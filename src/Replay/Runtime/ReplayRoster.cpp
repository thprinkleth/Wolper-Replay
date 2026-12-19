#include "src/Replay/Runtime/ReplayRoster.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/MountPresentation.h"
#include "src/Replay/Compat/PawnPresentation.h"
#include "src/Replay/Runtime/ReplayCooldowns.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayText.h"

namespace ReplayRoster {
    namespace {
        constexpr int kMaximumPawnWalk = 512;
        constexpr int kMaximumPlayers = 128;
        constexpr int kExpectedPlayers = 10;
        constexpr ULONGLONG kSeedSettleMs = 400;
        constexpr ULONGLONG kTeamGraceMs = 6000;

        constexpr std::array<ETG_EQUIP_POINT, 5> kHudSlots{{
            ETG_EQUIP_POINT::EQP_AUTO,
            ETG_EQUIP_POINT::EQP_OFFHAND01,
            ETG_EQUIP_POINT::EQP_OFFHAND,
            ETG_EQUIP_POINT::EQP_OFFHAND02,
            ETG_EQUIP_POINT::EQP_ALT_FIRE,
        }};

        struct Entry {
            int playerId = 0;
            std::string name;
            std::string champion;
            int teamId = -1;
            int column = 0;
            int row = 0;

            ATgRepInfo_Player* playerInfo = nullptr;
            ATgPawn* pawn = nullptr;
            bool alive = false;
            bool present = false;
        };

        struct Candidate {
            ATgRepInfo_Player* playerInfo = nullptr;
            int playerId = 0;
            int teamId = -1;
            std::string name;
        };

        struct PawnLink {
            ATgRepInfo_Player* playerInfo = nullptr;
            ATgPawn* pawn = nullptr;
        };

        std::vector<Entry> g_entries;
        std::array<int, 2> g_columnTeams{-1, -1};
        std::array<int, 2> g_columnRows{0, 0};
        bool g_seeded = false;
        bool g_allowUnknownTeams = false;
        int g_lastReadyCount = -1;
        ULONGLONG g_readyCountSince = 0;
        ULONGLONG g_firstCandidateAt = 0;
        // Old demos never replicate r_PawnOwner; one bounded PawnList scan
        // recovers their bodies without a recurring hitch.
        bool g_pawnListFallbackRequested = true;

        int g_activeIndex = -1;
        std::uintptr_t g_activePawn = 0;
        int g_activePlayerId = 0;
        bool g_waitingForRespawn = false;
        bool g_attachmentRestorePending = false;

        int SpectatorDeviceId(ATgPawn* pawn, ATgRepInfo_Player* playerInfo, const std::size_t slot) {
            if (!pawn) return 0;

            ATgDevice* const device = pawn->m_EquippedDevices[slot];
            if (ReplayEngine::IsLiveInstance(device, ATgDevice::StaticClass()) && device->r_nDeviceId > 0) return device->r_nDeviceId;
            const int replicatedDeviceId = pawn->r_EquipDeviceInfo[slot].nDeviceId;
            if (replicatedDeviceId > 0) return replicatedDeviceId;
            return playerInfo ? (std::max)(0, playerInfo->r_PlayerDevices[slot].CurrentDeviceId) : 0;
        }

        // Fills missing spectator device ids from the replicated equip slots;
        // playback-local UI state that never creates devices.
        bool RepairSpectatorAbilityCache(ATgPawn* pawn) {
            if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return false;

            APlayerReplicationInfo* const basePlayerInfo = pawn->PlayerReplicationInfo;
            if (!ReplayEngine::IsLiveInstance(basePlayerInfo, ATgRepInfo_Player::StaticClass())) return false;
            auto* const playerInfo = static_cast<ATgRepInfo_Player*>(basePlayerInfo);

            bool repaired = false;
            for (std::size_t slot = 0; slot < std::size(pawn->r_EquipDeviceInfo); ++slot) {
                const int deviceId = pawn->r_EquipDeviceInfo[slot].nDeviceId;
                if (deviceId <= 0) continue;

                auto& cached = playerInfo->r_PlayerDevices[slot];
                if (cached.CurrentDeviceId <= 0) {
                    cached.CurrentDeviceId = deviceId;
                    repaired = true;
                }
                if (cached.CurrentDeviceCount <= 0) {
                    cached.CurrentDeviceCount = 1;
                    repaired = true;
                }
                for (std::size_t team = 0; team < std::size(cached.LastKnownDeviceId); ++team) {
                    if (cached.LastKnownDeviceId[team] <= 0) {
                        cached.LastKnownDeviceId[team] = deviceId;
                        repaired = true;
                    }
                    if (cached.LastKnownDeviceCount[team] <= 0) {
                        cached.LastKnownDeviceCount[team] = 1;
                        repaired = true;
                    }
                }
            }
            return repaired;
        }

