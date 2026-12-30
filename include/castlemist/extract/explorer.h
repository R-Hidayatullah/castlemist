#pragma once

#include "castlemist/core/content_pack.h"

#include <atomic>
#include <unordered_map>

namespace castlemist::extract {

struct ExplorerData {
    core::ExplorerCatalog catalog;
    std::unordered_map<uint32_t,std::wstring> names;
};

// Use an independent archive on the worker. No SQLite index is required.
ExplorerData load_explorer_catalog(const std::string& path, const std::atomic<bool>& cancel);

} // namespace castlemist::extract
