#include "castlemist/core/npc_data.h"
#include "castlemist/core/packfile.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace castlemist::npc {
namespace {
using core::PackfileReader;
struct Chunk {
    PackfileReader r;
    size_t root = 0, end = 0;
    uint16_t version = 0;
    Chunk(const std::vector<uint8_t>& b, const char* container, const char* name) {
        core::PackfileHeader h;
        if (!core::is_packfile(b, container) || !core::read_header(b, h)) return;
        for (const auto& c : core::chunks(b)) {
            if (std::memcmp(c.name, name, 4)) continue;
            if (c.size < 8 || c.offset + 8 > b.size() || c.size > b.size() - c.offset - 8) return;
            r = PackfileReader(b, h.pointer_size);
            root = c.root; end = c.offset + 8 + c.size; version = c.version;
            return;
        }
    }
    bool fits(size_t p, size_t n) const { return root && p >= root && p <= end && n <= end - p; }
    size_t ptr() const { return size_t(r.pointer_size()); }
    size_t ap() const { return r.array_ptr_size(); }
    // Array payload must be contained in the SAME chunk, not just the pack.
    bool array(size_t field, size_t stride, size_t& first, uint32_t& count, uint32_t cap = 2000000) const {
        if (!fits(field, ap()) || !stride) return false;
        count = r.u32(field); first = 0;
        if (!count) return true;
        if (count > cap || !r.sptr(field + 4)) return false;
        first = r.deref(field + 4);
        return first >= root && first <= end && count <= (end - first) / stride;
    }
    uint32_t file(size_t field) const {
        if (!fits(field, ptr()) || !fits(r.deref(field), 4)) return 0;
        return r.fileref(field);
    }
    std::wstring text(size_t field) const {
        std::wstring out;
        if (!fits(field, ptr())) return out;
        for (size_t p = r.deref(field); fits(p, 2) && out.size() < 32768; p += 2) {
            auto c = r.u16(p); if (!c) break; out.push_back(wchar_t(c));
        }
        return out;
    }
};
void require(bool ok, const char* error) { if (!ok) throw std::runtime_error(error); }
}
std::string guid_hex(const Guid& guid) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out; out.reserve(32);
    for (auto b : guid) { out.push_back(hex[b >> 4]); out.push_back(hex[b & 15]); }
    return out;
}
bool nonzero_guid(const Guid& guid) { return std::any_of(guid.begin(), guid.end(), [](uint8_t b){ return b != 0; }); }

Scene read_scene(const std::vector<uint8_t>& bytes) {
    Chunk c(bytes, "CINP", "CSCN");
    Scene out;
    if (!c.root || c.version < 34 || c.version > 36) return out;
    const size_t resource = c.root + 8 + c.ap();
    const size_t stride = c.version == 34 ? 32 : 40;
    size_t first; uint32_t count;
    require(c.array(resource + 4*c.ap(), stride, first, count, 65536), "Invalid CSCN speciesResource array");
    for (uint32_t i = 0; i < count; ++i) {
        size_t p = first + stride*i;
        SceneSpecies row;
        std::copy_n(bytes.data() + p, row.species.size(), row.species.begin());
        p += 16;
        if (c.version >= 35) { row.name_token = c.r.bytes().u64(p); p += 8; }
        row.model_token = c.r.bytes().u64(p);
        row.variant_token = c.r.bytes().u64(p + 8);
        out.species.push_back(row);
    }
    const size_t ts = 16 + c.ap();
    require(c.array(resource + 3*c.ap(), ts, first, count, 65536), "Invalid CSCN textResource array");
    for (uint32_t i = 0; i < count; ++i) {
        size_t p = first + ts*i;
        SceneText row{c.r.bytes().u64(p), c.r.u32(p + 8), c.r.u32(p + 12), {}};
        size_t entries; uint32_t n;
        require(c.array(p + 16, c.ptr()+1, entries, n, 64), "Invalid CSCN textEntry array");
        for (uint32_t k = 0; k < n; ++k) {
            size_t q = entries + k*(c.ptr()+1);
            auto text = c.text(q);
            if (!text.empty() && (row.inline_text.empty() || c.r.u8(q+c.ptr()) == 0)) row.inline_text = std::move(text);
        }
        out.text.push_back(std::move(row));
    }
    out.supported = true;
    return out;
}

