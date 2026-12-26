#include "test_framework.h"
#include "npc_fixture.h"
#include "castlemist/core/npc_data.h"
#include "castlemist/core/content_pack.h"
#include <exception>
using namespace castlemist::npc;
namespace f=npc_fixture;
namespace {template<class F> bool rejects(F&& fn){try{fn();}catch(const std::exception&){return true;}return false;}}
CM_TEST(npc, species_filter_retains_empty_reference_records_and_guid){
    auto b=f::content();auto c=castlemist::core::read_content_pack(b,true,false,species_type);
    CHECK(c.valid);CHECK_EQ(c.records.size(),size_t(2));CHECK_EQ(c.records[0].uid,123u);
    CHECK_EQ(c.records[1].uid,125u);CHECK(c.records[1].file_indices.empty());CHECK_EQ(c.records[0].guid[0],1);CHECK_EQ(c.records[1].guid[0],3);
    CHECK_EQ(c.files[0],101u);CHECK_EQ(c.records[0].file_indices[0],0u);
    CHECK_EQ(c.records[0].name_text_id,2u);CHECK_EQ(c.records[1].name_text_id,1u);
    auto short_pack=castlemist::core::read_content_pack(f::content(404),true,false,species_type);
    CHECK_EQ(short_pack.records.size(),size_t(2));
    CHECK_EQ(short_pack.records[0].name_text_id,0u); // +404 starts the next GUID
    CHECK_EQ(guid_hex(c.records[0].guid),std::string("01000000000000000000000000000000"));
    f::le(b,28+200+16,66);auto bad=castlemist::core::read_content_pack(b,true,false,species_type);CHECK_EQ(bad.skipped_records,size_t(1));CHECK_EQ(bad.records.size(),size_t(1));
}
CM_TEST(npc, manifest_resolves_slots_not_consecutive_file_ids){
    for(int w:{4,8}){auto m=read_manifest(f::manifest(w));CHECK_EQ(m.span,2u);CHECK_EQ(m.file_for(1,0),102u);CHECK_EQ(m.file_for(2,0),103u);CHECK_EQ(m.file_for(0,1),104u);CHECK_EQ(m.file_for(4,0),0u);CHECK_EQ(m.file_for(0,2),0u);}
}
CM_TEST(npc, voice_mapping_and_banks_are_separate_namespaces){
    auto m=read_voices(f::voice_map());CHECK_EQ(m.size(),size_t(3));CHECK_EQ(m[0].text_id,1u);CHECK_EQ(m[0].voice_id,9001u);
    auto b=read_bank_index(f::banks());CHECK_EQ(b.size(),size_t(2));CHECK_EQ(b[0][0],105u);CHECK_EQ(b[1][0],106u);
}
CM_TEST(npc, scene_versions_preserve_guid_and_tokens_without_speaker_inference){
    for(int v:{34,35,36})for(int w:{4,8}){auto s=read_scene(f::scene(v,w));CHECK(s.supported);CHECK_EQ(s.species.size(),size_t(1));CHECK_EQ(s.species[0].species[0],1);CHECK_EQ(s.species[0].name_token,v==34?0ull:111ull);CHECK_EQ(s.species[0].model_token,222ull);CHECK_EQ(s.species[0].variant_token,333ull);CHECK_EQ(s.text[0].index,42u);CHECK_EQ(s.text[0].voice_id,9001u);CHECK(s.text[0].inline_text==L"Hi");}
    CHECK(!read_scene(f::scene(33)).supported);
}
CM_TEST(npc, exact_audio_array_bounds_and_versions){
    for(int v:{0,1,2})for(int w:{4,8}){auto b=f::bank(v,w);auto c=read_voice_clips(b);CHECK_EQ(c.size(),size_t(2));CHECK_EQ(c[0].voice_id,9001u);CHECK_EQ(c[0].record,0u);CHECK_EQ(c[0].size,size_t(3));CHECK_EQ(b[c[0].offset],1);CHECK_EQ(c[1].voice_id,9002u);CHECK_EQ(b[c[1].offset],7);
        auto direct=read_voice_clips(f::bank(v,w,true));CHECK_EQ(direct.size(),size_t(1));CHECK_EQ(direct[0].voice_id,9001u);}
    auto b=f::bank();f::le(b,28+40+36+4,1000);CHECK(rejects([&]{read_voice_clips(b);}));
    b=f::bank();f::le(b,16,8+170);CHECK(rejects([&]{read_voice_clips(b);}));
    b=f::bank(3);CHECK(rejects([&]{read_voice_clips(b);}));
}
CM_TEST(npc, raw_strings_preserve_locked_slots){
    auto b=f::strings();auto s=read_raw_strings(b,2);CHECK_EQ(s.size(),size_t(2));CHECK(s[0].text==L"Hi");CHECK(!s[0].locked);CHECK(s[1].locked);CHECK_EQ(s[1].slot,1u);
    b.pop_back();CHECK(rejects([&]{read_raw_strings(b,2);}));
}
