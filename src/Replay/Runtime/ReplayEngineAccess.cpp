#include "src/Replay/Runtime/ReplayEngineAccess.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <string_view>

#include "src/Game/ChampionNames.h"
#include "src/Game/GameContext.h"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Runtime/ReplayText.h"

namespace ReplayEngine {
    namespace {
        constexpr int kMaximumLocalPlayers = 8;

        // A dangling pointer faults here instead of in the caller. Script hooks
        // check objects on every event, and a VirtualQuery per check dominated
        // seeks that dispatch thousands of events in one tick.
        bool ReadObjectIndex(const UObject* object, int* index) noexcept {
            __try {
                *index = object->ObjectInternalInteger;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool HasCurrentGameplayHud(APlayerController* controller, AWorldInfo* world) {
            const ReplayMemory::RegionScope regions;
            AHUD* const hud = controller->myHUD;
            if (!IsLiveInstance(hud, AHUD::StaticClass()) || hud->WorldInfo != world) return false;

            UClass* type = hud->Class;
            for (int depth = 0; type && depth < 128; ++depth) {
                if (!IsLiveInstance(type, UClass::StaticClass())) return false;
                if (type->GetName() == "TgGameHUD" && IsLiveObject(type->Outer) && type->Outer->GetName() == "TgClient") return true;
                type = static_cast<UClass*>(type->SuperField);
            }
            return false;
        }

        bool IsRecordingWorld(AWorldInfo* world) {
            const ReplayMemory::RegionScope regions;
            UObject* object = world;
            for (int depth = 0; object && depth < 128; ++depth) {
                if (!IsLiveObject(object)) return false;
                if (!object->Outer) {
                    std::string name = object->GetName();
                    std::transform(name.begin(), name.end(), name.begin(), [](const char value) { return value >= 'A' && value <= 'Z' ? static_cast<char>(value + ('a' - 'A')) : value; });
                    return !name.empty() && !name.starts_with("lobbymap") && name != "entry";
                }
                object = object->Outer;
            }
            return false;
        }
    } // namespace

    // A live object's GObjects slot points back at it.
    bool IsLiveObject(UObject* object) {
        if (!object || !UObject::GObjects) return false;

        int objectIndex = -1;
        if (!ReadObjectIndex(object, &objectIndex) || objectIndex < 0) return false;

        auto& objects = UObject::GetGlobalObjects();
        const auto index = static_cast<std::size_t>(objectIndex);
        return index < objects.Num() && objects.GetByIndex(index) == object;
    }

    ObjectContext ResolveObjectContext() {
        const ReplayMemory::RegionScope regions;
        ObjectContext result;
        if (!GameContext::UEngineAddr) return result;

        auto* const engineSlot = reinterpret_cast<UEngine**>(GameContext::UEngineAddr);
        if (!ReplayMemory::IsReadable(engineSlot, sizeof(*engineSlot))) return result;

        UEngine* const engine = *engineSlot;
        if (!IsLiveInstance(engine, UEngine::StaticClass())) return result;
        result.engine = engine;

        ArrayView<ULocalPlayer*> players{};
        if (!SnapshotArray(engine->GamePlayers, &players, kMaximumLocalPlayers) || players.count < 1) {
            return result;
        }
        if (!IsLiveInstance(players.data[0], ULocalPlayer::StaticClass())) return result;

        APlayerController* const controller = players.data[0]->Actor;
        if (!IsLiveInstance(controller, APlayerController::StaticClass())) return result;
        result.controller = controller;

        AWorldInfo* const world = controller->WorldInfo;
        if (!IsLiveInstance(world, AWorldInfo::StaticClass())) return result;
        result.world = world;
        return result;
    }

    ObjectContext ResolveGameThreadContext() {
        ObjectContext result;
        if (!GameContext::UEngineAddr) return result;
        auto* engine = *reinterpret_cast<UEngine**>(GameContext::UEngineAddr);
        if (!engine || !engine->GamePlayers.IsValidIndex(0)) return result;
        result.engine = engine;
        auto* player = engine->GamePlayers[0];
        auto* controller = player ? player->Actor : nullptr;
        if (!controller || !controller->IsA(APlayerController::StaticClass())) return result;
        result.controller = controller;
        result.world = controller->WorldInfo;
        return result;
    }

    ATgDemoRecSpectator* AsDemoController(APlayerController* controller) {
        if (!IsLiveInstance(controller, ATgDemoRecSpectator::StaticClass())) return nullptr;
        return static_cast<ATgDemoRecSpectator*>(controller);
    }

    std::string ChampionNameFromPawn(APawn* pawn) {
        if (!IsLiveInstance(pawn, ATgPawn::StaticClass()) || !pawn->Class || !IsLiveObject(pawn->Class)) {
            return {};
        }

        UClass* type = pawn->Class;
        for (int depth = 0; type && depth < 128; ++depth) {
            if (!IsLiveObject(type)) break;
            const std::string_view champion = ChampionNames::FromPawnClassName(type->GetName());
            if (!champion.empty()) return std::string(champion);
            type = static_cast<UClass*>(type->SuperField);
        }
        return {};
    }

    std::string LocalChampionName(APlayerController* controller) {
        if (!IsLiveInstance(controller, APlayerController::StaticClass())) return {};

        std::string name = ChampionNameFromPawn(controller->AcknowledgedPawn);
        if (name.empty()) name = ChampionNameFromPawn(controller->Pawn);
        return name;
    }

    std::string LocalPlayerName(UEngine* engine) {
        if (!IsLiveInstance(engine, UEngine::StaticClass())) return {};

        ArrayView<ULocalPlayer*> players{};
        if (!SnapshotArray(engine->GamePlayers, &players, kMaximumLocalPlayers) || players.count < 1 || !IsLiveInstance(players.data[0], ULocalPlayer::StaticClass())) {
            return {};
        }
        return ReplayText::FStringToUtf8(players.data[0]->GetNickname());
    }

    bool IsLiveMatch(APlayerController* controller, AWorldInfo* world) {
        const ReplayMemory::RegionScope regions;
        if (!GameContext::isInGame.load(std::memory_order_acquire) || !GameContext::matchStarted.load(std::memory_order_acquire) || !IsLiveInstance(controller, ATgPlayerController::StaticClass()) || !IsLiveInstance(world, AWorldInfo::StaticClass())) {
            return false;
        }

        if (controller->WorldInfo != world || !IsLiveInstance(controller->PlayerReplicationInfo, APlayerReplicationInfo::StaticClass()) || !IsLiveInstance(controller->PlayerCamera, ACamera::StaticClass())) {
            return false;
        }

        if (!HasCurrentGameplayHud(controller, world) || !IsRecordingWorld(world) || AsDemoController(controller)) return false;

        AGameReplicationInfo* const game = world->GRI;
        return IsLiveInstance(game, AGameReplicationInfo::StaticClass()) && !game->bMatchIsOver;
    }

    ConsoleResult RunConsoleCommand(APlayerController* controller, const std::wstring& command) {
        if (!controller || command.empty()) return {};

        DebugLog::Print("replay command: %ls", command.c_str());
        const FString output = controller->ConsoleCommand(FString(command.c_str()), true);
        return {true, ReplayText::FStringToUtf8(output)};
    }
} // namespace ReplayEngine
