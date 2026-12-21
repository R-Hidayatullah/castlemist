#pragma once

#include "castlemist/extract/model_types.h"

namespace castlemist::model {
struct CloudSystem;
struct Skeleton;
}

namespace castlemist::extract {
void copy_effects(const model::CloudSystem& fx, const model::Skeleton& rig, ModelPreview& out);
}
