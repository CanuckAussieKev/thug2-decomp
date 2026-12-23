# T4AUDIT2 - THPS4's skater physics against ours, second pass (report only)

Round T4AUDIT2, branch `worktree-agent-a870e612671518b40`. **No source changed.** Continues `t4audit.md` (differences
#1-#11): the tiers its "Not line-compared" list named. Numbering goes on at #12.

NOT built, NOT run in the game: nothing to build (a record and helper scripts only). No typecheck / lint / test run
(the helpers are scratch tools under out/, outside the checked trees).

## The first thing to know: the first pass's dump did not hold all of THPS4's code

Both passes read THPS4 from a Ghidra dump (`C:\Dev\scratch-t4audit-ghidra\t4.dump`: every function Ghidra made, with
its instructions). Ghidra's analysis did not make functions for code reached only through a table (virtual methods,
script commands, a jump from a stub): **about 215 KB of code bytes in the first section lie outside every function of
the dump** (out/t4audit2/gaps.ts lists the holes; 158 holes of more than 60 bytes between 0x00480000 and 0x00520000).
Anything the first pass concluded from "no function calls X" / "the only reader of Y" was a statement about the dump,
not about the exe.

What that hid, found this round (out/t4audit2/DisGap.java disassembles and decompiles a hole in a read-only project
copy; results in `C:\Dev\scratch-t4audit-ghidra\gap4\`):

| Hole | What it is | Read this round |
|---|---|---|
| 0x004CF1E0 (5.7 KB, behind the stub 0x004CF1D0, in the skater's vtable) | **The skater's first member dispatcher**: 62 script members tested before 0x004D08E0 is called - PlayAnim, WaitAnim, Jump, BashOn / BashOff, Held, HeldLongerThan, Released, FrameIs, AnimEquals, AnimFinished, SpeedEquals / LessThan / GreaterThan, AirTimeLessThan / GreaterThan, GetAirtime, GetAirTimeLeft, GetSlope, DoCarPlantBoost, SetBalanceTrickParams, Obj_MoveToNode, MoveToRandomRestart, the state tests (OnGround, InAir, OnRail, OnLip, OnWall, Crouched, Flipped, Backwards, Braking), CanKick / CanBrake / AutoKick switches, PausePhysics | whole decompile read; WaitAnim, PlayAnim's wobble, BashOn, SetBalanceTrickParams compared with ours (below); the predicates not compared one by one |
| 0x004CB730 (in the skater's vtable) | **A vehicle's hit on the skater**: Carplant / CarBail / FlailLeft | read: #19 |
| 0x004B5CF0 | The skater's exception run (kExceptionEndsBalance's function) | read: confirmed |
| 0x00507340 | Wait (script command) | read: equal |
| 0x005078B0 | GetRandomValue (script command; two draws) | read: micro class |
| 0x00517DA0 | PreselectRandomPedestrians (a draw per part) | identified only |
| 0x0047DDA0 | net king / CTF code (one draw) | identified only (net) |
| 0x004B3AC0, 0x004B3E70 | the skater's pad handler (select_shift, UserSelectSelect) | NOT read |
| 0x004B4EA0, 0x004B5120 | skater.cpp set-up code | NOT read |
| 0x004B54C0 | skater against skater (SkaterCollideBail, MadeOtherSkaterBail) | NOT read (net / 2 players) |
| 0x00499DB0, 0x0049C480, 0x0049C4A0, 0x0049DCA0, 0x0049DEB0, 0x004A0390-0x004A04F0, 0x004A0DC0, 0x004A9B90, 0x004AC920, 0x004ACA60, 0x004B1880, 0x004B18C0, 0x004B21B0, 0x004B3470, 0x004C8CC0, 0x004D95F0-0x004D9670, 0x004DC510, 0x00507550-0x00507D00 | disassembled into gap4/, NOT read | - |
| every other hole (the list gaps.ts prints) | not disassembled | - |

The first pass's "no call" conclusions re-tested against the whole exe (gaps.ts with a target: every rel32 CALL / JMP
in the section, covered or not): the ceiling test 0x004BEB80 has one caller, 0x004C1D38 in the air step (#4 stands);
break vert 0x004B93A0 three (0x004BC00C, 0x004C11DD, 0x004C129F); recover 0x004B8870 one; the bash 0x004D8210 one;
try grind 0x004C6270 two; the wall bounce 0x004BD370 one; the wobble setter 0x004D5F10 one - in the hole (PlayAnim).
The random generator has **five call sites outside the dump** (see "Random draws").

## How it was done

- THPS4.exe read only (C:\Games\THPS4\Game). The first pass's scratch folder reused: t4.dump / t2.dump, the decompiles
  in c4/ (now ~300), dec.sh / v.sh / w.sh. New helpers in out/t4audit2/: `r.sh`, `f.sh` (an instruction range / a
  function out of a dump - the first pass's a.sh reads addresses like 00505e60 as numbers), `kc.ts` (a constant's
  float / double / int at an address, read from the exe - k.sh's headless run was slow), `crc.ts` (script checksums of
  names), `gaps.ts`, `DisGap.java`.
- Each pair: THPS4's decompile read against our C++ (the `// 0x...` function), constants read from the exe, and the
  instructions read wherever the decompiler's output could hide a rounding, a comparison's direction or an argument.
  "H" = the instructions were read; "M" = the decompile was read and the constants checked.
- NeverScript cannot decompile THPS4's bails.qb, groundtricks.qb, liptricks.qb, manualtricks.qb, skater_sfx.qb and
  tricks.qb ("No endif byte"): THPS4's bail scripts stayed unread.
- No leaked source read or recalled; nothing went online; no game run; nothing written into a game folder.

## Differences

| # | THPS4 | Ours | What differs | Effect on play | Mechanism | Conf |
|---|---|---|---|---|---|---|
| 12 | check_wall_ahead 0x004BDA70: 0x004BDC8B-0x004BDD4C | src/game/rider/core_physics_walls.cpp:360-425 | A rule for one place: when the ground's normal y (+0x3784) > 0.99, the wall hit's normal x < -0.5, the level number (0x004EAA40) is 0x17 and the level's load script (+0x85C of 0x00AB5B48) is load_sf2 (0xF1D4F040), and the hit is within 25 of (230, 8, 5835) on each axis, the face counts as skatable (+0x36D4 = 1): the skater is put on it (hit + 0.1 x normal) instead of bouncing. Ours has no such rule. | One spot in San Francisco: THPS4 rides onto the face, ours bounces off it | new (an engine rule, or the converter marks that face skatable) - a port decision, default "as the original" | H |
| 13 | wall bounce 0x004BD370: 0x004BD82B-0x004BD8F0 (THUG2 0x00505D01-0x00505D89) | src/game/rider/core_physics_walls.cpp:505-512 | The second (corner) feeler starts at the position + 1 x lift (Skater_First_Forward_Collision_Height x up); THUG2 / ours + 2 x lift | Which inside corners turn the skater straight back (half speed, FlailLeft) and which only bounce | new, low (`wall_bounce_corner_feeler_one_lift`) | H |
| 14 | grind start 0x004C6750 (no draw: rnd_callers4.tsv and the whole-exe scan) | src/game/rider/core_grind.cpp (grind_along_rail: `along == 0.0 ? maths::rnd(2)`) | Landing on a rail with the velocity exactly across it THUG2 draws rnd(2) for the way; THPS4 goes forwards, no draw | Rare (an exact 0); when it happens one more draw in the random order | new, low | H (the call list) |
| 15 | lip branch of 0x004C6750 | src/game/rider/core_grind.cpp:339 (start_lip_trick: `gap->scan_for_gaps`) | THUG2 scans the gaps at the lip's start, before the LipTrick script; THPS4 only its per-frame gap check (0x004D6330) after the state's step | A gap that ends on a lip is given one script earlier in ours (same frame) | new, low | M |
| 16 | recover in air 0x004B8870: 0x004B8895-0x004B88C7 | src/game/rider/core_physics_turning.cpp:368-374 | THPS4 leaves only when riding an object and (rising or the spine flag is on). THUG2 leaves whenever the acid-drop (spine) flag is on. The recover is called while L2 + R2 are held - the transfer's own buttons - so during a THPS4 spine transfer over non-vert ground (a face without the vert flag, normal y >= 0.2, within 500 below) vert air is cleared, the recover flag set and the skater turned upright at Physics_recover_rate | A spine transfer held over flat ground (a spine beside a deck / a street): THPS4 levels the skater out and drops vert air; ours keeps the transfer's lean | new (`recover_during_spine`) | H |
| 17 | ground turn 0x004B7DA0: 0x004B7F03-0x004B7F3A | src/game/rider/core_physics_turning.cpp:80-88 (turn_velocity), :171-183 (the kGroundTurnFloatRate branch) | THPS4 stores the sine of rate x frame as a float (FSTP float [ESP+0x10]) and multiplies with that; the cosine stays in the register. Ours (kGroundTurnFloatRate) uses both unrounded. THUG2 (0x0050368D-0x005036B6) keeps both in registers but takes them of the rounded angle | A last-bit difference in the velocity on frames the skater turns on the ground - every such frame, so it adds up over a run; nothing a player sees, but not bit-for-bit | within `ground_turn_float_rate` (the sine rounded to a float); THPS3's 0x0049C130 to be read for the same store before it is shared | H |
| 18 | WaitAnim member, in 0x004CF1E0 (case 0x74CF5C94) | src/engine/gfx/anim_channel.cpp:1330-1368 (BlendChannel::wait_anim, THUG2 0x0047FDCE) | THUG2 limits the time waited for to the animation's end (`forwards ? wait > end : wait < end` -> end); THPS4 has no such limit. The rest is equal (frames x 1/60, Percent, seconds, ms x 0.001; Relative / FromEnd by direction; the test at once; the per-frame test 0x004C9402-0x004C947A) | A THPS4 script that waits past its animation's end (a count longer than the animation) goes on at the end in ours; in THPS4 it waits until the animation's time gets there (a looping animation) or something else moves the script | new (`anim_wait_unclamped`) - first search THPS4's scripts for such a wait | H (decompile of the member; instructions of the per-frame test) |
| 19 | a vehicle's hit on the skater, 0x004CB730 (the skater's vtable; gate +0x3454) | src/game/world/car_contact.cpp:198 (CarContactModule::hit - THPS3's 0x004AA4E0), added only to Vehicle nodes with ContactBoxMin / Max, which only the THPS3 converter writes | THPS4 has THPS3's mechanism: in the air at no more than min_car_height_diff (min_car_height_downwards when falling) the Carplant exception; else 5 up and sent away - CarBail at 1.5 x the speed (100 at least), 200 up, when the vehicle is faster than 100 or the skater is in the air, else FlailLeft at 1.5 x (speed + 50) - and turned to face that way. The THPS4 port adds no such component. THPS4's own differences from ours' THPS3 copy: the hit also clears vert air and the vert wall flag (+0x3404, +0x340C); the height is the vehicle's (+0x84 - +0x94 of the argument) less the skater's height above the ground (+0x376C) | If THPS4's vehicles reach it: no car plants, no knock-down by a car in the THPS4 career | port (the THPS4 converter's contact box + the component with THPS4's two differences); **first find THPS4's caller** - the vehicle's test was not located (no rel32 call: it is virtual) | M (the function H; that the career's cars reach it not shown) |

