#include "src/Replay/Compat/ReceivedHealing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"

namespace ReplayCompat::ReceivedHealing {
    namespace {
        using HealingFn = void (*)(void* overlay, int target, unsigned char targetType, int amount);

        constexpr std::size_t kMaximumPlayers = 64;
        constexpr int kRingSize = 32;
        constexpr std::uint32_t kHealedEvent = 0x350000;

        struct Sample {
            std::uintptr_t pawn = 0;
            int pawnId = 0;
            int queueIndex = -1;
        };

        HealingFn g_healing = nullptr;
        std::array<Sample, kMaximumPlayers> g_previous{};
        std::size_t g_count = 0;
        std::uintptr_t g_world = 0;
        int g_viewedPawnId = 0;
        int g_frame = -1;
        int g_seekFromFrame = -1;
        float g_time = -1.0f;

        int ViewedPawnId(SDK::ATgDemoRecSpectator* controller) {
            auto* const target = controller->ViewTarget;
            if (!target || !target->IsA(SDK::ATgPawn_Character::StaticClass()) || target->bDeleteMe) return 0;
            return static_cast<SDK::ATgPawn*>(target)->r_nPawnId;
        }

        void PresentEvents(SDK::ATgPawn* pawn, int previousIndex, SDK::UUIWorldOverlay* overlay) {
            const int latest = pawn->r_nFlashQueIndex;
            if (latest < previousIndex) return;
            const auto first = (std::max)({static_cast<std::int64_t>(previousIndex) + 1, static_cast<std::int64_t>(latest) - kRingSize + 1, static_cast<std::int64_t>(pawn->r_nFirstValidFlashEventIdx), std::int64_t{0}});
            for (auto index = first; index <= latest; ++index) {
                const auto slot = static_cast<std::size_t>(index % kRingSize);
                if ((static_cast<std::uint32_t>(pawn->r_nFlashEvent[slot]) & 0xff0000u) != kHealedEvent) continue;
                const auto& event = pawn->r_vFlashLocation[slot];
                if (event.Z != static_cast<float>(g_viewedPawnId) || !std::isfinite(event.X) || event.X < 1.0f || event.X >= static_cast<float>((std::numeric_limits<int>::max)())) continue;
                if (overlay && !overlay->m_bDead && !overlay->m_bHasBeenUninitialized) {
                    g_healing(overlay, pawn->r_nPawnId, 0, static_cast<int>(event.X));
                }
            }
        }

        void HookedHealing(void* overlay, int target, unsigned char targetType, int amount) {
            if (!IsPlayingBack()) g_healing(overlay, target, targetType, amount);
        }

        bool Resolve() {
            void* const target = FindCode(kCreateHealingNumberPattern);
            if (!target) return false;
            g_healing = reinterpret_cast<HealingFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_healing, HookedHealing, "received-healing"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay received healing", Resolve, BindAll};
        return group;
    }

    void Reset() {
        g_count = 0;
        g_world = 0;
        g_viewedPawnId = 0;
        g_frame = -1;
        g_seekFromFrame = -1;
        g_time = -1.0f;
    }

    void OnSeek() {
        g_seekFromFrame = g_frame;
        g_count = 0;
        g_time = -1.0f;
    }

    void Present(SDK::ATgDemoRecSpectator* controller, SDK::UUIWorldOverlay* overlay) {
        if (!IsPlayingBack() || !controller || !g_healing) return;
        auto* const world = controller->WorldInfo;
        if (!world) {
            Reset();
            return;
        }
        const auto worldId = reinterpret_cast<std::uintptr_t>(world);
        if (g_world != worldId) {
            Reset();
            g_world = worldId;
        }
        const int viewedPawnId = ViewedPawnId(controller);
        const bool targetChanged = g_viewedPawnId != viewedPawnId;
        if (targetChanged) {
            g_count = 0;
            g_viewedPawnId = viewedPawnId;
        }
        const float time = world->TimeSeconds;
        if (!std::isfinite(time)) {
            g_count = 0;
            return;
        }
        if (!targetChanged && time == g_time) return;
        int frame = 0, total = 0;
        world->GetDemoFrameInfo(&frame, &total);
        if (frame == g_seekFromFrame) return;
        g_seekFromFrame = -1;
        if (!targetChanged && frame == g_frame) return;
        if (frame < g_frame || time < g_time || time - g_time > 0.5f) g_count = 0;
        g_frame = frame;
        g_time = time;
        if (g_viewedPawnId <= 0) {
            g_count = 0;
            return;
        }
        auto* const info = world->GRI;
        if (!info || info->bDeleteMe || info->PRIArray.Num() > kMaximumPlayers) {
            g_count = 0;
            return;
        }
        std::array<Sample, kMaximumPlayers> next{};
        std::size_t count = 0;
        for (std::size_t i = 0; i < info->PRIArray.Num(); ++i) {
            auto* const entry = info->PRIArray[i];
            if (!entry || entry->bDeleteMe || !entry->IsA(SDK::ATgRepInfo_Player::StaticClass())) continue;
            auto* const pawn = static_cast<SDK::ATgRepInfo_Player*>(entry)->r_PawnOwner;
            if (!pawn || !pawn->IsA(SDK::ATgPawn_Character::StaticClass()) || pawn->bDeleteMe || pawn->r_CloneParentPRI || pawn->r_nPawnId <= 0) continue;
            static_assert(std::extent_v<decltype(pawn->r_nFlashEvent)> == kRingSize);
            static_assert(std::extent_v<decltype(pawn->r_vFlashLocation)> == kRingSize);
            const Sample sample{reinterpret_cast<std::uintptr_t>(pawn), pawn->r_nPawnId, pawn->r_nFlashQueIndex};
            for (std::size_t j = 0; j < g_count; ++j) {
                const auto& previous = g_previous[j];
                if (previous.pawn != sample.pawn || previous.pawnId != sample.pawnId) continue;
                PresentEvents(pawn, previous.queueIndex, overlay);
                break;
            }
            next[count++] = sample;
        }
        g_previous = next;
        g_count = count;
    }
} // namespace ReplayCompat::ReceivedHealing
