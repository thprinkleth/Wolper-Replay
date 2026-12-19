#pragma once

namespace SDK {
    class UFunction;
}

namespace ReplayCompat::SpectatorKeybinds {
    // Playback only. Call before ProcessEvent dispatches a function. Returns
    // false when a keybind call would put gameplay bindings into the
    // spectator's input; the caller must not run it.
    bool BeforeScript(void* object, const SDK::UFunction* function, const void* params);
} // namespace ReplayCompat::SpectatorKeybinds
