#include "castlemist/extract/terrain.h"
#include "castlemist/core/asset_type.h"
#include "castlemist/core/packfile.h"
#include "castlemist/ui/info_panel.h"
#include "castlemist/render/model_renderer.h"

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <string>

#include "castlemist/native/gw2model.hpp" // castlemist::model::describeFvf
#include "castlemist/db/index_db.h"   // pre-computed sizes/type from the gw2index SQLite

namespace castlemist::info {

namespace {

struct State {
    std::wstring dat_info;
};

State* get_state(HWND panel) { return reinterpret_cast<State*>(GetWindowLongPtrW(panel, GWLP_USERDATA)); }

void set_panel_text(HWND panel, const std::wstring& entry_info, const std::wstring& texture = {}) {
    State* state = get_state(panel);
    if (state == nullptr) {
        return;
    }
    std::wstring combined = texture + state->dat_info;
    if (!entry_info.empty()) {
        combined += L"\r\n";
        combined += entry_info;
    }
    SetWindowTextW(panel, combined.c_str());
}

std::wstring texture_summary(uint32_t base_id, const std::string& magic) {
    const auto t = castlemist::db::lookup_texture(base_id);
    if (!t.found)
        return L"=== Texture metadata ===\r\nRun File > Build Index DB to add mip levels.\r\n\r\n";

    std::wstring text = L"=== Texture metadata ===\r\n";
    text.append(magic.begin(), magic.end());
    text += L"  /  ";
    text.append(t.fourcc.begin(), t.fourcc.end());
    if (t.format_id >= 0) text += L"  (format ID " + std::to_wstring(t.format_id) + L")";
    text += L"\r\n" + std::to_wstring(t.width) + L" x " + std::to_wstring(t.height)
          + L"  |  " + std::to_wstring(t.mip_count) + (t.mip_count == 1 ? L" mip level" : L" mip levels");
    text += L"\r\nSurface: " + std::to_wstring(t.surface_bytes) + L" bytes\r\n";
    text += t.complete ? L"Decode: complete\r\n" : L"Decode: incomplete\r\n";
    if (!t.error.empty()) {
        text.append(t.error.begin(), t.error.end());
        text += L"\r\n";
    }
    if (!t.mips.empty()) {
        text += L"\r\nMip   Dimensions  Flags     Bytes\r\n";
        for (const auto& mip : t.mips) {
            wchar_t row[96];
            swprintf(row, 96, L"%3d  %5dx%-5d 0x%03X %9lld\r\n", mip.level, mip.width,
                     mip.height, static_cast<unsigned>(mip.flags), mip.surface_bytes);
            text += row;
        }
    }
    return text + L"\r\n";
}

const wchar_t* dxgi_format_name(uint32_t format) {
    switch (format) {
    case 71: return L"BC1_UNORM (DXT1)";
    case 74: return L"BC2_UNORM (DXT2/3)";
    case 77: return L"BC3_UNORM (DXT4/5)";
    case 80: return L"BC4_UNORM (ATI1)";
    case 83: return L"BC5_UNORM (ATI2/3Dc)";
    case 95: return L"BC6H_UF16 (HDR)";
    case 98: return L"BC7_UNORM";
    case 28: return L"R8G8B8A8_UNORM (decoded RGBA)";
    default: return L"Unknown";
    }
}

// Channel layout (RGB / RGBA / RG / R / ...) inferred from the DXGI format.
const wchar_t* channel_layout(uint32_t format) {
    switch (format) {
    case 71: return L"RGB (BC1, 4 bpp, optional 1-bit alpha)";
    case 74: return L"RGBA (BC2, explicit alpha)";
    case 77: return L"RGBA (BC3, interpolated alpha)";
    case 80: return L"R (BC4, single channel)";
    case 83: return L"RG (BC5, two channel -- normal map)";
    case 95: return L"RGB (BC6H, HDR float)";
    case 98: return L"RGBA (BC7)";
    case 28: return L"RGBA (8-bit per channel)";
    default: return L"Unknown";
    }
}

// Whether the preview pixels are native block-compressed (GPU-decoded) or a
// fully decoded RGBA8888 surface.
bool is_block_compressed(uint32_t format) { return format != 28; }

void append_image_info(std::wstring& text, const ExtractedEntry& entry) {
    if(entry.pimg) {
        text+=L"\r\n--- PIMG / PGTB v3 ---\r\nIndependent tiles, streamed at viewport resolution.\r\n";
        text+=L"RGB and individual channels show stored data. Composite treats A as opacity.\r\n";
        wchar_t flags[32]{}; swprintf(flags,32,L"0x%08X",entry.pimg->flags);
        text+=L"Table flags: "; text+=flags; text+=L"\r\n";
        text+=L"Select a layer/page list in the preview toolbar.\r\n";
        for(const auto& v:entry.pimg->views) {
            size_t solids=0, absent=0;
            for(const auto& pg:v.pages) {
                if(pg.is_solid()) ++solids;
                else if(!pg.fileId) ++absent;
            }
            text+=L"\r\n"+std::wstring(v.label.begin(),v.label.end())+L"\r\n";
            text+=L"Stored dimensions: "+std::to_wstring(v.width())+L" x "+std::to_wstring(v.height())+L"\r\n";
            text+=L"Page size: "+std::to_wstring(v.tileW)+L" x "+std::to_wstring(v.tileH)+L"\r\n";
            text+=L"Pages: "+std::to_wstring(v.pages.size())+L" ("+std::to_wstring(solids)+L" solid, "+std::to_wstring(absent)+L" no reference)\r\n";
            auto format=[&](const wchar_t* name,uint32_t f) {
                wchar_t fmt[5]{}; for(int i=0;i<4;++i) {
                    uint32_t c=(f>>(8*i))&255; fmt[i]=(c>=32 && c<=126)?wchar_t(c):L'.';
                }
                text+=name; text+=fmt; text+=L"\r\n";
            };
            format(L"Raw format: ",v.rawFormat);
            format(L"Stripped format: ",v.strippedFormat);
            format(L"Disk format: ",v.diskFormat);
        }
        return;
    }
    std::wstring format_label;
    if (!entry.preview_format_label.empty()) {
        format_label.assign(entry.preview_format_label.begin(), entry.preview_format_label.end());
    } else {
        format_label = dxgi_format_name(entry.preview_dxgi_format);
    }

    uint32_t bytes = static_cast<uint32_t>(entry.preview_pixels.size());
    wchar_t buf[512];
    swprintf(buf, 512,
             L"\r\n--- Image ---\r\n"
             L"Image type: 2D texture\r\n"
             L"Dimensions: %u x %u\r\n"
             L"Source format: %ls\r\n"
             L"DXGI format: %ls\r\n"
             L"Pixel layout: %ls\r\n"
             L"Data type: %ls\r\n"
             L"Preview payload: %u bytes\r\n",
             entry.preview_width, entry.preview_height, format_label.c_str(),
             dxgi_format_name(entry.preview_dxgi_format), channel_layout(entry.preview_dxgi_format),
             is_block_compressed(entry.preview_dxgi_format) ? L"block-compressed (GPU-decoded)"
                                                            : L"uncompressed RGBA8888",
             bytes);
    text += buf;
    if (entry.preview_dxgi_format == 28 && entry.preview_pixels.size() >= 4 &&
        static_cast<uint64_t>(entry.preview_pitch) == uint64_t(entry.preview_width) * 4 &&
        uint64_t(entry.preview_pitch) * entry.preview_height == entry.preview_pixels.size()) {
        unsigned lo = 255, hi = 0;
        size_t transparent = 0;
        for (size_t i = 3; i < entry.preview_pixels.size(); i += 4) {
            const unsigned a = entry.preview_pixels[i];
            if (a < lo) lo = a;
            if (a > hi) hi = a;
            if (a == 0) ++transparent;
        }
        swprintf(buf, 512, L"Alpha range: %u to %u / 255\r\nFully transparent: %zu of %zu pixels\r\n",
                 lo, hi, transparent, entry.preview_pixels.size() / 4);
        text += buf;
    }
}

void append_model_info(std::wstring& text, const ExtractedEntry& entry) {
    if (!entry.model) {
        text += L"\r\n--- Model ---\r\n"
                L"Detected a .modl packfile, but no struct template is loaded.\r\n"
                L"Use File -> Load Struct JSON... (gw2_packfile.json) to preview it.\r\n";
        return;
    }
    const ModelPreview& m = *entry.model;

    wchar_t buf[512];
    swprintf(buf, 512,
             L"\r\n--- Model ---\r\n"
             L"Meshes/submeshes: %zu\r\n"
             L"Materials: %zu\r\n"
             L"Textures decoded: %zu\r\n"
             L"Total vertices: %u\r\n"
             L"Total triangles: %u\r\n"
             L"Bounding radius: %.2f\r\n",
             m.meshes.size(), m.materials.size(), m.textures.size(), m.totalVerts, m.totalTris, m.radius);
    text += buf;

    // Skeleton (bind pose) + embedded-animation summary.
    text += L"\r\n--- Skeleton / Animation ---\r\n";
    if (!m.joints.empty()) {
        std::wstring stypew(m.skeletonType.begin(), m.skeletonType.end());
        swprintf(buf, 512, L"Skeleton: %zu bones  (SKEL v%d, %ls)\r\n", m.joints.size(), m.skeletonVersion,
                 stypew.c_str());
        text += buf;
        // A few root/leading bone names for orientation.
        int shown = 0;
        for (const ModelJoint& j : m.joints) {
            if (j.name.empty()) continue;
            std::wstring nw(j.name.begin(), j.name.end());
            swprintf(buf, 512, L"    [%d] parent=%d  %ls\r\n", shown, j.parent, nw.c_str());
            text += buf;
            if (++shown >= 8) break;
        }
        if (m.joints.size() > 8) text += L"    ...\r\n";
    } else if (m.externalSkeletonRef != 0) {
        swprintf(buf, 512, L"Skeleton: external rig (fileId %u) -- not embedded in this .modl\r\n",
                 m.externalSkeletonRef);
        text += buf;
    } else {
        text += L"Skeleton: none (static model)\r\n";
    }
    if (m.soundScript) {
        text += L"Sound script " + std::to_wstring(m.soundScript) + L"  (" +
                std::to_wstring(m.soundFiles.size()) + L" linked cues)\r\n";
        text += m.soundFiles.empty() ? L"    No available samples resolved from this script.\r\n"
                                     : L"    Select a Loop file ID to repeat it independently of the animation.\r\n";
    } else text += L"No linked model sound script.\r\n";
    if (!m.soundVariants.empty()) {
        size_t clips = 0, cues = 0;
        for (const auto& track : m.soundTracks) {
            if (!track.events.empty()) ++clips;
            cues += track.events.size();
        }
        text += L"Anim sound: " + std::to_wstring(cues) + L" timed cues in " +
                std::to_wstring(clips) + L" clips marked [S].\r\n";
    }
    if (m.hasAnimation) {
        std::wstring atypew(m.animationType.begin(), m.animationType.end());
        if (m.animationVersion >= 0)
            swprintf(buf, 512, L"Animation: %zu clip(s) decoded  (v%d, %ls)\r\n", m.animClips.size(),
                     m.animationVersion, atypew.empty() ? L"unsupported layout" : atypew.c_str());
        else
            swprintf(buf, 512, L"Animation: %zu clip(s) from the external rig\r\n", m.animClips.size());
        text += buf;
        int shown = 0;
        for (const castlemist::granny::Anim& c : m.animClips) {
            std::wstring nw(c.name.begin(), c.name.end());
            swprintf(buf, 512, L"    \"%ls\"  %.3fs, %zu tracks\r\n", nw.c_str(), c.duration, c.tracks.size());
            text += buf;
            if (++shown >= 8) break;
        }
        if (m.animClips.size() > 8) text += L"    ...\r\n";
        text += L"    Use Emotes for matching clips, or select a clip and press Play.\r\n";
    } else {
        text += L"Animation: none embedded\r\n";
    }

    // Per-mesh: FVF breakdown with per-component sizes + stride.
    for (size_t i = 0; i < m.meshes.size(); ++i) {
        const ModelMeshCPU& mesh = m.meshes[i];
        int stride = 0;
        std::vector<std::string> comps = castlemist::model::describeFvf(mesh.fvf, &stride);
        swprintf(buf, 512,
                 L"\r\n  Mesh #%zu  material=%u  verts=%u  tris=%zu\r\n"
                 L"    FVF 0x%08X  stride=%dB  (%zu components):\r\n",
                 i, mesh.materialIndex, mesh.vertexCount, mesh.indices.size() / 3, mesh.fvf, stride, comps.size());
        text += buf;
        for (const std::string& c : comps) {
            text += L"      - ";
            text.append(c.begin(), c.end());
            text += L"\r\n";
        }
    }

    // Textures used, with size + role.
    if (!m.textures.empty()) {
        text += L"\r\n  Textures:\r\n";
        for (const ModelTextureCPU& t : m.textures) {
            std::wstring fmtw(t.fmt.begin(), t.fmt.end());
            swprintf(buf, 512, L"    fileId %u: %d x %d  %ls  [%ls]\r\n", t.fileId, t.width, t.height, fmtw.c_str(),
                     t.isNormal ? L"normal" : L"diffuse");
            text += buf;
        }
    }
}

} // namespace

HWND create(HWND parent, HINSTANCE instance, int control_id) {
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0,
                                 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(control_id)), instance,
                                 nullptr);
    if (edit != nullptr) {
        static HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                         FIXED_PITCH | FF_MODERN, L"Consolas");
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SendMessageW(edit, EM_SETLIMITTEXT, 0, 0); // lift the default edit-control text cap
        SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new State()));
    }
    return edit;
}

