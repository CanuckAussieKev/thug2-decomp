#pragma once

// NOT ORIGINAL (round BATCH14) - a spine transfer's lean in a career whose game leaned the skater over the spine at a
// constant rate (career_physics.h EngineDifference::kSpineLean: THPS4) instead of THUG2's eased slerp to the target's
// orientation.
//
// THPS4.exe: its break-vert transfer (0x004B93A0) sets the spine flag (+0x347C) and the lean's axis (+0xD0): the
// horizontal across the way from the skater's flattened up to the target's flattened normal - (-d.z, 0, d.x) for d
// the two's difference, flattened and normalised. Each frame in the air while the flag is set its air lean (0x004B8B90)
// turns the skater's matrix about that axis by -(Physics_Spine_Lean_stat x frame) while the matrix's up has a y above
// -0.05, and does nothing else (no slerp, no air lean).
//
// THUG2's component keeps the original's layout (+0x153C bytes), so the axis is kept here, by component, from the
// transfer's start (try_spine_transfer) until the next drop or transfer starts; rotate_in_acid_drop reads it while the
// drop flag is set.

#include "base/maths/vec4.h"

namespace skater {

class SkaterPhysicsModule;

namespace spine_lean {

// A spine transfer starts: with `lean` (the career's game leaned), the axis worked out from the skater's flattened up
// `out` and the target's normal `target_normal` is kept; without, anything kept is dropped.
void start(const SkaterPhysicsModule* core, bool lean, const maths::Vec4& out, const maths::Vec4& target_normal);
// Another drop starts (an acid drop): anything kept is dropped.
void stop(const SkaterPhysicsModule* core);
// The axis kept for `core`'s transfer, or null (THUG2's slerp turns the skater; always null outside a career with
// kSpineLean). Also read by the landing (round PHYS4: such a transfer lands as any landing).
[[nodiscard]] const maths::Vec4* axis(const SkaterPhysicsModule* core);

} // namespace spine_lean

} // namespace skater
