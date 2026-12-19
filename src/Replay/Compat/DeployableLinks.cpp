#include "src/Replay/Compat/DeployableLinks.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::DeployableLinks {
    namespace {
        constexpr int kMaximumEntries = 1024;

        bool IsLive(SDK::ATgDeployable* deployable) {
            return ReplayEngine::IsLiveInstance(deployable, SDK::ATgDeployable::StaticClass()) && !deployable->bDeleteMe;
        }

        bool IsLive(SDK::ATgRepInfo_Deployable* info) {
            return ReplayEngine::IsLiveInstance(info, SDK::ATgRepInfo_Deployable::StaticClass()) && !info->bDeleteMe;
        }

        template<typename T>
        std::vector<T*> Copy(const SDK::TArray<T*>& source) {
            ReplayEngine::ArrayView<T*> view;
            if (!ReplayEngine::SnapshotArray(source, &view, kMaximumEntries)) return {};
            return {view.data, view.data + view.count};
        }

        // A shield that a channel close or checkpoint restore destroys never
        // unregisters. Garbage collection then leaves None in its slot, which
        // every simulated projectile's CheckShieldPassthrough dereferences.
        void PruneBlockers(SDK::ATgRepInfo_Game* game) {
            ReplayEngine::ArrayView<SDK::ATgDeployable*> blockers;
            if (!ReplayEngine::SnapshotArray(game->m_MovableProjBlockers, &blockers, kMaximumEntries)) return;

            int kept = 0;
            for (int index = 0; index < blockers.count; ++index) {
                if (IsLive(blockers.data[index])) blockers.data[kept++] = blockers.data[index];
            }
            if (kept == blockers.count) return;

            std::fill(blockers.data + kept, blockers.data + blockers.count, nullptr);
            blockers.count = kept;
            std::memcpy(&game->m_MovableProjBlockers, &blockers, sizeof(blockers));
        }

        // A demo can hold a deployable and its TgRepInfo_Deployable with only one
        // of their references to each other: whichever was serialized before the
        // other had a demo channel recorded None, which is never resent. The
        // world overlay places damage numbers on a deployable through the info's
        // owner, so restore both links and notify them as their receipt would.
        void Relink(SDK::ATgRepInfo_Game* game) {
            static const SDK::FName ownerName("r_DeployableOwner");
            static const SDK::FName infoName("r_DRI");

            for (SDK::ATgDeployable* const deployable : Copy(game->m_Deployables)) {
                if (!IsLive(deployable)) continue;
                SDK::ATgRepInfo_Deployable* const info = deployable->r_DRI;
                if (!IsLive(info) || info->r_DeployableOwner) continue;
                info->r_DeployableOwner = deployable;
                info->ReplicatedEvent(ownerName);
            }
            for (SDK::ATgRepInfo_Deployable* const info : Copy(game->m_DRIArray)) {
                if (!IsLive(info)) continue;
                SDK::ATgDeployable* const deployable = info->r_DeployableOwner;
                if (!IsLive(deployable) || deployable->r_DRI) continue;
                deployable->r_DRI = info;
                deployable->ReplicatedEvent(infoName);
            }
        }
    } // namespace

    void Repair(SDK::AWorldInfo* world) {
        if (!IsPlayingBack() || !ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) || world->bDeleteMe) return;
        auto* const game = static_cast<SDK::ATgRepInfo_Game*>(world->GRI);
        if (!ReplayEngine::IsLiveInstance(game, SDK::ATgRepInfo_Game::StaticClass())) return;

        PruneBlockers(game);
        Relink(game);
    }
} // namespace ReplayCompat::DeployableLinks
