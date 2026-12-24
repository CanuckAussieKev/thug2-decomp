# TWIN15 - the velocity's last bit: THUG1's vector library and ground friction in their own order

NOT tested by hand in the game yet. Replayed in the twin (THUG2-4 + THUG1-twin8) only.

Branch worktree-agent-a0a7cd6e7fa6555ad (on TWIN14 c1bb337cd, a fast-forward). Pipeline commits on branch twin15 in
tools/pipeline (on twin14 83ce24c), not pushed.

## What TWIN14's traces already showed
- Replay A (20261224-170303): the F lines at 206 (the state after physics 205) already have v.z 49.318 (THUG1) /
  49.3179 (ours) while pb/ub/fb of 205 are bit-equal. So the velocity's last bit split in physics 205, and the
  position followed one move later (K 206 pos x 450f7b61 / 450f7b60).
- A's floor normal is (-0, 1, 0) at 205/206: flattening onto it is exact in any order. Its speed drops at the
  friction-side-feelers mark every frame (658.73 -> 657.86): the friction (auto_kick 1, so it runs).
- Replay B (20261224-122207) splits on a sloped floor (ground_n be7e9082,3f77ea9a,bc9a5d14 at 140-147).

## Cause 1 - the ground friction's products (A)
THUG.exe 0x00563B80 (the ground friction, from the ground step 0x0056DF80 at 0x0056E2BF) = THUG2's 0x00506DF0:
the stance friction 0x0055D650 -> 0x0055D100 (THUG2 0x004FE1F0), the slope turn 0x0055D6D0, the rolling friction
0x0055D860 (THUG2 0x004FE730). Same steps, other order of operations:

