// The walk code's interpolation helper (see walk_lerp.h). Floating point follows the original's x87 code: values it
// keeps on the x87 stack are doubles here, values it stores are floats.

#include "base/maths/x87.h"
#include "engine/objects/walk_lerp.h"

#include "base/maths/vec4.h"

// 0x0043D990
maths::Vec4* walk::get_lerp(maths::Vec4* out, const maths::Vec4* a, const maths::Vec4* b, float blend)
{
    const maths::X87 dx = maths::X87(b->x) - a->x;
    const maths::X87 dy = maths::X87(b->y) - a->y;
    auto dz = static_cast<float>(maths::X87(b->z) - a->z);
    auto dw = static_cast<float>(maths::X87(b->w) - a->w);
    auto sx = static_cast<float>(dx * blend);
    auto sz = static_cast<float>(maths::X87(dz) * blend);
    auto sw = static_cast<float>(maths::X87(dw) * blend);
    out->w = static_cast<float>(maths::X87(sw) + a->w);
    out->x = static_cast<float>(maths::X87(sx) + a->x);
    out->y = static_cast<float>((dy * blend) + a->y);
    out->z = static_cast<float>(maths::X87(sz) + a->z);
    return out;
}
