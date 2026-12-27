#ifndef GW2_MFT_LISTVIEW_H
#define GW2_MFT_LISTVIEW_H

#include <cstdint>
#include <functional>
#include <vector>
#include <windows.h>

#include "castlemist/native/gw2dat.h"

namespace castlemist::mft {

using SelectionCallback = std::function<void(uint32_t mft_index)>;

/// Creates an LVS_OWNERDATA report-view ListView. Because the control never
/// owns per-row data itself (only ever asked for the ~40 rows currently on
/// screen via LVN_GETDISPINFO), this scales to archives with hundreds of
/// thousands of MFT entries with no extra memory or up-front formatting cost.
HWND create(HWND parent, HINSTANCE instance, int control_id);

/// Binds the list to every asset (one row per distinct base_id) in data_gw2.
/// Must be called after the .dat file has finished loading.
void set_source(HWND listview, Gw2Dat& data_gw2);

/// Restricts the displayed rows to this set of base_ids (e.g. search results).
/// Empty search results show zero rows. Use clear_filter to restore all rows.
void set_filter(HWND listview, std::vector<uint32_t> base_ids);
void clear_filter(HWND listview);
using NameProvider = std::function<const wchar_t*(uint32_t)>;
void set_name_provider(HWND listview, NameProvider provider);

/// Selects and focuses one row, replacing the current selection. Raises the same
/// notification a mouse click would, so the preview follows. No-op if out of range.
void select_row(HWND listview, int row);

void set_selection_callback(HWND listview, SelectionCallback callback);

/// Optional provider for the Type/Container columns (filled from a loaded index
/// DB). Return false to leave the cells blank. Pass an empty function to clear.
using MetadataProvider = std::function<bool(uint32_t base_id, std::wstring& type, std::wstring& container)>;
void set_metadata_provider(HWND listview, MetadataProvider provider);

/// Optional provider for the "Uncompressed" column. The MFT's own uncompressed_size
/// field is 0 for every COMPRESSED entry (99.4% of a retail Gw2.dat -- ArenaNet only
/// can derive it without reading an auxiliary header when extraBytes == 0), so that column reads 0 almost everywhere. When an
/// index DB is loaded it knows the real decompressed size, so hand it in here.
/// Return false to fall back to the MFT field. Also drives that column's sorting.
using SizeProvider = std::function<bool(uint32_t base_id, uint64_t& uncompressed_size)>;
void set_size_provider(HWND listview, SizeProvider provider);

/// Forward WM_NOTIFY messages here from the parent window when
/// notify->hwndFrom is this listview's HWND.
LRESULT handle_notify(HWND listview, NMHDR* notify);

} // namespace castlemist::mft

#endif // GW2_MFT_LISTVIEW_H
