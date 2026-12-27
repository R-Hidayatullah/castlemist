/// @brief Synthetic DAT container tests (no retail archive required).
#include "test_framework.h"
#include "castlemist/native/gw2dat.h"
#include "castlemist/native/cmp_compress_method0.hpp"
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

namespace {
// Native MFT index 0 is the header itself. The ID table is native index 2.
// Deliberately chain 16 -> 20 -> 18, with stream IDs unrelated to order.
constexpr size_t stream_mft_offset = 40;
constexpr size_t stream_mft_count = 23;
constexpr size_t row_at(uint32_t native_index) {
    return stream_mft_offset + 24 * native_index;
}
void put_row(std::vector<uint8_t>& b, uint32_t native_index, uint64_t offset,
             uint32_t size, uint16_t extra, uint8_t flags, uint8_t stream, uint32_t next) {
    const auto at = row_at(native_index);
    le(b, at, offset, 8); le(b, at + 8, size); le(b, at + 12, extra, 2);
    le(b, at + 14, flags, 1); le(b, at + 15, stream, 1); le(b, at + 16, next);
}
struct StreamFixture {
    std::vector<uint8_t> head = {'P', 'F', 1, 2, 3, 4};
    std::vector<uint8_t> middle = std::vector<uint8_t>(200000, 0x81);
    std::vector<uint8_t> tail = {'t', 'a', 'i', 'l'};
    std::vector<uint8_t> head_raw = castlemist::cmp::add_crc32_framing(head);
    std::vector<uint8_t> middle_raw = castlemist::cmp::compress_entry(middle);
    std::vector<uint8_t> tail_raw = castlemist::cmp::add_crc32_framing(tail);
    std::vector<uint8_t> dat_bytes() const {
        std::vector<uint8_t> b(stream_mft_offset + 24 * stream_mft_count, 0);
        b[0]=3;b[1]='A';b[2]='N';b[3]=0x1A;
        le(b,4,40);le(b,12,65536);le(b,24,stream_mft_offset,8);le(b,32,24*stream_mft_count);
        b[40]='M';b[41]='f';b[42]='t';b[43]=0x1A;le(b,52,stream_mft_count);
        const auto id_offset = b.size();
        b.resize(b.size() + 8); le(b, id_offset, 1234); le(b, id_offset+4, 16);
        put_row(b, 2, id_offset, 8, 0, 0, 0, 0);
        auto append = [&](uint32_t index, const std::vector<uint8_t>& raw,
                          uint16_t extra, uint8_t flags, uint8_t stream, uint32_t next) {
            const auto offset = b.size();
            b.insert(b.end(), raw.begin(), raw.end());
            put_row(b, index, offset, static_cast<uint32_t>(raw.size()), extra, flags, stream, next);
        };
        append(18, tail_raw, 0, 1, 255, 0);
        append(16, head_raw, 0, 3, 7, 20);
        append(20, middle_raw, 8, 1, 0, 18);
        append(21, tail_raw, 0, 1, 0, 0); // ordinary, unlinked used row
        return b;
    }
};
template<typename F> bool rejects(F&& f) {
    try { f(); } catch (const std::exception&) { return true; }
    return false;
}
}

