#include "src/Replay/Compat/AudioEmitters.h"

#include <algorithm>
#include <cstdint>
#include <vector>

#include <windows.h>

#include "src/Platform/DebugLog.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/WwiseStats.h"

namespace ReplayCompat::AudioEmitters {
    namespace {
        // The engine registers every emitter for the first listener only.
        constexpr std::uint32_t kListenerMask = 1;
        // A registration made without room is dropped again.
        constexpr std::uint32_t kPoolFullPercent = 95;

        // Sorted; unknown to Wwise at the previous pass.
        std::vector<SDK::UAkComponent*> g_previouslyUnknown;

        RegisterAudioObjectFn ResolveRegister() {
            const HMODULE game = GetModuleHandleW(L"Paladins.exe");
            const auto function = game ? reinterpret_cast<RegisterAudioObjectFn>(GetProcAddress(game, kRegisterAudioObjectExport)) : nullptr;
            if (!function) DebugLog::Print("replay lost sound emitter repair unavailable: Wwise export missing");
            return function;
        }

        bool HasPoolRoom() {
            WwiseStats::PoolUsage pool;
            return !WwiseStats::DefaultPool(pool) || pool.used < pool.reserved / 100 * kPoolFullPercent;
        }
    } // namespace

    void RestoreLost() {
        static const RegisterAudioObjectFn registerObject = ResolveRegister();
        std::vector<SDK::UAkComponent*> unknown;
        if (!registerObject || !WwiseStats::FindUnknownEmitters(unknown)) return;
        std::sort(unknown.begin(), unknown.end());

        // Wwise registers what the engine queued when it next renders, so only
        // an emitter still unknown a pass later was dropped.
        std::size_t restored = 0;
        if (HasPoolRoom()) {
            for (SDK::UAkComponent* const component : unknown) {
                if (!std::binary_search(g_previouslyUnknown.begin(), g_previouslyUnknown.end(), component)) continue;
                registerObject(reinterpret_cast<std::uint64_t>(component), kListenerMask);
                ++restored;
            }
        }
        g_previouslyUnknown = std::move(unknown);
        if (restored) DebugLog::Print("replay registered %zu sound emitters Wwise had dropped", restored);
    }
} // namespace ReplayCompat::AudioEmitters
