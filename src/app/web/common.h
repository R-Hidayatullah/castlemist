#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace castlemist::web {

std::string utf8(const std::wstring& value);
uint32_t number(std::string_view text);
std::string_view label(const std::vector<std::string>& values, uint16_t id);
bool is_sound(std::string_view type, std::string_view container);

} // namespace castlemist::web
