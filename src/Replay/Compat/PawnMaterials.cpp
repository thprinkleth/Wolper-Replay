#include "src/Replay/Compat/PawnMaterials.h"

#include <cstddef>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::PawnMaterials {
    namespace {
        using SetParamFn = void (*)(SDK::ATgPawn*, const SDK::FName*, float);
        // The native UMaterialInstance virtual, not its ProcessEvent wrapper:
        // FName is passed by value in RDX and the scalar in XMM2.
        using SetScalarFn = void (*)(SDK::UMaterialInstanceConstant*, SDK::FName, float);

        SetParamFn g_setParam = nullptr;

        // Returns the number of entries skipped as invalid.
        int SetMaterialParams(const SDK::TArray<SDK::UMaterialInstanceConstant*>& source, const SDK::FName name, const float value) {
            ReplayEngine::ArrayView<SDK::UMaterialInstanceConstant*> materials;
            if (!ReplayEngine::SnapshotArray(source, &materials, 256)) return 1;

            int rejected = 0;
            for (int i = 0; i < materials.count; ++i) {
                auto* const material = materials.data[i];
                void* vtable = nullptr;
                SetScalarFn setter = nullptr;
                if (!ReplayEngine::IsLiveInstance(material, SDK::UMaterialInstanceConstant::StaticClass()) || !ReplayMemory::ReadField(material, 0, &vtable) || !ReplayMemory::ReadField(vtable, kMaterialSetScalarVirtualOffset, &setter) || !ReplayMemory::IsExecutable(reinterpret_cast<const void*>(setter))) {
                    ++rejected;
                    continue;
                }
                setter(material, name, value);
            }
            return rejected;
        }

        void HookedSetParam(SDK::ATgPawn* pawn, const SDK::FName* name, const float value) {
            if (!IsPlayingBack()) {
                g_setParam(pawn, name, value);
                return;
            }
            if (!ReplayEngine::IsLiveInstance(pawn, SDK::ATgPawn::StaticClass()) || pawn->bDeleteMe || !ReplayMemory::IsReadable(name, sizeof(*name))) return;

            const SDK::FName parameter = *name;
            int rejected = SetMaterialParams(pawn->m_ReplacementMICsBody, parameter, value);
            rejected += SetMaterialParams(pawn->m_ReplacementMICsHead, parameter, value);
            rejected += SetMaterialParams(pawn->m_ReplacementMICsWeapon, parameter, value);
            if (rejected) {
                static thread_local unsigned int reports = 0;
                if (reports++ < 8) DebugLog::Print("replay skipped invalid replacement material references: pawn=%p count=%d", pawn, rejected);
            }
        }

        bool Resolve() {
            void* const target = FindCode(kSetReplacementMaterialParamPattern);
            if (!target) return false;
            g_setParam = reinterpret_cast<SetParamFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_setParam, HookedSetParam, "replacement-material-params"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay pawn materials", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::PawnMaterials