CM_TEST(native_dat, stream_chain_uses_native_indices_and_stream_ids) {
    StreamFixture fixture; TempDat f; f.write(fixture.dat_bytes()); Gw2Dat dat;
    load_dat_file(dat, f.path.string());
    CHECK_EQ(get_by_base_id(dat,1234),16u);
    const auto& head=dat.mft_data_list[15];
    CHECK_EQ(head.flags(),3u); CHECK_EQ(head.stream_id(),7u);
    CHECK_EQ(head.next_stream(),20u); CHECK(head.first_stream());
    CHECK_EQ(dat.mft_data_list[19].extra_bytes(),8u);
    CHECK(collect_archive_stream_chain(dat,15)==std::vector<uint32_t>({15,19,17}));
    CHECK_EQ(select_archive_stream(dat,15,7),15u);
    CHECK_EQ(select_archive_stream(dat,15,0),19u);
    CHECK_EQ(select_archive_stream(dat,15,255),17u);
    CHECK(rejects([&]{ (void)select_archive_stream(dat,15,8); }));
    CHECK(rejects([&]{ (void)collect_archive_stream_chain(dat,19); }));
    CHECK(rejects([&]{ (void)collect_archive_stream_chain(dat,0); }));
    CHECK(rejects([&]{ (void)collect_archive_stream_chain(dat,UINT32_MAX); }));
    CHECK(collect_archive_stream_chain(dat,20)==std::vector<uint32_t>({20}));
}

CM_TEST(native_dat, stream_reads_do_not_concatenate_or_share_crc_state) {
    StreamFixture fixture; TempDat f; f.write(fixture.dat_bytes()); Gw2Dat dat;
    load_dat_file(dat, f.path.string());
    auto selected=read_archive_stream(dat,15,0);
    CHECK_EQ(selected.mft_index,19u); CHECK_EQ(selected.bytes,fixture.middle);
    CHECK_EQ(read_archive_stream(dat,15,7).bytes,fixture.head);
    CHECK_EQ(read_archive_stream(dat,15,255).bytes,fixture.tail);
    CHECK_EQ(read_archive_stream(dat,15,0,ArchiveStreamMode::Raw).bytes,fixture.middle_raw);
    CHECK_EQ(read_archive_stream(dat,15,0,ArchiveStreamMode::Method0).bytes,fixture.middle);
    CHECK_EQ(read_archive_stream(dat,15,7,ArchiveStreamMode::Stored).bytes,fixture.head);
    CHECK_EQ(read_archive_stream(dat,20,0).bytes,fixture.tail);
    CHECK_EQ(extract_compressed_data(dat,15),fixture.head_raw);

    // +0x0C interpretation is not settled: explicit codec overrides must work.
    dat.mft_data_list[15].compression_flag=3;
    CHECK_EQ(read_archive_stream(dat,15,7,ArchiveStreamMode::Stored).bytes,fixture.head);
    dat.mft_data_list[19].compression_flag=0;
    CHECK_EQ(read_archive_stream(dat,15,0,ArchiveStreamMode::Method0).bytes,fixture.middle);
    auto damaged=fixture.dat_bytes();
    damaged.at(static_cast<size_t>(dat.mft_data_list[19].offset))^=1;
    f.write(damaged);
    CHECK(rejects([&]{(void)read_archive_stream(dat,15,0,ArchiveStreamMode::Method0);}));
    CHECK_EQ(read_archive_stream(dat,15,7,ArchiveStreamMode::Stored).bytes,fixture.head);
    CHECK_EQ(read_archive_stream(dat,15,0,ArchiveStreamMode::Raw).bytes.size(),fixture.middle_raw.size());
}

CM_TEST(native_dat, stream_chain_rejects_malformed_links) {
    StreamFixture fixture; TempDat f; f.write(fixture.dat_bytes()); Gw2Dat dat;
    for (int i=0;i<9;++i) {
        auto b=fixture.dat_bytes();
        switch(i) {
        case 0: le(b,row_at(18)+16,16); break; // cycle to head
        case 1: le(b,row_at(20)+16,20); break; // self-loop
        case 2: le(b,row_at(20)+16,UINT32_MAX); break;
        case 3: le(b,row_at(20)+16,2); break; // reserved row
        case 4: le(b,row_at(20)+14,0,1); break; // unused link
        case 5: le(b,row_at(20)+14,3,1); break; // another head
        case 6: le(b,row_at(20)+15,7,1); break; // duplicate stream ID
        case 7: le(b,row_at(20),UINT64_MAX,8); break; // invalid payload region
        case 8: le(b,row_at(18)+12,65535,2); break; // extraBytes > size
        }
        f.write(b); load_dat_file(dat,f.path.string());
        CHECK(rejects([&]{(void)collect_archive_stream_chain(dat,15);}));
        // Asking for the first stream cannot bypass a malformed later link.
        CHECK(rejects([&]{(void)select_archive_stream(dat,15,7);}));
    }
}

