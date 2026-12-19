#include "src/Replay/Compat/CaptureHud.h"

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::CaptureHud {
    namespace {
        using UpdateSiegeFn = void (*)(SDK::UUIHudScore*);

        UpdateSiegeFn g_updateSiege = nullptr;
        thread_local bool g_updating = false;

        template<typename T>
        bool IsA(T* object) {
            return object && object->IsA(T::StaticClass());
        }

        SDK::ATgRepInfo_Player* TeamOnePlayer(SDK::APlayerReplicationInfo* candidate, SDK::ATgRepInfo_TaskForce* team) {
            if (!candidate || !candidate->IsA(SDK::ATgRepInfo_Player::StaticClass())) return nullptr;
            auto* player = static_cast<SDK::ATgRepInfo_Player*>(candidate);
            return player->r_TaskForce == team ? player : nullptr;
        }

        // Any recorded TF1 player; the two teams still own their scores.
        SDK::ATgRepInfo_Player* FindCapturePlayer(SDK::ATgPlayerController* owner) {
            if (!IsA(owner->WorldInfo)) return nullptr;
            if (!owner->WorldInfo->GRI || !owner->WorldInfo->GRI->IsA(SDK::ATgRepInfo_Game::StaticClass())) return nullptr;
            auto* game = static_cast<SDK::ATgRepInfo_Game*>(owner->WorldInfo->GRI);
            SDK::ATgRepInfo_TaskForce* team = game->GetTaskForce(1, false);
            SDK::ATgRepInfo_TaskForce* enemy = game->GetTaskForce(2, false);
            if (!IsA(team) || !IsA(enemy) || team->r_bSpectator) return nullptr;
            if (auto* player = TeamOnePlayer(owner->CachedPRI, team)) return player;
            if (auto* player = TeamOnePlayer(owner->PlayerReplicationInfo, team)) return player;

            ReplayEngine::ArrayView<SDK::APlayerReplicationInfo*> players;
            if (!ReplayEngine::SnapshotArray(game->PRIArray, &players, 128)) return nullptr;
            for (int index = 0; index < players.count; ++index) {
                if (auto* player = TeamOnePlayer(players.data[index], team)) return player;
            }
            return nullptr;
        }

        // Keep this helper free of C++ objects so MSVC SEH can restore CachedPRI.
        void UpdateWithPlayer(SDK::UUIHudScore* score, SDK::ATgPlayerController* owner, SDK::ATgRepInfo_Player* player) {
            SDK::ATgRepInfo_Player* const saved = owner->CachedPRI;
            owner->CachedPRI = player;
            g_updating = true;
            __try {
                g_updateSiege(score);
            } __finally {
                owner->CachedPRI = saved;
                g_updating = false;
            }
        }

        void HookedUpdateSiege(SDK::UUIHudScore* score) {
            if (!IsPlayingBack() || g_updating || !IsA(score) || score->m_bDead || score->m_bHasBeenUninitialized || !IsA(score->m_pMovie)) {
                g_updateSiege(score);
                return;
            }
            SDK::ATgPlayerController* owner = score->m_pMovie->GetPlayerOwner();
            if (!owner || !owner->IsA(SDK::ATgDemoRecSpectator::StaticClass())) {
                g_updateSiege(score);
                return;
            }

            if (SDK::ATgRepInfo_Player* player = FindCapturePlayer(owner)) {
                UpdateWithPlayer(score, owner, player);
            } else {
                g_updateSiege(score);
            }
        }

        bool Resolve() {
            void* const target = FindCode(kUpdateSiegeHudPattern);
            if (!target) return false;
            g_updateSiege = reinterpret_cast<UpdateSiegeFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_updateSiege, HookedUpdateSiege, "capture-hud-update"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay capture HUD", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::CaptureHud
