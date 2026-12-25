#pragma once

// NOT ORIGINAL - the collision queries' state shared between their files (the original's globals). The header is the
// render subsystem's own: other subsystems use its functions (set_current_cache).

#include <cstdint>

#include "base/maths/vec4.h"
#include "engine/memory/arena_alloc.h"

namespace render {

class HitMeshCache;
} // namespace render

namespace objects {
class GameEntity;
} // namespace objects

namespace render {

// The movable objects' list (its head; made by the start-up initialisers), whether a caller (0x00410930) wants the
// farthest hit rather than the nearest, and the cache queries use when the feeler has none. Made on first use, never
// destroyed (collision_state()).
class CollisionState {
public:
    memory::ListNode& movables() { return movables_; }
    [[nodiscard]] const memory::ListNode& movables() const { return movables_; }
    [[nodiscard]] bool want_farthest() const { return want_farthest_; }
    void set_want_farthest(bool value) { want_farthest_ = value; }
    [[nodiscard]] HitMeshCache* current_cache() const { return current_cache_; }
    void set_current_cache(HitMeshCache* value) { current_cache_ = value; }
    // NOT ORIGINAL (round T4DIFFS1) - a movable whose owner the movables' walk passes over while set (THPS4.exe's
    // 0x00AB5A44, set by its ground check 0x004BBD40 around its feeler while skitching: the skitched object's
    // collision; read by the walk at 0x0041D7AB / 0x0041D88C). Null: none - THUG2's walk.
    [[nodiscard]] const objects::GameEntity* ignored_owner() const { return ignored_owner_; }
    void set_ignored_owner(const objects::GameEntity* owner) { ignored_owner_ = owner; }

private:
    memory::ListNode movables_{};
    bool want_farthest_{};
    HitMeshCache* current_cache_{};
    const objects::GameEntity* ignored_owner_{};
};
CollisionState& collision_state();

// NOT ORIGINAL (round PHYS7) - the line tests' triangle maths:
//   kThug2 - THUG2's (ray_hits_triangle 0x0040B420's test, the hit face's normal made unit by its length);
//   kRenderWare - RenderWare 3's, as THPS3's collision did it (THPS3.exe 0x0051D690, the world's triangles):
//     - the line meets a triangle up to 1e-5 of its size past each edge and each end of the line (the bounds
//       -1e-5 x det and (1 + 1e-5) x det; THUG2: 0 and 1.00001 x det), any determinant over 1e-8 (THUG2: 0.03) - on a
//       seam between two faces both are met, and the nearer is the hit (the later one when they tie);
//     - every operation in floats: THPS3's x87 ran at Direct3D's 24-bit precision, as THUG2's did
//       (base/maths/fpu_precision.h) - worked in doubles, a seam's other face comes out nearer;
//     - the hit point along the line as THPS3.exe's world-line callback 0x004126C0 works it;
//     - the normal made unit by the inverse square root of its squared length read from a 4096-entry table
//       (THPS3.exe 0x00558BB0, the table made at 0x00558D00): unit only to about 6e-5 - flat ground's up comes out
//       1.00009 or so, and the skater's up row with it (its other intersection tests and the atomics' use the same).
//   kThug1 - (round TWIN14) THUG2's test in THUG1's order of operations (THUG.exe 0x00415C70): each dot product summed
//     x, y, z (the distance's y, x, z), p, the offset and q stored as floats - at 24 bits the hit's last bit;
//     everything else THUG2's (THUG1's world, object and instance line tests all call it).
// A ported career sets it while its game's engine is in use (game/rider/career_physics.h kRenderWareCollision,
// kLineTriangleSumsInAxisOrder).
enum class CollisionMaths : uint8_t {
    kThug2,
    kRenderWare,
    kThug1,
};
void set_collision_maths(CollisionMaths rule);
[[nodiscard]] CollisionMaths collision_maths();
// A face normal (unnormalised) made unit by the rule in use.
void make_face_normal_unit(maths::Vec4& normal);

} // namespace render
