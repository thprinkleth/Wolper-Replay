#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "SDK.hpp"

namespace ReplayCompat::Recording {
    // Per-object recording marks indexed by GObjects slot. The demo driver
    // visits every actor on every recorded frame, where hash lookups cost
    // several percent of the game thread. Owned by the recording game thread.
    class ActorMarks {
    public:
        enum : std::uint8_t {
            ServerActor = 1 << 0,
            VolumeChecked = 1 << 1,
            VolumeAdmitted = 1 << 2,
            ProjectileChannel = 1 << 3,
            ProjectileTearOff = 1 << 4,
        };

        bool Has(const SDK::UObject* object, const std::uint8_t mark) const {
            const std::size_t slot = Slot(object);
            return slot < marks_.size() && (marks_[slot] & mark) != 0;
        }

        void Set(const SDK::UObject* object, const std::uint8_t mark) {
            const std::size_t slot = Slot(object);
            if (slot >= kMaximumSlots) return;
            if (slot >= marks_.size()) marks_.resize(std::max(slot + 1, marks_.size() * 2));
            marks_[slot] |= mark;
        }

        void Clear(const SDK::UObject* object, const std::uint8_t mark) {
            const std::size_t slot = Slot(object);
            if (slot < marks_.size()) marks_[slot] &= static_cast<std::uint8_t>(~mark);
        }

        // Slots are reused, so a newly spawned actor must start unmarked.
        void Forget(const SDK::UObject* object) {
            const std::size_t slot = Slot(object);
            if (slot < marks_.size()) marks_[slot] = 0;
        }

        void Reserve(const std::size_t slots) {
            marks_.assign(slots, 0);
        }

        void Release() {
            marks_ = {};
        }

        std::size_t CountWith(const std::uint8_t mask, const std::uint8_t value) const {
            return static_cast<std::size_t>(std::ranges::count_if(marks_, [&](const std::uint8_t marks) { return (marks & mask) == value; }));
        }

    private:
        static constexpr std::size_t kMaximumSlots = std::size_t{1} << 24;

        static std::size_t Slot(const SDK::UObject* object) {
            return object && object->ObjectInternalInteger >= 0 ? static_cast<std::size_t>(object->ObjectInternalInteger) : kMaximumSlots;
        }

        std::vector<std::uint8_t> marks_;
    };

    // A deferred volume is already present in the loaded map; it needs a demo
    // channel only when it has state to send.
    class CollisionAdmission {
    public:
        explicit CollisionAdmission(ActorMarks& marks) : marks_(marks) {}

        bool ShouldDefer(SDK::UObject* object, const SDK::UClass* blockingVolumeClass, const SDK::UClass* levelClass) {
            // Exact class only: DynamicBlockingVolume and game-specific volume
            // subclasses can carry additional replicated state and RPCs.
            if (!object || !blockingVolumeClass || object->Class != blockingVolumeClass) return false;

            if (marks_.Has(object, ActorMarks::VolumeAdmitted)) return false;
            if (!HasOnlyMapState(*static_cast<SDK::ABlockingVolume*>(object), levelClass)) {
                marks_.Set(object, ActorMarks::VolumeChecked | ActorMarks::VolumeAdmitted);
                return false;
            }
            marks_.Set(object, ActorMarks::VolumeChecked);
            ++deferredVisits_;
            return true;
        }

        void RequireChannel(SDK::UObject* object, const SDK::UClass* blockingVolumeClass) {
            if (object && blockingVolumeClass && object->Class == blockingVolumeClass) marks_.Set(object, ActorMarks::VolumeChecked | ActorMarks::VolumeAdmitted);
        }

        void Reset() {
            deferredVisits_ = 0;
        }

        std::size_t DeferredVolumes() const {
            return marks_.CountWith(ActorMarks::VolumeChecked | ActorMarks::VolumeAdmitted, ActorMarks::VolumeChecked);
        }

        std::uint64_t DeferredVisits() const {
            return deferredVisits_;
        }

    private:
        static bool HasOnlyMapState(const SDK::ABlockingVolume& actor, const SDK::UClass* levelClass) {
            // Native AActor/ABlockingVolume::GetOptimizedRepList (Paladins 8.1:
            // 0x140424cc0 / 0x14042ad30) omits baked transforms for this case.
            // The remaining initial properties must match the actual native
            // archetype. Never use the recording-start state as the baseline:
            // a collision toggle before DEMOREC must still be recorded.
            if (!actor.bStatic || !actor.bNoDelete || !actor.bSkipActorPropertyReplication || actor.bDeleteMe || actor.bTearOff || actor.bNetTemporary || actor.bForceDemoRelevant || actor.bAlwaysRelevant || actor.bHardAttach || actor.bNetInitialRotation || actor.bReplicateRigidBodyLocation || actor.bUpdateSimulatedPosition || actor.bNetTimelapse || actor.bForceNetUpdate) return false;
            // Seek-free loading releases the Linker after loading the package:
            // all 1,947 live Ascension Peak map volumes have a null Linker.
            // A package NetIndex and an actual Level outer identify map actors
            // without relying on that temporary loader (or accepting CDOs).
            if (!levelClass || !actor.Outer || actor.Outer->Class != levelClass || actor.NetIndex < 0) return false;
            if (actor.Physics != SDK::EPhysics::PHYS_None || actor.Role != SDK::ENetRole::ROLE_None || actor.RemoteRole != SDK::ENetRole::ROLE_Authority || actor.Owner || actor.Base || actor.Instigator || actor.bNetOwner || actor.bNetRelevant) return false;
            if (actor.Velocity.X != 0.0f || actor.Velocity.Y != 0.0f || actor.Velocity.Z != 0.0f) return false;

            const SDK::UObject* const archetype = actor.ObjectArchetype;
            if (!archetype || archetype->Class != actor.Class) return false;
            const auto& baseline = *static_cast<const SDK::ABlockingVolume*>(archetype);
            if (baseline.Role != SDK::ENetRole::ROLE_Authority || baseline.RemoteRole != SDK::ENetRole::ROLE_None || baseline.Physics != SDK::EPhysics::PHYS_None || baseline.Owner || baseline.Base || baseline.Instigator || baseline.bNetOwner || baseline.bNetRelevant || baseline.bHardAttach || baseline.bTearOff) return false;
            if (baseline.Velocity.X != 0.0f || baseline.Velocity.Y != 0.0f || baseline.Velocity.Z != 0.0f) return false;

            return actor.DrawScale == baseline.DrawScale && actor.bHidden == baseline.bHidden && actor.bCollideActors == baseline.bCollideActors && actor.bCollideWorld == baseline.bCollideWorld && actor.bBlockActors == baseline.bBlockActors && actor.bProjTarget == baseline.bProjTarget && actor.ReplicatedCollisionType == baseline.ReplicatedCollisionType && actor.BotRankId == baseline.BotRankId;
        }

        // Admission is permanent until stop/spawn, including after a return to
        // default state. Otherwise the replay would miss that return transition.
        ActorMarks& marks_;
        std::uint64_t deferredVisits_ = 0;
    };
} // namespace ReplayCompat::Recording
