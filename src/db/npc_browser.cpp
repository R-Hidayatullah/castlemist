#include "castlemist/db/npc_browser.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/gw2dat.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cwctype>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>

namespace castlemist::npc {
namespace {
constexpr size_t max_pack=512u*1024*1024, max_results=500;
void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }
void check(const std::atomic<bool>* cancel) { if (cancel && *cancel) throw std::runtime_error("Cancelled"); }
void report(const Progress& p,const std::atomic<bool>* cancel,const char* stage,size_t i,size_t n) {
    check(cancel); if(p) p(stage,i,n);
}
template<class T> void unique(std::vector<T>& v) {
    std::sort(v.begin(),v.end()); v.erase(std::unique(v.begin(),v.end()),v.end());
}
std::wstring lower(std::wstring s) { for(auto& ch:s) ch=wchar_t(std::towlower(ch)); return s; }
std::vector<uint8_t> read(Gw2Dat& dat,uint32_t base) {
    require(base && base<=dat.mft_data_list.size(),"Missing File ID");
    const auto& e=dat.mft_data_list[base-1];
    require(e.used() && e.size && e.size<max_pack,"Invalid or oversized DAT entry");
    return cmp::decode_archive_payload(read_entry_bytes(dat.file_info.file_path,e),e.extra_bytes(),max_pack);
}
AssetRef asset(Gw2Dat& dat,uint32_t fid,const std::vector<std::string>* kinds=nullptr) {
    auto base=get_by_base_id(dat,fid);
    if (!base || base>dat.mft_data_list.size() || !dat.mft_data_list[base-1].used()) base=0;
    return {fid,base,base && kinds?(*kinds)[base-1]:std::string{}};
}
AssetRef source(Gw2Dat& dat,uint32_t base,const std::string& kind) {
    auto f=get_by_file_id(dat,base); return {f.empty()?0:f.front(),base,kind};
}
std::vector<std::string> index_kinds(Gw2Dat& dat,const std::filesystem::path& path,Catalog& c,
                                     const Progress& p,const std::atomic<bool>* cancel) {
    sqlite3* raw=nullptr; const auto u8=path.u8string();
    int rc=sqlite3_open_v2(reinterpret_cast<const char*>(u8.c_str()),&raw,SQLITE_OPEN_READONLY,nullptr);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
    require(rc==SQLITE_OK,"Cannot open index database");
    sqlite3_stmt* st=nullptr;
    rc=sqlite3_prepare_v2(raw,"SELECT base_id,offset,size,crc,comp_flag,type,container,error FROM entries ORDER BY base_id",-1,&st,nullptr);
    std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> q(st,sqlite3_finalize);
    require(rc==SQLITE_OK,"Invalid index schema");
    std::vector<std::string> kinds(dat.mft_data_list.size()); size_t i=0;
    while((rc=sqlite3_step(st))==SQLITE_ROW && i<kinds.size()) {
        if ((i&4095)==0) report(p,cancel,"Validating index",i,kinds.size());
        auto num=[&](int k){return uint64_t(sqlite3_column_int64(st,k));};
        auto txt=[&](int k){auto t=sqlite3_column_text(st,k); return t?std::string(reinterpret_cast<const char*>(t)):std::string{};};
        const auto& e=dat.mft_data_list[i];
        if (num(0)!=i+1 || num(1)!=e.offset || num(2)!=e.size || num(3)!=e.crc || num(4)!=e.compression_flag)
            throw std::runtime_error("Stale index at Base ID "+std::to_string(i+1)+". Rebuild and reopen it.");
        if (e.used() && e.size && i+1>=ARCHIVE_FIRST_FILE_INDEX) {
            auto kind=txt(6); if(kind.empty()) kind=txt(5);
            auto error=txt(7);
            if(kind.empty() || error.rfind("read:",0)==0 || error.rfind("decode:",0)==0) ++c.unclassified;
            kinds[i]=std::move(kind);
        }
        ++i;
    }
    require(i==kinds.size() && (rc==SQLITE_DONE || rc==SQLITE_ROW),"Incomplete or unreadable index");
    return kinds;
}
void verify(const Catalog& c) { require(current(c,c.path),"DAT changed; rescan the current archive"); }
Gw2Dat reopen(const Catalog& c) { verify(c); Gw2Dat d; load_dat_file(d,c.path); return d; }
std::vector<uint32_t> voice_ids(const Catalog& c,uint32_t id) {
    std::vector<uint32_t> out;
    auto it=std::lower_bound(c.voices.begin(),c.voices.end(),id,[](const auto& r,uint32_t v){return r.text_id<v;});
    for(;it!=c.voices.end() && it->text_id==id;++it) out.push_back(it->voice_id);
    return out;
}

// A species row denotes one creature. Leave other formatting and the raw
// Text / Voice results untouched, including unrecognized or incomplete tags.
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

SpeciesNames read_names(Gw2Dat& dat,const Catalog& c,size_t slot,const Progress& p,
                        const std::atomic<bool>* cancel,const PackedTextReader& packed) {
    SpeciesNames out;
    out.slot=slot;
    const auto span=c.manifest.span;
    if (!span || slot>=c.manifest.languages.size()) return out;
    for (const auto& s:c.species)
        if (s.name_text_id) out.by_text_id.try_emplace(s.name_text_id);

    // Sorting by global text ID groups duplicate names and STRS pages. Only
    // keep one decoded page in memory, even for a complete retail archive.
    auto next=out.by_text_id.begin();
    size_t done=0;
    while (next!=out.by_text_id.end()) {
        report(p,cancel,"Reading NPC names",done,out.by_text_id.size());
        const auto page=next->first/span;
        const auto fid=c.manifest.file_for(next->first,slot);
        AssetRef source;
        std::vector<uint8_t> bytes;
        std::vector<TextRecord> rows;
        if (fid) {
            source=asset(dat,fid);
            source.kind="strs";
            try {
                bytes=read(dat,source.base_id);
                rows=read_raw_strings(bytes,span);
            } catch (const std::runtime_error&) { ++out.skipped; }
        } else ++out.skipped;
        while (next!=out.by_text_id.end() && next->first/span==page) {
            auto& [id,name]=*next++;
            ++done;
            name.source=source;
            const auto index=id%span;
            if (index>=rows.size()) continue;
            auto& row=rows[index];
            if (row.locked && packed)
                row.text=packed(bytes.data(),bytes.size(),id-index,index);
            name.locked=row.locked && row.text.empty();
            name.text=singular_name(std::move(row.text));
        }
    }
    return out;
}
}
const SpeciesName& SpeciesNames::get(uint32_t text_id) const {
    static const SpeciesName missing;
    auto it=by_text_id.find(text_id);
    return it==by_text_id.end()?missing:it->second;
}
SpeciesNames load_names(const Catalog& c,size_t slot,const Progress& p,
                        const std::atomic<bool>* cancel,const PackedTextReader& packed) {
    require(c.manifest.span && slot<c.manifest.languages.size() && !c.manifest.languages[slot].empty(),
            "No text files in this slot");
    check(cancel);
    auto dat=reopen(c);
    auto names=read_names(dat,c,slot,p,cancel,packed);
    check(cancel); verify(c);
    return names;
}
bool current(const Catalog& c,const std::string& path) noexcept {
    try { return c.path==path && std::filesystem::last_write_time(path)==c.stamp && std::filesystem::file_size(path)==c.archive_size; }
    catch(...) { return false; }
}
Catalog scan(const std::string& path,const std::filesystem::path& index,bool scenes,const Progress& p,
             const std::atomic<bool>* cancel,const PackedTextReader& packed) {
    Catalog c; c.path=path; c.stamp=std::filesystem::last_write_time(path); c.archive_size=std::filesystem::file_size(path);
    report(p,cancel,"Reading DAT MFT",0,0); Gw2Dat dat; load_dat_file(dat,path);
    auto kinds=index_kinds(dat,index,c,p,cancel);
    auto root=get_by_base_id(dat,core::content_root_file_id);
    auto root_files=core::content_files(read(dat,root));
    require(!root_files.empty(),"Root cntc file table missing");
    std::vector<uint32_t> packs, cinematic;
    for(size_t i=0;i<kinds.size();++i) {
        if((i&4095)==0) check(cancel);
        auto& k=kinds[i];
        if(k=="cntc" || k=="txtm" || k=="txtv" || k=="txtvoice" || k=="ABIX") packs.push_back(uint32_t(i+1));
        if(scenes && k=="CINP") cinematic.push_back(uint32_t(i+1));
    }
    if(std::find(packs.begin(),packs.end(),root)==packs.end()) packs.push_back(root);
    for(size_t i=0;i<packs.size();++i) {
        report(p,cancel,"Reading species, text and bank metadata",i,packs.size());
        uint32_t base=packs[i]; auto k=kinds[base-1]; if(base==root) k="cntc";
        try {
            auto bytes=read(dat,base);
            if(k=="cntc") {
                auto pack=core::read_content_pack(bytes,true,false,species_type);
                require(pack.valid,"Invalid cntc"); c.skipped+=pack.skipped_records;
                auto& files=pack.files.empty()?root_files:pack.files;
                for(auto& r:pack.records) {
                    Species s; s.uid=r.uid; s.guid=r.guid; s.source=source(dat,base,"cntc"); s.labels=std::move(r.strings);
                    s.data_id=r.data_id; s.name_text_id=r.name_text_id;
                    std::vector<uint32_t> refs;
                    for(auto ix:r.file_indices) { if(ix>=files.size() || !files[ix]) {++c.unresolved; continue;} refs.push_back(files[ix]); }
                    unique(refs);
                    for(auto fid:refs) { auto a=asset(dat,fid,&kinds); if(!a.base_id) ++c.unresolved; s.assets.push_back(std::move(a)); }
                    c.species.push_back(std::move(s));
                }
            } else if(k=="txtm") {
                auto m=read_manifest(bytes);
                if(!c.manifest.span) c.manifest=std::move(m);
                else if(c.manifest.span!=m.span || c.manifest.languages!=m.languages) c.ambiguous_manifest=true;
            } else if(k=="txtv" || k=="txtvoice") {
                auto v=read_voices(bytes); c.voices.insert(c.voices.end(),v.begin(),v.end());
            } else if(k=="ABIX") {
                auto b=read_bank_index(bytes); if(c.banks.size()<b.size()) c.banks.resize(b.size());
                for(size_t s=0;s<b.size();++s) c.banks[s].insert(c.banks[s].end(),b[s].begin(),b[s].end());
            }
        } catch(const std::runtime_error&) { ++c.skipped; }
    }
    if(c.ambiguous_manifest) c.manifest={}; // never choose an arbitrary conflicting manifest
    c.names=read_names(dat,c,0,p,cancel,packed);
    std::sort(c.voices.begin(),c.voices.end(),[](auto a,auto b){return std::tie(a.text_id,a.voice_id)<std::tie(b.text_id,b.voice_id);});
    c.voices.erase(std::unique(c.voices.begin(),c.voices.end(),[](auto a,auto b){return a.text_id==b.text_id && a.voice_id==b.voice_id;}),c.voices.end());
    for(auto& v:c.banks) unique(v);
    std::sort(c.species.begin(),c.species.end(),[](const auto& a,const auto& b){return std::tie(a.uid,a.source.base_id,a.guid)<std::tie(b.uid,b.source.base_id,b.guid);});
    std::map<Guid,std::vector<size_t>> by_guid;
    for(size_t i=0;i<c.species.size();++i) if(nonzero_guid(c.species[i].guid)) by_guid[c.species[i].guid].push_back(i);
    for(size_t i=0;i<cinematic.size();++i) {
        report(p,cancel,"Matching cinematic species GUIDs",i,cinematic.size());
        try {
            auto s=read_scene(read(dat,cinematic[i])); if(!s.supported) {++c.unsupported_scenes; continue;}
            auto a=source(dat,cinematic[i],"CINP");
            auto lines=std::make_shared<const std::vector<SceneText>>(std::move(s.text));
            for(auto& r:s.species) if(auto it=by_guid.find(r.species);it!=by_guid.end())
                for(auto ix:it->second) c.species[ix].scenes.push_back({a,r,lines});
        } catch(const std::runtime_error&) { ++c.skipped; }
    }
    check(cancel); verify(c); return c;
}
TextResults search_text(const Catalog& c,size_t slot,const std::wstring& query,const Progress& p,const std::atomic<bool>* cancel) {
    require(c.manifest.span && slot<c.manifest.languages.size(),"No unambiguous text manifest for this slot");
    require(!query.empty(),"Enter a text ID or substring");
    bool numeric=std::all_of(query.begin(),query.end(),[](auto ch){return ch>=L'0'&&ch<=L'9';});
    uint32_t id=0;
    if(numeric) { auto n=std::stoull(query); require(n<=UINT32_MAX,"Text ID too large"); id=uint32_t(n); }
    const auto& files=c.manifest.languages[slot]; auto span=c.manifest.span;
    auto dat=reopen(c); TextResults out; auto needle=lower(query);
    size_t start=numeric?id/span:0, end=numeric?start+1:files.size();
    require(start<files.size(),"Text ID outside manifest");
    for(size_t i=start;i<end;++i) {
        report(p,cancel,"Searching text files",i-start,end-start);
        if(!files[i]) {++out.skipped; continue;}
        try {
            auto a=asset(dat,files[i]); a.kind="strs";
            auto rows=read_raw_strings(read(dat,a.base_id),span);
            for(auto& r:rows) {
                if(r.locked) ++out.locked;
                auto global=uint64_t(i)*span+r.slot; if(global>UINT32_MAX) continue;
                if(numeric ? global!=id : r.locked || lower(r.text).find(needle)==std::wstring::npos) continue;
                out.rows.push_back({uint32_t(global),a,std::move(r.text),r.locked,voice_ids(c,uint32_t(global))});
                if(out.rows.size()==max_results) {out.limited=true; break;}
            }
        } catch(const std::runtime_error&) {++out.skipped;}
        if(out.limited) break;
    }
    check(cancel); verify(c); return out;
}
VoiceResults find_voice(const Catalog& c,size_t slot,std::vector<uint32_t> ids,const Progress& p,const std::atomic<bool>* cancel) {
    require(slot<c.banks.size(),"No bank index for this slot"); unique(ids); require(!ids.empty(),"No voice ID selected");
    auto dat=reopen(c); VoiceResults out; const auto& banks=c.banks[slot];
    for(size_t i=0;i<banks.size();++i) {
        report(p,cancel,"Scanning indexed voice banks",i,banks.size());
        try {
            auto a=asset(dat,banks[i]); a.kind="Voice bank";
            for(auto r:read_voice_clips(read(dat,a.base_id))) if(std::binary_search(ids.begin(),ids.end(),r.voice_id)) {
                out.rows.push_back({a,r.voice_id,r.record,r.size});
                if(out.rows.size()==max_results) {out.limited=true; break;}
            }
        } catch(const std::runtime_error&) {++out.skipped;}
        if(out.limited) break;
    }
    check(cancel); verify(c); return out;
}
std::vector<uint8_t> load_clip(const Catalog& c,const VoiceHit& hit) {
    auto dat=reopen(c); auto a=asset(dat,hit.source.file_id);
    require(a.base_id==hit.source.base_id,"Voice bank moved; rescan");
    auto bytes=read(dat,a.base_id);
    for(auto r:read_voice_clips(bytes)) if(r.record==hit.record && r.voice_id==hit.voice_id && r.size==hit.size) {
        require(r.size<=32u*1024*1024,"Voice clip exceeds playback limit"); verify(c);
        return {bytes.begin()+r.offset,bytes.begin()+r.offset+r.size};
    }
    throw std::runtime_error("Voice record no longer matches");
}
} // namespace castlemist::npc
