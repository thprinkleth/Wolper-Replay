#include "src/Replay/Compat/LanePusherSync.h"

#include <cstddef>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::LanePusherSync {
    static_assert(offsetof(SDK::ATgPawn_LanePusherBase, m_Spline) == 0x30A0);
    static_assert(offsetof(SDK::ASplineActor, Connections) == 0x280);

    namespace {
        using SplineMoveFn = void (*)(SDK::ATgPawn_LanePusherBase*, float, int);

        constexpr int kMaximumSplineConnections = 64;

        SplineMoveFn g_splineMove = nullptr;

        bool HasNextSegment(SDK::ATgSplineActor* spline) {
            if (!ReplayEngine::IsLiveInstance(spline, SDK::ATgSplineActor::StaticClass()) || spline->bDeleteMe) return false;
            ReplayEngine::ArrayView<SDK::FSplineConnection> connections;
            if (!ReplayEngine::SnapshotArray(spline->Connections, &connections, kMaximumSplineConnections) || connections.count == 0) return false;
            return ReplayEngine::IsLiveInstance(connections.data[0].ConnectTo, SDK::ASplineActor::StaticClass());
        }

        // Mirrors the native move's own test: exactly one connection, with a
        // target and a component.
        bool HasMovableSegment(SDK::ATgSplineActor* spline) {
            if (!ReplayEngine::IsLiveInstance(spline, SDK::ATgSplineActor::StaticClass()) || spline->bDeleteMe) return false;
            ReplayEngine::ArrayView<SDK::FSplineConnection> connections;
            if (!ReplayEngine::SnapshotArray(spline->Connections, &connections, kMaximumSplineConnections) || connections.count != 1) return false;
            return ReplayEngine::IsLiveInstance(connections.data[0].ConnectTo, SDK::ASplineActor::StaticClass()) && ReplayEngine::IsLiveInstance(connections.data[0].SplineComponent, SDK::USplineComponent::StaticClass());
        }

        void HookedSplineMove(SDK::ATgPawn_LanePusherBase* pusher, const float deltaTime, const int iterations) {
            // A null spline is handled natively.
            if (!IsPlayingBack() || !ReplayEngine::IsLiveInstance(pusher, SDK::ATgPawn_LanePusherBase::StaticClass()) || !pusher->m_Spline || HasMovableSegment(pusher->m_Spline)) {
                g_splineMove(pusher, deltaTime, iterations);
                return;
            }

            static thread_local unsigned int reports = 0;
            if (reports++ < 16) DebugLog::Print("replay skipped lane pusher spline move without a segment: pusher=%p spline=%p sync=%p", pusher, pusher->m_Spline, pusher->r_ServerSyncSpline);
        }

        bool ResolveMove() {
            g_splineMove = reinterpret_cast<SplineMoveFn>(FindCode(kLanePusherSplineMovePattern));
            return g_splineMove != nullptr;
        }

        void BindMove(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_splineMove, HookedSplineMove, "lane-pusher-spline-move"));
        }
    } // namespace

    void AfterScript(void* object, const SDK::UFunction* function) {
        if (!IsPlayingBack() || !object || !function) return;
        static const SDK::FName replicatedEvent("ReplicatedEvent");
        static const SDK::FName clientUpdateMoving("ClientUpdateMoving");
        if (function->Name.Index != replicatedEvent.Index && function->Name.Index != clientUpdateMoving.Index) return;

        auto* const pusher = static_cast<SDK::ATgPawn_LanePusherBase*>(static_cast<SDK::UObject*>(object));
        if (!ReplayEngine::IsLiveInstance(pusher, SDK::ATgPawn_LanePusherBase::StaticClass()) || !pusher->c_bServerSync || !pusher->m_bMoving) return;

        // The native sync walks the next segment of both splines when they differ.
        // A chain end or a mismatched demo reference has none and faults on null.
        if (pusher->m_Spline == pusher->r_ServerSyncSpline || (HasNextSegment(pusher->m_Spline) && HasNextSegment(pusher->r_ServerSyncSpline))) return;

        pusher->c_bServerSync = 0;
        DebugLog::Print("replay dropped lane pusher server sync without a next spline segment: pusher=%p spline=%p sync=%p", pusher, pusher->m_Spline, pusher->r_ServerSyncSpline);
    }

    const HookGroup& MoveGroup() {
        static const HookGroup group{"Replay lane pusher spline move", ResolveMove, BindMove};
        return group;
    }
} // namespace ReplayCompat::LanePusherSync
