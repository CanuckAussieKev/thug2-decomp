// NOT ORIGINAL - a spine transfer's lean in a career whose game leaned (spine_lean.h).

#include "base/maths/x87.h"
#include "game/rider/spine_lean.h"

#include <cmath>
#include <unordered_map>

#include "base/maths/vec4.h"
#include "game/rider/career_physics.h"

namespace skater::spine_lean {

namespace {

// Each skater's lean axis while its transfer leans.
std::unordered_map<const SkaterPhysicsModule*, maths::Vec4>& axes()
{
    static std::unordered_map<const SkaterPhysicsModule*, maths::Vec4> kept;
    return kept;
}

} // namespace

void start(const SkaterPhysicsModule* core, bool lean, const maths::Vec4& out, const maths::Vec4& target_normal)
{
    if (!lean) {
        stop(core);
        return;
    }
    // THPS4.exe 0x004B93A0: the target's normal less the skater's flattened up, flattened and normalised (left as it
    // is at length 0), then crossed with the world's up.
    maths::Vec4 way = {.x = static_cast<float>(maths::X87(target_normal.x) - out.x),
                       .y = 0.0F,
                       .z = static_cast<float>(maths::X87(target_normal.z) - out.z),
                       .w = 0.0F};
    const maths::X87 length = maths::x87fn::sqrt((maths::X87(way.x) * way.x) + (maths::X87(way.z) * way.z));
    if (length > 0.0) {
        const maths::X87 inverse = 1.0 / length;
        way.x = static_cast<float>(way.x * inverse);
        way.z = static_cast<float>(way.z * inverse);
    }
    axes()[core] = {.x = -way.z, .y = 0.0F, .z = way.x, .w = 0.0F};
}

void stop(const SkaterPhysicsModule* core) { axes().erase(core); }

const maths::Vec4* axis(const SkaterPhysicsModule* core)
{
    // (round PHYS4) none outside such a career, whatever was kept: THUG2's modes never read one
    if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kSpineLean)) {
        return nullptr;
    }
    auto it = axes().find(core);
    return it == axes().end() ? nullptr : &it->second;
}

} // namespace skater::spine_lean
