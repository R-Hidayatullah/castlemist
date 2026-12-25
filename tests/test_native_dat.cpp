/// @brief Synthetic DAT container tests (no retail archive required).
#include "test_framework.h"
#include "castlemist/native/gw2dat.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>
namespace {
struct TempDat {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        ("cm_dat_"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".dat");
    ~TempDat(){std::error_code ec;std::filesystem::remove(path,ec);}
    void write(const std::vector<uint8_t>& b) const {
        std::ofstream f(path,std::ios::binary|std::ios::trunc);
        f.write(reinterpret_cast<const char*>(b.data()),b.size());
        if(!f) throw std::runtime_error("fixture write failed");
    }
};
void le(std::vector<uint8_t>& b,size_t at,uint64_t v,size_t n=4){
    for(size_t i=0;i<n;++i)b.at(at+i)=uint8_t(v>>(8*i));
}
std::vector<uint8_t> make_dat(){
    std::vector<uint8_t> b(128+65636,0);
    b[0]=3;b[1]='A';b[2]='N';b[3]=0x1A;
    le(b,4,40);le(b,12,65536);le(b,24,40,8);le(b,32,72);
    b[40]='M';b[41]='f';b[42]='t';b[43]=0x1A;le(b,52,3);
    le(b,64,128,8);le(b,72,65636);
    le(b,88,112,8);le(b,96,8);le(b,112,1234);le(b,116,1);
    return b;
}
}
CM_TEST(native_dat, metadata_crc_stride_and_reload){
    TempDat f;f.write(make_dat());Gw2Dat dat;
    load_dat_file(dat,f.path.string());
    CHECK_EQ(dat.mft_data_list.size(),size_t(2));
    CHECK_EQ(dat.mft_data_list[0].uncompressed_size,65628u);
    CHECK_EQ(get_by_base_id(dat,1234),1u);
    CHECK_EQ(read_entry_bytes(f.path.string(),dat.mft_data_list[0]).size(),size_t(65636));
    load_dat_file(dat,f.path.string());
    CHECK_EQ(dat.mft_base_id_data_list.size(),size_t(1));CHECK(!dat.dat_file.is_open());
}
CM_TEST(native_dat, invalid_regions_keep_previous_archive){
    TempDat f;auto b=make_dat();f.write(b);Gw2Dat dat;load_dat_file(dat,f.path.string());
    for(int i=0;i<5;++i){
        auto invalid=b;
        switch(i){case 0:invalid[1]='X';break;case 1:invalid[40]='X';break;
        case 2:le(invalid,24,UINT64_MAX,8);break;case 3:le(invalid,52,UINT32_MAX);break;
        case 4:le(invalid,88,UINT64_MAX,8);break;}
        f.write(invalid);bool threw=false;
        try{load_dat_file(dat,f.path.string());}catch(const std::runtime_error&){threw=true;}
        CHECK(threw);CHECK_EQ(get_by_base_id(dat,1234),1u);CHECK(!dat.dat_file.is_open());
    }
    f.write(b);MftData bad;bad.offset=UINT64_MAX;bad.size=1;bool threw=false;
    try{(void)read_entry_bytes(f.path.string(),bad);}catch(const std::runtime_error&){threw=true;}
    CHECK(threw);
}
