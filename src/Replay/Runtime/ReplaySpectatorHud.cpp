#include "src/Replay/Compat/FreecamHealthBars.h"
#include "src/Replay/Compat/PawnPresentation.h"
#include "src/Replay/Compat/ReceivedHealing.h"
#include "src/Replay/Runtime/ReplaySpectatorHud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayRoster.h"
#include "src/Replay/Runtime/ReplayText.h"
#include "src/Platform/DebugLog.h"

namespace ReplaySpectatorHud {
    namespace {
        constexpr int kMaximumSceneStack = 64;
        constexpr int kMaximumSceneMap = 512;
        constexpr int kMaximumSceneDepth = 12;
        constexpr int kMaximumBurnItems = 2048;
        constexpr int kMaximumChampions = 512;
        constexpr int kMaximumSkills = 128;
        constexpr ULONGLONG kSceneRetryMs = 250;
        constexpr ULONGLONG kClipRetryMs = 250;
        constexpr ULONGLONG kIconRetryMs = 250;
        constexpr ULONGLONG kIconDiagnosticIntervalMs = 5000;
        constexpr ULONGLONG kHudPaintIntervalMs = 16;
        constexpr ULONGLONG kFirstPersonWeaponRepairIntervalMs = 250;
        ULONGLONG g_nextFirstPersonWeaponRepairAt = 0;

        struct CardVisual {
            int deviceId = -1;
            int power = -1;
            int frame = 0;
            ULONGLONG nextFrameProbeAt = 0;
        };

        struct SkillVisual {
            UUIComponent_HudSkillIcon* component = nullptr;
            UGFxObject* slot = nullptr;
            UGFxObject* icon = nullptr;
            UGFxObject* iconTexture = nullptr;
            UGFxObject* cooldownBottom = nullptr;
            UGFxObject* cooldownTop = nullptr;
            UGFxObject* timer = nullptr;
            UGFxObject* timerText = nullptr;
            UGFxObject* percent = nullptr;
            UGFxObject* ready = nullptr;
            UGFxObject* shadow = nullptr;
            UGFxObject* ammo = nullptr;
            UGFxObject* ammoText = nullptr;
            UUIDataItem* item = nullptr;
            int deviceId = -1;
            int frame = 0;
            std::string iconSource;
            bool textureSourceDirty = true;
            bool resolutionLogged = false;
            ULONGLONG nextFrameProbeAt = 0;
            ULONGLONG nextDiagnosticAt = 0;
            ULONGLONG nextTextureCheckAt = 0;
        };

        struct HudCache {
            ATgClientHUD* hud = nullptr;
            UUIGameMoviePlayer* movie = nullptr;
            UUIHudCenter* center = nullptr;
            UUIHudCards* cards = nullptr;
            UUIHudBurns* burns = nullptr;
            UUIHudSkills* skills = nullptr;
            UUIWorldOverlay* worldOverlay = nullptr;
            UGFxObject* skillGroups[2]{};
            std::array<CardVisual, 4> cardVisuals{};
            std::array<SkillVisual, 5> skillVisuals{};
            ULONGLONG nextSceneProbeAt = 0;
            ULONGLONG nextClipProbeAt = 0;
            ULONGLONG nextHudPaintAt = 0;
            int championBotId = -1;
        };

        HudCache g_cache;
        std::uintptr_t g_lastTarget = 0;

        void ResetSkillArt(SkillVisual& visual) {
            visual.item = nullptr;
            visual.deviceId = -1;
            visual.frame = 0;
            visual.iconSource.clear();
            visual.textureSourceDirty = true;
            visual.resolutionLogged = false;
            visual.nextFrameProbeAt = 0;
            visual.nextDiagnosticAt = 0;
            visual.nextTextureCheckAt = 0;
        }

        using ReplayEngine::IsLive;

        bool IsLiveGfx(UGFxObject* object) {
            return ReplayEngine::IsLiveInstance(object, UGFxObject::StaticClass());
        }

        template<typename SceneType>
        bool IsUsableScene(SceneType* scene) {
            return IsLive(scene) && !scene->m_bDead && !scene->m_bHasBeenUninitialized;
        }

        void ResetTargetVisuals() {
            for (CardVisual& visual : g_cache.cardVisuals)
                visual = {};
            for (SkillVisual& visual : g_cache.skillVisuals)
                ResetSkillArt(visual);
            g_cache.championBotId = -1;
            g_cache.nextHudPaintAt = 0;
        }

        void ResetSkillClips() {
            g_cache.skillGroups[0] = nullptr;
            g_cache.skillGroups[1] = nullptr;
            g_cache.skillVisuals = {};
            g_cache.nextClipProbeAt = 0;
            g_cache.nextHudPaintAt = 0;
        }

        template<typename SceneType>
        SceneType* FindInSceneTree(UTgGfxScene* scene, UClass* expectedClass, std::vector<UTgGfxScene*>& visited, const int depth) {
            if (depth > kMaximumSceneDepth || !IsUsableScene(scene)) return nullptr;
            if (std::find(visited.begin(), visited.end(), scene) != visited.end()) return nullptr;
            visited.push_back(scene);

            if (ReplayEngine::IsLiveInstance(scene, expectedClass)) {
                return static_cast<SceneType*>(scene);
            }
            if (!ReplayEngine::IsLiveInstance(scene, UUIHud::StaticClass())) return nullptr;

            auto* const root = static_cast<UUIHud*>(scene);
            for (UTgGfxScene* subscene : root->m_mcSubscenes) {
                if (SceneType* const found = FindInSceneTree<SceneType>(subscene, expectedClass, visited, depth + 1)) {
                    return found;
                }
            }
            return nullptr;
        }

