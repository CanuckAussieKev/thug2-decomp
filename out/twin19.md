# Round TWIN19: the THUG1 twin, merge of TWIN16/17/18 and four engine differences

NOT tested by hand in the game yet. These were checked only by twin replays in C:\Games\THUG2-4 against THUG1 (C:\Games\THUG1-twin8).

## Merge
- TWIN16 (merge 7c3f56341), TWIN18 (merge 21701a5ab) and TWIN17 (cherry-picks e7271a252 + fb2adafc5) are in, without round T3CEND.
- The only conflict was the tools/pipeline pointer.
- Pipeline branch `twin19` is TWIN18's 146d7b5, then TWIN17's 7f2e7fd, then 4bc9630 and 8173914 from this round. T3CEND's 18d3219 is not in it.
- The T3CEND4 check is on a separate branch, `twin19-t3cend` (e3c094477, pipeline `twin19-t3cend` 700aac0). It is not merged into this branch.

## Replays (bit-identical K frames, every field the twin compares)
| replay | before this round | now |
|---|---|---|
| A 20261224-170303 (pads to 1413) | K 2-846 | K 2-7456, stopped there; the whole run |
| B 20261224-122207 (pads to 1334) | K 2-861 | K 2-3952, stopped there; the whole run |
| C 20261225-121156 (pads to 6677) | not run | skater K 2-3158 (see below) |

T3CEND4 (139b5d0d5) on replay B: bit-identical K 2-861, the same as this tree had at that point. It goes past K 495 and 605, and its first split, K 862, was the car speed that is fixed below. Its log shows four scripts given other code and their old code kept (0x457302c2, 0x0420ad1a, 0x2f47c7c3, 0x376be729), each "let go of" later. Nothing was begun again. The lead has this verdict.

## Causes and fixes

### 1. GetRandomValue at 53 bits (every mode)
- **Where:** our 0x0044B850 (src/engine/script/script_util_cfuncs.cpp).
- **Cause:** it computed a + step x (b - a) / (res - 1) in plain doubles. THUG2's code at 0x0044B962-0x0044B985 is the same x87 code as THUG.exe's 0x00522BF0 (FILD, FSUB, FMUL, FIDIV, FADD). Both run at 24 bits once Direct3D's device is made (fpu_precision.cpp), so each step is rounded to a float.
- **Fix:** written with maths::X87.
- **Evidence:** in replay B, Car_Accel01's GetRandomValue (a=22.5, b=30.000002, step 180) gave 41becf91 in ours and 41becf92 in THUG1.
- **THUG2 impact:** this is not an EngineDifference, because the original THUG2 rounds this way too. It does change THUG2's own modes (toward the exe). It is in its own commit, ee9a9a5a3, so it can be reverted alone if wanted.

### 2. kMphInSteps (mph_in_steps)
- **THUG.exe:** converts a script's miles an hour to inches a second as x 5280 x 12 / 3600, in doubles, at every site:
  - 0x0043AFF0: Obj_SetPathVelocity and its acceleration;
  - 0x0043CEF0: Obj_MoveToNode's speed and acceleration;
  - 0x00457580: a wheel's three grip velocities.
- **THUG2:** x the float 63360, then x the float 1/3600, at all five of its sites: 0x004269F0 (2) and 0x00434F20 (3).
- **The reverse conversion:** in the engine sound, THUG.exe's 0x0045FC40 computes / 12 / 5280 x 60 x 60, where THUG2's 0x0043C690 multiplies by 1/17.6.
- **Fix:** a new helper, maths::mph_to_inches_per_second (src/base/maths/speed_units.h). It is used by motion_path.cpp get_speed, motion_ground.cpp (speed and acceleration) and vehicle_wheel.cpp read_miles_per_hour. The engine sound's reverse conversion in vehicle_sound.cpp follows the same flag.
- **Coverage:** these are every site of the 63360 constant in our source; the rest of the 63360 / 1/3600 and 5280 sites in both dumps are the ones above.
- **Evidence:** in replay B at K 862, THUG2's formula on 41becf92 gives 40dfe27e, and THUG.exe's gives 40dfe27c.

