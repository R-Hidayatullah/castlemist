#pragma once

#include "http.h"
#include "castlemist/db/browser_index.h"
#include "castlemist/native/gw2dat.h"

#include <memory>

namespace castlemist::web {

struct WikiOptions {
    std::wstring local;
    bool use_local = true, supplement = false;
};

// The file browser pays no scan cost until the first wiki request.
class Wiki {
public:
    Wiki();
    ~Wiki();
    WikiOptions options;
    db::ApiCatalog supplement;
    Response handle(Gw2Dat& dat, const db::BrowserIndex& index, Query query);

private:
    struct Catalog;
    std::unique_ptr<Catalog> catalog;
};

} // namespace castlemist::web
