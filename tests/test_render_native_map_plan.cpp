#include "test_framework.h"
#include "detail/native_map_plan.h"
#include "detail/math.h"
#include <limits>
using namespace castlemist::gw2bgfxview::detail;

static MapFilePlacement placement(uint32_t id,float x,int layer=0) {
    MapFilePlacement p; p.fileId=id;p.instance.pos[0]=x;p.instance.layer=layer;return p;
}
CM_TEST(native_map_plan, groups_instances_by_file_id_across_layers) {
    NativeMapPlan p;
    p.add(placement(10,50));p.add(placement(10,100,4));p.add(placement(10,200,3));
    CHECK(p.placements.size()==3); CHECK(p.jobs.size()==1); CHECK(p.jobs.at(10).placements.size()==3);
}
CM_TEST(native_map_plan, terrain_first_props_then_enabled_zones) {
    NativeMapPlan p;p.add(placement(5,100));p.add(placement(6,1,3));p.add(placement(7,10,4));
    float eye[3]{};
    CHECK(p.next(eye)==7);p.jobs.at(7).status=NativeMapJob::Status::Ready;
    p.layers[3]=true;
    CHECK(p.next(eye)==5);p.jobs.at(5).status=NativeMapJob::Status::Ready;
    CHECK(p.next(eye)==6);p.layers[3]=false;CHECK(p.next(eye)==0);
}
CM_TEST(native_map_plan, reprioritizes_and_never_retries_finished_jobs) {
    NativeMapPlan p;p.add(placement(5,100));p.add(placement(7,10));p.add(placement(8,11));
    float eye[3]={0,0,0};CHECK(p.next(eye)==7);
    eye[0]=99;CHECK(p.next(eye)==5);p.jobs.at(5).status=NativeMapJob::Status::Loading;
    CHECK(p.next(eye)==8);p.jobs.at(8).status=NativeMapJob::Status::Failed;
    CHECK(p.next(eye)==7);p.jobs.at(7).status=NativeMapJob::Status::Budget;CHECK(p.next(eye)==0);
}
CM_TEST(native_map_plan, ignores_invalid_transforms_and_respects_layer_visibility) {
    NativeMapPlan p;p.add(placement(0,0));p.add(placement(10,0,7));
    p.add(placement(10,std::numeric_limits<float>::infinity()));
    auto bad=placement(11,1);bad.instance.scale=0;p.add(bad);
    p.add(placement(12,20,4));float eye[3]{};
    CHECK(p.placements.size()==1);CHECK(p.next(eye)==12);
    p.layers[4]=false;CHECK(p.next(eye)==0);
}
CM_TEST(native_map_plan, transforms_match_existing_map_math) {
    auto p=placement(10,15);p.instance.pos[1]=20;p.instance.pos[2]=-30;p.instance.scale=2;
    auto w=castlemist::render::sceneWorld(p.instance.pos,p.instance.rot,p.instance.scale);
    auto c=castlemist::render::transformPoint({1,2,3},w);
    CHECK(c.x==17);CHECK(c.y==24);CHECK(c.z==-24);
}
