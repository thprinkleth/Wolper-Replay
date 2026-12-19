#include "src/Replay/Compat/AssetPrecache.h"

#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/WwiseStats.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <windows.h>

namespace ReplayCompat::AssetPrecache {
    namespace {
        struct Loader {
            void* manager = nullptr;
            PrecacheDeviceFn request = nullptr;
            FlushPrecacheFn flush = nullptr;
        };

        struct BankKey {
            std::uint32_t id = 0;
            std::uint32_t padding = 0;
            const void* inMemoryBank = nullptr;
        };
        static_assert(sizeof(BankKey) == 16);

        struct AudioBankLoader {
            void** managerSlot = nullptr;
            int (*load)(SDK::UAkBank*) = nullptr;
            void* (*find)(void*, const BankKey*) = nullptr;
        };

        // Low dword of UObject::ObjectFlags.
        constexpr std::uint32_t kRootSetFlag = 0x4000;
        constexpr std::uint32_t kTemplateFlags = 0x600;
        // High dword of UObject::ObjectFlags.
        constexpr std::uint32_t kUnreachableFlag = 0x2;
        constexpr std::uint32_t kPendingKillFlag = 0x20000000;

        struct RetainedObject {
            SDK::UObject* object = nullptr;
            SDK::UClass* type = nullptr;
            int index = -1;
        };

        std::vector<RetainedObject> g_retainedAudioObjects;

        bool IsRetainedObjectLive(const RetainedObject& retained) {
            return ReplayEngine::IsLiveObject(retained.object) && retained.object->ObjectInternalInteger == retained.index && retained.object->Class == retained.type;
        }

        AudioBankLoader ResolveAudioBankLoader() {
            const auto* site = ModuleScanner::FindPattern(kAudioBankManagerSitePattern, L"Paladins.exe");
            AudioBankLoader loader;
            if (site) loader.managerSlot = RelativeAddress::ResolveRipRelativeTarget<void**>(site);
            loader.load = reinterpret_cast<decltype(loader.load)>(ModuleScanner::FindPattern(kLoadAudioBankPattern, L"Paladins.exe"));
            loader.find = reinterpret_cast<decltype(loader.find)>(ModuleScanner::FindPattern(kFindAudioBankPattern, L"Paladins.exe"));
            if (!loader.managerSlot || !loader.load || !loader.find) {
                DebugLog::Print("replay audio bank precache unavailable: native loader signature missing");
                return {};
            }
            return loader;
        }

        // A full default pool silences the whole replay and keeps the lobby
        // silent after it. Forced loads of skin banks stop while less than a
        // quarter of it is free; base banks stop only when a twentieth is
        // left for emitters.
        bool HasAudioPoolRoom(const bool baseBank) {
            WwiseStats::PoolUsage pool;
            if (!WwiseStats::DefaultPool(pool)) return true;
            const std::uint32_t keepFree = baseBank ? pool.reserved / 20 : pool.reserved / 4;
            return pool.used <= pool.reserved - keepFree;
        }

        // A champion's package holds every skin's banks; a skin bank only
        // overrides some of the sounds its base bank (wwb_wep_tyra) plays.
        bool IsSkinBank(std::string name) {
            for (char& character : name)
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            return name.find("_skin") != std::string::npos;
        }

        std::uint32_t BankId(const std::string_view name) {
            std::uint32_t hash = 2166136261u;
            for (unsigned char ch : name) {
                if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
                hash = (hash * 16777619u) ^ ch;
            }
            return hash;
        }

        struct LineupCache {
            void* battleClient = nullptr;
            void (*clear)(void* battleClient) = nullptr;
        };

        LineupCache ResolveLineupCache() {
            const auto* site = ModuleScanner::FindPattern(kMatchCompositionSitePattern, L"Paladins.exe");
            if (!site) {
                DebugLog::Print("replay match lineup reset unavailable: signature missing");
                return {};
            }
            auto* const composition = RelativeAddress::ResolveRipRelativeTarget<std::byte*>(site);
            LineupCache cache;
            cache.battleClient = composition - kBattleClientCompositionOffset;
            void* const* vtable = nullptr;
            if (!ReplayMemory::ReadField(cache.battleClient, 0, &vtable) || !ReplayMemory::ReadField(vtable, kBattleClientClearCompositionVirtualOffset, &cache.clear)) return {};
            const auto* clear = reinterpret_cast<const std::uint8_t*>(cache.clear);
            if (!ReplayMemory::IsExecutable(clear) || std::memcmp(clear, kClearCompositionPrologue, sizeof(kClearCompositionPrologue)) != 0) {
                DebugLog::Print("replay match lineup reset unavailable: clear function differs");
                return {};
            }
            return cache;
        }

        Loader ResolveLoader() {
            const auto* site = reinterpret_cast<const std::byte*>(ModuleScanner::FindPattern(kDevicePrecacheCallSitePattern, L"Paladins.exe"));
            if (!site) {
                DebugLog::Print("replay mount precache unavailable: device loader signature missing");
                return {};
            }
            Loader loader;
            loader.manager = RelativeAddress::ResolveRipRelativeTarget<void*>(site);
            loader.request = RelativeAddress::ResolveCallTarget<PrecacheDeviceFn>(site + kPrecacheDeviceCallOffset);
            loader.flush = RelativeAddress::ResolveCallTarget<FlushPrecacheFn>(site + kFlushPrecacheCallOffset);
            if (!ReplayMemory::IsExecutable(reinterpret_cast<void*>(loader.request)) || !ReplayMemory::IsExecutable(reinterpret_cast<void*>(loader.flush))) return {};
            return loader;
        }
    } // namespace

