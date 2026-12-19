#include "src/Replay/Compat/FreecamHealthBars.h"

#include <cstdint>
#include <intrin.h>

#include "SDK.hpp"
#include "src/Game/GameContext.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::FreecamHealthBars {
    namespace {
        using ColorFn = int (*)(SDK::UUIComponent_HealthBar_Overlay_Player*, int);
        using TeamColorFn = int (*)(int friendly, int spectator, int team);

        ColorFn g_color = nullptr;
        TeamColorFn g_teamColor = nullptr;
        const void* g_nameColorCaller = nullptr;
        SDK::UUIWorldOverlay* g_scene = nullptr;
        SDK::ATgDemoRecSpectator* g_controller = nullptr;
        SDK::AHUD* g_hud = nullptr;
        bool g_wasFreecam = false;

        bool IsFreecam(SDK::ATgDemoRecSpectator* controller) {
            if (!IsPlayingBack() || !controller || !controller->IsA(SDK::ATgDemoRecSpectator::StaticClass())) return false;
            if (controller->ViewTarget && controller->ViewTarget->IsA(SDK::APawn::StaticClass())) return false;
            auto* camera = controller->PlayerCamera;
            if (!camera || !camera->IsA(SDK::ACamera::StaticClass())) return false;
            auto* current = camera->ViewTarget.Target;
            auto* pending = camera->PendingViewTarget.Target;
            return !(current && current->IsA(SDK::APawn::StaticClass())) && !(pending && pending->IsA(SDK::APawn::StaticClass()));
        }

        bool IsCurrentFreecam() {
            if (!GameContext::UEngineAddr) return false;
            auto* engine = *reinterpret_cast<SDK::UEngine**>(GameContext::UEngineAddr);
            if (!engine || !engine->GamePlayers.IsValidIndex(0)) return false;
            auto* player = engine->GamePlayers[0];
            return player && IsFreecam(static_cast<SDK::ATgDemoRecSpectator*>(player->Actor));
        }

        int HookedTeamColor(const int friendly, const int spectator, const int team) {
            const void* const caller = _ReturnAddress();
            const int nativeColor = g_teamColor(friendly, spectator, team);
            if (caller != g_nameColorCaller || !IsPlayingBack() || (team != 1 && team != 2)) return nativeColor;
            if (!IsCurrentFreecam()) return nativeColor;
            return team;
        }

        int HookedColor(SDK::UUIComponent_HealthBar_Overlay_Player* bar, const int tickType) {
            const int nativeColor = g_color(bar, tickType);
            if (!IsPlayingBack() || !bar || (bar->m_nTaskForce != 1 && bar->m_nTaskForce != 2)) return nativeColor;
            if (tickType != static_cast<int>(SDK::EHealthTickType::EHTT_Health) && tickType != static_cast<int>(SDK::EHealthTickType::EHTT_Shadow) && tickType != static_cast<int>(SDK::EHealthTickType::EHTT_SelfPoison)) return nativeColor;
            if (!IsCurrentFreecam()) return nativeColor;

            using Type = SDK::EHealthTickType;
            using Color = SDK::EHealthTickColor_Overlay;
            const bool blue = bar->m_nTaskForce == 1;
            switch (static_cast<Type>(tickType)) {
                case Type::EHTT_Health:
                    return static_cast<int>(blue ? Color::EHTCO_Blue : Color::EHTCO_Red);
                case Type::EHTT_Shadow:
                    return static_cast<int>(blue ? Color::EHTCO_DarkBlue : Color::EHTCO_DarkRed);
                case Type::EHTT_SelfPoison:
                    return static_cast<int>(blue ? Color::EHTCO_SelfPoisonBlue : Color::EHTCO_SelfPoisonRed);
                default:
                    return nativeColor;
            }
        }

        bool Resolve() {
            void* const color = FindCode(kPlayerHealthBarColorPattern);
            const auto* const nameSite = static_cast<const std::uint8_t*>(FindCode(kWorldOverlayNameColorCallPattern));
            if (!color || !nameSite) return false;
            const auto* const nameCall = nameSite + kWorldOverlayNameColorCallOffset;
            void* const teamColor = RelativeAddress::ResolveCallTarget<void*>(nameCall);
            if (!ReplayMemory::IsExecutable(teamColor)) return false;

            g_color = reinterpret_cast<ColorFn>(color);
            g_teamColor = reinterpret_cast<TeamColorFn>(teamColor);
            g_nameColorCaller = nameCall + 5;
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_color, HookedColor, "freecam-health-bar-color"));
            bindings.push_back(Bind(g_teamColor, HookedTeamColor, "freecam-name-color"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay freecam health bars", Resolve, BindAll};
        return group;
    }

    bool NeedsSync(SDK::ATgDemoRecSpectator* controller) {
        return controller != g_controller || (controller ? controller->myHUD : nullptr) != g_hud || IsFreecam(controller) != g_wasFreecam;
    }

    void Sync(SDK::ATgDemoRecSpectator* controller, SDK::UUIWorldOverlay* scene) {
        const bool freecam = IsFreecam(controller);
        if (scene == g_scene && !NeedsSync(controller)) return;
        ReplayEngine::ArrayView<SDK::FUIPlayerOverlay> players;
        if (!ReplayEngine::IsLiveInstance(scene, SDK::UUIWorldOverlay::StaticClass()) || scene->m_bDead || scene->m_bHasBeenUninitialized || !ReplayEngine::SnapshotArray(scene->m_PlayerOverlays, &players, 64)) {
            Reset();
            return;
        }
        g_scene = scene;
        g_controller = controller;
        g_hud = controller ? controller->myHUD : nullptr;
        g_wasFreecam = freecam;
        for (int index = 0; index < players.count; ++index) {
            auto* bar = players.data[index].pHealthBar;
            if (ReplayEngine::IsLiveInstance(bar, SDK::UUIComponent_HealthBar_Overlay_Player::StaticClass())) {
                bar->m_bColorDirty = true;
            }
        }
    }

    void Reset() {
        g_scene = nullptr;
        g_controller = nullptr;
        g_hud = nullptr;
        g_wasFreecam = false;
    }
} // namespace ReplayCompat::FreecamHealthBars