        int ResolveTeam(ATgRepInfo_Player* playerInfo) {
            ATgRepInfo_TaskForce* const taskForce = playerInfo->r_TaskForce;
            if (ReplayEngine::IsLiveInstance(taskForce, ATgRepInfo_TaskForce::StaticClass())) return static_cast<int>(taskForce->r_nTaskForce);

            ATeamInfo* const team = playerInfo->Team;
            return ReplayEngine::IsLiveInstance(team, ATeamInfo::StaticClass()) ? team->TeamIndex : -1;
        }

        int ResolvePlayerId(ATgRepInfo_Player* playerInfo) {
            if (playerInfo->r_nPlayerId > 0) return playerInfo->r_nPlayerId;
            if (playerInfo->PlayerID > 0) return playerInfo->PlayerID;
            return 0;
        }

        // Recorded pawn identity first: PRI links lag camera changes and
        // retained pawn pointers lag respawns.
        Entry* FindViewedEntry(ATgPawn* pawn, ATgRepInfo_Player* playerInfo) {
            if (pawn) {
                const int pawnId = pawn->r_nPawnId;
                if (pawnId > 0) {
                    const auto idMatch = std::find_if(g_entries.begin(), g_entries.end(), [pawnId](const Entry& entry) { return entry.playerInfo && (entry.playerInfo->r_nPawnId == pawnId || entry.playerInfo->r_nControlledPawnId == pawnId); });
                    if (idMatch != g_entries.end()) return &*idMatch;
                }
                const auto pawnMatch = std::find_if(g_entries.begin(), g_entries.end(), [pawn](const Entry& entry) { return entry.pawn == pawn || (entry.playerInfo && entry.playerInfo->r_PawnOwner == pawn); });
                if (pawnMatch != g_entries.end()) return &*pawnMatch;
            }
            if (!playerInfo) return nullptr;

            const auto infoMatch = std::find_if(g_entries.begin(), g_entries.end(), [playerInfo](const Entry& entry) { return entry.playerInfo == playerInfo; });
            if (infoMatch != g_entries.end()) return &*infoMatch;

            const int playerId = ResolvePlayerId(playerInfo);
            if (playerId <= 0) return nullptr;
            const auto idMatch = std::find_if(g_entries.begin(), g_entries.end(), [playerId](const Entry& entry) { return entry.playerId == playerId; });
            return idMatch == g_entries.end() ? nullptr : &*idMatch;
        }

        std::vector<Candidate> CollectCandidates(AWorldInfo* world) {
            std::vector<Candidate> candidates;
            if (!ReplayEngine::IsLiveInstance(world, AWorldInfo::StaticClass())) return candidates;

            AGameReplicationInfo* const game = world->GRI;
            if (!ReplayEngine::IsLiveInstance(game, AGameReplicationInfo::StaticClass())) return candidates;

            ReplayEngine::ArrayView<APlayerReplicationInfo*> players{};
            if (!ReplayEngine::SnapshotArray(game->PRIArray, &players, kMaximumPlayers)) return candidates;

            for (int index = 0; index < players.count; ++index) {
                APlayerReplicationInfo* const base = players.data[index];
                if (!ReplayEngine::IsLiveInstance(base, ATgRepInfo_Player::StaticClass())) continue;

                auto* const playerInfo = static_cast<ATgRepInfo_Player*>(base);
                if (playerInfo->bOnlySpectator) continue;

                Candidate candidate;
                candidate.playerInfo = playerInfo;
                candidate.playerId = ResolvePlayerId(playerInfo);
                candidate.teamId = ResolveTeam(playerInfo);
                candidate.name = ReplayText::FStringToUtf8(playerInfo->PlayerName);
                if (candidate.playerId == 0 && candidate.name.empty()) continue;

                candidates.push_back(std::move(candidate));
            }
            return candidates;
        }