        template<typename SceneType>
        SceneType* FindScene(ATgClientHUD* hud, UUIGameMoviePlayer* movie) {
            UClass* const expectedClass = SceneType::StaticClass();
            if (!IsLive(hud) || !ReplayEngine::IsLiveObject(expectedClass)) return nullptr;

            std::vector<UTgGfxScene*> visited;
            visited.reserve(32);
            const auto inspectArray = [&](const TArray<UTgGfxScene*>& source) -> SceneType* {
                ReplayEngine::ArrayView<UTgGfxScene*> view;
                if (!ReplayEngine::SnapshotArray(source, &view, kMaximumSceneStack)) return nullptr;
                for (int index = 0; index < view.count; ++index) {
                    if (SceneType* const found = FindInSceneTree<SceneType>(view.data[index], expectedClass, visited, 0)) {
                        return found;
                    }
                }
                return nullptr;
            };

            if (SceneType* const found = inspectArray(hud->m_SceneStack)) return found;
            if (SceneType* const found = inspectArray(hud->m_PopupStack)) return found;
            if (!IsLive(movie)) return nullptr;

            ReplayEngine::MapView<FName, UTgGfxScene*> scenes;
            if (!ReplayEngine::SnapshotMap(movie->m_Scenes, &scenes, kMaximumSceneMap)) return nullptr;
            for (int index = 0; index < scenes.maximumIndex; ++index) {
                const auto* const pair = scenes.GetByIndex(index);
                if (!pair) continue;
                if (SceneType* const found = FindInSceneTree<SceneType>(pair->Value, expectedClass, visited, 0)) {
                    return found;
                }
            }
            return nullptr;
        }

        template<typename SceneType>
        SceneType* FindMappedScene(UUIGameMoviePlayer* movie, const FName& key) {
            if (!IsLive(movie)) return nullptr;

            UTgGfxScene* const* const sceneValue = FindMapValueByName(movie->m_Scenes, key);
            UTgGfxScene* const scene = sceneValue ? *sceneValue : nullptr;
            UClass* const expectedClass = SceneType::StaticClass();
            if (!IsUsableScene(scene) || !ReplayEngine::IsLiveObject(expectedClass) || !ReplayEngine::IsLiveInstance(scene, expectedClass)) {
                return nullptr;
            }
            return static_cast<SceneType*>(scene);
        }

        struct NametagClip {
            UGFxObject* clip = nullptr;
            int objectIndex = -1;
            bool originalForceHidden = false;
        };
        std::vector<NametagClip> g_nametagClips;

        void RestoreNametagClip(const NametagClip& saved) {
            if (!IsLiveGfx(saved.clip) || saved.clip->ObjectInternalInteger != saved.objectIndex) return;
            if (saved.clip->m_bForceHidden != saved.originalForceHidden) saved.clip->SetForceHidden(saved.originalForceHidden);
        }

        void RestoreNametagClips() {
            for (const NametagClip& saved : g_nametagClips)
                RestoreNametagClip(saved);
            g_nametagClips.clear();
        }

        void UpdateNametagClips(UUIWorldOverlay* scene) {
            ReplayEngine::ArrayView<FUIPlayerOverlay> players;
            if (!IsUsableScene(scene) || !ReplayEngine::SnapshotArray(scene->m_PlayerOverlays, &players, 64)) {
                RestoreNametagClips();
                return;
            }

            std::erase_if(g_nametagClips, [&](const NametagClip& saved) {
                for (int i = 0; i < players.count; ++i) {
                    if (players.data[i].pClip == saved.clip && IsLiveGfx(saved.clip) && saved.clip->ObjectInternalInteger == saved.objectIndex) return false;
                }
                RestoreNametagClip(saved);
                return true;
            });
            for (int i = 0; i < players.count; ++i) {
                UGFxObject* const clip = players.data[i].pClip;
                if (!IsLiveGfx(clip)) continue;
                const auto found = std::find_if(g_nametagClips.begin(), g_nametagClips.end(), [clip](const NametagClip& saved) { return saved.clip == clip; });
                if (found == g_nametagClips.end()) {
                    g_nametagClips.push_back({clip, clip->ObjectInternalInteger, clip->m_bForceHidden != 0});
                    if (!clip->m_bForceHidden) clip->SetVisible(clip->GetDisplayInfo().Visible);
                }
                if (!clip->m_bForceHidden) clip->SetForceHidden(true);
            }
        }

        void SyncWorldOverlay(ATgDemoRecSpectator* demoController) {
            if (!demoController) {
                RestoreNametagClips();
                ReplayCompat::FreecamHealthBars::Reset();
                return;
            }
            const bool hideNametags = ReplayProduct::state.hideNametags.load(std::memory_order_acquire);
            if (!hideNametags) {
                RestoreNametagClips();
                if (!ReplayCompat::FreecamHealthBars::NeedsSync(demoController)) return;
            }
            auto* const hud = ReplayEngine::IsLiveInstance(demoController->myHUD, ATgClientHUD::StaticClass()) ? static_cast<ATgClientHUD*>(demoController->myHUD) : nullptr;
            auto* const movie = hud && IsLive(hud->m_pMovie) ? hud->m_pMovie : nullptr;
            static const FName worldOverlayKey("UIWorldOverlay");
            UUIWorldOverlay* scene = FindMappedScene<UUIWorldOverlay>(movie, worldOverlayKey);
            if (!scene) scene = FindScene<UUIWorldOverlay>(hud, movie);
            ReplayCompat::FreecamHealthBars::Sync(demoController, scene);
            if (hideNametags) UpdateNametagClips(scene);
        }