void show_dat_info(HWND panel, const Gw2Dat& data_gw2) {
    State* state = get_state(panel);
    if (state == nullptr) {
        return;
    }

    wchar_t buf[2048];
    swprintf(buf, 2048,
             L"=== Archive ===\r\n"
             L"File: %hs\r\n"
             L"Size: %llu bytes\r\n"
             L"Version: %u\r\n"
             L"Header size: %u bytes\r\n"
             L"Allocation block size: %u bytes\r\n"
             L"MFT offset: 0x%llX\r\n"
             L"MFT size: %u bytes\r\n"
             L"MFT entries: %zu\r\n"
             L"Assets (base ids): %zu\r\n"
             L"File ids: %zu\r\n",
             data_gw2.file_info.file_path.c_str(), static_cast<unsigned long long>(data_gw2.file_info.file_size),
             static_cast<unsigned>(data_gw2.dat_header.version), data_gw2.dat_header.header_size,
             data_gw2.dat_header.chunk_size, static_cast<unsigned long long>(data_gw2.dat_header.mft_offset),
             data_gw2.dat_header.mft_size, data_gw2.mft_data_list.size(), data_gw2.mft_base_id_data_list.size(),
             data_gw2.mft_file_id_data_list.size());

    state->dat_info = buf;
    set_panel_text(panel, L"");
}

