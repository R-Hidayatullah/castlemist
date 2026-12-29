/// @file
/// @brief Shared index and export detection. Format reference: gw2rustbrowser/filetype.rs.
#include "castlemist/core/asset_type.h"
#include "castlemist/core/bitmap_glyphs.h"
#include "castlemist/core/bytes.h"
#include "castlemist/core/web_asset.h"
#include "castlemist/native/gw2_atex_inflate.hpp"
#include "castlemist/native/gw2_audio.hpp"
#include "castlemist/native/packfile_wire.hpp"

#include <algorithm>
#include <windows.h>

namespace castlemist::core {
namespace {

std::string_view text_type(std::span<const uint8_t> data) {
    // A prefix ending mid-character is valid evidence only if the rest of
    // that character is still in the file.
    size_t n = std::min<size_t>(4096, data.size());
    while (n < data.size() && n > 0 && (data[n] & 0xc0) == 0x80) --n;
    if (!n) return "binary";
    for (uint8_t c : data.first(n))
        if ((c < 32 && (c < 9 || c > 13)) || c == 127) return "binary";
    const char* p = reinterpret_cast<const char*>(data.data());
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, int(n), nullptr, 0)) return "binary";

    std::string_view s(p, n);
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    auto trim = [](std::string_view v) { return v.substr(std::min(v.size(), v.find_first_not_of(" \r\n\t"))); };
    s = trim(s);
    if (s.starts_with("<?php")) return "php";
    if (s.starts_with("<svg") || (s.starts_with("<?xml") && s.find("<svg") != s.npos)) return "svg";
    if (s.starts_with("<?xml")) return "xml";
    if (s.starts_with("<")) {
        std::string head(s.substr(0, 512));
        for (char& c : head) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (head.find("<!doctype html") != s.npos || head.find("<html") != s.npos ||
            head.starts_with("<div") || head.starts_with("<script") || head.starts_with("<body"))
            return "html";
    }
    if (s.starts_with("{") || s.starts_with("[")) {
        auto rest = trim(s.substr(1));
        if (rest.starts_with("\"") || rest.starts_with("}") ||
            (s.front() == '[' && rest.find_first_of("[]{-0123456789") == 0)) return "json";
    }
    while (s.starts_with("/*")) {
        auto end = s.find("*/", 2);
        if (end == s.npos) break;
        s = trim(s.substr(end + 2));
    }
    if (s.starts_with("package") && s.find("import flash.") != s.npos) return "actionscript";
    if (s.starts_with("#!")) {
        auto line = s.substr(0, s.find('\n'));
        if (line.find("node") != s.npos) return "js";
        if (line.find("python") != s.npos) return "python";
        return "shell";
    }
    for (auto tag : {"YUI.", "YUI(", "var ", "let ", "const ", "function ", "!function",
                     "(function", "require(", "module.exports", "console.", "'use strict'", "\"use strict\""})
        if (s.starts_with(tag)) return "js";
    const auto brace = s.find_first_of("{};");
    if (brace != s.npos && s[brace] == '{') {
        auto body = trim(s.substr(brace + 1));
        auto end = body.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-");
        if (end && end != s.npos && trim(body.substr(end)).starts_with(":")) return "css";
    }
    if (s.find("function(") != s.npos || s.find("function (") != s.npos || s.find("=>") != s.npos)
        return "js";
    return "text";
}

} // namespace

std::string_view asset_type(std::span<const uint8_t> data) {
    Bytes b(data.data(), data.size());
    if (b.empty()) return "empty";
    if (b.has(0, 12) && b.match(0, "PF", 2)) return "packfile";
    if (gw2atex::is_magic(b.data(), b.size())) return "texture";
    if (b.magic("DDS ")) return "dds";
    if (b.magic("strs")) return "strs";
    if (b.magic("asnd")) return "asnd";
    if (b.magic("ARAP")) return "arap";
    if (b.magic("RIFF")) {
        if (b.match(8, "WEBP", 4)) return "webp";
        if (b.match(8, "WAVE", 4)) return "wav";
        return "riff";
    }
    if (b.magic("\x89PNG")) return "png";
    if (b.match(0, "\xff\xd8\xff", 3)) return "jpeg";
    if (b.match(0, "GIF87a", 6) || b.match(0, "GIF89a", 6)) return "gif";
    if (b.match(0, "BM", 2) && b.has(0, 14) && b.u32(10) >= 14 && b.u32(10) < b.size()) return "bmp";
    if (b.match(0, "MZ", 2)) {
        const size_t pe = b.u32(60);
        if (pe >= 64 && b.has(pe, 24) && b.match(pe, "PE\0\0", 4))
            return (b.u16(pe + 22) & 0x2000) ? "dll" : "exe";
    }
    if (b.has(0, 4) && b.match(0, "KB2", 3)) return "bink2";
    if (b.has(0, 4) && b.match(0, "BIK", 3)) return "bink";
    if (b.magic("OggS")) return "ogg";
    if (b.magic("fLaC")) return "flac";
    if (b.match(0, "ID3", 3) || audio::detail::isMp3Frame(b.data(), b.size(), 0)) return "mp3";
    if (auto type = inspect_web_asset(data)) return type;
    if (inspect_glyphs(data)) return "glyphs";
    return text_type(data);
}

std::string asset_extension(std::span<const uint8_t> data) {
    const auto type = asset_type(data);
    if (type == "texture" || type == "packfile") {
        const auto bytes = data.subspan(type == "texture" ? 0 : 8, 4);
        std::string tag(bytes.begin(), bytes.end());
        if (type == "packfile") {
            if (tag == "ARMF" && pfwire::is_single_payload_chunk(data, 0x5453464d)) return "mfst";
            if (tag == "txtv") return "txtvoice";
            constexpr std::string_view known[] = {
                "ARMF","txtm","txtV","ASND","ABNK","ABIX","AMSP","MODL","bone","STAR","cmaC",
                "DEPS","eula","cntc","prlt","hvkC","mapc","area","mpsd","mMet","PIMG","AMAT",
                "cmpc","CINP","CSCN","anic","emoc","CDHS","locl","AFNT"
            };
            if (std::find(std::begin(known), std::end(known), tag) == std::end(known)) return "pf";
        }
        for (char& c : tag) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        return tag;
    }
    if (type == "bink2") return "bk2";
    if (type == "bink") return "bik";
    if (type == "jpeg") return "jpg";
    if (type == "icu") return "dat";
    if (type == "text" || type == "shell" || type == "python" || type == "actionscript") return "txt";
    if (type == "empty" || type == "binary" || type == "v8" || type == "exe" || type == "dll") return "bin";
    return std::string(type);
}

} // namespace castlemist::core