### 3. kAxisAngleFromStoredCosine (axis_angle_from_stored_cosine)
- **THUG.exe 0x004048C0** builds the rotation about any axis this way:
  - the axis is made unit by its vector normalize, 0x00403820 (summed x, y, z);
  - the cosine and sine come from the C runtime (0x005F8670, 0x005F87A0), each stored as a float;
  - 1 - cos is taken from the stored cosine.
- **THUG2 0x00404C60** normalizes in place, summing z, y, x, and takes 1 - cos from FCOS unrounded.
- **Fix:** maths::set_axis_angle_from_stored_cosine in mat4.h / mat4.cpp. Every caller of build_axis_angle_matrix goes through it (Mat4::spin_by: the recover in the air, the acid-drop slerp, the spine lean...).
- **Evidence:** replay A at K 847 (recovering in vert air).

### 4. kAcidDropEaseScaleFirst (acid_drop_ease_scale_first)
- **THUG.exe 0x0055F810 at 0x0055F86C** eases the acid drop / spine turn as ((-2 x t) x t) x (t - 1.5).
- **THUG2 0x00504A60** computes ((t - 1.5) x t) x t x -2. This is its only site.
- **Fix:** in core_physics_turning.cpp rotate_in_acid_drop.
- **Evidence:** replay A at K 854. The ar= notes put the split between the lean and the acid turn.

### 5. kRandomRangeDivides (random_range_divides) - a code difference, but not the cause of B's split
- **THUG.exe 0x0040ACA0 at 0x0040AE30** divides by the double 32760.0. THUG2 0x0046FBD0 multiplies by the float 1/32760.
- **Correction:** commit 354573b0a's message credits this with replay B's K 862. That was wrong: B's car speed came from GetRandomValue and the mph conversion, causes 1 and 2. The comment in career_physics.h has been corrected; the commit message has not.
- No replay has shown this one yet.

Each EngineDifference is in career_physics.h / .cpp (kDifferenceNames). Each has a pipeline ENGINE_DIFFERENCES entry and THUG1 ENGINE_FACTS (tools/pipeline/menu_level/career_physics.ts), and is in the test list. All are off for THUG2's modes and the THPS3/4 careers.

## Twin instrumentation added
These are in ours, in the recorder (tools/physrec/recorder/twin_thug1.cpp) and in twin_bits NOTE_KINDS:
- **rt=**: the rotate component's turn steps (THUG.exe 0x00404BB0 from 0x00577534).
- **sq=**: the skater's matrix before its finalize squares it up (0x00404C60 from 0x00570148).
- **ar=**: up and facing after the air step's spin, lean, acid turn and recover, and at the end of the air step (THUG.exe 0x0055F050, 0x0055F6A0, 0x0055F810, 0x0055F920 and 0x0056BAD0 from 0x0056F9C6).

## Next splits
- **C at K 3159:** state 4, pb.x 1 ULP (c52c7055 against c52c7056). The skater's position is identical up to then. Not looked into yet.
- **C recorder problem:** from K 1193 (a landing), THUG1's K lines carry no notes at all (fe / vb / sq / ar), while ours do. It looks like a recorder note-buffer problem on THUG1's side, not the game. From K 3109, THUG1 notes the car's pf= and ours doesn't (ours notes pf only in the air?). Both are instrumentation, but they hide splits in notes until fixed.
- **Standing peds' idle permutes (TWIN18):** not checked this round.
- **Other plain-double sites:** the "x87 at 53 bits" comments (about 15 files: rigidbody_math, view_transforms, anim_track, particle code, stats_man, skater_query_cfuncs' score pot...) are the same kind of mismatch as GetRandomValue, in every mode. They need an audit with the lead's agreement, because they change THUG2's own modes.

## Checks
- The x64 RelWithDebInfo build.
- `npm run typecheck`, `npm run lint`, `npm test`: 1180 + 1078 pass, 0 fail.
- The pipeline's career_physics.test.ts: 10 pass.
