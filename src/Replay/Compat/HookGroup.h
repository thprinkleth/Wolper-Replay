#pragma once

#include <vector>

namespace ReplayCompat {
    // One detour. `original` holds the scanned target until the group is
    // attached and the trampoline afterwards.
    struct HookBinding {
        void** original;
        void* detour;
        const char* name;
    };

    template<typename Fn>
    HookBinding Bind(Fn& original, Fn detour, const char* name) {
        return {reinterpret_cast<void**>(&original), reinterpret_cast<void*>(detour), name};
    }

    // Detours a session installs together, once. `resolve` scans and validates
    // every target and returns false when this game build lacks one; it is
    // null for groups whose targets the core signature scan already resolved.
    struct HookGroup {
        const char* name;
        bool (*resolve)();
        void (*bind)(std::vector<HookBinding>& bindings);
    };

    // Installs the group on first use; later calls return that outcome.
    bool EnsureInstalled(const HookGroup& group);

    // The executable Paladins.exe address matching `pattern`, or null.
    void* FindCode(const char* pattern);
} // namespace ReplayCompat
