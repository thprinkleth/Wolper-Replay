#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat {
    // The UFunction thunks the script hooks observe. False until the game's
    // script packages are loaded, which callers retry each tick.
    bool ResolveScriptTargets();
    // The engine's ProcessEvent; part of the mandatory signature set.
    bool ResolveProcessEvent();

    // ProcessEvent is the chokepoint both sessions use: recording mirrors
    // accepted RPCs and arms projectile tear-off, playback routes recorded
    // controller RPCs and finishes projectiles.
    const HookGroup& ProcessEventGroup();
    // The UnrealScript native dispatcher and the per-function thunks playback
    // observes for cooldown and explosion events.
    const HookGroup& ScriptDispatchGroup();

    // Calls the engine's ProcessEvent directly, bypassing the replay hook.
    void InvokeProcessEvent(void* object, void* function, const void* params);

    // Generated GFx wrappers re-enter ProcessEvent. HUD painting runs inside
    // this scope so the hook forwards those calls without replay work.
    class HudDispatchScope {
    public:
        HudDispatchScope() noexcept;
        ~HudDispatchScope();

        HudDispatchScope(const HudDispatchScope&) = delete;
        HudDispatchScope& operator=(const HudDispatchScope&) = delete;
    };
} // namespace ReplayCompat
