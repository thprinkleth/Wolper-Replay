#include "src/Replay/Compat/FastForward.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/HookGroup.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::FastForward {
    namespace {
        // ReplayClipFile: frame 0 is the preamble and frame 1 is empty.
        constexpr std::int32_t kLastClipPreambleFrame = 1;
        constexpr std::int32_t kNoFrameLimit = (std::numeric_limits<std::int32_t>::max)();

        struct DeferredEvent {
            SDK::AActor* actor = nullptr;
            SDK::UFunction* function = nullptr;
            SDK::FName variable;
        };

        struct EventKey {
            const void* actor;
            int index;
            int number;
            bool operator==(const EventKey&) const = default;
        };

        struct EventKeyHash {
            std::size_t operator()(const EventKey& key) const noexcept {
                return std::hash<const void*>{}(key.actor) ^ (static_cast<std::size_t>(static_cast<std::uint32_t>(key.index)) << 1) ^ (static_cast<std::size_t>(static_cast<std::uint32_t>(key.number)) << 33);
            }
        };

        ReceiveBunchFn g_receiveActorBunch = nullptr;
        bool g_armed = false;
        // Bunches of later frames play normally.
        std::int32_t g_lastFilteredFrame = kNoFrameLimit;
        thread_local unsigned int g_bunchDepth = 0;
        std::vector<DeferredEvent> g_deferred;
        std::unordered_set<EventKey, EventKeyHash> g_seen;
        std::uint64_t g_droppedRpcs = 0;

        void HookedReceiveActorBunch(void* channel, void* bunch) {
            if (!g_armed) {
                g_receiveActorBunch(channel, bunch);
                return;
            }
            ++g_bunchDepth;
            g_receiveActorBunch(channel, bunch);
            --g_bunchDepth;
        }

        bool ResolveTarget() {
            g_receiveActorBunch = reinterpret_cast<ReceiveBunchFn>(FindCode(kReceiveActorChannelBunchPattern));
            return g_receiveActorBunch != nullptr;
        }

        void BindHooks(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_receiveActorBunch, HookedReceiveActorBunch, "clip-actor-bunch"));
        }

        const HookGroup& Group() {
            static const HookGroup group{"Replay fast-forward", ResolveTarget, BindHooks};
            return group;
        }

        // The playback frame and whether the demo connection is past its handshake.
        bool ReadDriver(std::int32_t& frame, bool& open) {
            void** const slot = ResolveDemoDriverSlot();
            void* const driver = slot ? *slot : nullptr;
            void* connection = nullptr;
            std::int32_t state = 0;
            if (!ReplayMemory::ReadField(driver, kDemoDriverFrameOffset, &frame) || !ReplayMemory::ReadField(driver, kNetDriverServerConnectionOffset, &connection) || !ReplayMemory::ReadField(connection, kConnectionStateOffset, &state)) return false;
            open = state == kConnectionStateOpen;
            return true;
        }

        void Defer(void* object, SDK::UFunction* function, const void* params) {
            if (!ReplayMemory::IsReadable(params, sizeof(SDK::AActor_ReplicatedEvent_Params))) return;
            const SDK::FName variable = static_cast<const SDK::AActor_ReplicatedEvent_Params*>(params)->VarName;
            if (!g_seen.insert({object, variable.Index, variable.Number}).second) return;
            g_deferred.push_back({static_cast<SDK::AActor*>(static_cast<SDK::UObject*>(object)), function, variable});
        }

        void Clear() {
            g_armed = false;
            g_lastFilteredFrame = kNoFrameLimit;
            g_deferred.clear();
            g_seen.clear();
            g_droppedRpcs = 0;
        }

        void FireDeferred(const std::vector<DeferredEvent>& events) {
            const std::uint64_t seekGeneration = SeekGeneration();
            for (const DeferredEvent& event : events) {
                std::uint32_t flags = 0;
                if (!ReplayEngine::IsLiveInstance(event.actor, SDK::AActor::StaticClass()) || !ReplayMemory::ReadField(event.actor, kActorFlagsOffset, &flags) || (flags & kActorDeleteMeMask) != 0) continue;
                // The address may now hold a different actor.
                auto* const owner = static_cast<SDK::UClass*>(event.function->Outer);
                if (!owner || !event.actor->IsA(owner)) continue;
                SDK::AActor_ReplicatedEvent_Params params{event.variable};
                event.actor->ProcessEvent(event.function, &params);
                if (SeekGeneration() != seekGeneration) return;
            }
        }
    } // namespace

    void ArmForClip() {
        Clear();
        if (!EnsureInstalled(Group())) return;
        g_armed = true;
        g_lastFilteredFrame = kLastClipPreambleFrame;
        DebugLog::Print("replay clip preamble armed");
    }

    bool Begin() {
        if (!g_armed) {
            Clear();
            if (!EnsureInstalled(Group())) return false;
            g_armed = true;
        }
        g_lastFilteredFrame = kNoFrameLimit;
        return true;
    }

    void Finish() {
        if (!g_armed) return;
        const std::vector<DeferredEvent> events = std::move(g_deferred);
        const std::uint64_t droppedRpcs = g_droppedRpcs;
        Clear();
        FireDeferred(events);
        DebugLog::Print("replay fast-forward finished: rpcsDropped=%llu eventsFired=%zu", static_cast<unsigned long long>(droppedRpcs), events.size());
    }

    void Disarm() {
        Clear();
    }

    bool BeforeScript(void* object, SDK::UFunction* function, const void* params) {
        if (!g_armed || g_bunchDepth == 0 || !object || !function) return false;

        std::int32_t frame = 0;
        bool open = false;
        if (g_lastFilteredFrame != kNoFrameLimit && ReadDriver(frame, open) && frame > g_lastFilteredFrame) return false;

        if ((function->FunctionFlags & kFunctionNet) != 0) {
            ++g_droppedRpcs;
            return true;
        }
        static const int replicatedEventNameIndex = SDK::FName("ReplicatedEvent").Index;
        if (function->Name.Index != replicatedEventNameIndex) return false;
        Defer(object, function, params);
        return true;
    }

    void Update() {
        if (!g_armed || g_lastFilteredFrame == kNoFrameLimit) return;

        std::int32_t frame = 0;
        bool open = false;
        if (!ReadDriver(frame, open) || !open || frame < g_lastFilteredFrame) return;
        Finish();
    }
} // namespace ReplayCompat::FastForward
