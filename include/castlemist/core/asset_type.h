/// @file
/// @brief Content-based archive types and suggested raw export extensions.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace castlemist::core {

/// Stable Type filter value. PF containers keep their separate Container filter.
std::string_view asset_type(std::span<const uint8_t> data);

/// For decompressed files only. Never use an arbitrary fourcc as a file suffix.
std::string asset_extension(std::span<const uint8_t> data);

} // namespace castlemist::core
