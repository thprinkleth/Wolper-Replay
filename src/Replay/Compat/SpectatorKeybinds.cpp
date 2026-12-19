#include "src/Replay/Compat/SpectatorKeybinds.h"

#include <cstdint>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"

namespace ReplayCompat::SpectatorKeybinds {
    namespace {
        // TgPlayerController routes these to GetPlayerInputClass unless
        // bSpectator is set. That getter caches TgPlayerInput(PlayerInput), and a
        // spectator's TgSpectatorInput passes the cast, so ReloadKeybindsForPawn
        // replaces Q, E, Shift, Space, Tab, F and other spectator keys with the
        // viewer's ability binds.
        bool IsKeybindFunction(const SDK::UFunction* function) {
            static const int setCommandBind = SDK::FName("SetCommandBindPC").Index;
            static const int setBind = SDK::FName("SetBindPC").Index;
            static const int unbindCommand = SDK::FName("UnbindCommandPC").Index;
            static const int unbindCommandAll = SDK::FName("UnbindCommandAllPC").Index;
            const int name = function->Name.Index;
            return name == setCommandBind || name == setBind || name == unbindCommand || name == unbindCommandAll;
        }
    } // namespace

    bool BeforeScript(void* object, const SDK::UFunction* function, const void* params) {
        if (!IsPlayingBack() || !object || !function || !params || !IsKeybindFunction(function)) return true;
        if (!static_cast<SDK::UObject*>(object)->IsA(SDK::ATgSpectatorController::StaticClass())) return true;

        // Each of these functions takes bSpectator as its first parameter.
        const bool spectatorBinding = (*static_cast<const std::uint8_t*>(params) & 1) != 0;
        if (spectatorBinding) return true;

        DebugLog::Print("replay skipped gameplay keybind call on spectator: function=%s controller=%p", function->GetName().c_str(), object);
        return false;
    }
} // namespace ReplayCompat::SpectatorKeybinds
