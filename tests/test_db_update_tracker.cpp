/// Synthetic end-to-end snapshot/diff tests; no retail archive required.
#include "test_framework.h"
#include "castlemist/core/content_pack.h"
#include "castlemist/db/update_tracker.h"
#include "castlemist/native/gw2dat.h"
#include "castlemist/native/cmp_compress_method0.hpp"
#include <sqlite3.h>
#include <chrono>
#include <fstream>
#include <memory>

using namespace castlemist::updates;
namespace {
constexpr uint64_t key(uint32_t type, uint32_t id) { return (uint64_t(type) << 32) | id; }
struct TempDir {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("cm_update_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() { CHECK(std::filesystem::create_directory(path)); }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path,ec); }
};
template<class F> bool rejects(F&& f) { try { f(); } catch (const std::exception&) { return true; } return false; }
void le(std::vector<uint8_t>& b, size_t at, uint64_t v, size_t n=4) {
    for (size_t i=0;i<n;++i) b.at(at+i)=uint8_t(v>>(8*i));
}
void write(const std::filesystem::path& path, const std::vector<uint8_t>& b) {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size())); CHECK(bool(out));
}
// Root table references 101 and 102, two content objects (skin with a file
// reference and an item with none). Data ID differs from UID, and zero is a
// real shared file-table index. Reorder the table without changing the skin.
std::vector<uint8_t> root_pack(bool reorder, uint32_t skin_field=7) {
    constexpr size_t main = 28, table=136, index=160, fixups=192, data=196;
    std::vector<uint8_t> b(main+data+2*64);
    b[0]='P';b[1]='F';le(b,2,5,2);le(b,6,12,2);
    std::memcpy(b.data()+8,"cntcMain",8);le(b,16,b.size()-20);le(b,20,1,2);le(b,22,16,2);
    auto array=[&](size_t i,uint32_t count,size_t start){
        const size_t at=main+4+i*12;le(b,at,count);le(b,at+4,main+start-at-4,8);
    };
    array(2,2,table);array(3,2,index);array(6,1,fixups);array(10,128,data);
    for (unsigned i=0;i<2;++i) {
        const size_t field=main+table+8*i, ref=main+152+4*i;
        le(b,field,ref-field,8);
        const uint32_t id = 101 + (reorder ? 1-i : i);
        le(b,ref,id+255,2);le(b,ref+2,256,2);
    }
    le(b,main+index,66);le(b,main+index+4,0);
    le(b,main+index+16,35);le(b,main+index+20,64);
    le(b,main+fixups,48);
    le(b,main+data+16,66);le(b,main+data+20,999);le(b,main+data+40,42);
    le(b,main+data+48,reorder?1:0);le(b,main+data+52,skin_field);
    le(b,main+data+64+16,35);le(b,main+data+64+20,998);le(b,main+data+64+40,13);
    return b;
}
void fixture(const std::filesystem::path& dat_path, const std::filesystem::path& index_path,
             bool moved=false, uint8_t payload=4, uint32_t skin_field=7, bool reorder=false) {
    constexpr uint32_t mft=40,native_count=22;
    std::vector<uint8_t> b(mft+24*native_count);
    b[0]=3;b[1]='A';b[2]='N';b[3]=0x1A;le(b,4,40);le(b,12,65536);le(b,24,mft,8);le(b,32,24*native_count);
    std::memcpy(b.data()+40,"Mft\x1a",4);le(b,52,native_count);
    auto row=[&](uint32_t base,size_t offset,uint32_t size,uint8_t flags,uint8_t stream,uint32_t next,uint32_t crc){
        const size_t at=mft+24*base;le(b,at,offset,8);le(b,at+8,size);le(b,at+14,flags,1);
        le(b,at+15,stream,1);le(b,at+16,next);le(b,at+20,crc);
    };
    auto offset=b.size(); b.resize(offset+24);
    const uint32_t model_base=moved?19:17;
    le(b,offset,101);le(b,offset+4,model_base);
    le(b,offset+8,102);le(b,offset+12,18);
    le(b,offset+16,castlemist::core::content_root_file_id);le(b,offset+20,16);
    row(2,offset,24,0,0,0,0);
    auto append=[&](uint32_t base,std::vector<uint8_t> data,uint8_t flags,uint8_t stream,uint32_t next){
        auto raw=castlemist::cmp::add_crc32_framing(data);
        size_t at=b.size();b.insert(b.end(),raw.begin(),raw.end());
        row(base,at,uint32_t(raw.size()),flags,stream,next,castlemist::cmp::crc32c(data.data(),data.size()));
    };
    append(16,root_pack(reorder,skin_field),3,0,0);
    if(moved)b.resize(b.size()+25); // physical relocation does not change content
    append(model_base,{1,2,3},3,1,20);
    append(18,{8,9},3,0,0);
    append(20,{payload},1,2,0); // only the secondary stream may change
    write(dat_path,b);
    Gw2Dat dat;load_dat_file(dat,dat_path.string());
    std::filesystem::remove(index_path);
    sqlite3* db=nullptr;CHECK_EQ(sqlite3_open(index_path.string().c_str(),&db),SQLITE_OK);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> guard(db,sqlite3_close);
    CHECK_EQ(sqlite3_exec(db,"CREATE TABLE entries(base_id INTEGER PRIMARY KEY,offset,size,crc,comp_flag,type,container,error)",nullptr,nullptr,nullptr),SQLITE_OK);
    for(size_t i=0;i<dat.mft_data_list.size();++i){
        const auto& e=dat.mft_data_list[i];
        std::string sql="INSERT INTO entries VALUES("+std::to_string(i+1)+","+std::to_string(e.offset)+","+
          std::to_string(e.size)+","+std::to_string(e.crc)+","+std::to_string(e.compression_flag)+",'binary','"+
          (i+1==16?"cntc":i+1==model_base?"MODL":"")+"','')";
        CHECK_EQ(sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr),SQLITE_OK);
    }
}
} // namespace

