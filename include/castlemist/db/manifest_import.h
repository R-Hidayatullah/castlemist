#pragma once

#include "castlemist/core/asset_manifest.h"
#include <string>

struct Gw2Dat;

namespace castlemist::db {

// Read the directory or just one child without scanning unrelated payloads.
core::AssetManifest read_manifest_root(Gw2Dat& local);
core::AssetManifest read_manifest_group(Gw2Dat& local, uint32_t build, const core::ManifestGroup& group);

// Refresh only the ARMF/MFST tables in an existing Gw2.dat index.
// A missing or inconsistent manifest leaves the previous snapshot intact.
bool import_manifests(const std::string& index, const std::string& local_dat, std::string& report);

} // namespace castlemist::db
