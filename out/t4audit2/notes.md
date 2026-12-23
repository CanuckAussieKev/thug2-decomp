# T4AUDIT2 working notes

Record: out/pending/t4audit2.md. Scratch: C:\Dev\scratch-t4audit-ghidra (the first pass's; gap4/ added this round).

## Helpers (this folder)
- `sh r.sh 4|2 <from> <to>` - an instruction range out of t4.dump / t2.dump (string compare; pipe through head).
- `sh f.sh 4|2 <function address>` - one function's instructions.
- `node kc.ts <exe> <va>...` - float / double / int / text at virtual addresses, read from the exe.
- `node crc.ts <name>...` - script checksums.
- `node gaps.ts <exe> <dump>` - code bytes outside the dump's functions; with call targets after the dump: every rel32
  CALL / JMP to them in the first section, marked "NOT COVERED" when no dump function holds it.
- `DisGap.java` - Ghidra headless post-script (run with -readOnly -noanalysis on the project copy):
  `DisGap <out folder> <from> <to> [<from> <to>...]` disassembles from the first non-padding byte, makes a function,
  writes <address>.c / .asm, goes on after it.

## THPS4 skater offsets used (object pointer at +0x634)
Object: pos +0, old pos +0x10, safe pos +0x20, velocity +0x30, rows +0x40 right / +0x50 up / +0x60 facing, display
matrix +0x80, spine velocity +0xC0, spine axis +0xD0, frame length +0xE0.
Skater: state +0x3520 (0 ground, 1 air, 2 wall ride, 3 lip, 4 rail); timed flags 8 bytes each from +0x33DC (crouched;
+0x33FC flipped, +0x3404 vert air, +0x340C vert wall, +0x3414 on vert, +0x341C left vert, +0x3454 car-hit gate, +0x3464
bailing, +0x347C spine, +0x3484 recover, +0x348C skitching); +0x3538 local skater; +0x36D4 hit skatable; +0x3770 drawn
normal, +0x3780 ground normal, +0x3790 old normal, +0x37A4 blend; +0x376C height above the ground; +0x37CC rail node;
+0x36CC ride tracker; +0x2730 balance kind, +0x2734 started, +0x2728 SetBalanceTrickParams' structure (never read);
+0x77C bash on; event ring +0x998 (0x18 each, 100), count +0x12F8, newest +0x12FA; +0x3217 WaitAnim on, +0x3218 its
time, +0x321C the animation's time at PlayAnim; +0x3261 BailOn; +0x3394 the exception that keeps the balance.
Pad: +0x780 up, +0x7A4 down, +0x7C8 left, +0x7EC right, +0x810 / +0x858 L1 / R1, +0x834 / +0x87C L2 / R2, +0x8A0 /
+0x8C4 circle / square, +0x8E8 triangle, +0x90C X (press time at +4 of each, release at +8).
Script: wait type +0x3EC (1 count, 2 timed, 3 blocked, 0xB one per frame), +0x3C0 count, +0x3C8 ms left, +0x3C4 the
first-Update marker.

## The first dispatcher 0x004CF1E0: members
AutoKickIsOff, ForceAutokickOff, CanKick, Released, UnpausePhysics, PlayAnim, AddSkaterToWorld, Flipped,
AirTimeLessThan, DoCarPlantBoost, GetAirTimeLeft, AnimEquals, SkaterIsNamed, RightPressed, Braking, HeldLongerThan,
BashOff, ForceAutoKickOn, PausePhysics, InAir, TriggerType, Crouched, SetTrickName, Jump, OnLip, OnGround, CanKickOn,
BlendperiodOut, WaitAnim, AnimFinished, LeftPressed, ResetLookAround, DownPressed, Obj_MoveToNode, UpPressed, FrameIs,
GetSlope, RestoreAutoKick, OnWall, CanBrakeOn, RemoveSkaterFromWorld, MoveToRandomRestart, BashOn, SpeedLessThan,
GetAirtime, SpeedGreaterThan, CanKickOff, OnRail, SetBalanceTrickParams, CanBrakeOff, Held, Backwards, and ten whose
names qbnames.tsv does not have (0x4F50277C, 0x72C926CA, 0x7DCC5FB9, 0x80C81FC8, 0x80FDBDF2, 0xAC0F36D0, 0xB1A3D393,
0xBD8CE56A, 0xF937CCF8 and one more). Anything else goes to 0x004D08E0.

## Not decompilable
ns.exe fails ("No endif byte") on THPS4's bails.qb, groundtricks.qb, liptricks.qb, manualtricks.qb, skater_sfx.qb,
tricks.qb and about 30 others: no .ns for them in ns4/.
