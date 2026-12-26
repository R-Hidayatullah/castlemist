#include "test_framework.h"
#include "npc_fixture.h"
#include "castlemist/db/npc_browser.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/native/gw2dat.h"
#include "castlemist/native/cmp_compress_method0.hpp"
#include <sqlite3.h>
#include <chrono>
#include <fstream>
#include <memory>
using namespace castlemist::npc;
namespace f=npc_fixture;
namespace {
struct Temp {std::filesystem::path path=std::filesystem::temp_directory_path()/("cm_npc_"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));Temp(){CHECK(std::filesystem::create_directory(path));}~Temp(){std::error_code ec;std::filesystem::remove_all(path,ec);}};
template<class F> bool rejects(F&& fn){try{fn();}catch(const std::exception&){return true;}return false;}
void fixture(const std::filesystem::path& dat,const std::filesystem::path& index){
    constexpr uint32_t mft=40,count=28;
    f::Blob b(mft+count*24);b[0]=3;b[1]='A';b[2]='N';b[3]=0x1a;f::le(b,4,40);f::le(b,12,65536);f::le(b,24,mft,8);f::le(b,32,24*count);
    std::memcpy(b.data()+mft,"Mft\x1a",4);f::le(b,mft+12,count);
    auto row=[&](uint32_t base,size_t offset,uint32_t size,uint8_t flags,uint32_t crc){size_t p=mft+24*base;f::le(b,p,offset,8);f::le(b,p+8,size);b[p+14]=flags;f::le(b,p+20,crc);};
    std::vector<std::tuple<uint32_t,const char*,f::Blob>> files={
        {castlemist::core::content_root_file_id,"cntc",f::content()},{101,"MODL",{1,2,3}},
        {102,"strs",f::strings()},{103,"strs",f::strings()},{104,"strs",f::localized_strings()},
        {105,"ABNK",f::bank()},{106,"ASND",f::bank(0,4,true)},{107,"txtm",f::manifest()},
        {108,"txtv",f::voice_map()},{109,"ABIX",f::banks()},{110,"CINP",f::scene()}};
    auto p=b.size();b.resize(p+files.size()*8);row(2,p,uint32_t(files.size()*8),0,0);
    for(size_t i=0;i<files.size();++i){auto& [id,kind,data]=files[i];uint32_t base=16+uint32_t(i);f::le(b,p+i*8,id);f::le(b,p+i*8+4,base);auto raw=castlemist::cmp::add_crc32_framing(data);auto at=b.size();b.insert(b.end(),raw.begin(),raw.end());row(base,at,uint32_t(raw.size()),3,castlemist::cmp::crc32c(data.data(),data.size()));}
    {std::ofstream out(dat,std::ios::binary);out.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));CHECK(bool(out));}
    Gw2Dat archive;load_dat_file(archive,dat.string());sqlite3* db=nullptr;CHECK_EQ(sqlite3_open(index.string().c_str(),&db),SQLITE_OK);std::unique_ptr<sqlite3,decltype(&sqlite3_close)> guard(db,sqlite3_close);
    CHECK_EQ(sqlite3_exec(db,"CREATE TABLE entries(base_id INTEGER PRIMARY KEY,offset,size,crc,comp_flag,type,container,error)",nullptr,nullptr,nullptr),SQLITE_OK);
    for(size_t i=0;i<archive.mft_data_list.size();++i){auto& e=archive.mft_data_list[i];std::string k=i+1>=16 && i+1<16+files.size()?std::get<1>(files[i+1-16]):"";
        auto sql="INSERT INTO entries VALUES("+std::to_string(i+1)+","+std::to_string(e.offset)+","+std::to_string(e.size)+","+std::to_string(e.crc)+","+std::to_string(e.compression_flag)+",'binary','"+k+"','')";
        CHECK_EQ(sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr),SQLITE_OK);}
}
}
CM_TEST(npc, catalog_and_dialogue_lookup_from_synthetic_dat){
    Temp t;auto dat=t.path/"Gw2.dat",index=t.path/"index.db";fixture(dat,index);
    auto c=scan(dat.string(),index,true);CHECK(current(c,dat.string()));CHECK_EQ(c.species.size(),size_t(2));CHECK_EQ(c.skipped,size_t(0));CHECK_EQ(c.unresolved,size_t(0));
    CHECK_EQ(c.species[0].uid,123u);CHECK_EQ(c.species[0].assets[0].file_id,101u);CHECK_EQ(c.species[0].assets[0].kind,std::string("MODL"));CHECK_EQ(c.species[0].scenes.size(),size_t(1));CHECK_EQ(c.species[0].scenes[0].source.file_id,110u);CHECK(c.species[1].scenes.empty());CHECK_EQ(c.species[0].scenes[0].lines->at(0).voice_id,9001u);
    auto raw=search_text(c,0,L"hi");CHECK_EQ(raw.rows.size(),size_t(2));CHECK_EQ(raw.rows[1].text_id,2u);CHECK_EQ(raw.rows[1].source.file_id,103u);CHECK(raw.rows[1].voice_ids==std::vector<uint32_t>({9002}));
    auto locked=search_text(c,0,L"1");CHECK_EQ(locked.rows.size(),size_t(1));CHECK(locked.rows[0].locked);CHECK(locked.rows[0].voice_ids==std::vector<uint32_t>({9001,9003}));
    auto clips=find_voice(c,0,locked.rows[0].voice_ids);CHECK_EQ(clips.rows.size(),size_t(1));CHECK_EQ(clips.rows[0].source.file_id,105u);CHECK(load_clip(c,clips.rows[0])==std::vector<uint8_t>({1,2,3}));
    CHECK(find_voice(c,0,{105}).rows.empty()); // File ID is not a voice ID
    auto alt=find_voice(c,1,{9001});CHECK_EQ(alt.rows.size(),size_t(1));CHECK_EQ(alt.rows[0].source.file_id,106u);
    auto without=scan(dat.string(),index,false);CHECK(without.species[0].scenes.empty());
    std::filesystem::resize_file(dat,std::filesystem::file_size(dat)+1);CHECK(!current(c,dat.string()));CHECK(rejects([&]{load_clip(c,clips.rows[0]);}));
}
CM_TEST(npc, rejects_stale_index_and_cancellation){
    Temp t;auto dat=t.path/"Gw2.dat",index=t.path/"index.db";fixture(dat,index);
    std::atomic<bool> cancelled{true};CHECK(rejects([&]{scan(dat.string(),index,false,{},&cancelled);}));
    sqlite3* db=nullptr;CHECK_EQ(sqlite3_open(index.string().c_str(),&db),SQLITE_OK);CHECK_EQ(sqlite3_exec(db,"UPDATE entries SET crc=crc+1 WHERE base_id=17",nullptr,nullptr,nullptr),SQLITE_OK);sqlite3_close(db);CHECK(rejects([&]{scan(dat.string(),index,false);}));
}
CM_TEST(npc, species_names_use_the_global_text_id_and_selected_language){
    Temp t;auto dat=t.path/"Gw2.dat",index=t.path/"index.db";fixture(dat,index);
    auto c=scan(dat.string(),index,false);
    CHECK_EQ(c.species[0].name_text_id,2u);
    CHECK_EQ(c.species[0].data_id,700u);
    const auto& first=c.names.get(c.species[0].name_text_id);
    CHECK(first.text==L"Hi");CHECK(!first.locked);CHECK_EQ(first.source.file_id,103u);
    const auto& second=c.names.get(c.species[1].name_text_id);
    CHECK(second.locked);CHECK(second.text.empty());CHECK_EQ(second.source.file_id,102u);
    CHECK(c.names.get(0).text.empty());

    auto translated=load_names(c,1);
    CHECK_EQ(translated.slot,size_t(1));CHECK_EQ(translated.get(1).source.file_id,104u);
    CHECK(translated.get(1).text==L"\u00c9claireur");
    CHECK(translated.get(2).text.empty()); // no such file in this language
    CHECK(rejects([&]{load_names(c,2);}));

    c.species.push_back(c.species[1]); // shared title, one lookup
    int calls=0;
    auto names=load_names(c,0,{},nullptr,[&](const uint8_t*,size_t,long long base,uint32_t slot){
        ++calls; CHECK_EQ(base,0ll);CHECK_EQ(slot,1u);
        return std::wstring(L"Scout[pl:\"Scouts\"] of the Vale");
    });
    CHECK_EQ(calls,1);CHECK(!names.get(1).locked);
    CHECK(names.get(1).text==L"Scout of the Vale");
    std::atomic<bool> cancelled{true};
    CHECK(rejects([&]{load_names(c,0,{},&cancelled);}));
    c.manifest.languages[0][1]=101; // wrong container does not abort the scan
    CHECK_EQ(load_names(c,0).skipped,size_t(1));
    c.manifest={};CHECK(rejects([&]{load_names(c,0);}));
}
