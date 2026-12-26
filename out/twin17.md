# TWIN17 - the T3CEND check; THUG1's path follower and acos (wound up early)

NOT tested by hand in the game yet. Replay B only (THUG2-4 + THUG1-twin8, under the lock, muted; both games closed;
lock released). Replay A not run. The round was wound up at the lead's request (usage limit).

Branch worktree-agent-ac65b1144a6ee64d4: TWIN16 (f93c571aa, ad81a4a83) and round-t3cend (a39c274ed; its pipeline
commit 18d3219 fetched from the round-t3cend worktree) merged onto main 4dba09231. Commits: root c29e655e9 (+ this
record); pipeline 7f2e7fd on branch twin17 (on 18d3219). Nothing pushed.

## Part 1 - T3CEND against the twin: FAILS
Replay B (20261224-122207) with TWIN16 + T3CEND (+ this round's fixes) splits at **K 495**, TWIN11's symptom (TWIN16
reached K 605). The log line added this round (cscript_manager.cpp relaunch_scripts_referring_to: "script: X begun
again") shows T3CEND's loop in career_moves.cpp install_skater_layer beginning 10 running scripts again when the THUG1
source layer installs, among them **Car_CheckForSkater01 (0x0420ad1a) twice** - the skate-shop cars, whose relaunch
steps the career's own Car_CheckForSkater_Pause counter: NJ's car checks for the skitching skater on other frames (the
pf= note at K 495: the car's step distance T1 410637d4 / ours 41056f94). Others: 0x7c76c039 x5, 0x457302c2,
0x2f47c7c3, 0x376be729. Cause: every script referring to ANY name the layer installs is begun again, not only those
whose cached code was dropped while they ran it. Suggested fix (the objectives session's): begin again only scripts
whose current code was freed. T3CEND's code not changed here. Traces/log: out/r17/.

## Part 2 - causes found by reading (both fixed, neither confirmed by a replay yet)
1. **B K 606, the car's x - THUG.exe's path follower sums x, y, z** (0x0050FAB0-0x00510C33; THUG2 0x00469B00-
   0x0046AA9F sums z, y, x / x, z, y): the distance along the heading (0x005107C4), every span (0x00510424,
   0x00510473, 0x0051020D, 0x0051028D, 0x005105CD, 0x0051074D), compute_arc's four lengths (0x0050FB03, 0x0050FB88,
   0x0050FC84, 0x0050FD10) and its dot (0x00402110); the arc's radius (half chord x short-of) stored, / bisector
   (0x0050FD88); the arc length from the acos stored as a float (0x0050FEBF). Same in both: refresh_placement,
   arc_step, start_corner, the blend, path speed 0x0043B110, update_path 0x0043EE90. Fix: under kVectorSumsXyz
   (path_follower.cpp span_to / get_dot / compute_arc) - every path follower (cars, peds on paths, objects).
2. **A K 376, the facing's z at a side wall - THUG.exe's acos is the double's.** THUG.exe's CRT acos 0x005F88D0 takes
   its SSE2 path 0x00602A70 whenever the exceptions are masked; it does not test the precision bits (0x005F88F8 AND
   0x7F). THUG2's 0x00623630 computes sqrt((1+x)(1-x)) at the 24-bit precision. New EngineDifference
   **kAcosInDouble ("acos_in_double")**: maths::set_acos_in_double (x87.h) - every X87 acos; THUG1 fact in the
   pipeline's career_physics.ts (+ test). Also the deflection's dot 0x0055ED25 x, y, z under kXyz.
   Not confirmed: the new dw= notes will show it.
3. Yaw callers of 0x0042F6D0 (TWIN16's list): the hang transition (walk_moves 0x0052AD10 / THUG1 0x00467231) and
   the vehicle camera (0x00524780 / 0x00524940, THUG1 0x00457057 / 0x00457398; its dot x, y, z and its step
   (rate x angle) x frame) now go through maths::turn_about_y (THUG2's form is bit-identical). The walk camera
   (0x004618AA / 0x004618EF) and 0x00529F80 already match. Not audited: unpaired THUG1 callers 0x00434DD0,
   0x004398F0, 0x0047A0D0, 0x0050A0E0, 0x005732F0 (net), 0x00573420 (net).
THUG2's own modes and THPS3/4: unchanged (every change sits behind kXyz / kAcosInDouble, or is the same expression).

## Instrumentation
pf= (the skitched car's path steps; ours core_physics_skitch.cpp via PathFollower::set_tick_observer, THUG1
twin_thug1.cpp wrapping 0x0043EF1A -> 0x005107A0) and dw= (the wall deflection; ours deflect_from_wall, THUG1
0x0055ED10). twin_bits.ts compares both.

## Checks
x64 RelWithDebInfo -j2 OK; recorder OK; typecheck pass; lint pass; npm test 1175 pass / 1 fail
(trigger_data.test.ts: PortedCareer_JustGotLevelFlagBit - T3CEND's core change, not pinned). make_menu_level on
THUG2-4 rc 0 (0 name problems, 0 endless waits).

## Next
1. T3CEND's relaunch narrowed (its session), then replay B again: expect K 605+, then check the pf= notes at 606.
2. Replay A with the dw= notes: confirm the acos cause at K 376.
3. The unaudited yaw callers above.