## THUG1 rows tested for THPS4

| Row | For THPS4 | |
|---|---|---|
| T1 #10 (vert target feeler from the point's own height) | Already as THPS4 | THPS4's spine search (0x004B93A0: from 10, +6, to 500 back; each feeler from the point's own height to 4000 below, 0x0058AF94) is ours' find_source_spine (core_physics_acid_drop.cpp:488, kSpineLean): own height, 4000. THPS4 has no hip / acid drop search. H |
| T1 #14 (rail overshoot carried onto a shorter segment) | Yes - existing kRailOvershootAlwaysCarried, already on | 0x004C4030 has no "segment shorter" test. H |
| T1 #16 (blocked spine transfer: no retry flag) | Already as THPS4 | 0x004B93A0 returns with nothing set when the way is blocked; ours sets `transfer_blocked_ = source_spine ? 0 : 1` (core_physics_acid_drop.cpp:729). H |
| T1 #36 (corner transfer: no "found node has a next" test) | Yes, the same; nothing expected | 0x004C3910 reads found->next without a null test. M |

## Switches re-read this round

Re-read in THPS4's code now (decompile or instructions): **yes** = confirmed as the converter states it.

| Switch | Re-read | Where |
|---|---|---|
| kNoRobotRail | yes | 0x0049C9B0: no robot-rail time or nudge |
| kSameGrindWholeRail | yes, in part | 0x0049C9B0 calls 0x004B0DF0 with the last rail's id; 0x004B0DF0's first test read (node id), its walk along the rail not |
| kBalanceStartByKindOnly | yes | 0x004D2BB3-0x004D2D40: Tweak, ButtonA, ButtonB, Type, the same-type return, DoFlipCheck, PlayRangeAnimBackwards. SetBalanceTrickParams (in 0x004CF1E0 -> 0x004D5FF0) only stores a structure at +0x2728 that nothing reads (0x004D61A0 does not) |
| kBalanceClearedAtReset | yes | 0x004CEA60: kind 0, started 0, 0x0049C8F0 four times |
| kExceptionEndsBalance | yes | 0x004B5CF0 (kind and started cleared, the meters off, unless the exception is +0x3394) |
| kBashSetsSpeed (the bash on at the reset) | yes | 0x004CEA60: +0x77C = 1, the event buffer's counts 0; 0x004C93F1 |
| kGroundTurnFloatRate | yes - and #17 | 0x004B7DA0 |
| kGroundSnapAcosUnclamped | yes | 0x004BBD40: acos 0x00574AD0 |
| kTurnFixedRate | yes | 0x004C5970 |
| kWaitWholeMs | yes | 0x00507340 -> 0x00412F70; 0x00411B60 case 2 |
| kAnimWaitKeepsOtherWaits | yes | 0x004C9402-0x004C947A |
| kSparksEndOffTheRail | yes | 0x004CA03C-0x004CA06D |
| kGoalTimersOffRunClock | yes (M) | 0x004E69A0: the goal's clock takes the frame's ms; no run-clock pause read there |
| kCeilingUnitOffHit, kBonkBacksOffWall, kWallLeanPushRightTime, kWallrideWhileTricking, kRailOvershootAlwaysCarried, kSpineLean | yes | 0x004BEB80, 0x004BE050, 0x004BEDC0, 0x004BE050 / 0x004BF240, 0x004C4030, 0x004B8B90 + 0x004B93A0 |
| kWobbleFromManualParams "no" | yes | PlayAnim in 0x004CF1E0: DefaultWobbleParams, a PlayAnim's WobbleParams over it, 0x004D5F10 |
| kNoRailCornerTransfer, kSideFeelersEverySide, kRailVelocityNotLevelled, kLipFacingUpByAllowAngle, kBreakVertKeepsUpSpeed "no" | yes | 0x004C3910, 0x004BF940 (the 500 ms opposite-side test), 0x004C6750, 0x004B93A0 (physics_break_air_up_scale) |
| kFrictionInDoubles | the exe's own functions read (0x004BB200, 0x004BB730, 0x004BB5F0: floats / x87); the switch states PartyMod's replacement, which is not in the exe - **not re-read** | - |
| kFlipMirrorsPose, kPedAiOwnStreams, kTerrainSoundOwnStreams, kCamAnimSkipBySkaterInput, kGoalsAfterObjects, kObjectExistsReadsIdZero, kObjectSoundRangeFromWave, kRandomSeedAtRunStart "no", kCheatFrameTime, kCheatSlomo, kScriptAfterTricks, kTurnsBeforeGrind, kTurnAngleInPlace, kVertWallAnyNormal, kNoBrakeWhileTurning, kAirSpinBeforeLean | **not re-read** this round | - |

