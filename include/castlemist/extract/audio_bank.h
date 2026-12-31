#pragma once

#include <cstdint>
#include <vector>

struct Gw2Dat;

namespace castlemist::extract {

// Direct sample file IDs and samples from shared scripts, without loading
// their audio. Reuse the browser's open directory when following links.
std::vector<uint32_t> amsp_sources(Gw2Dat& dat, const std::vector<uint8_t>& script);

} // namespace castlemist::extract