CM_TEST(native_dat, stream_scan_counts_and_bounds_examples) {
    StreamFixture fixture; TempDat f; f.write(fixture.dat_bytes()); Gw2Dat dat;
    load_dat_file(dat,f.path.string());
    auto scan=scan_archive_streams(dat,1);
    CHECK_EQ(scan.used_rows,size_t(4));
    CHECK_EQ(scan.used_rows_with_links,size_t(2));
    CHECK_EQ(scan.used_rows_with_nonzero_stream,size_t(2));
    CHECK_EQ(scan.linked_heads,size_t(1)); CHECK_EQ(scan.valid_chains,size_t(1));
    CHECK_EQ(scan.longest_chain,size_t(3)); CHECK_EQ(scan.invalid_chains,size_t(0));
    CHECK_EQ(scan.unclaimed_linked_rows,size_t(0)); CHECK_EQ(scan.examples.size(),size_t(1));
    CHECK(scan.examples[0].indices==std::vector<uint32_t>({15,19,17}));
    CHECK(scan_archive_streams(dat,0).examples.empty());
    auto b=fixture.dat_bytes();
    // Another head claiming the same tail; a third head with a bad link.
    put_row(b,21,dat.mft_data_list[20].offset,dat.mft_data_list[20].size,0,3,1,18);
    put_row(b,22,dat.mft_data_list[20].offset,dat.mft_data_list[20].size,0,3,2,100);
    f.write(b); load_dat_file(dat,f.path.string()); scan=scan_archive_streams(dat,1);
    CHECK_EQ(scan.linked_heads,size_t(3)); CHECK_EQ(scan.valid_chains,size_t(2));
    CHECK_EQ(scan.invalid_chains,size_t(1)); CHECK_EQ(scan.shared_rows,size_t(1));
    CHECK_EQ(scan.unclaimed_linked_rows,size_t(1)); CHECK_EQ(scan.examples.size(),size_t(1));
    CHECK_EQ(scan.errors.size(),size_t(1)); CHECK_EQ(scan.errors[0].head_index,21u);
}

CM_TEST(native_dat, metadata_checks_use_native_crc_ranges) {
    auto b = StreamFixture{}.dat_bytes();
    le(b, 8, 0xcaba0001); le(b, 12, 512);
    le(b, 44, 7); // sequence
    put_row(b, 3, stream_mft_offset, 24 * stream_mft_count, 0, 1, 0, 0);
    // Construct an independent contiguous CRC input excluding native slot 3.
    std::vector<uint8_t> checksum(b.begin()+40, b.begin()+40+72);
    checksum.insert(checksum.end(), b.begin()+40+96, b.begin()+40+24*stream_mft_count);
    le(b, row_at(3)+20, castlemist::cmp::crc32c(checksum.data(),checksum.size()));
    le(b, 16, castlemist::cmp::crc32c(b.data(),16));
    TempDat f; f.write(b); Gw2Dat dat; load_dat_file(dat,f.path.string());
    const auto& c=dat.metadata_checks;
    CHECK(c.header_crc_matches); CHECK(c.header_block_size_valid);
    CHECK(c.mft_crc_available); CHECK(c.mft_crc_matches);
    CHECK(c.mft_self_row_matches); CHECK(c.mft_size_matches_count);
    CHECK(c.mft_reserved_count_valid); CHECK(c.mft_reserved08_zero);
    CHECK(c.directory_size_multiple_of_8);
    CHECK_EQ(c.directory_targets_out_of_range,size_t{0});
    CHECK_EQ(dat.mft_header.sequence,7u);
    CHECK_EQ(dat.dat_header.block_size(),512u);
    b[row_at(17)+20] ^= 1; // included in MFT checksum
    f.write(b); load_dat_file(dat,f.path.string());
    CHECK(!dat.metadata_checks.mft_crc_matches);
    CHECK(dat.metadata_checks.header_crc_matches);
    b[8] ^= 1; // included in header checksum
    f.write(b); load_dat_file(dat,f.path.string());
    CHECK(!dat.metadata_checks.header_crc_matches);
}

