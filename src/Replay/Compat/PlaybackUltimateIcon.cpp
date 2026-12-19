#include "src/Replay/Compat/PlaybackUltimateIcon.h"

#include <cstdint>

#include "SDK.hpp"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::PlaybackUltimateIcon {
    namespace {
        using UpdateIconFn = void (*)(SDK::UUIComponent_HudSkillIcon_Ult* icon, float deltaSeconds, int equipPoint, int extra);
        using SetAlphaFn = void (*)(SDK::UGFxObject* object, float alpha);

        constexpr int kUltimateSlot = 2;
        constexpr int kReadyStatus = 2;

        UpdateIconFn g_updateIcon = nullptr;
        SetAlphaFn g_setShadowAlpha = nullptr;

        bool ViewedPawnLacksUltimateDevice() {
            const auto objects = ReplayEngine::ResolveGameThreadContext();
            auto* const controller = ReplayEngine::AsDemoController(objects.controller);
            if (!controller || !ReplayEngine::IsLiveInstance(controller->ViewTarget, SDK::ATgPawn::StaticClass())) return false;
            return !static_cast<SDK::ATgPawn*>(controller->ViewTarget)->m_EquippedDevices[kUltimateSlot];
        }

        void HookedUpdateIcon(SDK::UUIComponent_HudSkillIcon_Ult* icon, const float deltaSeconds, const int equipPoint, const int extra) {
            g_updateIcon(icon, deltaSeconds, equipPoint, extra);
            if (!IsPlayingBack() || !icon || icon->m_nSkillStatus != kReadyStatus || !icon->m_mcSkillShadow) return;

            const ReplayMemory::RegionScope regions;
            if (ViewedPawnLacksUltimateDevice()) g_setShadowAlpha(icon->m_mcSkillShadow, 0.0f);
        }

        bool Resolve() {
            auto* const updateIcon = static_cast<std::uint8_t*>(FindCode(kUpdateUltimateIconPattern));
            if (!updateIcon || updateIcon[kUltimateIconShadowAlphaCallOffset] != 0xE8) return false;
            void* const setAlpha = RelativeAddress::ResolveCallTarget<void*>(updateIcon + kUltimateIconShadowAlphaCallOffset);
            if (!ReplayMemory::IsExecutable(setAlpha)) return false;

            g_updateIcon = reinterpret_cast<UpdateIconFn>(updateIcon);
            g_setShadowAlpha = reinterpret_cast<SetAlphaFn>(setAlpha);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_updateIcon, HookedUpdateIcon, "playback-ultimate-icon"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay playback ultimate icon", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::PlaybackUltimateIcon
