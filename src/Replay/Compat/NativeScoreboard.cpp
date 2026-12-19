#include "src/Replay/Compat/NativeScoreboard.h"

#include <algorithm>
#include <iterator>

#include "SDK.hpp"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"

namespace ReplayCompat::NativeScoreboard {
    namespace {
        using UpdateFn = void (*)(SDK::UUIHudScoreboard*, int);
        using PopulateRowFn = void (*)(SDK::UUIHudScoreboard*, SDK::FScoreInfo*, SDK::ATgRepInfo_Player*, SDK::ATgRepInfo_Game*);
        using FindCardFn = SDK::UUIDataItem* (*)(SDK::UUIDataChampion*, int);

        using ReplayEngine::IsLive;

        UpdateFn g_update = nullptr;
        PopulateRowFn g_populate = nullptr;
        FindCardFn g_findCard = nullptr;

        constexpr SDK::ETG_EQUIP_POINT kLoadoutSlots[] = {
            SDK::ETG_EQUIP_POINT::EQP_CARD, SDK::ETG_EQUIP_POINT::EQP_CARD01, SDK::ETG_EQUIP_POINT::EQP_CARD02, SDK::ETG_EQUIP_POINT::EQP_CARD03, SDK::ETG_EQUIP_POINT::EQP_CARD04,
        };
        struct CardDefinition {
            int id = 0;
            SDK::UUIDataItem* item = nullptr;
        };
        struct CardCache {
            SDK::ATgRepInfo_Game* game = nullptr;
            ULONGLONG retryAfter = 0;
            CardDefinition cards[50]{};
        };
        thread_local CardCache g_cardCache;

        struct UpdateContext {
            SDK::UUIHudScoreboard* score = nullptr;
            SDK::ATgRepInfo_Game* game = nullptr;
            SDK::ATgRepInfo_Player* activePlayer = nullptr;
            SDK::ATgRepInfo_Player* players[2][5]{};
            bool painted[2][5]{};
            bool refreshTextures = false;
        };
        thread_local UpdateContext* g_context = nullptr;
        struct RowIdentity {
            SDK::ATgRepInfo_Player* player = nullptr;
            SDK::UGFxObject* clip = nullptr;
        };
        thread_local RowIdentity g_rows[2][5]{};

        bool CollectPlayers(UpdateContext& context) {
            ReplayEngine::ArrayView<SDK::APlayerReplicationInfo*> players;
            if (!ReplayEngine::SnapshotArray(context.game->PRIArray, &players, 128)) return false;
            int counts[2]{};
            for (int index = 0; index < players.count; ++index) {
                auto* base = players.data[index];
                if (!ReplayEngine::IsLiveInstance(base, SDK::ATgRepInfo_Player::StaticClass()) || base->bOnlySpectator) continue;
                auto* player = static_cast<SDK::ATgRepInfo_Player*>(base);
                auto* team = player->r_TaskForce;
                if (!IsLive(team) || team->r_bSpectator || team->r_nTaskForce < 1 || team->r_nTaskForce > 2) continue;
                const int side = team->r_nTaskForce - 1;
                auto& seats = context.players[side];
                if (std::find(std::begin(seats), std::end(seats), player) != std::end(seats)) continue;
                if (counts[side] < 5) seats[counts[side]++] = player;
            }
            return counts[0] + counts[1] > 0;
        }

        bool HasRecordedCard(SDK::ATgRepInfo_Player* player, SDK::UUIDataChampion* champion, int deviceId) {
            if (!player || player->r_nProfileId != champion->m_nBotId) return false;
            for (auto slot : kLoadoutSlots) {
                if (player->r_PlayerDevices[static_cast<int>(slot)].CurrentDeviceId == deviceId) return true;
            }
            return false;
        }

        // Resident UIDataItem objects only; nothing is created on a miss.
        SDK::UUIDataItem* RecordedCardDefinition(SDK::ATgRepInfo_Game* game, int deviceId) {
            if (g_cardCache.game != game) {
                g_cardCache = {};
                g_cardCache.game = game;
            }
            for (const auto& card : g_cardCache.cards) {
                if (card.id == deviceId && IsLive(card.item) && card.item->m_nId == deviceId) return card.item;
            }
            const ULONGLONG now = GetTickCount64();
            if (now < g_cardCache.retryAfter) return nullptr;
            g_cardCache.retryAfter = now + 1000;

            UpdateContext roster;
            roster.game = game;
            if (!CollectPlayers(roster) || !SDK::UObject::GObjects) return nullptr;
            std::fill(std::begin(g_cardCache.cards), std::end(g_cardCache.cards), CardDefinition{});
            int count = 0;
            for (auto& side : roster.players) {
                for (auto* player : side) {
                    if (!player) continue;
                    for (auto slot : kLoadoutSlots) {
                        const int id = player->r_PlayerDevices[static_cast<int>(slot)].CurrentDeviceId;
                        if (id > 0) g_cardCache.cards[count++].id = id;
                    }
                }
            }
            auto* itemClass = SDK::UUIDataItem::StaticClass();
            if (!itemClass) return nullptr;
            auto& objects = SDK::UObject::GetGlobalObjects();
            const auto objectCount = objects.Num();
            for (std::size_t index = 0; index < objectCount; ++index) {
                auto* object = objects.GetByIndex(index);
                if (!object || object->Class != itemClass) continue;
                auto* item = static_cast<SDK::UUIDataItem*>(object);
                if (!IsLive(item)) continue;
                for (int card = 0; card < count; ++card) {
                    if (g_cardCache.cards[card].id == item->m_nId) g_cardCache.cards[card].item = item;
                }
            }
            for (const auto& card : g_cardCache.cards) {
                if (card.id == deviceId) return card.item;
            }
            return nullptr;
        }

