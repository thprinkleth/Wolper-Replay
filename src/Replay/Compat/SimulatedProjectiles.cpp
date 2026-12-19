#include "src/Replay/Compat/SimulatedProjectiles.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/RecordingHooks.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Runtime/ReplayText.h"

namespace ReplayCompat::SimulatedProjectiles {
    namespace {
        constexpr int kRingSize = 32;
        constexpr int kMaximumProjectiles = 4096;
        constexpr char kEventPrefix[] = "wolper:projectile:";
        constexpr std::size_t kPrefixLength = std::size(kEventPrefix) - 1;

        // One entry of the controller's ring. The index orders the server's
        // events; the flash word names the event type and the projectile.
        struct Event {
            std::int32_t index = 0;
            std::int32_t flash = 0;
            SDK::FsSimProjectileFireInfo info{};
        };
        static_assert(sizeof(Event) == 0x48);

        constexpr std::size_t kEncodedLength = kPrefixLength + 2 * sizeof(Event);

        SDK::ATgPlayerController* g_mirroredController = nullptr;
        int g_lastMirroredIndex = -1;

        void Encode(const Event& event, wchar_t (&text)[kEncodedLength + 1]) {
            constexpr char kDigits[] = "0123456789abcdef";
            std::copy_n(kEventPrefix, kPrefixLength, text);
            const auto* const bytes = reinterpret_cast<const std::uint8_t*>(&event);
            for (std::size_t index = 0; index < sizeof(Event); ++index) {
                text[kPrefixLength + 2 * index] = kDigits[bytes[index] >> 4];
                text[kPrefixLength + 2 * index + 1] = kDigits[bytes[index] & 0xF];
            }
            text[kEncodedLength] = L'\0';
        }

        int HexValue(const char digit) {
            if (digit >= '0' && digit <= '9') return digit - '0';
            if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
            return -1;
        }

        bool Decode(const SDK::FString& message, Event* event) {
            const std::string text = ReplayText::FStringToUtf8(message);
            if (text.size() != kEncodedLength || text.compare(0, kPrefixLength, kEventPrefix) != 0) return false;

            auto* const bytes = reinterpret_cast<std::uint8_t*>(event);
            for (std::size_t index = 0; index < sizeof(Event); ++index) {
                const int high = HexValue(text[kPrefixLength + 2 * index]);
                const int low = HexValue(text[kPrefixLength + 2 * index + 1]);
                if (high < 0 || low < 0) return false;
                bytes[index] = static_cast<std::uint8_t>(high << 4 | low);
            }
            return true;
        }

        void Mirror(SDK::ATgPlayerController* controller, const int index, SDK::UFunction* clientMessage) {
            const int slot = index % kRingSize;
            const Event event{index, controller->r_nFlashProjectile[slot], controller->r_FlashProjectileEx[slot]};
            wchar_t text[kEncodedLength + 1];
            Encode(event, text);

            // ClientMessage only carries the event through the demo; playback
            // consumes it before it could reach the chat.
            SDK::APlayerController_ClientMessage_Params params{};
            params.S = SDK::FString(text);
            Recording::SendReplayRpc(controller, clientMessage, &params);
        }

        void Apply(SDK::ATgPlayerController* controller, const Event& event) {
            const int slot = event.index % kRingSize;
            controller->r_nFlashProjectile[slot] = event.flash;
            controller->r_FlashProjectileEx[slot] = event.info;
            // The client's handler consumes c_nLastFlashSimProjIdx + 1 through
            // r_nFlashSimProjIdx; hand it exactly this entry.
            controller->r_nFirstValidProjIdx = event.index;
            controller->r_nFlashSimProjIdx = event.index;
            controller->c_nLastFlashSimProjIdx = event.index - 1;
            controller->HandleSimulatedProjectile();
        }
    } // namespace

    void OnRecordingStarted() {
        g_mirroredController = nullptr;
        g_lastMirroredIndex = -1;
    }

