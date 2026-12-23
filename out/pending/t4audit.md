# T4AUDIT - THPS4's skater physics against ours as the THPS4 career runs it (report only)

Branch `worktree-agent-ad9f9087f895f4de1`. **No source changed** - this record and the helpers in out/t4audit only.
NOT run in the game. No build, typecheck, lint or test was run (nothing they cover changed). Method and format: the
THUG1 audit's (t1audit.md, t1audit2.md).

## How it was done

- THPS4's exe read in headless Ghidra on a COPY of its project (scratch folder `C:\Dev\scratch-t4audit-ghidra`, not in
  the repo): every function dumped (t4.dump, 4,746 functions), the skater's ranges 0x004B3000-0x004DA400 and
  0x0049C000-0x0049D400 decompiled (290 functions), single functions by address after that. THUG2's side: our C++
  (the `// 0x...` comments) and the THUG1 audit's dump of the reference build.
- Pairing: THPS4 keeps the names of its tuning values and events as strings, so pair4.ts pairs a THPS4 function with a
  THUG2 one by the names both read (namepairs.tsv); match4.ts grows the pairs along the call graph (pairs.tsv: 952
  pairs, 290 identical token streams, 21 loose, 624 different). The skater is one big class in THPS4, so every
  physics pair is "different" as tokens: each was read, not diffed.
- Each pair below was read in the decompiler against our C++; "H" rows were also read in the instructions. The
  baseline is THPS4's engine facts today (the converter's PHYSICS_ENGINE, 34, + the pipeline's 7).
