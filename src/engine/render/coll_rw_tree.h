#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "base/maths/vec4.h"

// NOT ORIGINAL (round PHYS9) - THPS3's collision trees, for the THPS3 career's line tests (CollisionMaths::kRenderWare,
// collision_state.h).
//
// THPS3's line tests (RenderWare 3's, THPS3.exe 0x0051D190) didn't try every triangle of a world sector the line's box
// met: each sector carried a collision tree (its collision plugin's data, read by 0x0051CF80 / 0x0051EC00), and the
// test walked it (0x0051ED40) and tried the triangles of the leaves the line reached, leaf by leaf. A node splits on
// one axis with two values - its left child holds what lies at or below the first, its right child what lies at or
// above the second (the two overlap) - and the walk tells the sides apart by the sign bit of the line's ends minus each
// value, so an end exactly on a value is above it: a line lying exactly on a split goes to the right child only, and
// the faces of the left one are never tried. The converter writes each sector's tree beside the level's collision
// (<level>.rwtree.xbx - tools/pipeline's THPS3 converter, collisionTrees: its leaves in the collision object's face
// indices); the scene loads it with its collision.
namespace render::rw_trees {

// The trees of a scene's collision file (`data`, `size`: the .rwtree file), replacing any it had. A malformed file
// is refused whole (false).
bool load(const void* scene, const uint8_t* data, size_t size);
void unload(const void* scene);
// How many trees `scene` has.
[[nodiscard]] uint32_t count(const void* scene);

// The faces THPS3's walk tries for `line` in the collision object `checksum` of `face_count` faces, in its order, in
// `out`. False when no loaded tree is that object's (none, or made for another face count): the caller tries its own.
bool faces_for_line(uint32_t checksum, uint32_t face_count, const maths::Seg& line, std::vector<uint16_t>& out);

} // namespace render::rw_trees
