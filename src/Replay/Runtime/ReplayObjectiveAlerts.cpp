#include "src/Replay/Runtime/ReplayObjectiveAlerts.h"

#include <cstdint>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayObjectiveAlerts {
    namespace {
        // "CAPTURED THE POINT". During demo playback the notify scene labels and
        // colours it with the attacking task force, which the capture has just set.
        constexpr int kPointCapturedAlert = 0x28010;
        constexpr int kMaximumCapturePoints = 16;

        AWorldInfo* g_world = nullptr;
        std::uint64_t g_seekGeneration = 0;
        bool g_pointContested = false;

        bool IsCapturePointActive(ATgRepInfo_Game* game) {
            ReplayEngine::ArrayView<ATgChaosCapturePoint*> points;
            if (!ReplayEngine::SnapshotArray(game->m_CapturePoints, &points, kMaximumCapturePoints)) return false;
            for (int index = 0; index < points.count; ++index) {
                ATgChaosCapturePoint* const point = points.data[index];
                if (ReplayEngine::IsLiveInstance(point, ATgChaosCapturePoint::StaticClass()) && point->r_eStatus == EObjectiveStatus::Status_Active) return true;
            }
            return false;
        }
    } // namespace

    void Update(ATgDemoRecSpectator* demoController, AWorldInfo* world) {
        const std::uint64_t seekGeneration = ReplayCompat::SeekGeneration();
        if (world != g_world || seekGeneration != g_seekGeneration) {
            // A new world or checkpoint restore replaces the replicated state.
            g_world = world;
            g_seekGeneration = seekGeneration;
            g_pointContested = false;
        }
        if (!demoController || !world || !ReplayEngine::IsLiveInstance(world->GRI, ATgRepInfo_Game::StaticClass())) return;

        // A capture makes the capturing team the attacker; the server clears the
        // attacker again before the next point opens. Payload rounds assign an
        // attacker without a point, so require that one was in play.
        auto* const game = static_cast<ATgRepInfo_Game*>(world->GRI);
        if (!game->r_AttackingTaskForce) {
            g_pointContested = g_pointContested || game->r_CapturingTaskForce || IsCapturePointActive(game);
            return;
        }
        if (!g_pointContested) return;

        g_pointContested = false;
        demoController->ClientShowAlert(kPointCapturedAlert);
        DebugLog::Print("replay showed point capture alert: attacking task force=%p", game->r_AttackingTaskForce);
    }
} // namespace ReplayObjectiveAlerts
