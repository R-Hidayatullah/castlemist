#pragma once

#include "http.h"
#include "model.h"
#include "wiki.h"
#include "castlemist/extract/map_overlay.h"
#include "castlemist/db/browser_index.h"
#include "castlemist/native/gw2dat.h"

#include <mutex>

namespace castlemist::web {

class Browser {
public:
    Browser(std::wstring archive, const std::wstring& index, WikiOptions options);
    Response handle(const std::string& path, Query query);

private:
    Gw2Dat dat;
    db::BrowserIndex metadata;
    std::unordered_map<uint32_t, std::wstring> names;
    std::string summary;
    ModelRenderer models;
    uint32_t atlas_id = 0;
    extract::PimgImage atlas;
    extract::WorldMap maps[2];
    Wiki wiki;
    Response pimg(uint32_t id, bool tiles, Query& query, extract::WorldMap* world = nullptr);

    // Cache the most recent result order independently of the active GPU model.
    std::mutex lock;
    Query previous;
    std::vector<std::pair<uint32_t, uint32_t>> results; // sort key, archive row
    Response files(Query query);
    Response entry(const std::string& path, uint32_t id, Query& query);
};

} // namespace castlemist::web