## Pairs checked, no difference

Collision / bonk family (M unless noted): wall bounce 0x004BD370 (but #13; THPS4 has no wall push-off - refused by the
career's moves; the corner turn pi - turn, the velocity halved, the local-skater gate +0x3538, which resolves the first
pass's open item); deflect 0x004BD120; check_wall_ahead 0x004BDA70 (but #12; 0.01 flat test, 0.1 push-out, trigger 6);
step up 0x004BDDF0; air forward collision 0x004BE050 (0.8 / 0.5 skatable test, step-up with vel.y > 10 or normal.y <
0.1, ledge snap 4 / 2, the vert branch, the wall ride tried mid-trick, the bonk with the moving object's push x 2.0;
-0.1, 0.05, 0.1); side collision 0x004BF240 and 0x004BF170 (±0.25, deflect 0.2, the order); the skater feeler
0x004BCFD0 (flag order, Wall_Non_Skatable_Angle); script side feelers 0x004BF940 / 0x004BF830; ceiling 0x004BEB80;
lean push 0x004BEDC0.

Rail: corner 0x004C3910; try grind 0x004C6270; grind start 0x004C6750 (the same-rail / end-distance rule, the lip test
with the override flag and facing.y > 0, the velocity levelled above 10, bad ledge, sideways / backwards, the boost;
but #14, #15); rail step 0x004C4030 (the jump with Rail_Jump_Angle, the balance and perfect rail, gravity, the corner
test, the overshoot and the clear test, the facing's lerp, the feeler ahead, the face-flag 0x1000 rule).

Air: lean 0x004B8B90; recover 0x004B8870 (500, 0.2, 0.9; but #16); keep upright 0x004DD9B0 (0.95, ±1.2); **break vert
and the spine transfer 0x004B93A0, whole** (Skater_vert_push_time with no left / right / square / circle, or both
triggers; the slow path: speed x physics_break_air_speed_scale off the drawn normal, the up speed x
physics_break_air_up_scale, the forward tilt, three flags; the trigger path: the vert-only wall feeler 0.5 ahead, the
search, |facing| < 0.9 or farther than 24 -> straight up, the stepped flight time less two frames (0.1 at least), the
speed test against the rounded speed needed, the feeler to the target, the award script, the flags; no spine or too
slow: 24 off the drawn normal, the tilt, the recover flag) against rotation.cpp:297 and
core_physics_acid_drop.cpp:552 (H for the constants: 0.5, 4000, 10 / 6 / 500, 0.9, 24, 0.1, 1e-6, 0.5); its three
call sites (the ground check 0x004BC00C; the air step's left-vert branch with the feeler from up + 1 to up x -23,
Skater_vert_active_up_time and Skater_Vert_Allow_break_Time; the air step's vert air + both triggers + rising) against
core_physics.cpp:356 and :496; start vert air 0x004B9170 (1 down, 0.001, Physics_Vert_Push_Out, three flags, step 6).

Ground: the ground check and keep-to-ground 0x004BBD40 (the feeler Physics_Ground_Snap_Up to 200 below; a non-skatable
hit under 0.001 moves the skater out by the normal; Ground_stick_angle / _forward; tan(acos) x the frame's move against
Physics_Ground_Snap_Down; the snapped flag at 2 and 0.99; triggers 4 and 5; but #1's skitching values and #10); ground
normal 0x004BBB10 (Normal_Lerp_Speed x frame x 60); slope turn 0x004BA620 (0.001, the sign, the last step); ground turn
0x004B7DA0 (the sharp rate under 10 ramped over 600 ms x 1/600; but #17).

Balance: kickoff 0x0049C9B0 (New_Grind_Sub_Time / Same_Grind_Add_Time, Repeat_Min, the draw for any kind but a manual
/ nose manual, Repeat_Multiplier, Lean_Repeat_Multiplier with the cheese, Lean_Bail_Angle x 0.9, Cheese); parameters
0x004D61A0 (GrindParams for grind and slide, ManualParams for manual and nose manual, LipParams, SkitchParams, else 0);
wobble 0x004D5F10 (five values through the stat scaling).

Scripts: Wait 0x00507340 (seconds x 1000, frames x 16.666666, game frames, one_per_frame, a bare number ms, each
truncated; 999 frames the frame sync - round PHYS6's); the wait update 0x00411B60 (counts, the whole-ms countdown with
its first-Update marker +0x3C4, one-per-frame); WaitAnim (but #18); BashOn (the flag and the event buffer cleared) /
BashOff; DoBalanceTrick 0x004D2BB3.

Reset and end of run: the skater's reset 0x004CEA60 against Rider::relaunch (the balances, the bash on, the sparks off,
the 25 timed flags, the state; field by field only where a switch names it); BailOn / BailOff / BailIsOn (0x004D48DD,
0x004D2F0E, 0x004D0AA8: one flag, +0x3261, as ours); end of run 0x004D8790 (RunHasEnded, or ForceEndOfRun once, in the
modes that end runs) against end_run.cpp:108.

Input: check_trigger 0x004D69A0's kinds are all known to ours (Press, Release, InOrder, TapTwiceRelease,
TapOnceRelease, TripleInOrder, TripleInOrderSloppy, TripleInOrderStrict, HoldTwoAndPress, HoldThree, AirTrickLogic,
ExtraGrabTrickLogic, the eight directions); TripleInOrder and Release read step by step (the 100-event ring, the time
test `duration <= now - time` ending the scan, the used marks): as ours. The rest: see "Not mapped".

## Random draws

- The draw in the member dispatcher (0x004D5223) is **PlaySkaterStream**'s: a shuffle of `num_possible` (10 unless
  given) draws for the first stream - the same shuffle as ours (cfunc_play_skater_stream,
  src/game/rider/skater_misc_cfuncs.cpp:167; THUG2 0x005B4AF0). Equal.
- **Five call sites of the generator are outside the dump**, so missing from out/t4audit/rnd_callers4.tsv and from the
  "18 callers" the ped_ai_own_streams fact counts: MoveToRandomRestart (0x004D04FB: rnd(8), up to 20 times, until the
  restart differs from the last), GetRandomValue (0x0050793E, 0x005079B4), PreselectRandomPedestrians (0x0051808A: a
  draw per part until an allowed one), net king / CTF (0x0047E15C). The fact's conclusion (only THPS4's own code draws)
  is not changed by them; its list is short by five.
- Within the skater's frame (0x004C8ED0): the script's draws (PlaySkaterStream, GetRandomValue, the scripts' Random
  tokens, DoBalanceTrick's kickoff draw) come with the script, after the trick checks and before the bash and the
  state's step; the balance update's two (0x0049CBF0) after the step. Ours runs the same order with
  kScriptAfterTricks. Differences in the order: #14 (one draw THPS4 does not make). The scripts' own Random tokens
  were not traced.

## Side finding (THPS3's switches, not THPS4): the park editor test's polarity

The checksum the rail code tests, 0xD443A2BC, is "Off": the park editor's state OFF - an ordinary level. Our rider
code names the test `in_park_editor()` (core_rail.cpp:64; also kParkEditorLevel / kParkEditorTestPlay and comments in
core_grind.cpp, adjust_physics.cpp, rail_manager.h), which reads the wrong way round: it is true in ordinary levels.
THPS4 tests the same checksum the same way as THUG2 in every rail place, so nothing differs for THPS4. But the THPS3
switches written against that name - kNoRailCornerTransfer (applied only when `!in_park_editor()`, that is, only in a
park), kRailLeavesAtAnyFace, kNoRailFeelerGoingOn, kRegrindAnyAlignment, kNoRailEndDistanceCheck - may be applied in
the wrong case in a THPS3 career. Not resolved here (out of this round's scope): each needs its condition read against
THPS3.exe with the polarity in mind.

## Not mapped / not line-compared

- **The trick queue** 0x004B63E0-0x004B75F0 (0x004B6B70, 0x004B66E0, 0x004B6950, 0x004B72E0, 0x004B70B0, 0x004B73C0)
  and the rest of check_trigger (TapTwiceRelease, TapOnceRelease, InOrder, HoldTwoAndPress, HoldThree, AirTrickLogic,
  ExtraGrabTrickLogic, TripleInOrderSloppy / Strict): kinds matched, bodies not compared line by line.
- **The pad update**: the handler 0x004B3AC0 / 0x004B3E70 was outside the dump; disassembled, not read. Button timing
  (press / release times, the event ring's writes) not compared.
- **The first dispatcher's predicates** (0x004CF1E0): HeldLongerThan, Released, FrameIs, AnimEquals, AnimFinished, the
  speed and air-time tests, GetAirtime, GetAirTimeLeft, GetSlope, DoCarPlantBoost, Obj_MoveToNode (its NoReset /
  orient branches), MoveToRandomRestart - read, not compared with ours one by one.
- **Bails**: THPS4's bail scripts (bails.qb does not decompile); the get-up; skater against skater 0x004B54C0.
- **The rest of the holes**: every function listed "NOT read" in the first table, and the ~150 holes not disassembled
  (out/t4audit2/gaps.ts prints them). A hole can hold a caller, a reader or a draw that no dump-based search finds.
- **The vehicle's side of #19** (which THPS4 vehicles test the skater, and with what box).
- **0x004B0DF0**'s walk along the rail; the scripts' Random tokens; the big member dispatcher 0x004D08E0 beyond the
  cases named in the two passes.
- The 16 switches marked "not re-read" above.

## Micro class (rounding only, no flag proposed)

Deflect 0x004BD120 takes acos unclamped (ours clamps the cosine to [-1, 1]) and compares the rounded angle; the corner
transfer's stop.y is (y + 0.1) + 6.0 against y + 6.1; the clear-to-point test sqrt > 6 against the squares; the lip
start's right row normalised in THPS4; the side feelers' (angle / frame) x frame; the slope turn's last step (angle /
frame) x frame; degrees as v x pi x (1/180) in two multiplies where THUG2 has one constant (stick angle, forward
tilt, rail jump); the spine axis (+0xD0) written before the speed and blocked tests (read only while the transfer is
on); the Ollied handler cleared at a transfer in ours (THUG2's), not in THPS4 (no jump in the air to raise it);
GetRandomValue's float path: ours works it in doubles and rounds once, the x87 at Direct3D's 24 bits rounds each step
(THUG2's own too - not a career matter).

## Suggested fix order

1. **The dump's holes** before any more "no caller" conclusions: run DisGap over the remaining skater-range holes and
   read the pad handler 0x004B3AC0 - the input path cannot be called compared without it.
2. #19 - find THPS4's vehicle test; if the career's cars reach it, it is the difference a player meets (car plants,
   knock-downs).
3. #16 (recover during a spine transfer) - a visible pose and state difference on a held transfer.
4. #12 (one face in San Francisco) - the user's decision how (engine rule or converter).
5. #18 - only after a search of THPS4's scripts shows a wait past an animation's end.
6. #13, #17 - small; #17 matters only for bit-exact runs (twin runs with ground turns).
7. #14, #15 - rare / same frame.
8. The side finding: THPS3's five rail switches against the park test's true polarity.

## Checks

- Build: not run (no source changed). typecheck / lint / test: not run (helpers under out/ only).
- Game: not run.
- `git status`: only out/pending/t4audit2.md and out/t4audit2/* added.

## For the user to check by hand

1. THPS4 career, San Francisco, near (230, 8, 5835): skate at the wall face there from flat ground - THPS4 rides onto
   it, ours bounces (#12).
2. THPS4 career, a spine with flat ground beside it: hold both transfer buttons through a transfer that passes over
   the flat - in THPS4 the skater levels out (vert air off), ours keeps leaning over (#16).
3. THPS4 career, a level with driving cars (College, San Francisco): ollie onto a car's roof and get hit by one - does
   THPS4 give a car plant / knock the skater down where ours does nothing (#19)?
4. THPS4 career, skate into an inside corner of two walls at an angle: compare which corners turn the skater straight
   back (#13).
5. THPS3 career, a park-editor park and an ordinary level: rail corners, re-grinding the same rail, leaving a rail's
   end - whether the THPS3 rail rules apply in the right one of the two (the side finding).