CM_TEST(native_dat, directory_unused_slots_and_crc) {
    auto b = StreamFixture{}.dat_bytes();
    // Relocate the raw directory to EOF; exercise the same interior hole as
    // the retail archive, plus malformed rows and the upper valid boundary.
    const auto offset = b.size();
    const std::pair<uint32_t, uint32_t> rows[] = {
        {3126754, 16}, {0, 0}, {3126752, 22}, {0, 18},
        {123, 0}, {456, 23}, {2778058, 16}
    };
    b.resize(offset + 8 * std::size(rows));
    for (size_t i = 0; i < std::size(rows); ++i) {
        le(b, offset + 8*i, rows[i].first);
        le(b, offset + 8*i + 4, rows[i].second);
    }
    put_row(b, 2, offset, 8 * std::size(rows), 0, 3, 0, 0);
    // Independently calculated checksums of the complete on-disk bytes.
    constexpr uint32_t castagnoli = 0x7406fed8;
    constexpr uint32_t ieee = 0xd577e6c9;
    le(b, row_at(2)+20, castagnoli);
    TempDat f; Gw2Dat dat;
    f.write(b); load_dat_file(dat, f.path.string());
    const auto& check = dat.metadata_checks;
    CHECK(check.directory_crc_matches);
    CHECK(!check.directory_crc_uses_legacy);
    CHECK_EQ(check.directory_crc_stored, castagnoli);
    CHECK_EQ(check.directory_crc32c_computed, castagnoli);
    CHECK_EQ(check.directory_crc32_computed, ieee);
    CHECK_EQ(check.directory_record_count, size_t(7));
    CHECK_EQ(check.directory_unused_slots, size_t(2));
    CHECK_EQ(check.directory_unused_nonzero_targets, size_t(1));
    CHECK_EQ(check.directory_targets_out_of_range, size_t(2));
    CHECK_EQ(dat.mft_file_id_data_list.size(), size_t(3));
    CHECK_EQ(dat.mft_base_id_data_list.size(), size_t(2));
    CHECK_EQ(get_by_base_id(dat, 3126752), 22u);
    CHECK_EQ(get_by_base_id(dat, 3126754), 16u);
    CHECK_EQ(get_by_base_id(dat, 0), 0u);
    CHECK_EQ(get_by_base_id(dat, 123), 0u);
    CHECK_EQ(get_by_base_id(dat, 456), 0u);
    CHECK(get_by_file_id(dat, 0).empty());
    CHECK(get_by_file_id(dat, 18).empty());
    CHECK(get_by_file_id(dat, 16)==std::vector<uint32_t>({2778058,3126754}));

    le(b, row_at(2)+20, ieee);
    f.write(b); load_dat_file(dat, f.path.string());
    CHECK(dat.metadata_checks.directory_crc_matches);
    CHECK(dat.metadata_checks.directory_crc_uses_legacy);

    // Corruption in an unused slot still affects the raw checksum.
    b[offset+8+4] ^= 1;
    f.write(b); load_dat_file(dat, f.path.string());
    CHECK(!dat.metadata_checks.directory_crc_matches);
    CHECK(!dat.metadata_checks.directory_crc_uses_legacy);
    CHECK_EQ(dat.metadata_checks.directory_unused_slots, size_t(2));
    CHECK_EQ(dat.mft_file_id_data_list.size(), size_t(3));
}
