# Round T1AUDIT2 - THUG1's skater physics against ours, second pass (report only)

Branch `worktree-agent-a859b1ab24b8efa41` (the first pass's branch `worktree-agent-a8a34e7ef897cb8c5` merged in for its
record and helpers). No source changed. NOT run in the game. No build, no typecheck / lint / test (nothing they cover
changed). Work done: headless Ghidra decompiles and instruction dumps of THUG1's exe and of the reference build, node
helper scripts (out/t1audit2/), reading our source.

Continues `t1audit.md` (differences #1-#21): numbering goes on at #22. Addresses: "THUG1 0x..." are THUG.exe's; "THUG2
0x..." the reference build's (the `// 0x...` comments in our source). Mechanism names: `EngineDifference` of
src/game/rider/career_physics.h (pipeline fact names in tools/pipeline/menu_level/career_physics.ts `withEngineFacts`);
"existing" = already there for THPS3 / THPS4, only to be switched on for THUG1's career; "new" = a new EngineDifference.

## How it was done

- The first pass's dumps (t1.dump / t2.dump) and decompiles; each pair below read in the decompiler against our source
  and, where a branch, a return or an argument mattered, in the instructions.
- A caution found on the way: Ghidra's decompile of THUG.exe drops `return`s (after `ExceptionList = local_c`), hides
  `this` and some arguments. Three "differences" in the skitch code were only that. Every control-flow claim marked H
  below was read in the instructions.
- Two sieves for the tiers too big to read whole (they prove nothing equal, they only point at pairs to read):
  out/t1audit2/fdiff.ts (per pair: script names and constants only one side uses -> walk_triage.tsv,
  trick_triage.tsv) and rnd_callers.ts (which functions draw from the random streams, per exe -> rnd_callers.tsv).

## Differences (every one found)

Confidence: H = branch / constant read in the instructions; M = read in the decompiler only; L = inferred.

| # | THUG1 | Ours | What differs | Effect on play | Mechanism | Conf |
|---|---|---|---|---|---|---|
| 22 | anim update 0x00431EA0: 0x00431F57-0x00431F63 (waiting test 0x0040D7D0: wait type +0x9C == 3) | src/engine/gfx/anim_channel.cpp:484 (THUG2 0x0047E122-0x0047E139 -> 0x0047E191) | A channel's WaitAnim that finds its object's script no longer in a WaitAnim only forgets the wait. THUG2 lets the script go whatever it now waits on. | EVERY animated object. An exception that takes a script out of a WaitAnim into code with a `Wait` has that wait cut to one frame in ours: bails (GeneralBail's friction waits), landings into a bail, ped scripts. With #1 this is the bail timing. | existing `kAnimWaitKeepsOtherWaits` | H |
| 23 | SparksOn 0x00517B24 (need-rail +0x1E8, cleared by the RailNotRequired flag 0x00517B59), a skater component's update 0x0055C8E0 -> sparks off 0x00517B70 | src/game/rider/rider.cpp:428, finalize_physics.cpp:121 | The engine ends the sparks each frame the skater is not in the rail state (4) unless they were turned on with RailNotRequired. THUG2's engine has no such rule. | Sparks left on after a grind ends by a path whose script doesn't turn them off | existing `kSparksEndOffTheRail` | H |
| 24 | rail code's trigger pushes: 3 at 0x0056A73C (land on rail, via 0x00567140), 3 then 4 at 0x00569BAD / 0x00569FC1 (point rail kick), 5 at 0x0056D714 (next segment) and 0x0056B71A (corner transfer), 4 at 0x0056B74B / 0x0056DE7F (off the rail), 2 at 0x0056CFD9 (jump off), 7 at 0x0056A380 (lip on) | src/engine/objects/trigger_events.h (kGrindLandEvents {13,3,15}, kGrindNextEvents {13,3,16}, kGrindOffEdgeEvents {13,4,17}); core level_port/script_port.ts RAIL_TRIGGER_ARRAYS | THUG.exe fires the plain types LAND_ON (3) / SKATE_ONTO (5) / SKATE_OFF (4) from rails - THPS4's numbers. The THUG1 converter does not pass `railTriggers: true` (only THPS4's does), so a THUG1 rail node's `TriggerType = TRIGGER_LAND_ON / _SKATE_ONTO / _SKATE_OFF` test never matches our rail events. | Rail-triggered scripts of THUG1 levels (gaps and goal scripts on rails) don't run, or run on the wrong event | converter: `railTriggers: true` in thug2-thug1-level-converter (no engine change) | H (pushes), M (that no other path maps them) |
| 25 | lip step 0x0056B010: one push, type 9, at 0x0056B20A; type 8 only from the SetState member (0x005673D0, case at 0x00568572) when leaving Lip for another state | src/game/rider/core_states.cpp:93-94 (kLipOffEvents {7,2} then kOffLipEvents {7,4}), core_jump.cpp:380 | Jumping out of a lip THUG1 fires ONE trigger (LIP_JUMP); ours fires two event lists. | A THUG1 `TRIGGER_LIP_OFF` script runs at the jump in ours; a lip trigger script with no TriggerType test runs twice | new (`lip_jump_single_trigger`) or handled in the converter's trigger map with #24 | M |
| 26 | lip step 0x0056B010 | src/game/rider/core_states.cpp:43-61 | On a moving object THUG1 adds the ride's move of the frame to the position AND to the lip's start (+0x258); THUG2 sets the start to the contact point every frame. | Lip-out from a moving object (cars, moving ledges) starts from the wrong place | existing `kLipStartRidesObject` | M |
| 27 | ground control 0x00465380 (caller 0x00469C50), walk clamp 0x00464F80 | src/game/rider/walk_movement.cpp:417 (THUG2 0x00528950), walk_physics.cpp:319 | A DIFFERENT ALGORITHM. THUG1 keeps one scalar speed along the facing: (a) rotate in place - speed < max_rotate_in_place_speed and the push more than max_rotate_in_place_angle off the facing (or speed < min_skid_speed and nearly reversed): the facing turns rotate_in_place_rate deg/s x push (x walk_rotate_factor when not running, blocked or a wall ahead), anim RotateLeft / RotateRight, speed untouched; (b) skid - push reversed past max_reverse_angle above min_skid_speed: speed down by skid_accel, anim Skid; (c) else the facing lerps to the push at worse_turn_factor .. worse_worse_turn_factor (dpad_* on the d-pad), blended to best_turn_factor below max_pop_speed; then the speed goes to the slope-adjusted target by walk_accel_rate / run_accel_rate up, decel_factor / low_speed_decel_factor down, Skid above walk_speed and kept until stop_skidding_speed; velocity = facing x speed. THUG2 steers a velocity direction separate from the facing (slop_lock_angle, ignore_velocity_threshold, wall_rotate_factor), has no in-place turn gate and no skid here. | Walking feels and tracks differently: turning on the spot, reversing (skid), turn rates, acceleration. THUG1's own walk_parameters (the names above) are read by nothing in ours. | new (`walk_ground_control_scalar`: THUG1's own ground control behind the switch) | H (names, structure), M (each formula) |
| 28 | update_control 0x004649C0 end | src/game/rider/walk_movement.cpp:323 | With the forward control lock on, THUG1 also scales the push: push = max(0, (control . facing) x push). THUG2 only points the control along the facing. | Pushing sideways / back during the lock moves the skater at full speed in ours | with #27 | M |
| 29 | walk tick 0x00469EC0: 0x00469FED-0x00469FF5 | src/game/rider/walk_moves.cpp:629 (kStateTimeoutMs 500) | THUG1 tries the walking acid drop every frame on the ground; THUG2 only once 500 ms have passed since the ground state began. | Landing on foot and dropping in at once works in THUG1, not in ours for half a second | new (`walk_acid_drop_at_once`), low | H |
| 30 | get_begin 0x00467270 (0x004673AF: the time set) | src/game/rider/walk_moves.cpp:1041 (THUG2 0x0052AF40; THUG2 only ever zeroes +0x72C: 0x00527454) | Getting off the board tilted (up.y <= 0.999) THUG1 starts a turn upright: axis (-up.z, 0, up.x), angle acos(up.y) (up.y <= -0.999: about the right axis, pi), over rotate_upright_duration; below the horizontal the position moves 6 along the up; in vert air the velocity gets forward-turned x initial_vert_vel_boost. THUG2 never starts that turn (its update_rotate_upright is dead code, the boost never applies). | Stepping off on a ramp / in the air: THUG1 rolls the model upright over the duration, ours by lerp_upright_rate only; no vert boost | new (`walk_rotate_upright_on_dismount`) | M (H that THUG2 never sets it) |
| 31 | update_ground_below 0x00463340 | src/game/rider/walk_collision.cpp:257 | Feeler 1 above to 4800 below (THUG2: uber_frig_current_height x 12; plus a shade feeler). Nothing below: THUG1 goes back to the frame's start, velocity ZERO, on the ground, anim Land. THUG2 also reverses the velocity and the facing and locks the heading. | Walking off the world's edge: ours turns the skater round | new, low (check uber_frig_current_height in THUG1's career = 400 first) | M |
| 32 | air 0x0056BAD0: 0x0056C2DC-0x0056C316 (CRT sqrt 0x005F8400) | src/game/rider/core_physics.cpp:591 (THUG2 0x0050D2A2 FABS) | Following a vert wall: THUG1 tests sqrt(wall.z x n.z + wall.x x n.x) > 0.02 with NO fabs - a face turned the other way gives NaN: off the wall. THUG2 takes the absolute value. (The lowering search and the height rule are THUG2's: neither kVertWallNoLowering nor kVertWallAnyNormal.) | Vert air next to a wall whose faces point the other way (back of a ramp): ours stays on the wall | new, low (`vert_wall_normal_signed`) | H |
| 33 | bouncy-object component: 0x00435650 -> 0x004347D0 (rnd(100)), 0x00434DD0 (rnd(8) + 7 more draws) | (THUG2 has no such component; the THUG1 port's bouncy nodes: thug1_port.ts:492) | THUG1's kicked / bouncing objects draw from the game's first random stream; whatever the port turns them into draws other counts (THUG2's rigid body: rnd(100) x2 + spreads). | After the skater hits a cone / can the game's random order differs: the balance shake (rnd(2), rnd(Lean_Rnd_Speed)) and script Random choices | port decision first (what a bouncy node becomes); else streams of their own as kPedAiOwnStreams does | M |
| 34 | scaled value 0x005168F0, scaled physics 0x00516AD0 | src/game/rider/rider.cpp:613 (kStatToFraction 0.1F), :668 | (range x stat) / 10.0 against x 0.1F (one float step now and then); THUG1 has no "+1 difficulty in classic mode"; THUG1 reads the global skater_physics structure, THUG2 the skater's own physics structure. | Micro; the classic +1 only if a THUG1 career ever reports IsClassic | micro class / check the mode flag | M |
| 35 | start_acid_drop 0x005629E0 | src/game/rider/core_physics_acid_drop.cpp:454 | THUG1 does not set the no-acid-drop flag at the start (its air step sets it next frame, 0x0056BB0E-0x0056BB32) | None expected | none | M |
| 36 | transfer_or_leave_rail 0x0056B280 | src/game/rider/core_rail.cpp:96 | No "found node has a next" test (THUG2's safety) | None expected | none | M |
| 37 | update_contacts 0x00468C10, update_air 0x004698C0, update_ground 0x00469C50 | src/game/rider/walk_moves.cpp:1457, :720, :664 | THUG2-only: divide guards (length <= 0.0001, speed squared <= 1e-8), the ride-on feeler when inside a moving object in the air, update_projectiles, sticker slap from walking, jump_unsteered_ | None expected (sticker slap is move-gated: #6) | career_moves | M |
| 38 (#21 settled) | acid drop in the air 0x0056CAA1 / 0x0056CAAA, off the ground 0x00569352 / 0x0056935B; break vert 0x005692E6-0x005692FA; walking 0x0046376C / 0x00463779 | src/game/rider/core_physics.cpp:108 (triggers_held), :356; controls.cpp:41 | THUG.exe needs BOTH buttons (pad +0xA0 and +0x100) for the acid drop and skips break vert only with both - exactly THUG2's original. Ours differs only under PartyMod's PS2 controls (`ps2_controls()`: either button; walking: the second alone). | With UsePS2Controls on, one trigger acid-drops in a THUG1 career; THUG.exe (unpatched) needs two | input setting, the user's call (not physics) | H |

## Switches of THPS3 / THPS4 settled for THUG1

| Switch | THUG1 | Evidence | Conf |
|---|---|---|---|
| kAnimWaitKeepsOtherWaits | YES (#22) | 0x00431F57-0x00431F63 | H |
| kSparksEndOffTheRail | YES (#23) | 0x0055C8E0 | H |
| kLipStartRidesObject | YES (#26) | 0x0056B010 | M |
| kPlayAnimStepsAtOnce | no | the anim update 0x00431EA0 is reached only through its vtable; no play calls it | M |
| kRandomSeedAtRunStart | no | seed 0x06680BF3 once at start-up (0x004BFB4B) + the Randomize command, as THUG2 | H |
| kTerrainSoundOwnStreams | no (engine) | 0x0046F850 draws rnd once as THUG2's 0x00444760; how often depends on the terrain tables the career plays (THUG2's or THUG1's soundAction arrays) | H / data open |
| kPedAiOwnStreams | no (engine) | the ped brain's three drawing functions pair with the same draw counts (rnd_callers.tsv); what differs in the twin trace is script-side (which ped scripts run, their Random tokens) and #33 | M |
| kVertWallAnyNormal, kVertWallNoLowering | no | #32 (a third rule: signed) | H |
| kWallrideNoTopLanding | no | step_wall_ride 0x0056E8C0 lands on top at normal.y > 0.9 | M |
| kNoRailCornerTransfer | no | 0x0056B280 transfers outside the park editor | M |
| kSideFeelersEverySide | no | 0x00560FC0 has the 500 ms opposite-side test | M |
| kSpeedCapWholeVelocity | no | 0x00560CF0 takes y out | M |
| kLipFacingUpByAllowAngle, kRailVelocityNotLevelled | no | start_grind 0x00569840 | M |
| kFrictionInDoubles | no | PartyMod-for-THPS4's replacement; the T1BRAKE twin is bit-identical on the ground | H (trace) |
| kGoalTimersOffRunClock | moot | neither exe has PauseClock / UnPauseClock; only our NOT ORIGINAL run-clock pause could reach it | M |
| kGoalsAfterObjects | NOT SETTLED | the object task is at -900 in both (THUG1 0x0041D04C, THUG2 0x0045F72C); the goal manager's own task was not found in THUG.exe | - |
| kCamAnimSkipBySkaterInput | NOT SETTLED | THUG1's camera-movie step not located (`skippable` read at 0x0050D550 / 0x0050D690) | - |
| kFlipMirrorsPose | NOT SETTLED | needs the blend channel's flip read; #8 (turn round keeps the flip) is the part that is known | - |

## Pairs checked, no difference (THUG2-only extras aside)

Read line by line: start_grind 0x00569840 = core_grind.cpp:530 (lip test with the node's override flag and facing.y >
0, lip start, grind, bad ledge, sideways / backwards, point-rail kick; THUG2-only: Natas spin - move-gated by
Physics_Natas_Delay, absent in THUG1 -, on_vehicle, transfer_blocked_); transfer_or_leave_rail 0x0056B280 (6.0, 6.1,
/ 2; except #36); trigger_rail_script 0x00567140; check_side_collision 0x005693C0 (10, 0.2, +-0.25; the wall ride start
is #4); check_side_feeler 0x00560FC0 and check_side_feelers 0x00563BF0 (except #3 in place); try_start_skitch 0x005633B0
(except #18), get_skitch 0x005610E0 (6, 120, 32400; returns and breaks as THUG2 in the instructions), begin / end
skitch 0x005672D0 / 0x00567330, tow points 0x0044E110 / 0x0044E330; step_wall_ride 0x0056E8C0 (0.68, 18, 100;
triggers 1 / 5 / 2) and keep_off_ceiling_at_wall 0x00563860; find_acid_drop 0x00561B80 (except #17; THUG2-only moving
target) and fall time 0x0055E730; start_acid_drop 0x005629E0 (except #35, #3); clamp_skater_speed 0x00560CF0; the commit
component 0x00570070 = finalize_physics.cpp:74 and 0x00405030 = Mat4::restore_right_angles (0.99).

Walk, read line by line: tick 0x00469EC0 (order of the steps; except #29; THUG2-only focus button and heading-lock
countdown), update_ground 0x00469C50, update_air 0x004698C0 (grab / rehang_delay, grind, acid drop, wallplant order),
wallplant from walking 0x00465F70 = walk_collision.cpp:434 (order 0,1,6,2,5,3,4; all values), get_jump 0x00467CA0,
update_contacts 0x00468C10 (feelers, push, order 7,4,3,5,2,6,1,0, the "blocked" ratio 0.25, min_anim_run_speed),
change_phase 0x00462500, get_control_speed 0x00464C40, turn_facing_to_velocity 0x00462660, update_rotate_upright
0x00463630, ease_critical_point_offset 0x00463F90 (1000 / s, 0.1), camera override 0x00465050 (0.95, 0.05), run
adjustment 0x00464ED0, ride 0x004668A0, walking acid drops 0x00463740 / 0x00463810 (same two buttons: the pad is at
input + 0x20), platform_structure 0x00452220.

Others: run timer 0x00577D10 / 0x00577DB0 / 0x00577E00 = run_timer.cpp:110 / :132 / :141; stat getter 0x00516680
(forced stat, Skater_Default_Stats, net 10 / crown 1 / flag 6, cheat 15, special +3); the random generator and seed;
the anim wait's release test (forward: time >= the wait point, backward <=; before the timelines move).

## Not mapped / not line-compared

- Sieve only (fdiff.ts: same script names; constants differ only by 0 / 1 / immediates), NOT read line by line: every
  hang and ladder pair (walk_hang.cpp: update_hang 0x0046D550, shimmy 0x0046CF30 / 0x0046C950, check_rail 0x0046AB20,
  grab_rail 0x0046B690, drop_to_hang 0x0046B9C0, pull_up, next_hang_rail, place_on_hang, climb_ladder 0x0046ECA0,
  update_ladder 0x0046F000, the ladder checks; THUG2-only names: TaggingControl, SkaterExitHang), settle_onto_floor
  0x00467810, collide_air_move 0x00466980, steer_jump 0x00462CF0, check_ceiling 0x00463060, update_curb_float
  0x00462960, plan_jump_over_obstruction 0x00465C50, try_barrier_jump 0x00468160 (/ 9 against x 0.111), update_anim_wait
  0x00467020, copy_to / from_object, the walk camera (0x004615D0 has 0.9999 where THUG2 has 0.99: camera, not read).
- Sieve only: the trick component, trick queue, trick lists, balance, score (trick_triage.tsv). Names only THUG2 has:
  NoMult, NoSpecial, NoSwitch, Natas, GetActualSpin, spazzfactor, ForceSpecial, Get / SetSpecialValue, the quick
  get-up options (#13). The pad update (button timing, stick scaling 0x0051B4B0) was not read; walking reads the
  stick / 0.85 where THUG2 multiplies by 1.17647 (micro).
- 37 walk functions and ~30 trick / balance / score / run-timer functions have no THUG1 pair in pairs.tsv (small
  accessors and member-function tables mostly): not compared.
- NOT SETTLED switches: kGoalsAfterObjects, kCamAnimSkipBySkaterInput, kFlipMirrorsPose (table above).
- Random order: the engine's draw sites are listed and paired (rnd_callers.tsv); the ORDER within a frame (which
  object's script runs first) and the scripts' own Random tokens were not traced. Draw sites only in THUG2: obj_hover,
  tagging, the trick-beat goal, the skater vehicle.
- Script side, not audited: whether THUG1's rail scripts test TriggerType (#24, #25), which terrain tables and ped
  scripts a THUG1 career runs, uber_frig_current_height's value (#31).

## Micro class (sub-ulp; only if a twin run still differs after the above)

Sum order: squared feeler distance on the grind path (z2 + x2 + y2 against (z2 + y2) + x2), the dots in start_grind /
transfer / side feelers / acid drop; the acid drop's peak ((ratio x vy + y) + ratio2 x g x 0.5 against ((g x ratio x
0.5) + vy) x ratio + y); a float against a double 0.0001 compare; stats / 10.0 against x 0.1F (#34); walk stick / 0.85
against x 1.17647; barrier jump / 9 against x 0.1111.

## Suggested fix order (both passes; by likely effect on play)

1. #1 Wait in whole ms + #22 WaitAnim keeps other waits (existing switch): every script's timing, the bail first.
2. #2 + #3 spin before lean, turn-about-axis in place - rerun the twin.
3. #24 rail triggers in the THUG1 converter (+ #25 lip jump trigger): level scripts on rails.
4. #23 sparks (existing switch), #26 lip start rides the object (existing switch).
5. #27 + #28 THUG1's walk ground control (the largest new piece; needs a game run - walking has no twin trace yet),
   then #30 dismount turn, #29 walking acid drop at once, #31.
6. #4-#7 wallplant / wall ride rules, #8 turn round keeps the flip, #13 bash.
7. #33 bouncy objects' draws (a port decision), then the random order if a twin still drifts.
8. #32 vert wall sign, #9-#12, #14-#19, #34-#37 (low).
9. Settle the three open switches (goals order, cam-anim skip, flip mirror) and read the hang / ladder pairs.

## Checks

Headless Ghidra (decompiles, constant reads) and node helper scripts only. No build, no typecheck / lint / test, no
game run. Helpers: out/t1audit2/ (fdiff.ts, rnd_callers.ts, their .tsv outputs, notes.md = the working notes with
addresses per finding). The scratch Ghidra folder (dumps, decompiles) is C:\Dev\scratch-t1audit-ghidra.