        UGFxObject* Child(UGFxObject* parent, const wchar_t* name) {
            if (!IsLiveGfx(parent) || !name || !*name) return nullptr;
            UGFxObject* const child = parent->GetObject(FString(name), nullptr);
            return IsLiveGfx(child) ? child : nullptr;
        }

        UGFxObject* TextHolder(UGFxObject* parent) {
            if (!IsLiveGfx(parent)) return nullptr;
            for (const wchar_t* const name : {L"TF", L"Text", L"textField"}) {
                if (UGFxObject* const child = Child(parent, name)) return child;
            }
            return parent;
        }

        bool Show(UGFxObject* object, const float alpha = 100.0f) {
            if (!object) return false;
            object->SetVisible(true);
            object->SetBool(FString(L"_visible"), true);
            object->SetFloat(FString(L"_alpha"), alpha);
            object->SetAlpha(alpha);
            return true;
        }

        void Hide(UGFxObject* object) {
            if (!object) return;
            object->SetVisible(false);
            object->SetBool(FString(L"_visible"), false);
        }

        void SetText(UGFxObject* object, const int value) {
            if (!object) return;
            const std::wstring text = std::to_wstring(value);
            object->SetText(FString(text.c_str()), nullptr);
        }

        struct AmmoPaintState {
            UUIHudCenter* center = nullptr;
            UGFxObject* currentClip = nullptr;
            UGFxObject* maximumClip = nullptr;
            int current = -1;
            int maximum = -1;
        };
        AmmoPaintState g_ammoPaint;

        void StopAmmoVisibilityAnimations(UUIHudCenter* center) {
            if (!IsLive(center->m_UIScene)) return;
            for (UGFxObject* const clip : {center->m_mcAmmoNew, center->m_mcAmmoNewCurrent, center->m_mcAmmoNewClipSize, center->m_mcAmmoNewCharge}) {
                if (!IsLiveGfx(clip)) continue;
                // Native FadeOut queues both alpha and visibility. SetVisible /
                // SetAlpha alone leave those queued writes running. EndAnim
                // removes just these tracks without applying their end values.
                center->EndAnim(clip, EUIANIMTYPE::UIANIM_ALPHA);
                center->EndAnim(clip, EUIANIMTYPE::UIANIM_VISIBLE);
            }
        }

        void SetFormattedText(UGFxObject* container, const std::wstring& value) {
            if (!IsLiveGfx(container)) return;

            UGFxObject* const text = TextHolder(container);
            if (!IsLiveGfx(text)) return;
            text->SetText(FString(value.c_str()), nullptr);
            container->ActionScriptVoid(FString(L"UpdateFormat"));
        }

        void PaintHudCenterAmmo(UUIHudCenter* center, const ReplayAmmo::Snapshot& ammo) {
            if (!center) return;

            StopAmmoVisibilityAnimations(center);
            center->m_nAmmoCurrent = ammo.available ? ammo.current : 0;
            center->m_nAmmoClipSize = ammo.available ? ammo.maximum : 0;
            if (!ammo.available) {
                g_ammoPaint = {};
                if (IsLiveGfx(center->m_mcAmmoNew)) Hide(center->m_mcAmmoNew);
                return;
            }

            if (IsLiveGfx(center->m_mcAmmoNew)) Show(center->m_mcAmmoNew);
            const bool clipsReady = IsLiveGfx(center->m_mcAmmoNewCurrent) && IsLiveGfx(center->m_mcAmmoNewClipSize);
            const bool changed = g_ammoPaint.center != center || g_ammoPaint.currentClip != center->m_mcAmmoNewCurrent || g_ammoPaint.maximumClip != center->m_mcAmmoNewClipSize || g_ammoPaint.current != ammo.current || g_ammoPaint.maximum != ammo.maximum;
            // Re-entering the Flash timeline every frame resets the text/animation.
            // Keep visibility repaired each frame, but repaint text only on change.
            if (clipsReady && changed) {
                const int frame = ammo.maximum > 0 && ammo.current <= ammo.maximum / 4 ? 2 : 1;
                center->m_mcAmmoNewCurrent->GotoAndStopI(frame);
                SetFormattedText(center->m_mcAmmoNewCurrent, std::to_wstring(ammo.current));
                SetFormattedText(center->m_mcAmmoNewClipSize, ammo.maximum > 0 ? L"/ " + std::to_wstring(ammo.maximum) : L"/ ?");
                g_ammoPaint = {center, center->m_mcAmmoNewCurrent, center->m_mcAmmoNewClipSize, ammo.current, ammo.maximum};
            }
            if (!clipsReady) g_ammoPaint = {};
            if (IsLiveGfx(center->m_mcAmmoNewCurrent)) Show(center->m_mcAmmoNewCurrent);
            if (IsLiveGfx(center->m_mcAmmoNewClipSize)) Show(center->m_mcAmmoNewClipSize);
            if (IsLiveGfx(center->m_mcAmmoNewCharge)) Hide(center->m_mcAmmoNewCharge);
        }

        template<typename SceneType>
        SceneType* FindPreferredScene(ATgClientHUD* hud, UUIGameMoviePlayer* movie, const FName& key) {
            if (auto* scene = FindMappedScene<SceneType>(movie, key)) return scene;
            return FindScene<SceneType>(hud, movie);
        }