| | THUG1 | THUG2 (ours) |
|---|---|---|
| friction slowing | (rate x 60.0 x frame) x len2 (0x0055D16F-0x0055D187) | ((len2 x frame) x rate) x 60 |
| friction change's len2 | x, y, z, stored | z, x, y, unrounded |
| rolling length | x, y, z (0x0055D892-0x0055D8AC) | z, y, x |
| rolling scale | (rate x 60.0 x frame) / len, stored (0x0055D8DC-0x0055D8F0) | (frame / len) x rate x 60 |
| rolling change's len2 | x, y, z, stored | z, y, x |
| set_length (the friction's change) | 0x00434480: len and scale floats | 0x0042BBF0, ours worked at 53 bits |

At the 24-bit precision both games run at, the products' last bits differ: the velocity a float step apart after
each rolling frame. Rule: a THUG1 career's ground friction multiplies the rate first and sums x, y, z, as THUG.exe's.
EngineDifference kFrictionRateFirst ("friction_rate_first"): apply_friction / apply_wheel_drag
(core_physics_ground.cpp) take apply_friction_rate_first / apply_wheel_drag_rate_first. Every caller of the friction
(the ground friction, the speed cap's heavy air friction 0x00560E23, the stance friction) goes through these two
member functions in both games, so it covers every instance.

## Cause 2 - the vector library's sums (B)
THUG.exe's vector library vs THUG2's (pairs from round T1AUDIT's match):

| function | THUG1 | THUG2 | |
|---|---|---|---|
| flatten onto plane | 0x00405AD0: dot x, y, z, stored | 0x00406080: x, z, y | differs |
| align to plane | 0x00405B50 (via the flatten) | 0x004060F0 | differs through the flatten |
| project onto | 0x00405CA0: x, y, z, stored | 0x00406200: x, z, y | differs |
| change heading | 0x00405C10: len x, y, z | 0x004061A0: z, y, x | differs |
| angle between | 0x00405F50: units by 0x00403820, dot x, y, z, deg as double 57.29577791868205 | 0x00406460: z,x,y / z,y,x / dot z,x,y, float 57.2957763671875 | differs |
| set_length | 0x00434480: len, scale floats | 0x0042BBF0 (ours at 53 bits) | differs |
| unit 0x00403820, len 0x004037F0, len2 0x004037C0, dot 0x00402110, cross 0x004038A0 | | same as ours | same (a+b commutes) |
| turn around axis 0x00406150 | | | already round T1DIFFS1 (kTurnAngleInPlace + kTurnAngleSumsXyz) |

The ground step flattens gravity onto the floor (0x0056E118) and aligns the velocity to it (0x0056E09F) every
frame: on a sloped floor the last bits differ. Rule: in a THUG1 career the vector library computes in THUG.exe's
order. EngineDifference kVectorSumsXyz ("vector_sums_x_y_z") sets maths::VectorSums::kXyz (base/maths/vec4.h) for
the career (career_physics.cpp use(), like TWIN14's SquareUpSums): Vec4::flatten_onto_plane, project_onto,
change_heading, set_length and read_turn_angle take THUG1's form. It covers every caller of those library functions
(skater, peds, cars, cameras, objects), as THUG1's callers all call these. Not covered: code THUG2 inlined where
THUG1 called the library or the other way round (not audited), is_angle_beyond / get_distance /
get_distance_squared (no THUG1 counterpart found by the pairing), the Mat4 library beyond the square-up.

Both rules are data in the pipeline (career_physics.ts ENGINE_DIFFERENCES + THUG1's ENGINE_FACTS, test updated), so
every THUG1 career gets them; THUG2's modes and the THPS3/4 careers keep the kThug2 order / their own paths (the
difference defaults off, VectorSums::kThug2 is reset at every career change).

## Instrumentation
- Ours: ` vb=<label>:<x>,<y>,<z>` step notes (collision_events::note_velocity) at cap_in / cap_out (the speed
  cap), align_in / aligned (the floor align), gravity (before the friction), fsf (after the side feelers); ` gg=` the
  flattened gravity and the floor normal. ck= marks get `~<vel bits>` where the velocity changed.
- THUG1 (twin_thug1.cpp): the same notes from wrappers of the speed cap 0x00560CF0, the align call 0x0056E09F, the
  gravity flatten call 0x0056E118, the friction 0x00563B80 (entry) and the side feelers 0x00563BF0 (exit).
- Move step (task 2): THUG1's ground step stores frame x vel per component as floats (0x0056E2CB-0x0056E31x), then
  adds each to the position and stores it (0x0056E4FD-0x0056E522), before the wall-ahead check (0x0056E53A). Ours
  (core_ground.cpp: step = frame_length * v, then move_on_ground's adds) is the same operation in the same order, so
  the move was never the difference - its input, the velocity, was.
- tools/physrec/twin_bits.ts (+ test): TWIN14's cmpbits.py as a TypeScript tool, all note kinds (wa, gc, fe, vb, gg).
  `node tools/physrec/twin_bits.ts <thug1.trace> <ours.trace> 2` - on TWIN14's traces: A bit-identical K 2-205, B
  K 2-146 (as cmpbits).

## Checks
- x64 RelWithDebInfo build (out/build/tw15-x64, THUG2_GAME_DIR=NONE, -j2): OK. Recorder (build_recorder.cmd): OK.
- npm run typecheck: pass. npm run lint: pass (the old 2 warnings). npm test: pass (0 failures).

## Cause 3 - the velocity's yaw (found in the first replay)
With causes 1 and 2 fixed, the first replay of A still split the velocity (not yet the position) at K 130: frame 129's
ck= marks show it changing at `turned` (turn_on_ground) - the velocity entered equal (fsf bits equal), the facing
stayed equal, the turned velocity was a float step longer. THUG.exe's ground turn 0x0055E790 turns the velocity by
calling its vector yaw 0x0042F6D0 (at 0x0055E8C8): the angle a float argument, cos and sin (the C runtime's 0x005F8670
/ 0x005F87A0) each STORED AS A FLOAT (0x0042F6D8-0x0042F6FC), then x' = c x + s z, z' = c z - s x. THUG2 inlines the
same turn with FSIN / FCOS left unrounded (0x00503560; ours turn_velocity). THUG1 calls 0x0042F6D0 at every place THUG2
inlined it in the skater's physics: the ground turn, 0x0055ED10 (THUG2 0x005039F0) at 0x0055EDE3, the wall bounce
0x00561530 (THUG2 0x005059D0) at 0x00561A79; and it is THUG2's rotate_about_y 0x00420A90's counterpart.
Rule (part of kVectorSumsXyz - THUG1's vector library): every velocity yaw goes through one function,
maths::turn_about_y (vec4.h); both turn_velocity helpers (core_physics_turning.cpp, core_physics_walls.cpp) and
Vec4::rotate_about_y call it, and under VectorSums::kXyz it is 0x0042F6D0's form. THUG2's own form is unchanged (the
same expression as before). THPS3/4's turn_velocity_float_sine (kGroundTurnFloatRate) is untouched.

## Replays (2026-12-25, THUG2-4 under the lock, muted; both games closed after each; lock released)
Traces in out/r15/. Compare: `node tools/physrec/twin_bits.ts <t1> <ours> 2`.

| replay | before (TWIN14) | causes 1+2 (4c6eb076e) | + cause 3 |
|---|---|---|---|
| A 20261224-170303 | identical K 2-205 (position) | position K 2-205 still; velocity bits first differ K 130 (the yaw) | **K 2-340, no difference** - the run was stopped at frame 349, our game passing 6 GB (6156 MB) |
| B 20261224-122207 | identical K 2-146 | velocity K 142 (side collisions in frame 141), position K 147 | **K 2-494**; first split K 495 |

- The vb= notes showed the fixes are live: `career physics: its game's engine: vector_sums_x_y_z` /
  `friction_rate_first` in ours' log, and with them A's flat-floor frames and B's slope frames go bit-equal through
  the gravity, align, friction and side-feeler steps.
- B's next split, K 495 (on the ground, state 0): the frame-end position y 1 ULP apart (c2339823 / c2339822), and with
  it the frame-end feeler's start and hit. The frame's wall-ahead check hit a wall and bounced (ours' ck= shows the
  position and velocity changing at wall-ahead-check: THUG.exe 0x00561530 / ours 0x005059D0, bounce_off_wall_ahead).
  Not analysed further this round: next round, put vb= / a pos note at the bounce in both (THUG1 already wraps
  0x00561530: add the velocity and position after it) and compare 0x00561530 with ours line by line.
- A's next split is past frame 340: a longer run needs our game under 6 GB (it sits at 6.05-6.16 GB in the twin).
  Replays A/B pads only cover frames 0-1413 / 0-1334; later frames replay a neutral pad.

## Still to do
- B K 495: the wall bounce (above).
- A beyond 340 (memory).
- Audit the rest of THUG1's 18 callers of 0x0042F6D0 (cameras, walking, objects) against ours: those whose THUG2
  code inlines its yaw instead of calling rotate_about_y still use THUG2's form in a THUG1 career.
