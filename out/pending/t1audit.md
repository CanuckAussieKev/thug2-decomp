# Round T1AUDIT - THUG1's skater physics against ours (report only)

Branch `worktree-agent-a8a34e7ef897cb8c5`. No source changed. NOT run in the game. No build, no typecheck / lint / test
(nothing they cover changed). Work done: headless Ghidra decompiles and instruction dumps of THUG1's exe and of the
reference build, node helper scripts (out/t1audit/), reading our source.

Addresses: "THUG1 0x..." are THUG.exe's; "THUG2 0x..." the reference build's (the `// 0x...` comments in our source).
Mechanism names: `EngineDifference` of src/game/rider/career_physics.h (pipeline fact names in
tools/pipeline/menu_level/career_physics.ts `withEngineFacts`); "existing" = already there for THPS3 / THPS4, only to be
switched on for THUG1's career; "new" = a new EngineDifference.

THUG1's engine facts today: `object_exists_reads_id_zero`, `balance_ramped_safe_push` (+ `bonk_backs_off_wall` on
T1BONK's branch).

## How it was done

- Every function of both exes dumped (out/t1audit/Dump.java -> t1.dump / t2.dump, kept in the scratch Ghidra folder),
  matched by constants / script names / call shape (match.ts -> pairs.tsv; 443 physics pairs), each pair's "skeleton"
  (ordered calls, constants, script names) diffed (skel.ts -> skel_core.txt, skel_phys.txt). Pairs with hunks were read
  in the decompiler and, where an argument or a compare mattered, in the instructions.
- The twin trace of round T1BRAKE (run1-thug1 / run1-ours.trace) proves the hot path: 944 frames of pushing, turning,
  jumping, air and landing bit-identical in position and velocity. Differences below are off that path.
- Precision: THUG.exe's device is made without FPU-preserve as THUG2's: 24-bit x87 in both. THUG.exe is a later
  compiler: more double constants and CRT sin / cos / sqrt calls where THUG2 has FSIN / FCOS / FSQRT. See "Micro class".

## Differences (every one found)

Confidence: H = branch / constant read in the instructions; M = read in the decompiler only; L = inferred.