        void RefreshSceneCache(ATgDemoRecSpectator* demoController, const ULONGLONG now, const bool playerHud) {
            if (now < g_cache.nextSceneProbeAt) return;
            g_cache.nextSceneProbeAt = now + kSceneRetryMs;

            auto* hud = ReplayEngine::IsLiveInstance(demoController->myHUD, ATgClientHUD::StaticClass()) ? static_cast<ATgClientHUD*>(demoController->myHUD) : nullptr;
            auto* movie = hud && IsLive(hud->m_pMovie) ? hud->m_pMovie : nullptr;
            if (g_cache.hud != hud || g_cache.movie != movie) {
                g_cache = {};
                g_cache.hud = hud;
                g_cache.movie = movie;
                g_cache.nextSceneProbeAt = now + kSceneRetryMs;
            }
            if (!hud) return;

            static const FName worldOverlayKey("UIWorldOverlay");
            g_cache.worldOverlay = FindPreferredScene<UUIWorldOverlay>(hud, movie, worldOverlayKey);
            static const FName centerKey("UIHudCenter");
            g_cache.center = FindPreferredScene<UUIHudCenter>(hud, movie, centerKey);
            if (!playerHud) return;
            static const FName cardsKey("UIHudCards");
            static const FName burnsKey("UIHudBurns");
            UUIHudCards* const cards = FindPreferredScene<UUIHudCards>(hud, movie, cardsKey);
            UUIHudBurns* const burns = FindPreferredScene<UUIHudBurns>(hud, movie, burnsKey);
            static const FName skillsSceneKey("UIHudSkills");
            UUIHudSkills* skills = FindMappedScene<UUIHudSkills>(movie, skillsSceneKey);
            if (!skills) skills = FindScene<UUIHudSkills>(hud, movie);
            if (g_cache.cards != cards) {
                g_cache.cards = cards;
                g_cache.cardVisuals = {};
                g_cache.nextHudPaintAt = 0;
            }
            g_cache.burns = burns;
            if (g_cache.skills != skills) {
                g_cache.skills = skills;
                ResetSkillClips();
            }
        }

        template<typename ItemArray>
        int FindItemFrame(const ItemArray& source, const int deviceId) {
            ReplayEngine::ArrayView<UUIDataItem*> items;
            if (!ReplayEngine::SnapshotArray(source, &items, kMaximumBurnItems)) return 0;
            for (int index = 0; index < items.count; ++index) {
                UUIDataItem* const item = items.data[index];
                if (IsLive(item) && item->m_nId == deviceId) return item->m_nIcon;
            }
            return 0;
        }

        int FindBurnFrame(UTgGfxScene* source, const int deviceId) {
            if (!IsLive(source) || deviceId <= 0 || !IsLive(source->m_pUIData) || !IsLive(source->m_pUIData->m_CommonData)) {
                return 0;
            }

            UUIDataCommon* const common = source->m_pUIData->m_CommonData;
            int frame = FindItemFrame(common->m_BurnA, deviceId);
            if (frame <= 0) frame = FindItemFrame(common->m_BurnB, deviceId);
            if (frame <= 0) frame = FindItemFrame(common->m_BurnC, deviceId);
            if (frame <= 0) frame = FindItemFrame(common->m_BurnD, deviceId);
            return frame;
        }

        UUIDataItem* FindSkillInChampion(UUIDataChampion* champion, const int deviceId) {
            if (!IsLive(champion)) return nullptr;
            ReplayEngine::ArrayView<UUIDataItem*> skills;
            if (!ReplayEngine::SnapshotArray(champion->m_Skills, &skills, kMaximumSkills)) return nullptr;
            for (int index = 0; index < skills.count; ++index) {
                UUIDataItem* const skill = skills.data[index];
                if (IsLive(skill) && skill->m_nId == deviceId) return skill;
            }
            return nullptr;
        }

        UUIDataItem* FindSkill(UUIHudSkills* skillsScene, const int deviceId, const int championBotId) {
            if (!IsLive(skillsScene) || deviceId <= 0 || !IsLive(skillsScene->m_pUIData) || !IsLive(skillsScene->m_pUIData->m_ChampionData)) {
                return nullptr;
            }

            ReplayEngine::ArrayView<UUIDataChampion*> champions;
            if (!ReplayEngine::SnapshotArray(skillsScene->m_pUIData->m_ChampionData->m_Champions, &champions, kMaximumChampions)) {
                return nullptr;
            }

            if (championBotId > 0) {
                for (int index = 0; index < champions.count; ++index) {
                    UUIDataChampion* const champion = champions.data[index];
                    if (!IsLive(champion) || champion->m_nBotId != championBotId) continue;
                    if (UUIDataItem* const skill = FindSkillInChampion(champion, deviceId)) return skill;
                    break;
                }
            }
            for (int index = 0; index < champions.count; ++index) {
                if (championBotId > 0 && IsLive(champions.data[index]) && champions.data[index]->m_nBotId == championBotId) continue;
                if (UUIDataItem* const skill = FindSkillInChampion(champions.data[index], deviceId)) return skill;
            }
            return nullptr;
        }

        ATgRepInfo_Player* PlayerInfo(ATgPawn* pawn, ATgDemoRecSpectator* demoController) {
            if (pawn && ReplayEngine::IsLiveInstance(pawn->PlayerReplicationInfo, ATgRepInfo_Player::StaticClass())) {
                return static_cast<ATgRepInfo_Player*>(pawn->PlayerReplicationInfo);
            }
            if (demoController && ReplayEngine::IsLiveInstance(demoController->PlayerReplicationInfo, ATgRepInfo_Player::StaticClass())) {
                return static_cast<ATgRepInfo_Player*>(demoController->PlayerReplicationInfo);
            }
            return nullptr;
        }