void show_entry_info(HWND panel, const Gw2Dat& data_gw2, uint32_t mft_index, const ExtractedEntry& entry) {
    if (mft_index >= data_gw2.mft_data_list.size()) {
        return;
    }
    const MftData& mft = data_gw2.mft_data_list[mft_index];

    const wchar_t* kind_name = L"Binary";
    switch (entry.kind) {
    case PreviewKind::Image: kind_name = L"Image"; break;
    case PreviewKind::Model: kind_name = L"Model"; break;
    case PreviewKind::Map: kind_name = L"Map (mapc/area)"; break;
    case PreviewKind::Text: kind_name = L"Text"; break;
    case PreviewKind::Strs: kind_name = L"String table (strs)"; break;
    case PreviewKind::Audio: kind_name = L"Audio"; break;
    case PreviewKind::Content:
        kind_name = core::is_packfile(entry.decompressed, "prlt") ?
                    L"Portal manifest (prlt / mfst)" : L"Content datastore (cntc)";
        break;
    case PreviewKind::Manifest: kind_name = L"Asset manifest (ARMF / MFST)"; break;
    case PreviewKind::Video: kind_name = L"Video (Bink)"; break;
    case PreviewKind::Cinematic: kind_name = L"Cinematic (CINP)"; break;
    default: break;
    }

    wchar_t buf[1024];
    int written = swprintf(buf, 1024,
                            L"\r\n=== Selected Entry ===\r\n"
                            L"Base ID: %u\r\n"
                            L"MFT index: %u\r\n"
                            L"Detected type: %ls\r\n"
                            L"Offset: 0x%llX\r\n"
                            L"Stored size: %u bytes\r\n"
                            L"Extra header bytes: %u\r\n"
                            L"Entry flag: %u\r\n"
                            L"Counter: %u\r\n"
                            L"CRC32C: 0x%08X\r\n"
                            L"Compressed (before) bytes: %zu\r\n"
                            L"Decompressed (after) bytes: %zu\r\n",
                            mft_index + 1, mft_index, kind_name, static_cast<unsigned long long>(mft.offset), mft.size,
                            mft.compression_flag, mft.entry_flag, mft.counter, mft.crc, entry.compressed.size(),
                            entry.decompressed.size());

    std::wstring text(buf, static_cast<size_t>(written > 0 ? written : 0));
    // Local.dat slots have no relation to the same slot number in Gw2.dat.
    if (entry.kind == PreviewKind::Manifest) {
        set_panel_text(panel, text + L"\r\n" + entry.text_preview);
        return;
    }
    if (entry.kind == PreviewKind::Map && entry.map) {
        const auto& map=*entry.map;
        text += L"\r\n--- Map preview diagnostics ---\r\n";
        if (!map.deferredNativeModels) {
            const auto zones = std::count_if(map.nativePlacements.begin(),map.nativePlacements.end(),
                [](const auto& p){return p.instance.layer == render::LAYER_ZONE;});
            const auto props = render::scene_layer_count(render::LAYER_PROP);
            text += L"Props uploaded: " + std::to_wstring(props) +
                    L"/" + std::to_wstring(map.totalProps) + L"\r\n";
            text += L"Zone foliage and objects uploaded: " +
                    std::to_wstring(render::scene_layer_count(render::LAYER_ZONE)) +
                    L"/" + std::to_wstring(zones) + L"\r\n";
            if (props < map.totalProps)
                text += L"Only static meshes are uploaded. Some props are effects.\r\n";
        }
        text += L"Terrain CPU: " + std::wstring(map.terrain ? L"built" : L"missing") + L"\r\n";
        text += L"Terrain GPU: " + std::wstring(render::terrain_uploaded() ? L"uploaded" : L"missing") + L"\r\n";
        if (map.terrain) {
            text += L"Terrain size: " + std::to_wstring(map.terrain->width-1) + L" x " +
                    std::to_wstring(map.terrain->height-1) + L" tiles\r\n";
            if (map.terrain->sourceChunkTiles)
                text += L"Source block size: " + std::to_wstring(map.terrain->sourceChunkTiles) +
                        L" tiles per side\r\n";
            text += L"GPU terrain patches: " + std::to_wstring(map.terrain->chunks.size()) + L"\r\n";
            const auto materialCount=std::count_if(map.terrain->chunks.begin(),map.terrain->chunks.end(),
                [](const auto& c){return c.material!=0;});
            text += L"Terrain material patches: " + std::to_wstring(materialCount) + L"/" +
                    std::to_wstring(map.terrain->chunks.size()) + L"\r\n";
        }
        text += L"Map shaders: native prop DXBC where available; terrain/fallback reconstructed.\r\n";
        text += L"Native map: progressive bgfx prop shaders; reconstructed ground. See viewport counters.\r\n";
        if (map.deferredNativeModels) text += L"Legacy prop extraction deferred (CASTLEMIST_NATIVE_MAP).\r\n";
        text += L"Fly path: " + std::wstring(render::fly_ready() ? L"available" : L"unavailable (Full fallback)") + L"\r\n";
        if (map.homesteadPreview && map.deferredNativeModels) {
            text += L"Homestead placements queued for native rendering: " +
                    std::to_wstring(map.homesteadDeclared) + L"\r\n";
        } else if (map.homesteadPreview) {
            text += L"Homestead: " + std::to_wstring(map.homesteadLoaded) + L"/" + std::to_wstring(map.homesteadDeclared) + L" CPU placements\r\n";
            text += L"Homestead GPU instances: " + std::to_wstring(render::scene_layer_count(render::LAYER_HOMESTEAD)) + L"\r\n";
        } else text += L"Homestead: no overlay loaded\r\n";
    }
    if (auto refs = db::api_references(mft_index + 1); !refs.empty())
        text += L"\r\n=== API references ===\r\n" + refs;
    if (auto refs = db::archive_references(mft_index + 1); !refs.empty())
        text += L"\r\n=== Archive names and hints ===\r\n" + refs;
    std::error_code ec;
    if (db::is_open() && std::filesystem::equivalent(data_gw2.file_info.file_path, db::dat_path(), ec)) {
        if (auto refs = db::manifest_references(mft_index + 1); !refs.empty())
            text += L"\r\n=== Asset manifests (MFST) ===\r\n" + refs;
    }

    if (entry.kind == PreviewKind::Text || entry.kind == PreviewKind::None) {
        const auto type = core::asset_type(entry.decompressed);
        if (type != "empty" && type != "binary")
            text += L"File type: " + std::wstring(type.begin(), type.end()) + L"\r\n";
    }
    if ((entry.is_image || entry.model) && !entry.text_preview.empty()) text += entry.text_preview;

    // Bink cinematic: the stream facts, straight from its header.
    if (entry.kind == PreviewKind::Video && entry.video.ok) {
        const VideoMeta& v = entry.video;
        wchar_t vb[512];
        std::wstring codec(v.codec.begin(), v.codec.end());
        swprintf(vb, 512,
                 L"\r\n--- Video ---\r\n"
                 L"Codec: %ls\r\n"
                 L"Resolution: %u x %u\r\n"
                 L"Frames: %u\r\n"
                 L"Frame rate: %.3f fps (%u/%u)\r\n"
                 L"Duration: %.2f s\r\n"
                 L"Audio tracks: %u\r\n"
                 L"Alpha plane: %ls\r\n",
                 codec.c_str(), v.width, v.height, v.frames,
                 v.fps_den ? static_cast<double>(v.fps_num) / v.fps_den : 0.0, v.fps_num, v.fps_den,
                 v.seconds, v.tracks, v.has_alpha ? L"yes" : L"no");
        text += vb;
    }

    // Pre-computed truth from the gw2index DB (baseId == mft_index + 1), when an
    // index is open: the DECOMPRESSED size and verified compression state are known
    // without decompressing anything, and they also cover entries whose preview
    // failed to build (where entry.decompressed is empty).
    std::wstring texture;
    if (castlemist::db::is_open()) {
        castlemist::db::EntryInfo ie = castlemist::db::lookup(mft_index + 1);
        if (ie.found) {
            if (ie.type == "texture") texture = texture_summary(mft_index + 1, ie.magic);
            wchar_t ib[512];
            std::wstring ty(ie.type.begin(), ie.type.end());
            std::wstring co(ie.container.begin(), ie.container.end());
            swprintf(ib, 512,
                     L"\r\n--- Index (gw2index DB) ---\r\n"
                     L"Indexed type: %ls%ls%ls\r\n"
                     L"On-disk size: %lld bytes\r\n"
                     L"Stripped (no CRC): %lld bytes\r\n"
                     L"Uncompressed size: %lld bytes\r\n"
                     L"Extra header bytes: %d, actually compressed: %ls\r\n",
                     ty.empty() ? L"?" : ty.c_str(),
                     co.empty() ? L"" : L" / ", co.c_str(),
                     ie.size, ie.size_stripped, ie.size_final,
                     ie.comp_flag, ie.actually_compressed ? L"yes" : L"no");
            text += ib;
            if (!ie.chunks.empty()) {
                text += L"Chunks: ";
                for (size_t i = 0; i < ie.chunks.size(); ++i) {
                    if (i) text += L", ";
                    text += std::wstring(ie.chunks[i].begin(), ie.chunks[i].end());
                }
                text += L"\r\n";
            }
            if (!ie.error.empty())
                text += L"Index error: " + std::wstring(ie.error.begin(), ie.error.end()) + L"\r\n";
        }
    }

    if (entry.kind == PreviewKind::Image) {
        append_image_info(text, entry);
    } else if (entry.kind == PreviewKind::Model) {
        append_model_info(text, entry);
    } else if (entry.kind == PreviewKind::Map) {
        text += L"\r\n--- Map scene ---\r\n";
        if (entry.map) {
            wchar_t mb[256];
            swprintf(mb, 256, L"Placed props: %u\r\nUnique models loaded: %u\r\nInstances loaded: %zu\r\n",
                     entry.map->totalProps, entry.map->loadedModels, entry.map->instances.size());
            text += mb;
            if (entry.map->homesteadPreview) {
                text += L"Homestead payloads omitted: " + std::to_wstring(entry.map->homesteadPayloads) +
                        L"\r\nHomestead rotations are provisional.\r\n";
            }
            if (const auto& t = entry.map->terrain) {
                swprintf(mb, 256, L"Terrain: %zu chunks, %u x %u tiles\r\n",
                         t->chunks.size(), t->width-1, t->height-1);
                text += mb;
                if (t->pimgFileId)
                    text += L"PIMG file ID: " + std::to_wstring(t->pimgFileId) + L"\r\n";
            }
            text += L"Fly with WASD and Q/E. Drag to look, wheel to change speed.\r\n";
        } else {
            text += L"Map detected, but the scene could not be built (load the struct template).\r\n";
        }
    }

    if (texture.empty() && entry.kind == PreviewKind::Image && entry.decompressed.size() >= 4 &&
        (entry.decompressed[0] == 'A' || entry.decompressed[0] == 'C') && entry.decompressed[1] == 'T') {
        texture = L"=== Texture metadata ===\r\nOpen the matching index DB to see mip levels.\r\n\r\n";
    }
    set_panel_text(panel, text, texture);
}

} // namespace castlemist::info