    void BeforeRecordingScript(void* object, const SDK::UFunction* function, const void* params) {
        if (!object || !function || !params) return;
        static const SDK::FName replicatedEvent("ReplicatedEvent");
        if (function->Name.Index != replicatedEvent.Index) return;
        static const SDK::FName latestIndex("r_nFlashSimProjIdx");
        const SDK::FName& variable = static_cast<const SDK::AActor_ReplicatedEvent_Params*>(params)->VarName;
        if (variable.Index != latestIndex.Index || variable.Number != latestIndex.Number) return;

        SDK::UClass* const controllerClass = Objects().tgPlayerController.load(std::memory_order_acquire);
        SDK::UFunction* const clientMessage = Objects().clientMessage.load(std::memory_order_acquire);
        if (!controllerClass || !clientMessage || !static_cast<SDK::UObject*>(object)->IsA(controllerClass)) return;

        auto* const controller = static_cast<SDK::ATgPlayerController*>(static_cast<SDK::UObject*>(object));
        if (controller != g_mirroredController) {
            g_mirroredController = controller;
            g_lastMirroredIndex = -1;
        }

        // The client consumes everything after c_nLastFlashSimProjIdx right
        // after this notification; only the newest ring's worth is still held.
        const int latest = controller->r_nFlashSimProjIdx;
        const int first = (std::max)({controller->c_nLastFlashSimProjIdx + 1, g_lastMirroredIndex + 1, controller->r_nFirstValidProjIdx, latest - kRingSize + 1, 0});
        for (int index = first; index <= latest; ++index)
            Mirror(controller, index, clientMessage);
        if (latest >= first) g_lastMirroredIndex = latest;
    }

    bool IsMirrored(void* projectile) {
        SDK::UClass* const simulated = Objects().tgProjSimulated.load(std::memory_order_acquire);
        return projectile && simulated && Objects().clientMessage.load(std::memory_order_acquire) && static_cast<SDK::UObject*>(projectile)->IsA(simulated);
    }

    bool ConsumeRecordedEvent(void* object, const void* function, const void* params) {
        SDK::UFunction* const clientMessage = Objects().clientMessage.load(std::memory_order_acquire);
        if (!object || !params || !clientMessage || function != clientMessage) return false;

        Event event;
        if (!Decode(static_cast<const SDK::APlayerController_ClientMessage_Params*>(params)->S, &event)) return false;

        SDK::UClass* const controllerClass = Objects().tgPlayerController.load(std::memory_order_acquire);
        auto* const controller = static_cast<SDK::UObject*>(object);
        if (controllerClass && controller->IsA(controllerClass) && event.index >= 0) {
            Apply(static_cast<SDK::ATgPlayerController*>(controller), event);
        }
        return true;
    }

    bool IsClientSimulated(void* projectile) {
        SDK::UClass* const simulated = Objects().tgProjSimulated.load(std::memory_order_acquire);
        auto* const object = static_cast<SDK::UObject*>(projectile);
        if (!object || !simulated || !object->IsA(simulated)) return false;

        // Demo actors never receive the server's instance id, including torn-off ones.
        const auto* const typed = static_cast<const SDK::ATgProj_Simulated*>(object);
        return typed->m_nProjectileInstanceId != 0 && typed->Role == SDK::ENetRole::ROLE_Authority && typed->RemoteRole == SDK::ENetRole::ROLE_None;
    }

    void BeforeSeek(SDK::AWorldInfo* world) {
        if (!IsPlayingBack() || !ReplayEngine::IsLiveInstance(world, SDK::AWorldInfo::StaticClass()) || world->bDeleteMe) return;
        auto* const game = static_cast<SDK::ATgRepInfo_Game*>(world->GRI);
        if (!ReplayEngine::IsLiveInstance(game, SDK::ATgRepInfo_Game::StaticClass())) return;

        ReplayEngine::ArrayView<SDK::ATgProjectile*> listed;
        if (!ReplayEngine::SnapshotArray(game->m_Projectiles, &listed, kMaximumProjectiles)) return;
        // Destroy removes each projectile from this list; walk a copy.
        const std::vector<SDK::ATgProjectile*> projectiles(listed.data, listed.data + listed.count);

        int removed = 0;
        for (SDK::ATgProjectile* const projectile : projectiles) {
            if (!ReplayEngine::IsLiveInstance(projectile, SDK::ATgProj_Simulated::StaticClass()) || projectile->bDeleteMe || !IsClientSimulated(projectile)) continue;
            projectile->Destroy();
            ++removed;
        }
        if (removed) DebugLog::Print("replay removed client-simulated projectiles before checkpoint restore: count=%d", removed);
    }
} // namespace ReplayCompat::SimulatedProjectiles
