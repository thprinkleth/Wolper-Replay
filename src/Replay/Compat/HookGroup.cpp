#include "src/Replay/Compat/HookGroup.h"

#include <mutex>
#include <unordered_map>

#include "src/Hooks/DetourTransaction.h"
#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat {
    namespace {
        std::mutex g_mutex;
        std::unordered_map<const HookGroup*, bool> g_installed;

        bool Install(const HookGroup& group) {
            if (group.resolve && !group.resolve()) {
                DebugLog::Print("replay hooks unavailable: %s (signature missing)", group.name);
                return false;
            }

            std::vector<HookBinding> bindings;
            group.bind(bindings);
            DetourTransaction transaction(group.name);
            for (const HookBinding& binding : bindings) {
                transaction.Attach(binding.original, binding.detour, binding.name);
            }
            if (!transaction.Commit()) return false;
            DebugLog::Print("replay hooks installed: %s (count=%zu)", group.name, bindings.size());
            return true;
        }
    } // namespace

    bool EnsureInstalled(const HookGroup& group) {
        std::scoped_lock lock(g_mutex);
        const auto [entry, inserted] = g_installed.try_emplace(&group, false);
        if (inserted) entry->second = Install(group);
        return entry->second;
    }

    void* FindCode(const char* pattern) {
        void* const address = ModuleScanner::FindPattern(pattern, L"Paladins.exe");
        return ReplayMemory::IsExecutable(address) ? address : nullptr;
    }
} // namespace ReplayCompat
