# TWIN12 - the twin's split at frame 1154 (session 20261224-122207)

NOT tested by hand in the game yet. Replayed in the twin (THUG2-4 + THUG1-twin8) only.

## Cause
Not an engine difference: the twin's THUG1 wasn't running THUG.exe's own code at the ground check.
- At 1154 both games hand the ground check (THUG.exe 0x00568C80, ours check_for_ground / keep_to_ground)
  identical inputs except the facing z, 5 ulps apart; the hit is the street 35.35 below (NJ obj 1110 face 17).
  The turn (facing in the hit's plane . facing in the ground's) rounds to 1.00000012 (3f800001) in both.
- THUG.exe's acos 0x005F88D0 of that is NaN (probed in THUG1's own process: acos(1.0000001192) = -nan), so
  the reach test fails and the skater stays on the ground - what kGroundSnapAcosUnclamped (THUG1 fact, round
  PHYS3) models, and what ours did.
- But THUG1 went to the air. Counters on the ground check's branches (0x00569031 / 0x00569042 / 0x00569048 /
  0x00569100) showed it took the reach test with reach = 8.2 (Physics_Ground_Snap_Down alone) and tan = 0.
- The CALL at 0x00569081 no longer called 0x005F88D0: partymod.dll (loaded by THUGPM.exe) points it, and the
  net skater's ground snap's acos call at 0x005746FB (in 0x00574380), at its +0x11F0 - an acos "clamp"
  (`sub esp,8; fst; ftst; jl; fld1; fcom st1; fstp st0; jle; fstp st0; fld1 ...; push 0x005F88D0; call`)
  whose JL / JLE read the CPU's flags from its own SUB ESP,8 rather than the FPU's: it always replaces the
  argument with 1. acos(1) = 0, tan 0, reach = the snap-down minimum. THUG.exe never does that.

## Fix (tools/physrec/recorder/twin_thug1.cpp)
Rule: the twin's THUG1 runs THUG.exe's own calls where a DLL wrapped them. restore_wrapped_calls() compares the
exe's code with its file on disk; every CALL rel32 that called X on disk and now calls into another module (not
the recorder) whose first 64 bytes `push X` is given its disk bytes back. Calls a DLL replaced outright (no push
of the original target - PartyMod's window / input work) are left alone. Runs at install and again at the first
ground check (PartyMod patches after the recorder installs). In this replay it gave back exactly two calls:
  twin: the call at 0x00569081 to 0x005F88D0 given back (partymod.dll +0x11F0 wrapped it)
  twin: the call at 0x005746FB to 0x005F88D0 given back (partymod.dll +0x11F0 wrapped it)
No engine change: kGroundSnapAcosUnclamped stands (it is THUG.exe's behaviour). No converter change.
(Question for the lead/user: PartyMod's THUG1 - as players run it - always uses the snap-down reach here. The
port follows THUG.exe; if the user wants PartyMod's behaviour it would be an engine difference of its own.)

Also (diagnostics, kept): gc= on the K lines - THUG1's ground check inputs/outcome as float bits (recorder
t1_ground_check), ours the same plus turn / into / dist / along (core_physics.cpp under [debug] collision_events,
collision_events::note_ground_check).

## Replay
The 1154 split is gone; the velocities now part at frame 3333 (NJ, houseporchx01 face 1, a 10.56 step down):
THUG1 keeps to the ground, ours rejects it (turn exactly 1 -> reach 8.2 < 10.56). THUG1's facing is
3e11e9c0,0,bf7d6342 vs ours 3e11e9b7 - 9 ulps in x; THUG1's turn is presumably past 1 (NaN -> kept) where ours
rounds to exactly 1. So the next split is again the knife-edge of the turn at 1, from the facing's float bits
drifting: gc= facing bits differ from frame 22 on by a few ulps (and from ~31 ours' gc= seems a frame ahead of
THUG1's for the same bits - check whether that's the noting point or a real frame offset). Next round: find where the
facing (object +0x80) first rounds differently.
Traces: out/tw12/r11-thug1.trace, r11-ours.trace, compare11.txt.
