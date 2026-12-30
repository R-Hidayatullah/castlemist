/// @file
/// @brief cntc PackContent datastore: summary, objects and referenced assets.

#include "internal.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

#include "castlemist/core/bytes.h"

#include <unordered_set>
#include "castlemist/core/content_pack.h"
#include "castlemist/core/npc_data.h"
#include "castlemist/extract/explorer.h"
#include "castlemist/core/packfile.h"

namespace castlemist::extract {

ExplorerData load_explorer_catalog(const std::string& path, const std::atomic<bool>& cancel) {
    Gw2Dat dat;
    load_dat_file(dat,path);
    ExplorerData data;
    data.catalog = core::read_explorer_catalog([&](uint32_t file) {
        return cancel ? std::vector<uint8_t>{} : load_modl_bytes_by_fileid(dat,file);
    });
    if (cancel) return {};
    // Read each relevant English STRS page once, including on installations
    // without an API import or a separate names database.
    npc::TextManifest manifest;
    try { manifest = npc::read_manifest(load_modl_bytes_by_fileid(dat,110865)); }
    catch (const std::runtime_error&) { return data; }
    if (!manifest.span) return data;
    std::vector<uint32_t> ids;
    for (const auto& item : data.catalog.items)
        if (item.name_text_id) ids.push_back(item.name_text_id);
    std::sort(ids.begin(),ids.end());
    std::vector<npc::TextRecord> page;
    uint32_t last = 0;
    for (auto id : ids) {
        if (cancel) return {};
        const auto file = manifest.file_for(id,0);
        if (!file) continue;
        if (file!=last) {
            last = file;
            page.clear();
            try { page = npc::read_raw_strings(load_modl_bytes_by_fileid(dat,file),manifest.span); }
            catch (const std::runtime_error&) { continue; }
        }
        auto slot = id%manifest.span;
        if (slot>=page.size()) continue;
        const auto& text = page[slot].text;
        if (!text.empty() && text.front()!=L'<')
            data.names.try_emplace(id,npc::singular_name(text));
    }
    return data;
}

// ---- cntc (content datastore) ---------------------------------------------
// A "cntc" packfile (PF v5, 64-bit ptrs, single chunk "Main" = PackContent) is GW2's
// content database: content type/namespace definitions, an index, fixup tables, a
// string table of content codenames, and a big content-data blob. It's not a viewable
// asset, so we parse the header into a readable summary + a sample of the codenames.
std::wstring parse_cntc_summary(const std::vector<uint8_t>& d) {
    if (d.size() < 12 || d[0] != 'P' || d[1] != 'F' || std::memcmp(d.data() + 8, "cntc", 4) != 0) return {};
    core::PackfileReader reader;
    size_t base = 0;
    if (!core::open_chunk(d, "Main", reader, base) || reader.pointer_size() != 8) return {};
    size_t end = 0;
    for (const auto& c : core::chunks(d)) if (c.root == base) { end = c.end; break; }
    if (base > end || end - base < 136) return {};
    auto rd32 = [&](size_t p) -> uint32_t { return reader.u32(p); };
    auto rd64 = [&](size_t p) -> int64_t { return reader.bytes().i64(p); };
    // Each array_ptr = {u32 count, i64 self-relative ptr} (12 bytes); ptr from its own position.
    auto arr = [&](int idx, size_t& dataOff) -> uint32_t {
        size_t p = base + 4 + (size_t)idx * 12;   // skip flags(4)
        uint32_t c = rd32(p);
        int64_t rel = rd64(p + 4);
        dataOff = (size_t)((p + 4) + rel);
        return c;
    };
    static const wchar_t* kNames[11] = {
        L"content types", L"namespaces", L"file references", L"index entries", L"local fixups",
        L"external fixups", L"file-index fixups", L"string-index fixups", L"tracked references",
        L"strings (codenames)", L"content data bytes" };
    size_t off[11]; uint32_t cnt[11];
    for (int i = 0; i < 11; ++i) cnt[i] = arr(i, off[i]);

    if (cnt[1] && (off[1] > d.size() || cnt[1] > (d.size() - off[1]) / 16)) return {};
    if (cnt[9] && (off[9] > d.size() || cnt[9] > (d.size() - off[9]) / 8)) return {};
    std::wstring s = L"GW2 content datastore (cntc / PackContent)\r\n";
    s += L"An internal content database -- not a viewable/playable asset.\r\n\r\n";
    wchar_t line[128];
    for (int i = 0; i < 11; ++i) { swprintf(line, 128, L"  %-22ls %u\r\n", kNames[i], cnt[i]); s += line; }

    // Namespace names (present in master-manifest cntc files): wchar_ptr + domain + parentIndex (16 B).
    if (cnt[1] > 0) {
        s += L"\r\nNamespaces:\r\n";
        uint32_t nn = cnt[1] < 60 ? cnt[1] : 60;
        for (uint32_t i = 0; i < nn; ++i) {
            size_t ep = off[1] + (size_t)i * 16;
            int64_t rel = rd64(ep);
            size_t sp = (size_t)(ep + rel);
            std::wstring name;
            for (size_t q = sp; q <= d.size() - 2 && name.size() < 120; q += 2) {
                wchar_t ch = (wchar_t)(d[q] | (d[q + 1] << 8)); if (!ch) break; name += ch;
            }
            if (rel == 0) name = L"(root)";
            s += L"  " + name + L"\r\n";
        }
    }

    // Sample of the content codename string table.
    if (cnt[9] > 0) {
        s += L"\r\nContent codenames (first 60 of "; s += std::to_wstring(cnt[9]); s += L"):\r\n";
        uint32_t ns = cnt[9] < 60 ? cnt[9] : 60;
        for (uint32_t i = 0; i < ns; ++i) {
            size_t ep = off[9] + (size_t)i * 8;
            int64_t rel = rd64(ep);
            if (rel == 0) continue;
            size_t sp = (size_t)(ep + rel);
            std::wstring name;
            for (size_t q = sp; q <= d.size() - 2 && name.size() < 120; q += 2) {
                wchar_t ch = (wchar_t)(d[q] | (d[q + 1] << 8)); if (!ch) break; name += ch;
            }
            s += L"  " + name + L"\r\n";
        }
    }
    return s;
}

std::vector<ContentObject> parse_cntc_objects(const std::vector<uint8_t>& d, size_t cap,
                                              const std::vector<uint32_t>& files) {
    auto pack = core::read_content_pack(d, true);
    const auto& table = pack.files.empty() ? files : pack.files;
    std::vector<ContentObject> out;
    for (auto& rec : pack.records) {
        if (out.size() >= cap) break;
        ContentObject obj;
        obj.type = rec.type;
        obj.id = rec.uid;
        obj.data_id = rec.data_id;
        obj.name_text_id = rec.name_text_id;
        auto resolve = [&](uint32_t i) { return i < table.size() ? table[i] : 0u; };
        if (rec.icon_index) obj.icon_file_id = resolve(*rec.icon_index);
        if (rec.model_index) obj.model_file_id = resolve(*rec.model_index);
        if (rec.sound_index) obj.sound_file_id = resolve(*rec.sound_index);
        std::unordered_set<uint32_t> seen;
        for (uint32_t i : rec.additional_model_indices) {
            auto file = resolve(i);
            if (file && file != obj.model_file_id && seen.insert(file).second)
                obj.additional_model_file_ids.push_back(file);
        }
        seen.clear();
        for (uint32_t i : rec.file_indices)
            if (auto file = resolve(i); file && seen.insert(file).second)
                obj.assets.push_back(file);
        for (auto& str : rec.strings) {
            if (obj.name.empty() && is_content_slug(str)) obj.name = std::move(str);
            else if (obj.labels.size() < 12) obj.labels.push_back(std::move(str));
        }
        out.push_back(std::move(obj));
    }
    std::sort(out.begin(), out.end(), [](const ContentObject& a, const ContentObject& b) {
        return a.type != b.type ? a.type < b.type : a.id < b.id;
    });
    return out;
}

void fill_content_preview(ExtractedEntry& result, const std::string& dat_path) {
    auto files = core::content_files(result.decompressed);
    if (files.empty() && !dat_path.empty()) {
        try {
            Gw2Dat dat;
            load_dat_file(dat, dat_path);
            files = core::content_files(load_modl_bytes_by_fileid(dat, core::content_root_file_id));
        } catch (const std::exception&) {
            // A loose pack can still show its object names and ids.
        }
    }
    result.content_objects = parse_cntc_objects(result.decompressed, 100000, files);
    std::unordered_set<uint32_t> seen;
    for (const auto& obj : result.content_objects)
        for (uint32_t fid : obj.assets)
            if (seen.insert(fid).second) result.content_asset_ids.push_back(fid);
    result.kind = result.content_objects.empty() ? PreviewKind::Text : PreviewKind::Content;
    result.text_preview = parse_cntc_summary(result.decompressed);
    result.text_preview += L"\r\n" + std::to_wstring(result.content_objects.size()) + L" objects, " +
                           std::to_wstring(seen.size()) + L" distinct assets.\r\n";
    if (files.empty()) result.text_preview += L"Open the archive to resolve shared asset references.\r\n";
    else result.text_preview += L"Select a type, an entry and an asset to preview.";
}

// Lightweight type peek for an entry addressed by fileId: decompress its header and
// classify by magic/container. Used to characterize cntc asset references.
std::string classify_fileid(Gw2Dat& dat, uint32_t fileId) {
    std::vector<uint8_t> b = load_modl_bytes_by_fileid(dat, fileId); // generic decompress
    if (b.size() < 12) return "";
    if (b[0] == 'P' && b[1] == 'F') {
        char c[5] = {0}; std::memcpy(c, b.data() + 8, 4);
        std::string cs(c);
        if (castlemist::core::has_chunk(b, "GEOM")) return "model";
        if (cs == "ASND" || cs == "ABNK" || cs == "AMSP") return "audio";
        if (cs == "PIMG") return "image atlas";
        return "packfile " + cs;
    }
    static const char* atex[] = {"ATEX", "ATTX", "ATEC", "ATEP", "ATEU", "ATET", "CTEX"};
    for (const char* m : atex) if (std::memcmp(b.data(), m, 4) == 0) return "texture";
    if (b[0] == 'D' && b[1] == 'D' && b[2] == 'S') return "texture";
    if (std::memcmp(b.data(), "strs", 4) == 0) return "strings";
    return "other";
}

} // namespace castlemist::extract

// ---- public API (declared in castlemist/extract/entry_extractor.h) ----

using namespace castlemist::extract;

// True for an ArenaNet content IDENTIFIER slug: two short base64-ish groups joined
// by a dot, e.g. "vl8Av.4gynM" / "sEhjD.9j1Ju". Measured over a live cntc's string
// table, 20316 of 21997 entries have this shape and the remaining 1681 are readable
// English labels ("Damage Multiplier", "Within Range"), so shape cleanly separates
// "which string is this object's id" from "which strings describe it".
bool is_content_slug(const std::string& s) {
    size_t dot = s.find('.');
    if (dot == std::string::npos || dot < 3 || dot > 8) return false;
    if (s.size() - dot - 1 < 3 || s.size() - dot - 1 > 8) return false;
    if (s.find(' ') != std::string::npos) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == dot) continue;
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '+' || c == '/' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

const char* content_type_name(uint32_t type) {
    return castlemist::core::content_fields(type).label;
}