        bool SyncCards(ATgPawn* pawn, ATgRepInfo_Player* playerInfo, const ULONGLONG now) {
            UUIHudCards* const cards = g_cache.cards;
            if (!cards) return false;

            std::array<int, 4> deviceIds{};
            std::array<int, 4> powers{};
            bool anyItem = false;
            for (std::size_t index = 0; index < deviceIds.size(); ++index) {
                const std::size_t slot = static_cast<std::size_t>(ETG_EQUIP_POINT::EQP_BURN_CARD) + index;
                if (playerInfo) {
                    const FDeviceTeamInfo& item = playerInfo->r_PlayerDevices[slot];
                    deviceIds[index] = item.CurrentDeviceId;
                    powers[index] = item.Power > 0 ? item.Power : item.CurrentDeviceCount;
                }
                if (deviceIds[index] <= 0 && pawn) {
                    ATgDevice* const device = pawn->m_EquippedDevices[slot];
                    if (IsLive(device)) deviceIds[index] = device->r_nDeviceId;
                }
                if (deviceIds[index] <= 0 && pawn) {
                    deviceIds[index] = pawn->r_EquipDeviceInfo[slot].nDeviceId;
                }
                if (deviceIds[index] > 0 && powers[index] <= 0) powers[index] = 1;
                anyItem = anyItem || deviceIds[index] > 0;
            }

            if (anyItem) {
                cards->m_bShouldShow = 1;
                Show(cards);
                Show(cards->m_grScene);
            }

            UTgGfxScene* const dataSource = g_cache.burns ? static_cast<UTgGfxScene*>(g_cache.burns) : static_cast<UTgGfxScene*>(cards);
            for (std::size_t index = 0; index < deviceIds.size(); ++index) {
                FUICardDisplayEntry& entry = cards->m_CardDisplayGroup.Items[index];
                CardVisual& visual = g_cache.cardVisuals[index];
                const int deviceId = deviceIds[index];
                if (deviceId <= 0) {
                    if (entry.Icon) cards->FadeOut(entry.Icon, 0.05f, 0.0f);
                    if (entry.Obj) cards->FadeOut(entry.Obj, 0.05f, 0.0f);
                    visual = {};
                    continue;
                }

                if (visual.deviceId != deviceId) {
                    visual.deviceId = deviceId;
                    visual.frame = 0;
                    visual.nextFrameProbeAt = 0;
                }
                if (visual.frame <= 0 && now >= visual.nextFrameProbeAt) {
                    visual.nextFrameProbeAt = now + kIconRetryMs;
                    visual.frame = FindBurnFrame(dataSource, deviceId);
                    if (visual.frame <= 0 && dataSource != cards) visual.frame = FindBurnFrame(cards, deviceId);
                }
                entry.DeviceID = deviceId;
                if (visual.frame > 0 && entry.Icon) {
                    cards->CancelAnim(entry.Icon);
                    entry.Icon->GotoAndStopI(visual.frame);
                    Show(entry.Icon);
                    cards->FadeIn(entry.Icon, 0.05f, 0.0f);
                }
                if (entry.Obj) {
                    cards->CancelAnim(entry.Obj);
                    Show(entry.Obj);
                    cards->FadeIn(entry.Obj, 0.05f, 0.0f);
                }

                if (powers[index] > 0 && entry.PowerLevel) {
                    entry.PowerLevel->GotoAndStopI(powers[index]);
                }
                visual.power = powers[index];
            }
            return anyItem;
        }

        UGFxObject* SkillSlot(UUIHudSkills* scene, const int index) {
            UGFxObject* parent = scene;
            if (index <= 1 && IsLiveGfx(g_cache.skillGroups[0])) parent = g_cache.skillGroups[0];
            if (index >= 3 && IsLiveGfx(g_cache.skillGroups[1])) parent = g_cache.skillGroups[1];

            const std::wstring name = L"Skill" + std::to_wstring(index);
            if (UGFxObject* const slot = Child(parent, name.c_str())) return slot;
            return parent == scene ? nullptr : Child(scene, name.c_str());
        }

        UUIScene_UIHudSkillsBase* SkillsModel(UUIHudSkills* scene) {
            if (!IsLive(scene) || !ReplayEngine::IsLiveInstance(scene->m_UIScene, UUIScene_UIHudSkillsBase::StaticClass())) {
                return nullptr;
            }
            return static_cast<UUIScene_UIHudSkillsBase*>(scene->m_UIScene);
        }