uint32_t TextManifest::file_for(uint32_t text_id, size_t slot) const {
    if (!span || slot >= languages.size() || text_id/span >= languages[slot].size()) return 0;
    return languages[slot][text_id/span];
}
TextManifest read_manifest(const std::vector<uint8_t>& bytes) {
    Chunk c(bytes, "txtm", "txtm");
    require(c.root && c.version == 0 && c.fits(c.root, 4), "Unsupported txtm manifest");
    TextManifest out;
    out.span = c.r.u32(c.root);
    require(out.span && out.span <= 65536, "Invalid stringsPerFile");
    size_t first; uint32_t count;
    require(c.array(c.root + 4, c.ap(), first, count, 64) && count, "Invalid txtm language array");
    for (uint32_t i = 0; i < count; ++i) {
        size_t p; uint32_t n;
        require(c.array(first+i*c.ap(), c.ptr(), p, n, 65536), "Invalid txtm filenames array");
        auto& files = out.languages.emplace_back(); files.reserve(n);
        for (uint32_t j = 0; j < n; ++j) files.push_back(c.file(p+j*c.ptr()));
    }
    return out;
}
std::vector<VoiceMapping> read_voices(const std::vector<uint8_t>& bytes) {
    Chunk c(bytes,"txtv","txtv");
    size_t first; uint32_t count;
    require(c.root && c.version == 0 && c.array(c.root, 8, first, count), "Unsupported or malformed txtv");
    std::vector<VoiceMapping> out; out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        auto p = first+8*i;
        auto voice = c.r.u32(p+4);
        if (voice) out.push_back({c.r.u32(p),voice});
    }
    return out;
}
std::vector<std::vector<uint32_t>> read_bank_index(const std::vector<uint8_t>& bytes) {
    Chunk c(bytes,"ABIX","BIDX");
    size_t first; uint32_t count;
    require(c.root && c.version == 0 && c.array(c.root,c.ap(),first,count,64), "Unsupported or malformed BIDX");
    std::vector<std::vector<uint32_t>> out;
    for (uint32_t i = 0; i < count; ++i) {
        size_t p; uint32_t n;
        require(c.array(first+i*c.ap(),c.ptr(),p,n,1000000), "Invalid BIDX bankFileName array");
        auto& files=out.emplace_back(); files.reserve(n);
        for (uint32_t j=0;j<n;++j) if (auto id=c.file(p+j*c.ptr())) files.push_back(id);
    }
    return out;
}
std::wstring singular_name(std::wstring text) {
    size_t pos=0;
    while ((pos=text.find(L'[',pos))!=std::wstring::npos) {
        if (text.compare(pos,3,L"[s]")==0) {
            text.erase(pos,3);
        } else if (text.compare(pos,5,L"[pl:\"")==0) {
            auto end=text.find(L'"',pos+5);
            if (end!=std::wstring::npos && end+1<text.size() && text[end+1]==L']')
                text.erase(pos,end+2-pos);
            else ++pos;
        } else ++pos;
    }
    return text;
}

std::vector<TextRecord> read_raw_strings(const std::vector<uint8_t>& bytes, uint32_t max_slots) {
    core::Bytes r(bytes);
    require(r.magic("strs"), "Invalid strs magic");
    require(max_slots <= 65536, "Invalid strs slot limit");
    std::vector<TextRecord> out;
    for (size_t p=4; p<r.size() && out.size()<max_slots;) {
        if ((!r.has(p,6) || !r.u16(p)) &&
            std::all_of(bytes.begin()+p,bytes.end(),[](uint8_t b){return b==0;})) break;
        require(r.has(p,6), "Truncated strs header");
        auto len=r.u16(p);
        require(len>=6 && r.has(p,len), "Invalid strs record length");
        TextRecord rec{uint32_t(out.size()), true, {}};
        if (r.u16(p+2)==0 && r.u8(p+4)==16 && (len-6)%2==0) {
            rec.locked=false;
            for (size_t i=p+6;i<p+len;i+=2) rec.text.push_back(wchar_t(r.u16(i)));
            if (!rec.text.empty() && !rec.text.back()) rec.text.pop_back();
        }
        out.push_back(std::move(rec)); p+=len;
    }
    return out;
}
std::vector<VoiceClip> read_voice_clips(const std::vector<uint8_t>& bytes) {
    const bool bank=core::is_packfile(bytes,"ABNK");
    Chunk c(bytes,bank?"ABNK":"ASND",bank?"BKCK":"ASND");
    require(c.root && c.version<=2, "Unsupported voice bank/ASND version");
    const size_t audio_field = c.version==2 ? 36 : 24;
    const size_t stride=audio_field+c.ap();
    size_t first=c.root; uint32_t count=1;
    if (bank) require(c.array(c.root+(c.version==2?16:8),stride,first,count,1000000), "Invalid BKCK asndFile array");
    else require(c.fits(first,stride), "Truncated ASND record");
    std::vector<VoiceClip> out;
    for (uint32_t i=0;i<count;++i) {
        size_t p=first+i*stride, data; uint32_t len;
        if (!c.array(p+audio_field,1,data,len,256u*1024*1024)) throw std::runtime_error("Invalid voice audioData array");
        uint32_t id=c.r.u32(p);
        if (id && len) out.push_back({id,i,data,len});
    }
    return out;
}
} // namespace castlemist::npc
