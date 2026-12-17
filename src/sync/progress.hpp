#pragma once

// Progress of MailSync, for a progress bar in the UI. A light header on its
// own, so the UI does not pull in the network and storage headers.

#include <cstddef>
#include <functional>

#include "core/types.hpp"

namespace ec::sync {

struct SyncProgress {
    std::size_t folder_index = 0;  // the folder being synced, counted from 0
    std::size_t folder_count = 0;  // folders synced in this run
    FolderPath folder;
    // New messages of this folder: stored so far and to store in total;
    // both 0 until the folder was compared with the server
    std::size_t fetched = 0;
    std::size_t to_fetch = 0;

    bool operator==(const SyncProgress&) const = default;
};

// Called on the syncing thread when a folder starts, when its new messages
// are known, and after each stored batch of them
using ProgressCallback = std::function<void(const SyncProgress&)>;

}  // namespace ec::sync
