# TWIN14 - where a THUG1 career first rounds differently from THUG1

NOT tested by hand in the game yet. The twin replays below are the only runs.

## Records added (both games)
- K line: ` pb= ub= fb=`, the skater's position, up and facing as float bits at the frame's end (ours
  src/devtools/twin.cpp; THUG1 tools/physrec/recorder/twin_thug1.cpp at skater +0x40 / +0x70 / +0x80).
- `wa=` (the wall-ahead check): the position before > after, the feeler's start / end, the hit point, normal and
  skatable byte, all as bits. Ours: src/game/rider/core_ground.cpp. THUG1: its core +0x208 / +0x218 / +0x120 /
  +0x130 / +0x228.
- `gc=` (the ground check) gains `start` / `end` / `now` / `facing_now`. In THUG1 it is appended in the same order as
  wa=.
- `fe=` (the frame-end feeler): the position before > after, start, end and hit. Ours:
  adjust_physics_component.cpp keep_above_ground. THUG1: a wrapper for THUG.exe 0x0055B530, installed at its call
  0x0055BC52.
- `ck=` marks: `#<pos bits>` / `@<facing bits>` after a mark wherever they changed (collision_events.cpp).
- THUG1's x87 precision, logged once: `0x20000` (_PC_24). Both games run their physics at 24 bits.
- Compare tool (scratch): cmpbits.py compares pb/ub/fb and the notes field by field.

## Split 1 - the line-triangle test's order of operations (fixed)
Replay A (20261224-170303) before the fix: positions identical to frame 10; K11 `fe` had identical inputs but
`hit_at.y` 1 ULP apart (c21f300c vs c21f300d). Lead B's first split (K12/K13 `hit_at.y`) is the same kind.

THUG.exe 0x00415C70 (called by THUG1's world, object and instance line tests 0x00419310, 0x004195D0 and
0x0043D360) against THUG2's 0x0040B420 (ours, coll_tests.cpp ray_hits_triangle):

| sum | THUG1 | THUG2 |
|---|---|---|
| determinant | x, y, z | z, x, y |
| u | x, y, z | z, y, x |
| v | x, y, z | z, x, y |
| distance's dot (THUG1 via 0x00402110) | y, x, z | z, y, x |

1.00001 is a double in THUG1 (0x0062E2F8) and a float in THUG2. Everything else (bounds, the hit point 0x00418BD0,
the normal, normalise 0x00403820) matches.

Rule: a THUG1 career's line-triangle test runs in THUG1's order. EngineDifference
`kLineTriangleSumsInAxisOrder` ("line_triangle_sums_in_axis_order") selects `render::CollisionMaths::kThug1`
(collision_state.h; coll_tests.cpp `thug1_ray_hits_triangle`; coll_line.cpp's normal takes THUG2's path for it).
It covers every line test, because all of THUG1's call that one function and all of ours call ray_hits_triangle.
The pipeline's THUG1 ENGINE_FACTS names it, so every THUG1 career gets it.

Result: replay A's positions now match bit for bit to frame 36, with no position difference at all before frame 37.

## Split 2 - the matrix square-up's dot products (fixed and built; not replayed yet)
Replay A after fix 1: K21 `fb.z` is 3e982679 in THUG1 and 3e982677 in ours. The facing was unchanged through every
mark up to `adjusted`, so it changes in the frame's finish (finalize_physics.cpp, 0x00511080:
`square_up_axes(1)`). THUG.exe 0x00404C60, THUG1's square-up, is THUG2's 0x00405170 except that its two dot
products are summed y, x, z, each stored as a float (0x00404C84-0x00404CDD); THUG2's are summed z, y, x. Those two
dots choose which row is rebuilt first. The cross products and the normalise are the same.

Rule: a THUG1 career's square-up sums its dots in THUG1's order. EngineDifference `kSquareUpDotsSumYXZ`
("square_up_dots_sum_y_x_z") selects `maths::SquareUpSums::kYxz` (base/maths/mat4.h). It covers every caller of
Mat4::square_up_axes (the skater, peds, cars, cameras), as THUG1's callers all use 0x00404C60.

## Other
- TWIN12's branch doesn't build on its own: core_physics.cpp uses kGroundSnapReachLeastOnly, which its
  career_physics.h never declares. The leftover use is removed here, as TWIN12's record says "no engine change".
- Frame-end feeler: THUG1 0x0055B530 uses 0.001 as a double (the up nudge and least height); ours uses the float
  0.001F. No split traced to it so far; left as is.
- A candidate, not yet seen in a split: THUG1's dot function 0x00402110 sums y, x, z, and our dot_vec sums x, y, z.
  Whether THUG1 calls it wherever THUG2 calls dot_vec is unverified, so it is left until a replay shows it.

## Replays with both fixes (b33d8f521, 2026-12-25)
- Fix 2 holds. Replay A (20261224-170303) is bit-identical in pb/ub/fb and every wa/gc/fe field through frame 205;
  before fix 2 it split at frame 21, before fix 1 at frame 11.
- Replay B (20261224-122207) is bit-identical through frame 146; before the fixes it split at frame 12.
- The next split looks the same in both, A at K206 and B at K147. The previous frame ends bit-equal, but the position
  the wall-ahead check starts from has x one float step apart (A 450f7b61 / ours 450f7b60; B 44f3a182 / ours
  44f3a181). Everything after follows from that. So it is the frame's move, `pos += frame_length * vel`
  (core_ground.cpp, 0x00501DB0's step), which is a plain float multiply-add in ours. That points at the velocity's last
  bit: the speed and velocity the traces print agree to 5 decimals, so ground gravity / apply_ground_friction / the
  speed cap are the candidates. The traces have no velocity bits, so this isn't pinned down yet. Next round: a `vb=`
  (velocity bits) at each mark in both games, then compare the step that changes it with THUG1's code.
- Traces: out/r14c/ (a_*.trace, b_*.trace). B's game was closed at frame ~9870 when it passed 6 GB.

## Still to do
- THUG2-4's overlay was rebuilt from this branch with make_menu_level (it carries both new flags). The lock has
  been released.
