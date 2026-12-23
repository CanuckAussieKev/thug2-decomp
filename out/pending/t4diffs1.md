# T4DIFFS1 - the THPS4 audits' findings fixed for the THPS4 career

Branch `worktree-agent-a8f286b5c03bb0c94` (T4AUDIT2's branch merged in, out/ only); pipeline branch `t4diffs1`.
Built (x64 RelWithDebInfo, THUG2_GAME_DIR=NONE), typecheck / lint / tests run (see Checks). **NOT run in the game.**

## First: the dump's holes in the skater's ranges

Every remaining hole of 0x0049C000-0x0049D400 and 0x004B3000-0x004DA400 (gaps.ts) disassembled with DisGap
(`C:\Dev\scratch-t4audit-ghidra\gap4b\`): 0x0049C0C0 (a forwarder to 0x0049BEC0), 0x004C8570-0x004C85B0 (four empty
virtuals and one that pushes trigger 0 via 0x004B90B0), the rest jump tables / data (0x004B4E20, 0x004B74A8,
0x004CA006, 0x004D81D2, 0x004D9F69). Nothing in them calls or reads what a fix below rests on.

The pad handler 0x004B3AC0 (read): if the skater's input isn't locked (+0x97A / +0x97B, 0x004B3800), each of the 12
buttons' states from the pad mask (0x004B35B0) goes to the event ring (0x004B7500); the d-pad's 8 directions and the
other buttons to the button table (0x004D84C0, 1-16); select (`select_shift` 0) runs UserSelectSelect /
UserSelectSelect2. 0x004B3E70 is the skater's task: 0x004FA670, then the update 0x004C8ED0 and 0x004C88D0. No physics
difference in either; button timing still not compared line by line (as T4AUDIT2 left it).

No-caller claims re-tested on the whole exe (gaps.ts targets): the car's skater loop 0x00499130 (one caller, the car's
task 0x004992E0 - see #19), 0x004A0610 (one, 0x00499130).

## Fixed (each a new engine difference, a THPS4 fact)

All ten are new `EngineDifference`s (src/game/rider/career_physics.h, names in career_physics.cpp), stated as THPS4
facts in the pipeline (tools/pipeline/menu_level/career_physics.ts `ENGINE_FACTS`, added by withEngineFacts - not in
the THPS4 converter's PHYSICS_ENGINE, no converter repo change). With no profile in use nothing changes: THUG2's
modes keep every path as before (each change is behind `differs(...)`).

| # | Flag | THPS4 | Ours now (in the THPS4 career) |
|---|---|---|---|
| t4audit #1 | `skitch_keeps_to_ground` | ground step 0x004C0594-0x004C05BB: skitching and settled (+0x2868 clear) -> ground check 0x004BBD40 with Physics_Ground_Snap_Up_SKITCHING (0x004BBDD5) / _Down_Skitching (0x004BC35B); the skitched object's collision (+0x2874 -> +0x60C) put in 0x00AB5A44 for the feeler (0x004BBE4C), which the movables' walk skips (0x0041D7AB, 0x0041D88C); drawn to a new point (+0x2868 set): nothing | core_ground.cpp move_on_ground: settled -> check_for_ground, drawn -> nothing; core_physics.cpp check_for_ground / keep_to_ground read the two skitching values (career_physics::fetch_float, THPS4's physics.qb 50 / 150); new render::CollisionState::ignored_owner, skipped by coll_world.cpp test_movable, set around the feeler to the tow tracker's entity |
| t4audit #5 | `wallride_object_change_skate_off` | wall ride step 0x004C2670 pushes 4 then 5 (0x004C32EC, 0x004C3304) on an object change | core_wallride.cpp: kKickEvents {1,4} (TRIGGER_SKATE_OFF) in place of {1,5}, then {1,3} |
| t4audit #6 | `landing_step_up_no_ride_timer` | 0x004C0B70: not yet = stepped && (vel.y > 10 or normal.y < 0.1) | core_physics.cpp land_on_hit: the ride's 500 ms test dropped |
| t4audit #7 | `vert_wall_follow_while_riding` | 0x004C0B70: follow on +0x340C / +0x3404 only | core_physics.cpp: follow_vert_wall while riding too |
| t4audit2 #16 | `recover_during_spine` | 0x004B8870: leaves only when riding && (rising or spine) | core_physics_turning.cpp recover_in_air |
| t4audit2 #18 | `anim_wait_unclamped` | WaitAnim member (0x004CF1E0, case 0x74CF5C94): no limit at the end; the only WaitAnim in the exe (0x74CF5C94 appears nowhere else in the dump or the holes) | anim_channel.cpp wait_anim: no limit for the local skater (gfx::set_anim_wait_unclamped, a rule like play_steps_at_once's) |
| t4audit2 #13 | `wall_bounce_corner_feeler_one_lift` | 0x004BD82B-0x004BD88E: start = pos + 1 x lift | core_physics_walls.cpp: the second lift add skipped |
| t4audit2 #14 | `grind_start_no_coin_toss` | 0x004C6750: forwards when 0 <= dir . vel (decompile line "_DAT_00589284 <= ..."), no draw | core_grind.cpp grind_along_rail |
| t4audit2 #15 | `lip_start_no_gap_scan` | lip start in 0x004C6750: matrix -> trigger 7 -> LipTrick, no gap call | core_grind.cpp start_lip_trick: scan_for_gaps skipped |
| t4audit #11 | `balance_frame_scale_last` | 0x0049CBF0: each term rounded to a float, then x frame x 60 unrounded (0x004B3F10): cheese rate (0x0049CC3F-0x0049CC6D), instable stored and the lean's parts instable x lean x gravity, instable x lean speed, each added and stored (0x0049CCEE-0x0049CD3D), the push Lean_Acc stored, scaled, x ramp (0x0049CE07, 0x0049CE77); integer ramp and x 0.01F shake as THUG2 | manual_balance.cpp Balance::tick_frame: a third branch (thps4_terms) beside THUG2's and THUG1's |

**#11 is not a split of balance_ramped_safe_push:** read in the instructions, THPS4 differs from THUG1 too - THUG1
stores the frame-scaled terms (leaned x frame x 60, the push step) as floats and multiplies lean x gravity x instable;
THPS4 stores only the unscaled terms and multiplies instable x lean x gravity. So a THPS4 flag of its own; THUG1 unchanged.

**#17 (within ground_turn_float_rate, THPS3 and THPS4):** THPS3.exe 0x0049C2FB-0x0049C333 stores the sine as a float
exactly as THPS4.exe 0x004B7F0D-0x004B7F3A does (FSIN; FSTP float; FCOS left in the register), so the existing flag's
branch now turns the velocity with the sine rounded (core_physics_turning.cpp turn_velocity_float_sine). This changes
the THPS3 career's ground turn too (by the last bit) - as its own exe.

**Side fix:** career_physics.cpp's use() never reset gfx::set_anim_wait_keeps_other_waits when a career ended (only
set it when a profile came in): a THPS4 career's kAnimWaitKeepsOtherWaits outlived it into THUG2's modes. Now reset
with the other rules (and the new unclamped rule).

## Checked, no change

- **t4audit #8 (Landed order):** THPS4's post 0x004A9DE0 -> 0x004A9BF0 only marks the exception record (+0x10) and
  makes / reuses its params script; it runs no handler. The handler runs later in both games, after the landing's flags
  and velocity are set. Nothing to change.

## NOT done - needs the lead

- **t4audit2 #12 (San Francisco face): a converter repo change.** THPS4's check_wall_ahead 0x004BDA70
  (0x004BDC8B-0x004BDD4C) counts one face skatable when: ground normal y > 0.99, the wall hit's normal x < -0.5, level
  0x17 with load_sf2, the hit within 25 of (230, 8, 5835) on each axis. Marking the face skatable in the collision would
  NOT be the original (it is skatable only for this test, only from flat ground at that approach). As data it needs the
  THPS4 converter (thug2-thps4-level-converter, its San Francisco output) to write the rule - e.g. a level global
  `WallAheadSkatableSpots=[{pos=(...) reach=25 ground_up=0.99 normal_x=-0.5}]` in THUG2's coordinates - and the engine
  (core_physics_walls.cpp check_wall_ahead, under a new THPS4 flag) to read it. Not started: the converter repo.
- **t4audit2 #19 (a vehicle's hit on the skater): reached in THPS4, needs the converter's boxes.** The caller is found:
  the car's task 0x004992E0 (car.cpp) runs its script, its path, then 0x00499130, which for every skater runs the box
  test 0x004A0610 (THPS3's 0x0048AB90's: 6 towards, 36 up, the segment along the skater's up between its box ends +0x84
  / +0x94, radii +0xB0) and on a hit calls the skater's virtual +0x30 = 0x004CB730 with the car's velocity ((pos - old)
  / frame, +0x458). So THPS4's cars plant / knock down the skater. Ours gives the CarContact component only to vehicles
  with ContactBoxMin / Max, which only the THPS3 converter writes: the THPS4 converter must write them (its vehicles'
  model boxes, as thps3_vehicles.ts contactBox). The engine's THPS4 side then needs: THPS4's hit differences (three
  timed flags cleared - vert air, vert wall and one more -, the height the CAR's box +0x84 - +0x94 less the skater's
  height above the ground +0x376C, the event name "CarPlant") and THPS4's skater box (from its model, +0x84 / +0x94 /
  +0xB0) in place of THPS3's constants. Not started.

## Checks

- Build: `ninja -C out\build\t4-x64 thug2` (x64 RelWithDebInfo, -j3): passes.
- `npm run typecheck`: passes. `npm run lint`: passes (2 warnings, 19 infos - none in the changed files). Pipeline
  biome on career_physics.ts / .test.ts: 1 old warning.
- `node --test tools/career_engine_differences.test.ts tools/pipeline/menu_level/career_physics.test.ts`: 11 / 11.
- `npm test`: passes (1111 + 1029 pass, 0 fail, the rest skipped).
- **No unit test of the changed rider functions and no workspace run** (the lead's machine was short of memory; the
  rider functions need the game's world to run). Each change is a gate on its flag, read against the exe's
  instructions or decompile as quoted above; off the flag every path is the code as before.

## For the user to check by hand (THPS4 career; the overlay rebuilt with this pipeline)

1. The log at a THPS4 career's start lists `career physics: its game's engine:` with the ten new names.
2. Skitch a car over a kerb / ramp / off a ledge: the skater follows the ground, and falls off where there's none (#1).
3. Wall ride from one object onto another (a wall made of two objects with level triggers): no misfired off-edge scripts (#5).
4. Hold both transfer buttons through a spine transfer that passes over flat ground: the skater levels out (#16).
5. Manuals / grinds: the balance feels as before (#11 is last-bit only).
6. Tricks with `WaitAnim 15 frames` (Kickflip to Melon): the melon still comes (#18 - if KickFlipBlendBS were shorter
   than 15 frames the script would now wait, as THPS4's).
