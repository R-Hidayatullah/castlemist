/// @file
/// @brief Header and directory inspection for fonts, Flash and Chromium data.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace castlemist::core {

/// Returns the index type or nullptr. Only build the text preview when requested.
const char* inspect_web_asset(std::span<const uint8_t> data, std::wstring* preview = nullptr);

} // namespace castlemist::core