        void ResetTexture(SDK::UGFxObject* texture) {
            if (!IsLive(texture)) return;
            texture->SetString(SDK::FString(L"initialSource"), SDK::FString(L""), nullptr);
            texture->SetString(SDK::FString(L"source"), SDK::FString(L""), nullptr);
        }

        void PaintRow(UpdateContext& context, int side, int slot) {
            auto* player = context.players[side][slot];
            if (!player || context.painted[side][slot]) return;
            auto& row = side == 0 ? context.score->m_BlueScore[slot] : context.score->m_RedScore[slot];
            if (!IsLive(row.pObj)) return;
            context.painted[side][slot] = true;

            auto& identity = g_rows[side][slot];
            if (context.refreshTextures || identity.player != player || identity.clip != row.pObj) {
                identity = {player, row.pObj};
                ResetTexture(row.Icon);
                ResetTexture(row.TalentIcon);
                ResetTexture(row.PassiveIcon);
                for (auto* texture : row.CardIcon)
                    ResetTexture(texture);
            }
            std::fill(std::begin(row.nItemLevel), std::end(row.nItemLevel), 0);
            std::fill(std::begin(row.nItemV2Level), std::end(row.nItemV2Level), 0);
            context.activePlayer = player;
            g_populate(context.score, &row, player, context.game);
            context.activePlayer = nullptr;
        }

        void UpdateWithRoster(UpdateContext* context, int force) {
            g_context = context;
            __try {
                g_update(context->score, force);
                for (int side = 0; side < 2; ++side) {
                    for (int slot = 0; slot < 5; ++slot)
                        PaintRow(*context, side, slot);
                }
            } __finally {
                g_context = nullptr;
            }
        }

        SDK::UUIDataItem* HookedFindCard(SDK::UUIDataChampion* champion, int deviceId) {
            auto* result = g_findCard(champion, deviceId);
            if (result || !IsPlayingBack() || deviceId <= 0 || !IsLive(champion)) return result;

            if (g_context && g_context->activePlayer) {
                return HasRecordedCard(g_context->activePlayer, champion, deviceId) ? RecordedCardDefinition(g_context->game, deviceId) : nullptr;
            }

            auto* game = g_context ? g_context->game : nullptr;
            if (!game) {
                const auto objects = ReplayEngine::ResolveObjectContext();
                if (!ReplayEngine::AsDemoController(objects.controller) || !IsLive(objects.world) || !ReplayEngine::IsLiveInstance(objects.world->GRI, SDK::ATgRepInfo_Game::StaticClass())) return nullptr;
                game = static_cast<SDK::ATgRepInfo_Game*>(objects.world->GRI);
            }
            UpdateContext roster;
            roster.game = game;
            if (!CollectPlayers(roster)) return nullptr;
            for (auto& side : roster.players) {
                for (auto* player : side) {
                    if (HasRecordedCard(player, champion, deviceId)) return RecordedCardDefinition(game, deviceId);
                }
            }
            return nullptr;
        }

        void HookedUpdate(SDK::UUIHudScoreboard* score, int force) {
            if (g_context && g_context->score == score) return;
            if (!IsPlayingBack() || g_context || !IsLive(score) || score->m_bDead || score->m_bHasBeenUninitialized || !IsLive(score->m_pMovie) || !IsLive(score->m_pUIData)) {
                g_update(score, force);
                return;
            }
            auto* owner = score->m_pMovie->GetPlayerOwner();
            if (!ReplayEngine::AsDemoController(owner) || !IsLive(owner->WorldInfo) || !ReplayEngine::IsLiveInstance(owner->WorldInfo->GRI, SDK::ATgRepInfo_Game::StaticClass())) {
                g_update(score, force);
                return;
            }
            UpdateContext context;
            context.score = score;
            context.game = static_cast<SDK::ATgRepInfo_Game*>(owner->WorldInfo->GRI);
            context.refreshTextures = force != 0;
            if (CollectPlayers(context))
                UpdateWithRoster(&context, force);
            else
                g_update(score, force);
        }

        void HookedPopulateRow(SDK::UUIHudScoreboard* score, SDK::FScoreInfo* row, SDK::ATgRepInfo_Player* player, SDK::ATgRepInfo_Game* game) {
            if (!g_context || g_context->score != score || g_context->game != game) {
                g_populate(score, row, player, game);
                return;
            }
            for (int side = 0; side < 2; ++side) {
                for (int slot = 0; slot < 5; ++slot) {
                    if (g_context->players[side][slot] == player && player) {
                        PaintRow(*g_context, side, slot);
                        return;
                    }
                }
            }
        }

        bool Resolve() {
            void* const update = FindCode(kUpdateNativeScoreboardPattern);
            void* const populate = FindCode(kPopulateNativeScoreboardRowPattern);
            void* const findCard = FindCode(kFindNativeScoreboardCardPattern);
            if (!update || !populate || !findCard) return false;
            g_update = reinterpret_cast<UpdateFn>(update);
            g_populate = reinterpret_cast<PopulateRowFn>(populate);
            g_findCard = reinterpret_cast<FindCardFn>(findCard);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_update, HookedUpdate, "native-scoreboard-update"));
            bindings.push_back(Bind(g_populate, HookedPopulateRow, "native-scoreboard-row"));
            bindings.push_back(Bind(g_findCard, HookedFindCard, "native-scoreboard-card"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay native scoreboard", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::NativeScoreboard