        // Explicit death state wins over stale positive health or HUD values.
        bool IsAlive(ATgPawn* pawn, ATgRepInfo_Player* playerInfo) {
            if (pawn->r_DeathInfo.bDead || pawn->bPlayedDeath || pawn->bTearOff || pawn->bDeleteMe || (playerInfo && playerInfo->c_bIsDying)) return false;
            if (playerInfo && playerInfo->r_nHealthMaximum > 0) return playerInfo->r_nHealthCurrent > 0;

            const float propertyHealth = pawn->r_CurrentPropValues[static_cast<int>(ETG_PAWN_PROPERTIES::TGPIDX_HEALTH)];
            return propertyHealth > 0.0f || pawn->Health > 0 || pawn->c_fHUDHealthPercent > 0.0f;
        }

        void CollectPawnLinks(AWorldInfo* world, std::vector<PawnLink>& links) {
            links.clear();
            if (!ReplayEngine::IsLiveInstance(world, AWorldInfo::StaticClass())) return;

            ReplayCompat::MountPresentation::BeginRefresh();
            UClass* const characterClass = ATgPawn_Character::StaticClass();
            UClass* const playerInfoClass = ATgRepInfo_Player::StaticClass();

            const auto append = [&](ATgRepInfo_Player* playerInfo, ATgPawn* pawn) {
                if (!ReplayEngine::IsLiveInstance(playerInfo, playerInfoClass) || !ReplayEngine::IsLiveInstance(pawn, characterClass) || pawn->WorldInfo != world || pawn->r_CloneParentPRI != nullptr || pawn->PlayerReplicationInfo != playerInfo) return false;
                if (std::none_of(g_entries.begin(), g_entries.end(), [playerInfo](const Entry& entry) { return entry.playerInfo == playerInfo; })) return false;
                if (std::any_of(links.begin(), links.end(), [playerInfo](const PawnLink& link) { return link.playerInfo == playerInfo; })) return true;

                ReplayCooldowns::RepairFlashQueue(pawn);
                ReplayCompat::MountPresentation::Repair(pawn, playerInfo);
                ReplayCompat::PawnPresentation::MaintainWeapon(pawn);
                ReplayCooldowns::ObserveFlashQueue(pawn);
                if (RepairSpectatorAbilityCache(pawn) && reinterpret_cast<std::uintptr_t>(pawn) == g_activePawn) pawn->UpdateSpectatorStatUI();
                links.push_back({playerInfo, pawn});
                return true;
            };

            bool unresolved = false;
            for (Entry& entry : g_entries) {
                ATgRepInfo_Player* const playerInfo = entry.playerInfo;
                if (!ReplayEngine::IsLiveInstance(playerInfo, playerInfoClass)) {
                    unresolved = true;
                    continue;
                }
                if (!append(playerInfo, playerInfo->r_PawnOwner) && !append(playerInfo, entry.pawn)) unresolved = true;
            }

            if (unresolved && g_pawnListFallbackRequested) {
                APawn* pawn = world->PawnList;
                for (int guard = 0; guard < kMaximumPawnWalk && pawn; ++guard) {
                    if (!ReplayEngine::IsLiveInstance(pawn, APawn::StaticClass())) break;
                    APawn* const next = pawn->NextPawn;
                    if (ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) {
                        auto* const tgPawn = static_cast<ATgPawn*>(pawn);
                        APlayerReplicationInfo* const basePlayerInfo = tgPawn->PlayerReplicationInfo;
                        if (!ReplayEngine::IsLiveInstance(tgPawn, characterClass) || tgPawn->r_CloneParentPRI != nullptr || !ReplayEngine::IsLiveInstance(basePlayerInfo, playerInfoClass) || !append(static_cast<ATgRepInfo_Player*>(basePlayerInfo), tgPawn)) {
                            ReplayCooldowns::RepairFlashQueue(tgPawn);
                        }
                    }
                    pawn = next;
                }
            }

            ReplayCompat::MountPresentation::EndRefresh();
            g_pawnListFallbackRequested = false;
        }

        ATgPawn* FindPawn(const std::vector<PawnLink>& links, ATgRepInfo_Player* playerInfo) {
            if (!playerInfo) return nullptr;
            const auto match = std::find_if(links.begin(), links.end(), [&](const PawnLink& link) { return link.playerInfo == playerInfo; });
            return match == links.end() ? nullptr : match->pawn;
        }