    void ForgetLiveMatchLineup() {
        static const LineupCache cache = ResolveLineupCache();
        if (cache.clear) cache.clear(cache.battleClient);
    }

    bool LoadDeviceSkin(const int deviceId, const int skinId) {
        if (deviceId <= 0 || skinId < 0) return false;
        static const Loader loader = ResolveLoader();
        if (!loader.manager || !loader.request || !loader.flush) return false;

        void* group = nullptr;
        if (!ReplayMemory::ReadField(loader.manager, kAssetManagerPrecacheGroupOffset, &group) || !ReplayMemory::IsReadable(group, sizeof(SDK::UTgManifestGroup))) return false;

        if (loader.request(loader.manager, deviceId, skinId, false, false)) {
            loader.flush(loader.manager, true);
        }
        return true;
    }

    void RefreshAudioBanks() {
        static const AudioBankLoader loader = ResolveAudioBankLoader();
        void* manager = nullptr;
        if (!loader.managerSlot || !ReplayMemory::ReadField(loader.managerSlot, 0, &manager) || !ReplayMemory::IsReadable(manager, kAudioBankMapOffset + 24)) return;
        auto* const bankClass = SDK::UAkBank::StaticClass();
        if (!bankClass || !SDK::UObject::GObjects) return;

        // Native lookup owns Wwise's bank-map lock; never retain its node.
        auto* const bankMap = static_cast<std::byte*>(manager) + kAudioBankMapOffset;
        auto& objects = SDK::UObject::GetGlobalObjects();
        const auto count = objects.Num();
        std::vector<std::pair<SDK::UAkBank*, std::string>> missing;
        for (std::size_t index = 0; index < count; ++index) {
            auto* const object = objects.GetByIndex(index);
            if (!object || object->Class != bankClass) continue;
            auto* const bank = static_cast<SDK::UAkBank*>(object);
            if (!bank->AutoLoad || bank->bIsAsyncLoading) continue;
            auto name = bank->GetName();
            if (name.empty() || name.starts_with("Default__")) continue;
            const BankKey key{BankId(name)};
            if (!loader.find(bankMap, &key)) missing.emplace_back(bank, std::move(name));
        }

        // Skin banks loaded with a champion's package can fill the pool before
        // the base banks every skin needs, so base banks go first.
        std::stable_partition(missing.begin(), missing.end(), [](const auto& entry) { return !IsSkinBank(entry.second); });
        int restored = 0;
        int skipped = 0;
        for (const auto& [bank, name] : missing) {
            if (!HasAudioPoolRoom(!IsSkinBank(name))) {
                ++skipped;
                continue;
            }
            const bool loaded = loader.load(bank) != 0;
            DebugLog::Print("replay missing audio bank precache: %s loaded=%d", name.c_str(), loaded ? 1 : 0);
            if (loaded) ++restored;
        }
        if (restored) DebugLog::Print("replay restored %d missing audio banks", restored);
        static int reportedSkipped = 0;
        if (skipped != reportedSkipped) DebugLog::Print("replay left %d audio banks unloaded to keep Wwise's sound pool from filling", skipped);
        reportedSkipped = skipped;
    }

    void RetainAudioObjects() {
        auto* const eventClass = SDK::UAkEvent::StaticClass();
        auto* const bankClass = SDK::UAkBank::StaticClass();
        if (!eventClass || !bankClass || !SDK::UObject::GObjects) return;

        auto& objects = SDK::UObject::GetGlobalObjects();
        const auto count = objects.Num();
        int retained = 0;
        for (std::size_t index = 0; index < count; ++index) {
            auto* const object = objects.GetByIndex(index);
            if (!object || (object->Class != eventClass && object->Class != bankClass)) continue;
            if ((object->ObjectFlags.A & (kRootSetFlag | kTemplateFlags)) != 0 || (object->ObjectFlags.B & (kUnreachableFlag | kPendingKillFlag)) != 0) continue;
            object->ObjectFlags.A |= kRootSetFlag;
            g_retainedAudioObjects.push_back({object, object->Class, object->ObjectInternalInteger});
            ++retained;
        }
        if (retained) DebugLog::Print("replay retained %d audio objects for playback (%zu total)", retained, g_retainedAudioObjects.size());
    }

    void ReleaseAudioObjects() {
        int released = 0;
        for (const RetainedObject& retained : g_retainedAudioObjects) {
            if (!IsRetainedObjectLive(retained) || (retained.object->ObjectFlags.A & kRootSetFlag) == 0) continue;
            retained.object->ObjectFlags.A &= ~kRootSetFlag;
            ++released;
        }
        if (released) DebugLog::Print("replay released %d retained audio objects", released);
        g_retainedAudioObjects.clear();
    }
} // namespace ReplayCompat::AssetPrecache
