#include "test_framework.h"
#include "detail/hero_surface.h"
#include <iterator>
using namespace castlemist::ui::hero_surface;

CM_TEST(hero_surface, virtual_grid_hit_testing) {
    CHECK_EQ(maxScroll(0),0);
    CHECK_EQ(maxScroll(28),0);
    CHECK_EQ(maxScroll(29),1);
    CHECK_EQ(indexAt(inventory.x,inventory.y,0,100),0);
    CHECK_EQ(indexAt(inventory.x+cell,inventory.y,0,100),-1);
    CHECK_EQ(indexAt(inventory.x+cell+gap,inventory.y,2,100),9);
    CHECK_EQ(indexAt(inventory.x,inventory.y+6*(cell+gap),1,28),-1);
    CHECK_EQ(indexAt(inventory.x,inventory.y,0,0),-1);
}
CM_TEST(hero_surface, alpha_and_crop_match_viewport) {
    Surface s(4,4,0x0000ff);
    Texture t{1,2,1,{255,0,0,128,0,255,0,255}};
    s.blit(t,{1,1,2,2});
    CHECK_EQ(s.pixels[5],0x80007fu);
    CHECK_EQ(s.pixels[6],0x00ff00u);
    auto r=s.cropRgba({1,1,2,1});
    CHECK_EQ(r.size(),size_t(8));
    CHECK_EQ(int(r[0]),128); CHECK_EQ(int(r[2]),127); CHECK_EQ(int(r[3]),255); CHECK_EQ(int(r[5]),255);
}
CM_TEST(hero_surface, clipping_does_not_shift_uv) {
    Surface s(2,2,0);
    Texture t{1,2,1,{255,0,0,255,0,255,0,255}};
    s.blit(t,{-1,0,2,1});
    CHECK_EQ(s.pixels[0],0x00ff00u);
    CHECK_EQ(s.pixels[1],0u);
    s.blit(t,{0,0,2,1},{1,0,1,1});
    CHECK_EQ(s.pixels[1],0x00ff00u);
    s.blit(t,{0,1,2,1},{1,0,2,1});
    CHECK_EQ(s.pixels[2],0u);
}
CM_TEST(hero_surface, equipment_tiles_are_separate_from_paper_doll) {
    CHECK_EQ(std::size(slotRects),size_t(14));
    CHECK_EQ(std::size(defaultSlotArt),std::size(slotRects));
    int count=0;
    for(size_t i=0;i<std::size(slotRects);++i) {
        const auto r=slotRects[i];
        if(r.w==0) { CHECK(!r.contains(0,0)); continue; }
        ++count;
        CHECK(r.x>=0 && r.y>=0 && r.x+r.w<=width && r.y+r.h<=height);
        CHECK(r.x+r.w<=viewport.x || r.x>=viewport.x+viewport.w);
        CHECK(equipmentSlot(unsigned(i)));
        for(size_t j=i+1;j<std::size(slotRects);++j) {
            auto b=slotRects[j]; if(b.w==0) continue;
            CHECK(r.x+r.w<=b.x || r.x>=b.x+b.w || r.y+r.h<=b.y || b.y+b.h<=r.y);
        }
    }
    CHECK_EQ(count,9);
}
CM_TEST(hero_surface, appearance_is_not_equipment_and_shield_is_offhand) {
    for(unsigned slot:{5u,6u,12u,13u}) {
        CHECK(!equipmentSlot(slot)); CHECK_EQ(defaultSlotArt[slot],0u);
        CHECK(!sameEquipmentSlot(slot,slot));
    }
    CHECK(!equipmentSlot(14));
    CHECK(equipmentSlot(2)); CHECK(sameEquipmentSlot(1,2)); CHECK(sameEquipmentSlot(2,1));
    CHECK(!sameEquipmentSlot(0,2)); CHECK(!sameEquipmentSlot(3,2));
    for(unsigned slot:{0u,1u,2u,3u}) CHECK_EQ(defaultSlotArt[slot],0u);
}
CM_TEST(hero_surface, reference_geometry) {
    const auto r=artworkRect({37,37,54,54});
    CHECK_EQ(r.x,0); CHECK_EQ(r.y,0); CHECK_EQ(r.w,128); CHECK_EQ(r.h,128);
}

CM_TEST(hero_surface, artwork_scissor_preserves_neighbors) {
    Surface s(4,4,0x111111);
    Texture t{1,1,1,{255,0,0,255}};
    s.blit(t,{0,0,4,4},{0,0,1,1},255,{1,1,2,2});
    CHECK_EQ(s.pixels[0],0x111111u);
    CHECK_EQ(s.pixels[5],0xff0000u);
    CHECK_EQ(s.pixels[10],0xff0000u);
    CHECK_EQ(s.pixels[15],0x111111u);
}