CM_TEST(update_tracker, synthetic_capture_relocation_and_shared_table_reordering) {
    TempDir t;auto dat=t.path/"Gw2.dat",idx=t.path/"index.db";
    fixture(dat,idx);auto a=capture(dat.string(),idx,"build A");
    CHECK_EQ(a.assets.size(),size_t(3));CHECK_EQ(a.objects.size(),size_t(2));
    CHECK_EQ(a.unresolved_refs,0ull);CHECK_EQ(a.skipped_records,0ull);
    CHECK(find_object(a,key(66,42))!=nullptr);CHECK(find_object(a,key(35,13))!=nullptr);
    CHECK(find_object(a,key(66,999))==nullptr);
    CHECK(find_object(a,key(66,42))->files==std::vector<uint32_t>({101}));
    CHECK(find_object(a,key(35,13))->files.empty());
    fixture(dat,idx,true,4,7,true);auto b=capture(dat.string(),idx,"build B");
    auto d=compare(a,b);
    CHECK_EQ(find_asset(a,101)->base_id,17u);CHECK_EQ(find_asset(b,101)->base_id,19u);
    CHECK_EQ(d.assets.size(),size_t(1)); // root file changed, skin did not
    CHECK_EQ(d.assets[0].file_id,castlemist::core::content_root_file_id);
    CHECK(d.objects.empty());
    fixture(dat,idx,true,5,7,true);auto c=capture(dat.string(),idx,"build C");
    auto dc=compare(b,c);
    CHECK_EQ(dc.assets.size(),size_t(1));CHECK_EQ(dc.assets[0].file_id,101u);
    CHECK(dc.assets[0].owners==std::vector<uint64_t>({key(66,42)}));
    CHECK_EQ(dc.objects.size(),size_t(1));CHECK(dc.objects[0].asset_changed);
    CHECK(!dc.objects[0].data_changed);CHECK(!dc.objects[0].references_changed);
    fixture(dat,idx,true,5,8,true);auto e=capture(dat.string(),idx,"build D");
    auto de=compare(c,e);CHECK_EQ(de.objects.size(),size_t(1));CHECK(de.objects[0].data_changed);
    CHECK(!de.objects[0].asset_changed);
}
CM_TEST(update_tracker, rejects_stale_index_and_cancelled_capture) {
    TempDir t;auto dat=t.path/"Gw2.dat",idx=t.path/"index.db";
    fixture(dat,idx);
    auto s=capture(dat.string(),idx,"test");
    Gw2Dat archive;load_dat_file(archive,dat.string());CHECK(matches_asset(archive,*find_asset(s,101)));
    sqlite3* db=nullptr;CHECK_EQ(sqlite3_open(idx.string().c_str(),&db),SQLITE_OK);
    CHECK_EQ(sqlite3_exec(db,"UPDATE entries SET crc=crc+1 WHERE base_id=17",nullptr,nullptr,nullptr),SQLITE_OK);
    sqlite3_close(db);
    CHECK(rejects([&]{capture(dat.string(),idx,"stale");}));
    std::atomic<bool> stop{true};CHECK(rejects([&]{capture(dat.string(),idx,"cancel",{},&stop);}));
}
CM_TEST(update_tracker, compares_add_remove_reference_and_record_changes) {
    Snapshot a,b;
    a.assets={{1,10,11,"MODL"},{2,11,12,"texture"},{4,12,14,"texture"}};
    b.assets={{1,20,11,"MODL"},{2,11,13,"texture"},{3,12,14,"texture"}};
    a.objects={{key(35,1),20,{1}},{key(35,2),21,{2}},{key(35,4),22,{4}},{key(66,8),23,{1}}};
    b.objects={{key(35,1),20,{1}},{key(35,2),21,{2}},{key(35,3),22,{3}},{key(66,8),23,{2}}};
    auto d=compare(a,b);CHECK_EQ(d.assets.size(),size_t(3));CHECK_EQ(d.objects.size(),size_t(4));
    CHECK(d.assets[0].status==Status::Modified);CHECK(d.assets[1].status==Status::Added);CHECK(d.assets[2].status==Status::Removed);
    CHECK(d.assets[0].owners==std::vector<uint64_t>({key(35,2),key(66,8)}));
    CHECK(d.objects[0].asset_changed);CHECK(!d.objects[0].data_changed);
    CHECK(d.objects[1].status==Status::Added);CHECK(d.objects[2].status==Status::Removed);
    CHECK(d.objects[3].references_changed);CHECK(d.objects[3].asset_changed);
    CHECK_EQ(chat_header(key(35,2)),0x02);CHECK_EQ(chat_header(key(66,2)),0x0A);
    CHECK_EQ(chat_header(key(51,2)),0x0B);CHECK_EQ(chat_header(key(64,2)),0);
}
CM_TEST(update_tracker, snapshot_round_trip_and_corruption) {
    TempDir t;auto path=t.path/"s.cmupd";
    Snapshot a;a.label="build 1234";a.captured=123456;a.archive_size=234567;a.unresolved_refs=3;a.skipped_records=4;a.unclassified_rows=5;
    a.assets={{123,16,UINT64_MAX,"MODL"}};a.objects={{key(66,5),UINT64_MAX,{123}}};
    save(path,a);auto b=load(path);
    CHECK_EQ(b.label,a.label);CHECK_EQ(b.captured,a.captured);CHECK_EQ(b.archive_size,a.archive_size);
    CHECK_EQ(b.unresolved_refs,3ull);CHECK_EQ(b.skipped_records,4ull);CHECK_EQ(b.unclassified_rows,5ull);
    CHECK_EQ(b.assets[0].fingerprint,UINT64_MAX);CHECK(compare(a,b).assets.empty());CHECK(compare(a,b).objects.empty());
    CHECK(rejects([&]{save(path,a);}));
    std::atomic<bool> stop{true};auto cancelled=t.path/"cancel.cmupd";
    CHECK(rejects([&]{save(cancelled,a,&stop);}));CHECK(!std::filesystem::exists(cancelled));
    std::filesystem::resize_file(path,std::filesystem::file_size(path)-1);CHECK(rejects([&]{load(path);}));
    std::filesystem::remove(path);save(path,a);
    {std::fstream f(path,std::ios::binary|std::ios::in|std::ios::out);f.seekp(13);f.put('x');}
    CHECK(rejects([&]{load(path);}));
}
