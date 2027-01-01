#pragma once

#include <cmath>

namespace castlemist::core {

// GW2 placement matrix in the client's column-vector convention. The preview
// transposes this for row vectors. Map packfiles store negative Z toward the sky.
struct MapTransform {
    float m[3][4];

    MapTransform(const float pos[3], const float rot[3], float scale) {
        const float cx = std::cos(rot[0]), sx = std::sin(rot[0]);
        const float cy = std::cos(rot[1]), sy = std::sin(rot[1]);
        const float cz = std::cos(rot[2]), sz = std::sin(rot[2]);
        m[0][0] = scale * (cz*cy - sz*sx*sy);
        m[0][1] = scale * (cz*sx*sy + sz*cy);
        m[0][2] = scale * (-cx*sy);
        m[1][0] = scale * (-cx*sz);
        m[1][1] = scale * (cz*cx);
        m[1][2] = scale * sx;
        m[2][0] = scale * (sz*sx*cy + cz*sy);
        m[2][1] = scale * (sz*sy - cz*sx*cy);
        m[2][2] = scale * (cy*cx);
        for (int i = 0; i < 3; ++i) m[i][3] = pos[i];
    }
};

} // namespace castlemist::core
