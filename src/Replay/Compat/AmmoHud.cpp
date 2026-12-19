#include "src/Replay/Compat/AmmoHud.h"

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/SharedHooks.h"
#include "src/Replay/Runtime/ReplaySpectatorHud.h"

namespace ReplayCompat::AmmoHud {
    namespace {
        UpdateHudCenterAmmoFn g_updateAmmo = nullptr;
        UpdateHudCenterReticleFn g_updateReticle = nullptr;

        void HookedUpdateAmmo(SDK::UUIHudCenter* center, SDK::ATgDevice* device) {
            if (!IsPlayingBack()) {
                g_updateAmmo(center, device);
                return;
            }
            if (!center) return;

            HudDispatchScope scope;
            ReplaySpectatorHud::UpdateAmmo(center);
        }

        void HookedUpdateReticle(SDK::UUIHudCenter* center) {
            g_updateReticle(center);
            if (!IsPlayingBack() || !center) return;

            HudDispatchScope scope;
            ReplaySpectatorHud::UpdateAmmo(center);
        }

        bool Resolve() {
            void* const ammo = FindCode(kUpdateHudCenterAmmoPattern);
            if (!ammo) return false;
            g_updateAmmo = reinterpret_cast<UpdateHudCenterAmmoFn>(ammo);
            g_updateReticle = reinterpret_cast<UpdateHudCenterReticleFn>(FindCode(kUpdateHudCenterReticlePattern));
            if (!g_updateReticle) DebugLog::Print("replay ammo visibility hook unavailable: reticle signature missing");
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_updateAmmo, HookedUpdateAmmo, "spectator-ammo-hud"));
            if (g_updateReticle) bindings.push_back(Bind(g_updateReticle, HookedUpdateReticle, "spectator-ammo-visibility"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay ammo HUD", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::AmmoHud
