#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "src/Replay/Runtime/ReplayLibrary.h"

// The replay list, indexed on a low-priority worker. Directory rows appear
// first and durations follow as each file is parsed. Snapshots are immutable,
// so any thread may hold one without a lock.
namespace ReplayCatalog {
    struct Catalog {
        std::string directory;
        std::vector<ReplayLibrary::ReplayFile> files;
        bool loading = false;
    };

    // Starts a re-index. With keepFiles the current list stays visible until
    // the new one is complete, as after a delete.
    void Refresh(bool keepFiles = false);
    std::shared_ptr<const Catalog> Current();
    std::shared_ptr<const ReplayLibrary::Timeline> TimelineFor(std::string_view fileName);
} // namespace ReplayCatalog
