#pragma once

#include "castlemist/core/asset_manifest.h"

#include <memory>
#include <windows.h>
#include <commctrl.h>

namespace castlemist::ui {

constexpr UINT_PTR ID_TOOLS_MANIFEST_BROWSER = 1032;
void create_manifest_browser(HWND owner);
void open_manifest_browser();
void preview_manifest(std::shared_ptr<core::AssetManifest> data, bool from_archive);
void refresh_manifest_archive();
void layout_manifest_browser(int width, int height);
bool manifest_browser_active();
bool manifest_command(WPARAM command);
bool manifest_notify(NMHDR* header);
void show_manifest_note(const std::wstring& text);

} // namespace castlemist::ui