        void ResolveSkillClips(UUIHudSkills* scene) {
            if (!IsLive(scene)) return;

            g_cache.skillGroups[0] = Child(scene, L"GroupA");
            g_cache.skillGroups[1] = Child(scene, L"GroupB");
            if (ReplayEngine::IsLiveInstance(scene->m_UIScene, UUIScene_UIHudSkills::StaticClass())) {
                auto* const model = static_cast<UUIScene_UIHudSkills*>(scene->m_UIScene);
                if (!IsLiveGfx(g_cache.skillGroups[0])) g_cache.skillGroups[0] = model->m_mcGroupA;
                if (!IsLiveGfx(g_cache.skillGroups[1])) g_cache.skillGroups[1] = model->m_mcGroupB;
            }

            UUIScene_UIHudSkillsBase* const model = SkillsModel(scene);
            for (int index = 0; index < static_cast<int>(g_cache.skillVisuals.size()); ++index) {
                SkillVisual& visual = g_cache.skillVisuals[static_cast<std::size_t>(index)];
                UUIComponent_HudSkillIcon* const component = model && IsLive(model->m_pSkillIcon[index]) ? model->m_pSkillIcon[index] : nullptr;
                UGFxObject* slot = component && IsLiveGfx(component->m_mcSkill) ? component->m_mcSkill : SkillSlot(scene, index);
                UGFxObject* icon = component && IsLiveGfx(component->m_mcSkillIcon) ? component->m_mcSkillIcon : Child(slot, L"Icon");
                UGFxObject* iconTexture = component && IsLiveGfx(component->m_mcSkillIconTexture) ? component->m_mcSkillIconTexture : nullptr;
                if (!iconTexture) iconTexture = Child(icon, L"Texture");
                if (visual.component != component || visual.slot != slot || visual.icon != icon || visual.iconTexture != iconTexture) {
                    ResetSkillArt(visual);
                }
                visual.component = component;
                visual.slot = slot;
                visual.icon = icon;
                visual.iconTexture = iconTexture;
                visual.cooldownBottom = Child(visual.slot, L"CDBot");
                if (!IsLiveGfx(visual.cooldownBottom) && component) visual.cooldownBottom = component->m_mcSkillCDBot;
                visual.cooldownTop = Child(visual.slot, L"CDTop");
                if (!IsLiveGfx(visual.cooldownTop) && component) visual.cooldownTop = component->m_mcSkillCDTop;
                visual.timer = Child(visual.slot, L"Timer");
                if (!IsLiveGfx(visual.timer) && component) visual.timer = component->m_mcSkillTimer;
                visual.timerText = TextHolder(visual.timer);
                visual.percent = Child(visual.slot, L"Percent");
                visual.ready = Child(visual.slot, L"Ready");
                if (!IsLiveGfx(visual.ready) && component) visual.ready = component->m_mcSkillReady;
                visual.shadow = Child(visual.slot, L"Shadow");
                if (!IsLiveGfx(visual.shadow) && component) visual.shadow = component->m_mcSkillShadow;
                visual.ammo = Child(visual.slot, L"Ammo");
                if (!IsLiveGfx(visual.ammo) && component) visual.ammo = component->m_mcSkillAmmo;
                visual.ammoText = TextHolder(visual.ammo);
            }
        }

        void ForceSkillsVisible(UUIHudSkills* scene) {
            if (!scene) return;
            scene->m_bShouldShow = 1;
            scene->SetVisible(true);
            scene->SetBool(FString(L"_visible"), true);
            scene->SetFloat(FString(L"_alpha"), 100.0f);

            for (UGFxObject* group : g_cache.skillGroups) {
                if (!group) continue;
                group->SetVisible(true);
                group->SetFloat(FString(L"_alpha"), 100.0f);
            }
            for (SkillVisual& visual : g_cache.skillVisuals) {
                if (!visual.slot) continue;
                visual.slot->SetVisible(true);
                visual.slot->SetFloat(FString(L"_alpha"), 100.0f);
            }
        }

        void SetSkillIconAlpha(SkillVisual& visual, const float alpha) {
            if (visual.icon) visual.icon->SetAlpha(alpha);
            if (!visual.icon && visual.iconTexture) visual.iconTexture->SetAlpha(alpha);
        }

        std::string SkillTextureSource(UUIDataItem* item) {
            std::string source = ReplayText::FStringToUtf8(item->m_sIcon);
            if (source.empty() || source == "undefined" || source == "None") return {};
            if (source.find("://") == std::string::npos) source.insert(0, "img://");
            return source;
        }

        bool ApplySkillTexture(SkillVisual& visual, const ULONGLONG now) {
            UGFxObject* const loader = IsLiveGfx(visual.iconTexture) ? visual.iconTexture : nullptr;
            if (!loader) return false;

            if (visual.iconSource.empty() || visual.iconSource == "undefined") {
                Hide(loader);
                return false;
            }

            if (visual.textureSourceDirty || now >= visual.nextTextureCheckAt) {
                visual.nextTextureCheckAt = now + kIconRetryMs;
                if (visual.textureSourceDirty || ReplayText::FStringToUtf8(loader->GetString(FString(L"initialSource"))) != visual.iconSource || ReplayText::FStringToUtf8(loader->GetString(FString(L"source"))) != visual.iconSource) {
                    const std::wstring source = ReplayText::Utf8ToWide(visual.iconSource);
                    if (source.empty()) {
                        Hide(loader);
                        return false;
                    }

                    loader->SetString(FString(L"initialSource"), FString(source.c_str()), nullptr);
                    loader->SetString(FString(L"source"), FString(source.c_str()), nullptr);
                }
                visual.textureSourceDirty = false;
            }

            Show(visual.icon);
            Show(loader);
            Show(Child(loader, L"contentHolder"));
            return true;
        }

