#pragma once

#include "castlemist/db/index_db.h"

namespace castlemist::db {

// Dense archive IDs use a flat table. A sparse or legacy index may have
// exceptional IDs much larger than its row count.
struct BrowserIndex {
    struct Row {
        uint64_t size = 0;
        uint16_t type = UINT16_MAX, container = UINT16_MAX;
    };
    std::vector<std::string> types, containers;
    std::vector<Row> rows;
    std::unordered_map<uint32_t, Row> extra;
    size_t count = 0;

    Row lookup(uint32_t id) const {
        if (id < rows.size()) return rows[id];
        auto it = extra.find(id);
        return it == extra.end() ? Row{} : it->second;
    }
};

struct BrowserData {
    BrowserIndex index;
    ApiCatalog api;
};

// Uses an independent read-only connection, including the matching names
// catalog. Safe to run while the UI uses the regular index connection.
BrowserData read_browser_data(const std::wstring& path);

} // namespace castlemist::db