        int ColumnForTeam(const int teamId) {
            if (g_columnTeams[0] == teamId && teamId >= 0) return 0;
            if (g_columnTeams[1] == teamId && teamId >= 0) return 1;
            if (g_allowUnknownTeams) return g_columnRows[0] <= g_columnRows[1] ? 0 : 1;
            return -1;
        }

        bool Seat(const Candidate& candidate) {
            int column = ColumnForTeam(candidate.teamId);
            if (column < 0 && candidate.teamId >= 0) {
                if (g_columnTeams[0] < 0) {
                    g_columnTeams[0] = candidate.teamId;
                    column = 0;
                } else if (g_columnTeams[1] < 0) {
                    g_columnTeams[1] = candidate.teamId;
                    column = 1;
                }
            }
            if (column < 0) return false;

            Entry entry;
            entry.playerId = candidate.playerId;
            entry.name = candidate.name.empty() ? "Player" : candidate.name;
            entry.teamId = candidate.teamId;
            entry.playerInfo = candidate.playerInfo;
            entry.column = column;
            entry.row = g_columnRows[static_cast<std::size_t>(column)]++;
            g_entries.push_back(std::move(entry));
            return true;
        }

        std::vector<Entry>::iterator FindEntry(const Candidate& candidate) {
            return std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& entry) {
                if (candidate.playerId != 0 && entry.playerId != 0) return entry.playerId == candidate.playerId;
                return !entry.name.empty() && entry.name == candidate.name;
            });
        }

        int DistinctKnownTeams(const std::vector<Candidate>& candidates) {
            std::array<int, 2> seen{-1, -1};
            int count = 0;
            for (const Candidate& candidate : candidates) {
                if (candidate.teamId < 0) continue;
                if (seen[0] == candidate.teamId || seen[1] == candidate.teamId) continue;
                if (count < 2) seen[static_cast<std::size_t>(count)] = candidate.teamId;
                ++count;
            }
            return count;
        }

        // The lower task-force id owns the left column.
        void LockColumns(const std::vector<Candidate>& sorted) {
            for (const Candidate& candidate : sorted) {
                if (candidate.teamId < 0) continue;
                if (g_columnTeams[0] == candidate.teamId || g_columnTeams[1] == candidate.teamId) continue;
                if (g_columnTeams[0] < 0) {
                    g_columnTeams[0] = candidate.teamId;
                } else if (g_columnTeams[1] < 0) {
                    g_columnTeams[1] = candidate.teamId;
                } else {
                    break;
                }
            }
        }

        void SeedRoster(std::vector<Candidate>& candidates, const bool allowUnknownTeams) {
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) {
                if (left.teamId != right.teamId) return left.teamId < right.teamId;
                if (left.playerId != right.playerId) return left.playerId < right.playerId;
                return left.name < right.name;
            });

            LockColumns(candidates);
            g_allowUnknownTeams = allowUnknownTeams && DistinctKnownTeams(candidates) < 2;
            for (const Candidate& candidate : candidates)
                Seat(candidate);
            g_seeded = true;

            DebugLog::Print("replay roster seeded: candidates=%d seated=%d leftTeam=%d rightTeam=%d leftRows=%d rightRows=%d balanceUnknown=%d", static_cast<int>(candidates.size()), static_cast<int>(g_entries.size()), g_columnTeams[0], g_columnTeams[1], g_columnRows[0], g_columnRows[1], g_allowUnknownTeams ? 1 : 0);
        }

        // Seats once both sides are known and the sided count has settled; a
        // grace deadline provides a balanced fallback for team-less recordings.
        bool ShouldSeed(const std::vector<Candidate>& candidates, const ULONGLONG now) {
            if (candidates.empty()) return false;
            if (g_firstCandidateAt == 0) g_firstCandidateAt = now;

            if (now - g_firstCandidateAt >= kTeamGraceMs) return true;
            if (DistinctKnownTeams(candidates) < 2) return false;

            int ready = 0;
            for (const Candidate& candidate : candidates) {
                if (candidate.teamId >= 0) ++ready;
            }
            if (ready != g_lastReadyCount) {
                g_lastReadyCount = ready;
                g_readyCountSince = now;
                return false;
            }
            if (ready == static_cast<int>(candidates.size()) && ready >= kExpectedPlayers) return true;
            return g_readyCountSince != 0 && now - g_readyCountSince >= kSeedSettleMs;
        }

        void SyncActiveIndex() {
            if (g_activeIndex >= 0 && g_activeIndex < static_cast<int>(g_entries.size())) return;

            g_activeIndex = -1;
            for (std::size_t index = 0; index < g_entries.size(); ++index) {
                const Entry& entry = g_entries[index];
                const bool samePawn = entry.pawn && reinterpret_cast<std::uintptr_t>(entry.pawn) == g_activePawn;
                const bool samePlayer = g_activePlayerId != 0 && entry.playerId == g_activePlayerId;
                if (samePawn || samePlayer) {
                    g_activeIndex = static_cast<int>(index);
                    if (samePawn) break;
                }
            }
        }

        void ClearSelection() {
            g_activeIndex = -1;
            g_activePawn = 0;
            g_activePlayerId = 0;
            g_waitingForRespawn = false;
        }

        // The last roster snapshot can still say "alive" after death, so the
        // attached body is inspected directly; a replacement body belongs to
        // the respawn path.
        bool ReleaseAttachedTargetIfAlive(ATgDemoRecSpectator* demoController) {
            if (g_waitingForRespawn || g_attachmentRestorePending || g_activeIndex < 0 || g_activeIndex >= static_cast<int>(g_entries.size()) || !ReplayEngine::IsLiveInstance(demoController, ATgDemoRecSpectator::StaticClass())) return false;

            const Entry& active = g_entries[static_cast<std::size_t>(g_activeIndex)];
            auto* const attachedPawn = reinterpret_cast<ATgPawn*>(g_activePawn);
            if ((active.pawn && active.pawn != attachedPawn) || !ReplayEngine::IsLiveInstance(attachedPawn, ATgPawn::StaticClass())) return false;
            auto* const playerInfo = ReplayEngine::IsLiveInstance(attachedPawn->PlayerReplicationInfo, ATgRepInfo_Player::StaticClass()) ? static_cast<ATgRepInfo_Player*>(attachedPawn->PlayerReplicationInfo) : nullptr;
            if (!IsAlive(attachedPawn, playerInfo)) return false;

            DebugLog::Print("replay camera detached before death: player=%d pawn=%p", g_activePlayerId, attachedPawn);
            ClearSelection();
            return true;
        }
    } // namespace

    void Clear() {
        ReplayAmmo::Reset();
        ReplayCooldowns::Clear();
        ReplayCompat::MountPresentation::Reset();
        g_entries.clear();
        g_columnTeams = {-1, -1};
        g_columnRows = {0, 0};
        g_seeded = false;
        g_allowUnknownTeams = false;
        g_lastReadyCount = -1;
        g_readyCountSince = 0;
        g_firstCandidateAt = 0;
        g_pawnListFallbackRequested = true;
        g_attachmentRestorePending = false;
        ClearSelection();
    }

    void PrepareForSeek() {
        ReplayAmmo::ResetSampling();
        ReplayCompat::MountPresentation::RequestFullInspection();
        g_attachmentRestorePending = true;
        g_pawnListFallbackRequested = true;
    }

    void Refresh(AWorldInfo* world, const ULONGLONG now) {
        std::vector<Candidate> candidates = CollectCandidates(world);
        if (!g_seeded) {
            if (!ShouldSeed(candidates, now)) return;
            SeedRoster(candidates, now - g_firstCandidateAt >= kTeamGraceMs);
        } else {
            for (Entry& entry : g_entries)
                entry.playerInfo = nullptr;
            for (const Candidate& candidate : candidates) {
                const auto existing = FindEntry(candidate);
                if (existing == g_entries.end()) {
                    Seat(candidate);
                    g_pawnListFallbackRequested = true;
                    continue;
                }
                existing->playerInfo = candidate.playerInfo;
                if (!candidate.name.empty()) existing->name = candidate.name;
                if (candidate.teamId >= 0) existing->teamId = candidate.teamId;
            }
        }

        static std::vector<PawnLink> links;
        CollectPawnLinks(world, links);

        for (Entry& entry : g_entries) {
            ATgPawn* const pawn = FindPawn(links, entry.playerInfo);
            entry.pawn = pawn;
            entry.present = pawn != nullptr;
            entry.alive = pawn && IsAlive(pawn, entry.playerInfo);
            if (pawn) {
                ReplayAmmo::Observe(pawn, entry.playerInfo);
                std::string champion = ReplayEngine::ChampionNameFromPawn(pawn);
                if (!champion.empty()) entry.champion = std::move(champion);
            }
        }

        SyncActiveIndex();
    }

    void EnsureBuilt(AWorldInfo* world, const ULONGLONG now) {
        if (g_entries.empty()) Refresh(world, now);
    }

    std::vector<ReplayRuntime::SpectatorTarget> Targets() {
        std::vector<std::size_t> order(g_entries.size());
        for (std::size_t index = 0; index < order.size(); ++index)
            order[index] = index;
        std::stable_sort(order.begin(), order.end(), [](const std::size_t left, const std::size_t right) {
            const Entry& a = g_entries[left];
            const Entry& b = g_entries[right];
            if (a.column != b.column) return a.column < b.column;
            return a.row < b.row;
        });

        std::vector<ReplayRuntime::SpectatorTarget> targets;
        targets.reserve(g_entries.size());
        for (const std::size_t index : order) {
            const Entry& entry = g_entries[index];
            targets.push_back({entry.name, entry.champion, entry.column, entry.row, entry.teamId, entry.alive, entry.present});
        }
        return targets;
    }

    int Rows() {
        return (std::max)(kDefaultRows, (std::max)(g_columnRows[0], g_columnRows[1]));
    }

    int ActiveIndex() {
        if (g_activeIndex < 0 || g_activeIndex >= static_cast<int>(g_entries.size())) return -1;

        int position = 0;
        const Entry& active = g_entries[static_cast<std::size_t>(g_activeIndex)];
        for (const Entry& entry : g_entries) {
            if (&entry == &active) continue;
            if (entry.column < active.column || (entry.column == active.column && entry.row < active.row)) ++position;
        }
        return position;
    }

    ReplayAmmo::Snapshot Ammo(ATgDemoRecSpectator* demoController) {
        if (!ReplayEngine::IsLiveInstance(demoController, ATgDemoRecSpectator::StaticClass()) || !IsFollowCameraMode(demoController->m_CameraMode.GetValue()) || !ReplayEngine::IsLiveInstance(demoController->ViewTarget, ATgPawn::StaticClass())) {
            ReplayAmmo::ResetSampling();
            return {};
        }

        auto* const pawn = static_cast<ATgPawn*>(demoController->ViewTarget);
        auto* const basePlayerInfo = pawn->PlayerReplicationInfo;
        auto* playerInfo = ReplayEngine::IsLiveInstance(basePlayerInfo, ATgRepInfo_Player::StaticClass()) ? static_cast<ATgRepInfo_Player*>(basePlayerInfo) : nullptr;
        if (Entry* const entry = FindViewedEntry(pawn, playerInfo)) playerInfo = entry->playerInfo;
        return ReplayAmmo::Read(pawn, playerInfo);
    }

    ReplayRuntime::SpectatedHud Hud(ATgDemoRecSpectator* demoController) {
        ReplayRuntime::SpectatedHud hud;

        ATgPawn* pawn = nullptr;
        if (ReplayEngine::IsLiveInstance(demoController, ATgDemoRecSpectator::StaticClass()) && ReplayEngine::IsLiveInstance(demoController->ViewTarget, ATgPawn::StaticClass())) {
            pawn = static_cast<ATgPawn*>(demoController->ViewTarget);
        } else if (g_activeIndex >= 0 && g_activeIndex < static_cast<int>(g_entries.size())) {
            pawn = g_entries[static_cast<std::size_t>(g_activeIndex)].pawn;
        }
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return hud;

        APlayerReplicationInfo* const basePlayerInfo = pawn->PlayerReplicationInfo;
        ATgRepInfo_Player* playerInfo = ReplayEngine::IsLiveInstance(basePlayerInfo, ATgRepInfo_Player::StaticClass()) ? static_cast<ATgRepInfo_Player*>(basePlayerInfo) : nullptr;
        if (Entry* const viewedEntry = FindViewedEntry(pawn, playerInfo); viewedEntry && ReplayEngine::IsLiveInstance(viewedEntry->playerInfo, ATgRepInfo_Player::StaticClass())) {
            playerInfo = viewedEntry->playerInfo;
        }
        if (playerInfo) {
            const int charge = (std::max)(0, playerInfo->r_nUltimateCharge);
            const int required = (std::max)(0, playerInfo->r_nRequiredUltimateCharge);
            hud.ultimateAvailable = required > 0 || charge > 0 || playerInfo->r_bUltimateIsReady;
            if (required > 0) {
                hud.ultimatePercent = std::clamp(static_cast<float>(charge) * 100.0f / static_cast<float>(required), 0.0f, 100.0f);
            } else if (playerInfo->r_bUltimateIsReady) {
                hud.ultimatePercent = 100.0f;
            }
        }

        for (std::size_t uiIndex = 0; uiIndex < kHudSlots.size(); ++uiIndex) {
            hud.deviceIds[uiIndex] = SpectatorDeviceId(pawn, playerInfo, static_cast<std::size_t>(kHudSlots[uiIndex]));
        }

        // Sampled per tick so short cooldown events cannot fall between roster refreshes.
        ReplayCooldowns::ObserveFlashQueue(pawn);

        for (std::size_t abilityIndex = 0; abilityIndex < ReplayCooldowns::kAbilitySlots.size(); ++abilityIndex) {
            const ReplayCooldowns::AbilitySlot& ability = ReplayCooldowns::kAbilitySlots[abilityIndex];
            const auto slot = static_cast<std::size_t>(ability.point);
            const FEquipDeviceInfo& info = pawn->r_EquipDeviceInfo[slot];

            ReplayRuntime::DeviceCooldown cooldown;
            cooldown.binding = ability.binding;
            cooldown.deviceId = SpectatorDeviceId(pawn, playerInfo, slot);

            ATgDevice* const device = pawn->m_EquippedDevices[slot];
            if (ReplayEngine::IsLiveInstance(device, ATgDevice::StaticClass())) {
                const float remaining = device->GetCooldownRemaining();
                const int mode = info.nMode >= 0 ? info.nMode : static_cast<int>(device->CurrentFireMode);
                const float total = device->GetCooldownTime(mode);
                if (std::isfinite(remaining) && std::isfinite(total)) {
                    cooldown.available = true;
                    cooldown.remainingSeconds = (std::max)(0.0f, remaining);
                    cooldown.totalSeconds = (std::max)(cooldown.remainingSeconds, total);
                }
            }
            if (!cooldown.available) {
                if (const ReplayCooldowns::Observed* const observed = ReplayCooldowns::Find(pawn, slot)) {
                    const float now = ReplayCooldowns::Clock(pawn);
                    if (std::isfinite(now)) {
                        cooldown.available = true;
                        cooldown.remainingSeconds = (std::max)(0.0f, observed->expiresAt - now);
                        cooldown.totalSeconds = (std::max)(cooldown.remainingSeconds, observed->totalSeconds);
                    }
                } else if (ReplayCooldowns::HasObservedQueue(pawn)) {
                    cooldown.available = true;
                }
            }
            hud.cooldowns[abilityIndex] = std::move(cooldown);
        }
        return hud;
    }

    bool IsFollowCameraMode(const ESpectatorCameraMode mode) {
        return mode == ESpectatorCameraMode::SpecCam_FollowThirdPerson || mode == ESpectatorCameraMode::SpecCam_FollowFirstPerson || mode == ESpectatorCameraMode::SpecCam_FollowTopDown;
    }

    bool ApplyTarget(ATgDemoRecSpectator* demoController, const int index) {
        if (!demoController || index < 0) return false;

        const std::vector<ReplayRuntime::SpectatorTarget> view = Targets();
        if (index >= static_cast<int>(view.size())) return false;

        const ReplayRuntime::SpectatorTarget& wanted = view[static_cast<std::size_t>(index)];
        const auto seat = std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& entry) { return entry.column == wanted.column && entry.row == wanted.row; });
        if (seat == g_entries.end() || !seat->pawn) return false;

        ATgPawn* const pawn = seat->pawn;
        if (!ReplayEngine::IsLiveInstance(pawn, ATgPawn::StaticClass())) return false;

        RepairSpectatorAbilityCache(pawn);

        FViewTargetTransitionParams transition{};
        if (demoController->m_bIsPaused) {
            transition.BlendFunction = TEnumAsByte<EViewTargetBlendFunction>(EViewTargetBlendFunction::VTBlend_Linear);
        } else {
            const float configuredBlend = demoController->m_fDefaultTweenTime;
            transition.BlendTime = std::clamp(std::isfinite(configuredBlend) && configuredBlend > 0.0f ? configuredBlend : 0.2f, 0.12f, 0.75f);
            transition.BlendFunction = TEnumAsByte<EViewTargetBlendFunction>(EViewTargetBlendFunction::VTBlend_Cubic);
            transition.BlendExp = 2.0f;
        }

        demoController->SetNewSpectatorMode(TEnumAsByte<ESpectatorMode>(ESpectatorMode::SPECMODE_Manual));
        demoController->SpectatorSetViewTarget(pawn, transition);

        const ESpectatorCameraMode cameraMode = demoController->m_CameraMode.GetValue();
        demoController->SetSpectatorCameraMode(TEnumAsByte<ESpectatorCameraMode>(IsFollowCameraMode(cameraMode) ? cameraMode : ESpectatorCameraMode::SpecCam_FollowThirdPerson), true);

        g_activeIndex = static_cast<int>(std::distance(g_entries.begin(), seat));
        g_activePawn = reinterpret_cast<std::uintptr_t>(pawn);
        g_activePlayerId = seat->playerId;
        g_waitingForRespawn = !seat->alive;
        g_attachmentRestorePending = false;
        return true;
    }

    bool CycleTarget(ATgDemoRecSpectator* demoController, const bool reverse) {
        const std::vector<ReplayRuntime::SpectatorTarget> view = Targets();
        const int count = static_cast<int>(view.size());
        if (count == 0) return false;

        int index = ActiveIndex();
        for (int attempt = 0; attempt < count; ++attempt) {
            if (index < 0 || index >= count) {
                index = reverse ? count - 1 : 0;
            } else {
                index = ((index + (reverse ? -1 : 1)) % count + count) % count;
            }
            if (view[static_cast<std::size_t>(index)].present && ApplyTarget(demoController, index)) return true;
        }
        return false;
    }

    void BeforeCameraScript(void* object, const UFunction* function) {
        if (g_activeIndex < 0 || !object || !function) return;
        static const FName clearViewTarget("SpectatorClearViewViewTarget");
        if (function->Name.Index != clearViewTarget.Index) return;
        // This script switches to SpecCam_Fly. Observing it before execution
        // keeps a later death in the same roster interval from turning the
        // detach into a pending respawn attachment.
        ReleaseAttachedTargetIfAlive(static_cast<ATgDemoRecSpectator*>(object));
    }

    bool MaintainAttachedTarget(ATgDemoRecSpectator* demoController, const bool enabled) {
        if (!ReplayEngine::IsLiveInstance(demoController, ATgDemoRecSpectator::StaticClass())) return false;
        if (demoController->m_CameraMode == ESpectatorCameraMode::SpecCam_Fly && ReleaseAttachedTargetIfAlive(demoController)) return false;
        const bool restoring = g_attachmentRestorePending;
        g_attachmentRestorePending = false;
        if (!enabled) {
            g_waitingForRespawn = false;
            return false;
        }
        if (g_activeIndex < 0 || g_activeIndex >= static_cast<int>(g_entries.size())) return false;

        const Entry& active = g_entries[static_cast<std::size_t>(g_activeIndex)];
        auto* const playerInfo = ReplayEngine::IsLiveInstance(active.playerInfo, ATgRepInfo_Player::StaticClass()) ? active.playerInfo : nullptr;
        if (!active.present || !ReplayEngine::IsLiveInstance(active.pawn, ATgPawn::StaticClass()) || !IsAlive(active.pawn, playerInfo)) {
            g_waitingForRespawn = true;
            return false;
        }

        const auto currentBody = reinterpret_cast<std::uintptr_t>(active.pawn);
        if (!restoring && !g_waitingForRespawn && currentBody == g_activePawn) return false;

        const int targetIndex = ActiveIndex();
        if (targetIndex < 0 || !ApplyTarget(demoController, targetIndex)) return false;

        g_waitingForRespawn = false;
        DebugLog::Print("replay camera reattached after respawn: player=%d pawn=%p", g_activePlayerId, active.pawn);
        return true;
    }
} // namespace ReplayRoster