        bool PaintSkillIcon(UUIHudSkills* scene, SkillVisual& visual, const std::size_t slotIndex, const int deviceId, const int championBotId, const ULONGLONG now) {
            if (deviceId <= 0) {
                Hide(visual.icon);
                Hide(visual.iconTexture);
                ResetSkillArt(visual);
                return false;
            }

            if (visual.deviceId != deviceId) {
                ResetSkillArt(visual);
                visual.deviceId = deviceId;
            }
            if ((!visual.item || (visual.iconTexture ? visual.iconSource.empty() : visual.frame <= 0)) && now >= visual.nextFrameProbeAt) {
                visual.nextFrameProbeAt = now + kIconRetryMs;
                visual.item = FindSkill(scene, deviceId, championBotId);
                if (IsLive(visual.item)) {
                    visual.frame = visual.item->m_nIcon;
                    visual.iconSource = SkillTextureSource(visual.item);
                    visual.textureSourceDirty = true;
                } else {
                    visual.item = nullptr;
                }
            }

            const bool hasFrame = visual.frame > 0;
            const bool hasSource = !visual.iconSource.empty();
            if (!hasFrame && !hasSource) {
                Hide(visual.icon);
                Hide(visual.iconTexture);
                if (now >= visual.nextDiagnosticAt) {
                    visual.nextDiagnosticAt = now + kIconDiagnosticIntervalMs;
                    DebugLog::Print("replay skill icon unresolved: slot=%zu device=%d bot=%d item=%p frame=%d source=<empty> icon=%p texture=%p", slotIndex, deviceId, championBotId, visual.item, visual.frame, visual.icon, visual.iconTexture);
                }
                return false;
            }

            bool painted = ApplySkillTexture(visual, now);
            if (!visual.iconTexture && hasFrame && visual.icon) {
                scene->CancelAnim(visual.icon);
                visual.icon->GotoAndStopI(visual.frame);
                Show(visual.icon);
                painted = true;
            }

            if (!painted) {
                if (now >= visual.nextDiagnosticAt) {
                    visual.nextDiagnosticAt = now + kIconDiagnosticIntervalMs;
                    DebugLog::Print("replay skill icon unresolved: slot=%zu device=%d bot=%d item=%p frame=%d source=%s icon=%p texture=%p", slotIndex, deviceId, championBotId, visual.item, visual.frame, hasSource ? visual.iconSource.c_str() : "<empty>", visual.icon, visual.iconTexture);
                }
                return false;
            }

            if (!visual.resolutionLogged) {
                visual.resolutionLogged = true;
                DebugLog::Print("replay skill icon requested: slot=%zu device=%d bot=%d item=%p frame=%d source=%s icon=%p texture=%p", slotIndex, deviceId, championBotId, visual.item, visual.frame, hasSource ? visual.iconSource.c_str() : "<empty>", visual.icon, visual.iconTexture);
            }
            return painted;
        }

        void ReapplyUltimateIcon(UUIHudSkills* scene) {
            SkillVisual& ultimate = g_cache.skillVisuals[2];
            if (!scene || (ultimate.frame <= 0 && ultimate.iconSource.empty())) return;

            if (!ultimate.iconTexture && ultimate.icon && ultimate.frame > 0) {
                scene->CancelAnim(ultimate.icon);
                ultimate.icon->GotoAndStopI(ultimate.frame);
                ultimate.icon->SetVisible(true);
                ultimate.icon->SetBool(FString(L"_visible"), true);
            }
            if (!ultimate.iconSource.empty() && IsLiveGfx(ultimate.iconTexture)) {
                Show(ultimate.iconTexture);
                Show(Child(ultimate.iconTexture, L"contentHolder"));
            }
        }

        void MaintainCardsVisible() {
            UUIHudCards* const cards = g_cache.cards;
            if (!cards) return;
            const bool hasCards = std::any_of(g_cache.cardVisuals.begin(), g_cache.cardVisuals.end(), [](const CardVisual& visual) { return visual.deviceId > 0; });
            if (!hasCards) return;

            cards->m_bShouldShow = 1;
            cards->SetVisible(true);
            cards->SetBool(FString(L"_visible"), true);
            if (cards->m_grScene) cards->m_grScene->SetVisible(true);
        }

        const ReplayRuntime::DeviceCooldown* Cooldown(const ReplayRuntime::SpectatedHud& hud, const char* binding) {
            const auto found = std::find_if(hud.cooldowns.begin(), hud.cooldowns.end(), [binding](const ReplayRuntime::DeviceCooldown& cooldown) { return cooldown.binding == binding; });
            return found == hud.cooldowns.end() ? nullptr : &*found;
        }

        void ClearCooldownPaint(SkillVisual& visual) {
            Hide(visual.cooldownBottom);
            Hide(visual.cooldownTop);
            Hide(visual.timer);
        }

        void PaintCooldown(SkillVisual& visual, const ReplayRuntime::DeviceCooldown* cooldown) {
            const bool cooling = cooldown && cooldown->available && std::isfinite(cooldown->remainingSeconds) && cooldown->remainingSeconds > 0.05f;
            if (!cooling) {
                ClearCooldownPaint(visual);
                SetSkillIconAlpha(visual, 100.0f);
                if (visual.ready) visual.ready->SetVisible(cooldown && cooldown->available);
                return;
            }

            const float total = std::isfinite(cooldown->totalSeconds) ? cooldown->totalSeconds : 0.0f;
            const float fraction = total > 0.0f ? std::clamp(cooldown->remainingSeconds / total, 0.0f, 1.0f) : 1.0f;
            SetSkillIconAlpha(visual, 50.0f);
            if (Show(visual.cooldownBottom)) visual.cooldownBottom->SetHeight(80.0f * fraction);
            if (Show(visual.cooldownTop)) visual.cooldownTop->SetY(80.0f - 80.0f * fraction);
            Show(visual.timer);
            SetText(visual.timerText, (std::max)(1, static_cast<int>(std::ceil(cooldown->remainingSeconds))));
            Hide(visual.ready);
        }

        void PaintUltimate(SkillVisual& visual, const ReplayRuntime::SpectatedHud& hud) {
            const float percent = std::clamp(hud.ultimatePercent, 0.0f, 100.0f);
            const bool ready = hud.ultimateAvailable && percent >= 99.5f;
            if (ready) {
                SetSkillIconAlpha(visual, 100.0f);
                ClearCooldownPaint(visual);
                Hide(visual.percent);
                Show(visual.ready);
                return;
            }

            SetSkillIconAlpha(visual, 35.0f);
            if (Show(visual.cooldownBottom)) visual.cooldownBottom->SetHeight(percent * 1.24f);
            if (Show(visual.cooldownTop)) visual.cooldownTop->SetY(140.0f - percent * 1.22f);
            Show(visual.timer);
            SetText(visual.timerText, static_cast<int>(std::round(percent)));
            Show(visual.percent);
            Hide(visual.ready);
        }

