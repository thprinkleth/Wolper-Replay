#include "src/Replay/Compat/StrixStealthJuice.h"

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"

namespace ReplayCompat::StrixStealthJuice {
    void BeforeScript(void* object, const SDK::UFunction* function, const void* params) {
        if (!IsPlayingBack() || !object || !function || !params) return;
        static const SDK::FName replicatedEvent("ReplicatedEvent");
        static const SDK::FName remoteJuice("r_fRemoteOwlStealthJuice");
        if (function->Name.Index != replicatedEvent.Index) return;
        const auto* const event = static_cast<const SDK::AActor_ReplicatedEvent_Params*>(params);
        if (event->VarName.Index != remoteJuice.Index || event->VarName.Number != remoteJuice.Number) return;

        auto* const strix = static_cast<SDK::ATgPawn_Owl*>(static_cast<SDK::UObject*>(object));
        if (!strix->IsA(SDK::ATgPawn_Owl::StaticClass())) return;

        // UpdateOwlStealthFX sends the HUD bar the owner-simulated juice, which a
        // viewer never updates. The replicated remote value is the same quantity.
        strix->m_fOwlStealthJuice = strix->r_fRemoteOwlStealthJuice;
    }
} // namespace ReplayCompat::StrixStealthJuice
