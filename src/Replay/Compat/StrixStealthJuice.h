#pragma once

namespace SDK {
    class UFunction;
}

namespace ReplayCompat::StrixStealthJuice {
    // Playback only. Call before ProcessEvent dispatches a script event.
    void BeforeScript(void* object, const SDK::UFunction* function, const void* params);
} // namespace ReplayCompat::StrixStealthJuice