| # | THUG1 | Ours | What differs | Effect on play | Mechanism | Conf |
|---|---|---|---|---|---|---|
| 1 | Wait 0x0051F050, setter 0x0040DBB0, update 0x0040D820 case 2 (0x0040D87D) | src/script_qb/cscript_wait.cpp:96 (rule), src/engine/script/script_cfuncs.cpp:390 | A timed Wait counts WHOLE MILLISECONDS: seconds -> trunc(v x 1000.0), frames -> trunc((v x 1000.0) / 60.0); each Update takes trunc(frame time x 1000.0) = 16; less than a frame left: done (the first Update only zeroes). THUG2 counts float seconds. | EVERY script: "Wait 2 frames" lasts 3 updates in THUG1, 2 in ours; 3 frames 4 vs 3; n seconds 1-2 frames longer. All skater scripts' timing (bails, get-ups, land / ollie windows, goal scripts, peds). | existing `kWaitWholeMs` (TimedWaitRule::kWholeMs is exactly THUG1's countdown). Caveat: script_cfuncs.cpp:401 gives "Wait 999 frames" THPS4's frame-sync meaning under that rule - THUG1's Wait has no such case (0x0051F050): split that off kWholeMs. | H |
| 2 | air 0x0056BAD0: spin 0x0055F050 called before lean 0x0055F6A0 | src/game/rider/core_physics.cpp:692 | Order of spin and lean in the air | Facing after any air with both spin and lean held: lead (a) (0.25 deg at landing, frame 944). | existing `kAirSpinBeforeLean` | H (order), M (that it is the whole of lead (a)) |
| 3 | turn-about-axis 0x00406150 | career_physics::turn_around_axis users: core_physics_feelers.cpp:554, core_physics_turning.cpp:239, rotation.cpp:282; direct calls core_physics_acid_drop.cpp:438, :771 | Works IN PLACE: the axis made unit and both directions flattened + made unit in the caller's own vectors (0x0040615A-0x00406182). Callers pass the skater's own matrix rows: turn_down_slope 0x0055D6D0 (up), spin's facing ramp 0x0055F050 @0x0055F4F3 (facing, ramp facing), side feelers 0x00563BF0 (facing), start_acid_drop 0x005629E0 (up), try_spine_transfer 0x005643E0 (facing, up). acos is clamped (as THUG2). | The skater's rows left flattened / re-normalised after those calls: small facing / up differences on slopes, in spins, at wall deflections, acid drops and spine transfers. Second candidate for lead (a). | existing `kTurnAngleInPlace` - and extend it to the two acid-drop / spine call sites (they call maths::get_turn_around_axis directly). NOT kTurnAngleAcosUnclamped. | H |
| 4 | 0x005666A0 -> wallplant 0x005657B0, wall ride 0x00565F40 | src/game/rider/core_collision.cpp:213; core_physics_wallplant.cpp:219, :368 | Neither callee tests "in a trick" or "bailing" (lead (b): they do not). | THUG1 wall rides and wallplants in the middle of a flip / grab and while bailing; ours refuse. | wall ride: existing `kWallrideWhileTricking`; wallplant: new (`wallplant_while_tricking`) | H |
| 5 | wallplant 0x005657B0, air 0x0056BAD0 | core_physics_wallplant.cpp ~165-185 (air_plant_allowed), core_physics.cpp:760 | No late wallplant: no Physics_late_wallplant_frames window (8 in THUG2), no 24-unit back-off, no facing re-align when the window ends | Ours plants up to 8 frames after touching the wall; THUG1 only in the frame of the hit | new (`no_late_wallplant`) | H |
| 6 | (absent) | core_physics_walls.cpp:100 (vert wallplant, THUG2 0x00503710), core_physics_wallplant.cpp:292 (sticker slap) | Move::kWallplant is allowed for THUG1 (it has Physics_Wallplant_Duration) but the class also opens THUG2's vert wallplant and sticker slap; THUG1 has neither | Moves THUG1 never had | split the move class in career_moves (pipeline career_moves.ts): wallplant / vert wallplant / sticker slap | H |
| 7 | start wall ride 0x00565F40 | core_physics_wallplant.cpp:368 | THUG2 also refuses a wall ride within Wall_Ride_Delay of the last WALLPLANT's end; THUG1 tests only the last wall ride | Wallplant -> wall ride straight away works in THUG1 | new (`wallride_right_after_wallplant`) | H |
| 8 | turn_round_if_backwards 0x0055EE80 | src/game/rider/core_physics_moves.cpp:380 | THUG1 only negates facing + right of both matrices: no flip toggle, no script (0x005704F0 called only from 0x00570560 / 0x005705F0). Ours without Move::kTurnaround toggles the flip (THPS3/4's rule) | Landing backwards: stance / "switch" state and the anim mirror differ | new (`turn_round_keeps_flip`) | H |
| 9 | spin 0x0055F050 | src/game/rider/rotation.cpp:121 | No shoulder-button spin delay (THUG2 skater_xbox_shoulder_turn_no_rotate_time) | Spin on the triggers starts at once in THUG1 | new (`no_shoulder_spin_delay`) or a value (delay 0 in THUG1's profile if fetch reads the profile) | M |
| 10 | find_vert_target 0x0055DF90 | core_physics_moves.cpp:132 | THUG1's feeler starts at the point's own height; THUG2 400 above it | Which spine / hip / acid-drop target is found under overhangs and roofs | new (`vert_target_feeler_from_point`) | M |
| 11 | check_for_ground 0x00568C80 @0x00569081 | src/game/rider/core_physics.cpp:283 | acos not clamped: a dot just over 1 gives NaN, the compare then keeps the ground | Rare: snapping to ground on near-parallel normals | existing `kGroundSnapAcosUnclamped` | H |
| 12 | end-of-frame ground feeler 0x0055B530 | src/game/rider/adjust_physics.cpp:95 | Feeler: 0.001 along up + 8 above, 4800 below (THUG2: 0.01, height x 12) | Where the skater is put at frame end on steep / thin ground | existing `kFrameEndFeelerPlumb` (check its constants are these) | M |
| 13 | bash count 0x004546D0; anim speed 0x004555C0, reset 0x00452080 / 0x00452210 | src/game/skate/trick_queue.cpp:242, :785 | Every press counts; the anim speed set every frame while bashing is on; no TantrumOff / quick get-up / 1.5 threshold | Get-up speed when mashing after a bail | existing `kBashCountsEveryPress`, `kBashSetsSpeed` | M |
| 14 | step_grind_move 0x0056CE20 | src/game/rider/core_rail.cpp:463 | No "overshoot dropped when the new segment is shorter" test | Position after a rail corner onto a short segment | existing `kRailOvershootAlwaysCarried` | M |
| 15 | DoBalanceTrick in 0x0055C370 | src/game/rider/balance_trick.cpp:428 | Carries on only when the type is the SAME; THUG2 also Manual <-> NoseManual, and returns on IsATap. (Balance args and ClearCheese are read: not kBalanceStartByKindOnly.) | Manual -> nose manual restarts the balance in THUG1 (its scripts may never do it: check) | new (`balance_same_type_only`) | M |
| 16 | try_spine_transfer 0x005643E0 | src/game/rider/core_physics_acid_drop.cpp:551 | A blocked way returns "done" with no retry flag (THUG2 transfer_blocked_) | Spine transfer under a blocker: ours tries again next frames | new, low | M |
| 17 | fall time 0x0055E730 | core_physics_acid_drop.cpp:83 | No guard for a negative discriminant (NaN; THUG2 gives 1e-5) | Acid drop onto higher ground: NaN path | new, low (or leave) | M |
| 18 | try_start_skitch 0x005633B0 | src/game/rider/core_physics_skitch.cpp:60 | Skitched event posted only to the skater (THUG2 also to the car) | A THUG1 car script would not get the event - harmless unless a THUG1 script has a handler of that name | none / low | M |
| 19 | step_wallplant 0x00567020 | src/game/rider/core_jump.cpp:314 | No feeler + trigger when the plant ends (THUG2-only) | Trigger polys behind a planted wall fire in ours | new, low | M |
| 20 | air 0x0056BAD0, core tick 0x0056F8D0 | core_physics.cpp:719 (check_flip_spin), find_nearest_wall_side at landing, vehicle sound component, tagging | THUG2-only paths still running in THUG1's career; mostly inert without their scripts (AerialFlips needs Move data) | None expected; gate by move classes | career_moves | L |
| 21 | 0x00562xxx acid drop, break_vert 0x00565430 | input path (PartyMod either-trigger under ps2_controls) | THUG.exe needs BOTH triggers for acid drop / break vert as built | Input suspicion, not physics | input, not audited | L |

Already known, confirmed only: wallplant speed-loss values (T1PHYS), `kBalanceRampedSafePush` (T1BRAKE),
`kBonkBacksOffWall` (T1BONK).

Side note for THUG2 itself (not a THUG1 difference): script_cfuncs.cpp:405 multiplies `double(value) x 16.666666F` in
double; the original's FMUL at 24 bits rounds 3 x 16.666666 to exactly 50.0 where the double gives 49.999998 -> 49 ms.
Only matters at whole-ms boundaries (e.g. frame counts whose ms is a multiple of the countdown step).

## The three leads

- (a) Frame 944 (1.45 vs 1.20 deg): the ground turn 0x0055E790 is our turn_on_ground (same ramp, same constants). The
  trace has 44 air frames before it with the stick left (+ down for the first 25): at 944 velocity = facing x speed in
  both, headings 0.25 deg apart, then the same 1.72 deg / frame. So the facing at landing differs: spin before lean
  (#2), with in-place turn-about-axis in the spin's facing ramp (#3) as second cause. Settle by switching on
  `air_spin_before_lean` (+ `turn_angle_in_place`) for THUG1 and rerunning the twin.
- (b) No: neither 0x005657B0 nor 0x00565F40 tests in-trick or bailing (#4).
- (c) Engine side identical: SetRollingFriction (0x00567C81) = change_wheel_drag (core_member_functions.cpp:827), the
  ground friction gate and the special-friction timer the same. The duration differs through Wait (#1): bails.ns
  "SetRollingFriction <HeavyFriction> ... Wait 3 frames ... SetRollingFriction <Friction>" holds the heavy friction 4
  updates in THUG1, 3 in ours; every later WaitAnim / Wait in the bail shifts too.

## Pairs checked, no difference (THUG2-only extras aside)

do_ground_physics 0x0056DF80 (friction, push, brake, slope turn); the landing block; lean_in_air 0x0055F6A0;
keep_upright; set_physics_state 0x0055CE30; update_speed_override; get_along_facing; should_brake / get_brake /
may_turn_on_slope; get_gravity 0x0055E670; can_push_off 0x0055D410; push_off 0x0055D4F0; turn_on_ground 0x0055E790;
rail-jump turn 0x00560260; jump 0x00560410 (take-off before speed: not kJumpSpeedBeforeTakeOff); lean_push_off_wall
0x00562FD0 (not kWallLeanPushRightTime); keep_off_ceiling 0x00563540 (not kCeilingUnitOffHit); break_vert 0x00565430;
deflect_from_wall 0x0055ED10; wall bounce (has Wall_Bounce_Dont_Flail_Speed); wallplant constants (0.15, 6, 2.0, 1e-4,
0.1); Balance::kickoff 0x0050B6B0 (robot rail present: not kNoRobotRail; same-rail test by node: not
kSameGrindWholeRail; rnd(2) at the same place); balance reset 0x0050B580 and its callers (not kBalanceClearedAtReset);
AdjustBalance (at-hand balance: not kAdjustBalanceManualOnly); no balance-keeping exception (not
kExceptionEndsBalance); uber frig / under-floor part of 0x0055B530 (not kGroundKeptAtContact / kUberFrigStraightBack);
core tick 0x0056F8D0 order; object tick 0x0041BBA0 (script, then components: not kScriptAfterTricks); skater component
list 0x00518DB0 = rider.cpp:1581 order (THUG2 adds SpecialItem, SkaterVehicleSound, TaggingControl, PagerMessage);
rotate component 0x005774A0 (not kTurnFixedRate, not kTurnsBeforeGrind); gap masks 0x00570C60 (not
kLandingFrameKeepsGroundGaps); SetRollingFriction; step_grind_move 0x0056CE20 except #14 (corner test, rail gravity,
backwards toggle, 0.3 facing lerp, matrices, feeler; THUG2-only natas spin and kJumped flag); try_spine_transfer
constants (0.5, 4000, 0.9, 24, 0.1, 30 deg) except #16.

## Not mapped / not line-compared

Matched and skeleton-diffed but NOT read line by line (hunks listed in out/t1audit/skel_phys.txt): start_grind
0x00569840 (THUG2-only Physics_Natas_Delay and a block after the event post), transfer_or_leave_rail 0x0056B280,
step_coping_move 0x0056B010 (kLipStartRidesObject not settled), check_side_collision 0x005693C0, check_side_feelers
0x00563BF0 body, get_skitch 0x005610E0 and the skitch step, step_wall_ride 0x0056E8C0, start_acid_drop /
find_acid_drop bodies, clamp_skater_speed, the commit component (0x00405030 vs restore_right_angles), all walk_*
pairs, dismount / remount order.

Not touched: the trick component and the input path (button update, stick thresholds, trick queue timing beyond the
bash), stats (0x00516AD0 scaling), run timer, random draws and their order (the trace shows ped scripts drawing
differently: kPedAiOwnStreams / random-order suspicion), kWaitWholeMs's siblings (WaitAnim rules,
kAnimWaitKeepsOtherWaits), kSparksEndOffTheRail, kGoalsAfterObjects, kGoalTimersOffRunClock,
kTerrainSoundOwnStreams (THUG1 0x0046F850), kCamAnimSkipBySkaterInput, kFlipMirrorsPose, kVertWallAnyNormal,
kFrictionInDoubles, cheats.

## Micro class (sub-ulp; only if a twin run still differs after the above)

THUG1 double constants where THUG2 has floats (57.29577791868205, 600.0, 0.001, 1 / 100.0, 1000.0, 60.0), groupings
((add x 0.5) / run in the robot rail, held x rate / 600.0 in the turn ramp), CRT sin / cos (0x005F87A0 / 0x005F8670)
against FSIN / FCOS (same values in practice at 24-bit stores).

## Suggested fix order (by likely effect on play)

1. #1 Wait in whole ms (every script's timing; settles lead (c)). Check the "Wait 999 frames" caveat first.
2. #2 + #3 spin before lean, turn-about-axis in place (lead (a)) - rerun the twin; expect frame 944 on to match.
3. #4 wallplant / wall ride mid-trick and bailing; #5 no late wallplant; #7 wall ride after a wallplant; #6 split the
   wallplant move class.
4. #8 turn round keeps the flip.
5. #13 bash get-up (with round T1BAIL's scripts).
6. #9 shoulder spin delay, #10 vert target feeler, #14 rail overshoot, #15 balance same type.
7. #11, #12 (existing switches, rare), then #16-#19.
Then the not-compared list: grind start / lip / skitch / walk, then input and random order.

## Script-side suspicions (not audited)

- THUG1's scripts use the `Backwards` member, never flip_skating_backwards (#8's script half).
- bails.ns timing rests on Wait / WaitAnim counts (#1); SpeedCheckStop's friction 100 under 300.
- THUG1's physics.qb has no Physics_late_wallplant_frames / Wall_Ride_Delay-after-plant values: values fetched by our
  THUG2-only paths fall back to THUG2's globals unless the paths are gated (#5, #7, #20).
- Acid drop / break vert trigger combination (#21) and the bash's button set are input-side.

## Checks

Headless Ghidra and node helper scripts only. No build, no typecheck / lint / test, no game run.
Helpers: out/t1audit/ (Dump.java, DecF.java, Imp.java, match.ts, names.ts, qbnames.ts, skel.ts, tokens.ts, tk.sh, their
.tsv / .txt outputs, notes.md = the working notes with addresses per finding).

## For the user to check by hand (after the fix rounds; THUG1's own game as the reference)

1. Bail on flat ground at speed: the slide length and the time until BashOn / the get-up match THUG1 (#1).
2. Air with spin + lean held, land: the first ground frame's heading as THUG1 (twin frame 944) (#2, #3).
3. Wallplant in the middle of a flip trick, and while bailing into a wall: THUG1 does both (#4).
4. Touch a wall and press the plant a few frames late: THUG1 does nothing (#5).
5. Wallplant then wall ride at once: works in THUG1 (#7).
6. Land backwards: the skater turns round; switch / regular state as THUG1 shows it (#8).
7. Mash after a bail: the get-up speeds up as in THUG1 (#13).
8. No vert wallplant and no sticker slap in THUG1's career (#6).
