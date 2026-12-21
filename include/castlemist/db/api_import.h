#pragma once

#include <filesystem>
#include <string>

namespace castlemist::db {

// Uses a separate connection. On failure the previous import stays intact.
bool import_api(const std::filesystem::path& index, const std::filesystem::path& dump, std::string& report);

} // namespace castlemist::db