- **What this round read line by line:** update order, ground step, speed clamp, brake / kick / push, turn round, set
  state, jump released, jump, air step (top, landing, vert wall), air spin, ground check (shape), wall ride start and
  step, lip step, skitch (try, get, ground step's skitch branch), balance update, stats, bash, frame-end feeler
  (feeler and uber frig), every trigger push of the rail / lip / ground code. **What it did not** is in "Not mapped /
  not line-compared" - the collision family, the rail step and the trick queue rest on the earlier rounds' records.
- THPS4's scripts (163 non-level .qb decompiled into the scratch folder) were used to decide whether an engine path
  can be reached (an event with no handler, a parameter no script passes).

## Differences

| # | THPS4 | Ours | What differs | Effect on play | Mechanism | Conf |
|---|---|---|---|---|---|---|
| 1 | ground step 0x004BFE30: 0x004C0594-0x004C05BB; ground check 0x004BBD40 (Physics_Ground_Snap_Up_SKITCHING, Physics_Ground_Snap_Down_Skitching) | src/game/rider/core_ground.cpp:70 (move_on_ground's skitch branch, THUG2 0x0050EE70), core_physics.cpp:284 | Skitching and settled on the tow point (+0x2868 clear) THPS4 runs the whole ground check, with its two skitching snap values: the skater is kept to the ground under it, takes its normal, fires the ground's triggers, and LEAVES the ground (GroundGone, air) when there is none within the snap. Ours (THUG2's) only reads the terrain with a feeler 36 above / 200 below. | Skitching over a kerb, a ramp or a gap: THPS4's skater follows the ground and can come off; ours stays glued to the car's point. Skitch goals over bumps. | new (`skitch_keeps_to_ground`) + the two values in THPS4's profile | H |
| 2 | spin 0x004B80E0 | src/game/rider/rotation.cpp:121 (read_held_spin) | No shoulder-button spin delay: L1 / R1 (+0x810 / +0x858) spin at once. Ours waits skater_xbox_shoulder_turn_no_rotate_time unless PS2 controls are on. (= THUG1 #9) | Spin on the shoulder buttons starts late in ours with the default controls | new (`no_shoulder_spin_delay`), one flag for THUG1 and THPS4 | M |
| 3 | lip step 0x004C56E0: one push, type 9, at 0x004C590F; type 8 only from the SetState member leaving Lip (0x004D30F3) | src/game/rider/core_states.cpp:93-94 ({7,2} then {7,4}), core_jump.cpp:380 | Jumping out of a lip THPS4 fires ONE trigger (LIP_JUMP); ours fires two event lists. (= THUG1 #25) | A THPS4 `TRIGGER_LIP_OFF` script runs at the jump in ours; a lip trigger script with no type test runs twice | new (`lip_jump_one_trigger`), one flag for THUG1 and THPS4 | H |
| 4 | wall ride step 0x004C2670 (its callees: no call of the ceiling test 0x004BEB80, the only reader of Skater_default_head_height) | src/game/rider/core_wallride.cpp:271 (keep_off_ceiling_at_wall, THUG2 0x005051B0) | THUG2 leaves the wall when the head meets a ceiling; THPS4's wall ride has no ceiling test | Wall rides under a low roof / overhang carry on in THPS4, end in ours | new (`wallride_no_ceiling`) | H |
| 5 | wall ride step 0x004C2670: pushes 4 then 5 when the object under the feeler changes | src/game/rider/core_wallride.cpp:327-331 ({1,5} then {1,3}) | THPS4 fires SKATE_OFF then SKATE_ONTO; ours fires THUG2's off-edge list ({1,5} = the converter's TRIGGER_SKATE_OFF_EDGE) then {1,3} | A wall object with a TRIGGER_SKATE_OFF script misses it while wall riding; one with TRIGGER_SKATE_OFF_EDGE runs when it should not | new, low (with #3: the trigger lists by career) | H (pushes), M (ours' mapping) |
| 6 | air step 0x004C0B70 (landing: "not yet" after a step-up) | src/game/rider/core_physics.cpp (land_on_hit) | THPS4: stepped && (vel.y > 10 or steep). THUG2 adds && more than 500 ms since the skater stopped riding an object | Landing right after leaving a moving object | new, low | M |
| 7 | air step 0x004C0B70 (vert wall follow) | src/game/rider/core_physics.cpp (follow_vert_wall) | THUG2 skips the vert wall follow while riding an object; THPS4 does not test | Vert air on a moving ramp | new, low | M |
| 8 | air step 0x004C0B70: Landed posted right after the state is set (0x004A9DE0 runs the handler at once, 0x004A9BF0) | src/game/rider/core_physics.cpp (land_from_air: at its end) | The Landed handler runs before the landing's flags / velocity are settled in THPS4, after in ours | Only if a THPS4 Landed script reads them in its first statements (not found; not searched exhaustively) | check, then none / low | M |
| 9 | try skitch 0x004D8B90 | src/game/rider/core_physics_skitch.cpp:60 | Skitched event to the skater only (THUG2 also to the car) (= THUG1 #18) | None unless a THPS4 car script has a handler of that name | none | M |
| 10 | ground check 0x004BBD40: break vert skipped only with BOTH +0x834 and +0x87C held | src/game/rider/core_physics.cpp:356 (ps2_controls: second held without the first) | THPS4's own rule is THUG2's original; ours differs only under PS2 controls (= THUG1 #38) | Input, not physics: which buttons keep the skater in vert air off the lip | input (controls), not a physics flag | H |
| 11 | balance update 0x0049CBF0 | src/game/rider/manual_balance.cpp (Balance::tick_frame) | THPS4 keeps THUG2's INTEGER safe-period division (not the float ramp) but stores the lean's two growth parts one after the other and the cheese rate as a float - THUG1's order, the second half of kBalanceRampedSafePush | A float step in the lean now and then | micro class (the flag would have to be split: sum order / ramp) | M |

## Switches settled for THPS4

"this round": seen in the decompile / instructions now. "earlier": taken from the round that added it, not re-read.

| Switch | THPS4 | Evidence |
|---|---|---|
| kNoBrakeWhileTurning | yes | this round (ground step) |
| kAirSpinBeforeLean | yes | this round (air step: spin 0x004B80E0 before lean 0x004B8B90) |
| kVertWallAnyNormal | yes | this round |
| kVertWallNoLowering | no | this round (10 tries x 3) |
| kGravityAfterSpin | no | this round |
| kUprightWhileRotating | no | this round |
| kTurnAngleInPlace, kTurnAngleAcosUnclamped | yes | this round (spin's face ramp: 0x00405730, 0x00574AD0) |
| kGroundSnapAcosUnclamped | yes | this round (ground check) |
| kScriptAfterTricks, kTurnsBeforeGrind | yes | this round (update 0x004C8ED0: order) |
| kBashCountsEveryPress, kBashSetsSpeed | yes | this round (0x004D8210, called from the update) |
| kAnimWaitKeepsOtherWaits | yes | this round (+0x3217 / 0x00410BB0) |
| kCheatFrameTime, kCheatSlomo | yes | this round (update's block) |
| kLipStartRidesObject | yes | this round (0x004C57A1) |
| kLandingFrameKeepsGroundGaps | yes | this round (+0x36D7) |
| kWallrideWhileTricking | yes | this round (no in-trick test in 0x004C1D50) |
| kWallrideNoTopLanding | no | this round (normal.y > 0.9: grind try, ground, Landed) |
| kJumpSpeedBeforeTakeOff | yes | this round (0x004BCAF0) |
| kAirJumpOnlyInVertAir | no | this round (+0x3414 on the ground counts) |
| kFrameEndFeelerPlumb | yes | this round (0.001, 4800; the offsets as ours) |
| kBalanceRampedSafePush | no | this round (integer DIV) - but see #11 |
| kRandomSeedAtRunStart | no | earlier (RUN_START_RANDOM THPS4 reseeds:false) |
| kNoRobotRail, kCeilingUnitOffHit, kBonkBacksOffWall, kWallLeanPushRightTime, kRailOvershootAlwaysCarried, kSameGrindWholeRail, kBalanceStartByKindOnly, kBalanceClearedAtReset, kExceptionEndsBalance, kGroundTurnFloatRate, kSpineLean, kTurnFixedRate, kFlipMirrorsPose, kWaitWholeMs, kPedAiOwnStreams, kTerrainSoundOwnStreams, kCamAnimSkipBySkaterInput, kFrictionInDoubles, kSparksEndOffTheRail, kGoalsAfterObjects, kGoalTimersOffRunClock, kObjectExistsReadsIdZero, kObjectSoundRangeFromWave | yes | earlier rounds (PHYSDIFF, PHYS4-26, SPECIALGAP, T4GOALS); not re-read |
| every other switch (kWobbleFromManualParams, kSpeedCapWholeVelocity, kAirLeanInVertAir, kUprightAtAnyTilt, kBreakVertKeepsUpSpeed, kAirStepUpWhenRising, kNoAirSideCollision, kCeilingOntoHit, kNoAirLedgeSnap, kSideFeelersEverySide, kWallAheadOntoHit, kWallBounceAlwaysFlails, kNoRailCornerTransfer, kRailLeavesAtAnyFace, kNoRailFeelerGoingOn, kRegrindAnyAlignment, kNoRailEndDistanceCheck, kLipFacingUpByAllowAngle, kRailVelocityNotLevelled, kRailSnapStraightDownUnaligned, kAdjustBalanceManualOnly, kBonkNoObjectPush, kWaitSinceStart, kGroundStepRunsOn, kRenderWareCollision, kGroundKeptAtContact, kUberFrigStraightBack, kGroundBackwardsUndoesTurn, kPlayAnimStepsAtOnce, kStaticWorldOnly, kExceptionsAtObjectStep) | no | THPS3's; kSpeedCapWholeVelocity "no" seen this round (clamp 0x004BAF40 = THUG2's), the rest as the earlier rounds left them, not re-read |

## THUG2 features THPS4 lacks - does the THPS4 career turn them off?

| Feature | THPS4 | Our THPS4 career |
|---|---|---|
| Walking | none (the WalkTest block in its exe is dead) | off (FLAG_EXPERT_MODE_NO_WALKING) |
| Wallplant, sticker slap, vert wallplant, wall push | none | refused (career moves); so the late-wallplant window, the plant delay in the wall ride start and the plant-end feeler are never reached |
| Acid drop, bank drop, hip transfer | none | refused; rotate_in_acid_drop unreachable |
| Natas spin, point rails | none | refused |
| Focus, throwing, pressure, created tricks, manual turnarounds, freak out | none | refused / off |
| Air flips and rolls (check_flip_spin) | none | runs, but its trick tables are empty in the career's closed trick namespace: inert |
| Spine transfer, skitch, recover in air | has them | kept (kSpineLean) |
| Jump's `speed=`, the stat structures' `diff` pair (difficulty; +1 in classic) | none | no THPS4 script or structure passes them: inert |
| Ceiling test in a wall ride | none | NOT off: #4 |
| Shoulder spin delay | none | NOT off: #2 |
| Second trigger list at a lip jump | none | NOT off: #3 |
| THUG2-only engine paths still running, expected inert: special friction, kNoSecondSpin, find_nearest_wall_side at landing, the vehicle / tagging components | - | not gated; nothing in THPS4's data reaches them (L) |

Dead or unreachable in THPS4 itself (no difference to make): the extra ground step counter +0x373C (only zeroed),
+0x37B1 (never set), the WallRideBail event posted by 0x004C1D50 when the angle test fails (no THPS4 script sets that
exception; walltricks.qb's script of the name is empty), the state's set-time +0x3524 (never read).

## Pairs checked, no difference

Ground step 0x004BFE30 (but #1) = core_ground.cpp:70; should-brake, kick 0x004BABF0, push 0x004BAD10, brake
0x004BA920; speed clamp 0x004BAF40; turn round 0x004BA3F0 (flip toggled, no script); set state 0x004BC960; jump
released 0x004BC570; jump 0x004BCAF0 (with kJumpSpeedBeforeTakeOff); air step 0x004C0B70's top and landing block (but
#6-#8); air spin 0x004B80E0 (but #2: tap spin, the second pair's ramp, the face ramp, the snap); try skitch 0x004D8B90
/ get-skitch 0x004D8EA0 (6, 120, 180; but #9); balance update 0x0049CBF0's logic (but #11) and its draws (rnd(2), the
shake); wall ride start 0x004C1D50 (triangle window, delay, wall above, minimum speed, upside-down / incident / tilt,
trigger 3, three probes, the side's sign); wall ride step 0x004C2670 (0.68, 0.01, top landing at 0.9 with a grind try
first, 100, triggers 1 and 2, jump up / out speeds; but #4, #5); lip step 0x004C56E0 (with kLipStartRidesObject; but
#3); ground check 0x004BBD40 in shape (but #1's values, #10); stat fetch 0x004BC5E0 and scaling 0x004BC790 (forced
stat, default, net 10 / crown 1 / flag 6, cheat 15, special +3, x 0.1F, switch pair, limit); bash 0x004D8210;
frame-end feeler 0x004C7D00's feeler and uber frig; the rail code's trigger pushes (3 land 0x004C6E2A, 7 lip on
0x004C77ED, 5 next 0x004C513E, 4 off 0x004C3FE8 / 0x004C5603, 2 jump 0x004C4878) against trigger_events.h and the
converter's RAIL_TRIGGER_ARRAYS (round T4GOALS's); bonk pushes 6 (0x004BDA70, 0x004BE050, 0x004BF240).

## Not mapped / not line-compared

- **Collision / bonk family** (0x004BD120 wall bounce, 0x004BD370, 0x004BDA70, 0x004BDDF0 step up, 0x004BE050,
  0x004BEB80 ceiling, 0x004BEDC0 lean push, 0x004BF170, 0x004BF240, 0x004BF940 side feelers): not re-read; rests on
  PHYSDIFF round 2's line-by-line read (kCeilingUnitOffHit, kBonkBacksOffWall, kWallLeanPushRightTime).
- **Rail**: grind start 0x004C6750, rail step 0x004C4030, corner 0x004C3910, try grind 0x004C6270 - only their trigger
  pushes and their place in the update were read. The THUG1 audit's rail rows (#14, #36) were not tested for THPS4.
- **Lean 0x004B8B90, recover 0x004B8870, keep upright 0x004DD9B0, spine transfer 0x004B93A0, start vert air
  0x004B9170**: not read (kSpineLean from the earlier round). THUG1's #10 (vert target feeler height) and #16 not
  tested for THPS4.
- **keep_to_ground's body, slope turn 0x004BA620, ground turn 0x004B7DA0, ground normal 0x004BBB10, frictions
  0x004BB200 / 0x004BB730**: not re-read (kGroundTurnFloatRate, kTurnFixedRate, kFrictionInDoubles; the twin runs
  t4_push / t4_ollie / t4_manual / t4_grind passed on these paths).
- **Balance kickoff 0x0049C9B0, parameters 0x004D61A0, wobble 0x004D5F10**: not read this round.
- **Input path**: the pad update, button timing, check_trigger 0x004D69A0 and the trick queue 0x004B63E0-0x004B75F0
  were not compared. The trigger kinds THPS4's scripts use are all known to ours (Press, InOrder, TripleInOrder,
  AirTrickLogic, ExtraGrabTrickLogic, TapTwiceRelease; TapOnceRelease added by round CAREERANIMS).
- **Script waits**: Wait and the script update 0x00412B90 were not re-read (kWaitWholeMs, the "Wait 999 frames" frame
  sync of round PHYS6); only the WaitAnim rule in the skater update was confirmed.
- **Bails and get-up**: only bash. The skater reset 0x004CEA60, BailOn / Off and the bail scripts were not compared.
- **Timers**: the run timer / end of run 0x004D8790 not read (kGoalTimersOffRunClock from T4GOALS).
- **Random order**: draw sites listed (out/t4audit/rnd_callers4.tsv), the skater's paired (balance 1 + 2); the
  member dispatcher's one draw (0x004D5223, a pick among n) not identified; the order within a frame and the scripts'
  own Random tokens not traced.
- **The member dispatcher 0x004D08E0** (5,078 instructions): only the cases named above.
- +0x3538, a gate before the spin is shown, was not resolved.
- Stance, sound and animation members; the camera; net code.

## Micro class (float order, no logic)

Spin total summed as (180 / pi x frame x speed) + total against our step rounded first; skitch suck compared as
length >= suck against squares; the jump's (most - least) x tense / max against x (tense / max); #11; landing sound
volume from vel.y (sound only).

## Suggested fix order

1. #1 skitch keeps to the ground (the only one a player meets in a goal; needs the two skitching snap values).
2. #3 + #5 the lip jump's and the wall ride's trigger lists (level scripts run at the wrong time; #3 shared with THUG1).
3. #2 shoulder spin delay (shared with THUG1 #9).
4. #4 wall ride ceiling test.
5. #6, #7 (riding-object corners), #8 after a search of THPS4's Landed handlers.
6. Then the tiers not line-compared, in this order: rail step / grind start, the collision family against the THUG1
   audit's rows, bails / reset, the input path.

## Checks

Headless Ghidra on copies of the projects and the node helpers only. No build, typecheck, lint, test or game run.
Helpers: out/t4audit/ (pair4.ts, match4.ts, qbnames.ts, tokens.ts, names.ts, Strs.java, the .sh wrappers, pairs.tsv,
namepairs*.tsv, rnd_callers4.tsv, notes.md = the working notes with addresses).

## For the user to check by hand

1. THPS4 career, a level with a skitchable car driving over a kerb or ramp: in THPS4 the skater follows the ground and
   can come off; in ours it should currently stay glued (#1).
2. Shoulder-button spin with the default controls: is the start of the spin late against THPS4 (#2)?
3. A lip with a level script on it (a gap or sound from the lip): does it fire twice, or at the jump (#3)?
4. A wall ride under a low overhang: does it end early in ours (#4)?
5. Whether #8 matters: any THPS4 trick that looks wrong only in the first frame after landing.