        void SyncSkills(const ReplayRuntime::SpectatedHud& hud, const ULONGLONG now) {
            UUIHudSkills* const scene = g_cache.skills;
            if (!scene) return;

            for (std::size_t index = 0; index < hud.deviceIds.size(); ++index) {
                SkillVisual& visual = g_cache.skillVisuals[index];
                PaintSkillIcon(scene, visual, index, hud.deviceIds[index], g_cache.championBotId, now);
                if (visual.shadow) visual.shadow->SetAlpha(0.0f);
            }

            SkillVisual& primary = g_cache.skillVisuals[0];
            ClearCooldownPaint(primary);
            Hide(primary.ready);
            Hide(primary.ammo);

            PaintCooldown(g_cache.skillVisuals[1], Cooldown(hud, "Q"));
            PaintUltimate(g_cache.skillVisuals[2], hud);
            PaintCooldown(g_cache.skillVisuals[3], Cooldown(hud, "F"));
            PaintCooldown(g_cache.skillVisuals[4], Cooldown(hud, "RMB"));
        }

        ATgPawn* ViewTargetPawn(ATgDemoRecSpectator* demoController) {
            if (!demoController) return nullptr;

            if (demoController->ViewTarget && demoController->ViewTarget->IsA(ATgPawn::StaticClass())) {
                return static_cast<ATgPawn*>(demoController->ViewTarget);
            }
            if (demoController->PlayerCamera && demoController->PlayerCamera->IsA(ACamera::StaticClass())) {
                AActor* const pending = demoController->PlayerCamera->PendingViewTarget.Target;
                if (pending && pending->IsA(ATgPawn::StaticClass())) return static_cast<ATgPawn*>(pending);
            }
            return nullptr;
        }
    } // namespace

    void UpdateAmmo(UUIHudCenter* center) {
        if (!IsUsableScene(center)) return;
        const auto context = ReplayEngine::ResolveGameThreadContext();
        PaintHudCenterAmmo(center, ReplayRoster::Ammo(ReplayEngine::AsDemoController(context.controller)));
    }

    void BeforeViewportPostRender(ATgDemoRecSpectator* demoController) {
        if (!demoController) return;
        RefreshSceneCache(demoController, GetTickCount64(), ViewTargetPawn(demoController) != nullptr);
        if (IsUsableScene(g_cache.center)) PaintHudCenterAmmo(g_cache.center, ReplayRoster::Ammo(demoController));
    }

    void AfterViewportPostRender(ATgDemoRecSpectator* demoController) {
        SyncWorldOverlay(demoController);
        if (!demoController) return;

        const ULONGLONG now = GetTickCount64();
        ATgPawn* const pawn = ViewTargetPawn(demoController);
        RefreshSceneCache(demoController, now, pawn != nullptr);
        ReplayCompat::ReceivedHealing::Present(demoController, g_cache.worldOverlay);
        if (!pawn) {
            g_lastTarget = 0;
            return;
        }

        const auto targetAddress = reinterpret_cast<std::uintptr_t>(pawn);
        const bool targetChanged = g_lastTarget != targetAddress;
        if (targetChanged) {
            g_lastTarget = targetAddress;
            g_nextFirstPersonWeaponRepairAt = 0;
            ResetTargetVisuals();
            ResetSkillClips();
            g_cache.nextSceneProbeAt = 0;
            demoController->UpdateViewTargetUI();
            pawn->UpdateSpectatorStatUI();
        }

        // The follow camera also shows first person in SpecCam_FollowThirdPerson,
        // so the pawn's own perspective decides.
        if (pawn->m_bShouldBeFirstPersonLastFrame) {
            if (now >= g_nextFirstPersonWeaponRepairAt) {
                g_nextFirstPersonWeaponRepairAt = now + kFirstPersonWeaponRepairIntervalMs;
                ReplayCompat::PawnPresentation::MaintainFirstPersonWeapon(pawn);
            }
        } else {
            g_nextFirstPersonWeaponRepairAt = 0;
        }

        RefreshSceneCache(demoController, now, true);
        if (!g_cache.cards && !g_cache.skills) return;

        if (g_cache.skills && now >= g_cache.nextClipProbeAt) {
            g_cache.nextClipProbeAt = now + kClipRetryMs;
            ResolveSkillClips(g_cache.skills);
        }
        if (g_cache.championBotId < 0) g_cache.championBotId = pawn->GetBotId();

        if (now < g_cache.nextHudPaintAt) return;
        g_cache.nextHudPaintAt = now + kHudPaintIntervalMs;

        if (g_cache.skills) ForceSkillsVisible(g_cache.skills);
        MaintainCardsVisible();

        if (g_cache.cards) {
            ATgRepInfo_Player* const playerInfo = PlayerInfo(pawn, demoController);
            SyncCards(pawn, playerInfo, now);
        }

        if (g_cache.skills) {
            const ReplayRuntime::SpectatedHud hud = ReplayRoster::Hud(demoController);
            SyncSkills(hud, now);
            ReapplyUltimateIcon(g_cache.skills);
        }
    }

    void Reset() noexcept {
        ReplayCompat::ReceivedHealing::Reset();
        RestoreNametagClips();
        ReplayCompat::FreecamHealthBars::Reset();
        g_cache = {};
        g_ammoPaint = {};
        g_lastTarget = 0;
        g_nextFirstPersonWeaponRepairAt = 0;
    }
} // namespace ReplaySpectatorHud
