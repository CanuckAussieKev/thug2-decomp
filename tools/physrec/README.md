# physrec - the physics validation

Records runs in the original THPS3 / THPS4 (and THUG2's reference build), plays their inputs again in our port of
that game's career (THUG2's: its own free skate), and
compares the two frame by frame: the first frame each physics value leaves the original's, and what the skater was
doing then.

- `recorder/` - the recorder: a DLL put into THPS3.exe / THPS4.exe / the reference build while they run (nothing written into the game
  folder, no exe changed on disk) and the program that starts the game with it.
- `src/devtools/physrec.h` (the game) - the replayer.
- `compare.ts` - the comparer.

## Building the recorder

```
tools\physrec\build_recorder.cmd
```

(32-bit, Visual Studio's x86 tools.) Out: `out\physrec\recorder\physrec_inject.exe`, `physrec_hook.dll` and the field
lists `thps3.fields` / `thps4.fields` / `thug2.fields`.

## Recording

```
out\physrec\recorder\physrec_inject.exe C:\Games\THPS3\THPS3.exe
out\physrec\recorder\physrec_inject.exe C:\Games\THPS4\Game\THPS4.exe --ini my_run.ini
out\physrec\recorder\physrec_inject.exe <a copy of THUG2's reference build's folder>\<its exe> --ini my_run.ini --at-entry
```

THUG2's reference build needs `--at-entry`: the DLL goes in before the game's own code runs (the process started
suspended, held at its entry point in memory), because the game makes its window and device before its main loop.
In it the recorder, in memory only: makes the window 640 x 480 and windowed (the device's Windowed flag and size),
not topmost and never activated, keeps the game running when it isn't the active window (its WM_ACTIVATE handler's
minimise / pause skipped), and puts the pad's recorded state into port 0's control data after the game's own read
(THUG2's PS2-format data, the pressures from the buttons). THUG2's main loop counts one refresh a pass and its skater's
frame is the slow-motion factor x 1/60 s, so its runs need no clock lock (`lock_60` only paces it). `level` there is
the level's load script (`load_bo`...): the DLL runs SetGameType freeskate + SetCurrentGameType and spawns
`level_select_change_level` (as our `-level` does). Don't record in the game folder you play from: use a copy.

The options are read from `physrec.ini` beside the DLL (or `--ini`), section `[physrec]`:

| key | default | what |
| --- | --- | --- |
| `out_dir` | `Documents\thug2-physrec` | where the runs go (`<name>.physrec`, `<name>.raw`) and the log `physrec_hook.log` |
| `level` | (none: the menus) | a level to go straight into, free skate (`load_foun`, `load_sch`...): the DLL calls the game's own start (THPS3: SetGameType + the requested level + the `start_game` script; THPS4: SetGameType, SetCurrentGameType, Skate::ChangeLevel) - no menus |
| `game_type` | `freeskate` (a replay: the run's own) | the game type `level` starts the level in - `career` (THPS3 / THPS4) starts it as the career would: its goals, its first-visit start |
| `record` | `auto` | `auto`: the run starts once the level is up and the skater has settled; `hotkey`: F9 starts and stops it |
| `settle_frames` | 120 | frames in the level before `auto` starts |
| `script` | (none) | an input script (below) fed to the pad instead of yours |
| `settle_script` | (none) | an input script played through the settle, counted from the level's first update (not started again at a placement; neutral after its end) - what a career's level needs pressed before the skater is put in (THPS3's goals screen) |
| `name` | the date and time | the run's file name |
| `max_frames`, `tail_frames` | 0, 60 | a length limit; frames recorded after the script ends |
| `quit_after` | 0 | 1: the game closes when the run is saved |
| `lock_60` | 1 | each frame exactly 1/60 s (the games' frame timers fed a fixed frame; THPS3's button clock moved 1/60 s a frame; THPS4's vblank count - its ms clock, which the skater's trick and button times read - one a frame from a fixed count: counted from real time a frame now and then got 0 or 2, and the ms clock's truncation made the same frames from another start count a ms apart now and then) - a run that replays exactly |
| `mute` | 1 | the game's sound off |
| `window_display` | 0 | 2: the window on the second monitor, behind the others |
| `replay` | (none) | a recorded run (`.physrec`) to play back in the original game itself: below |
| `replay_start` | 0 | with `replay`: start from the run's frame k (its state put there) |
| `watch` | (none) | THPS3 / THPS4: up to 4 hex offsets from the skater (`364,368,37C`) watched for writes by the debug registers; `<p>*<o>` watches offset `o` of the object the skater's `p` points to (THPS3's score: `9268*50`; its script: `9C*368`); `@<address>[:<offset>]` (round PHYS22) breaks on executing the exe's instruction at `address` - a `break:` line each time (the frame, in or between skater updates, the return address and the first four stack arguments, the registers, and 128 words from the pointer at `[esp + offset]`, 8 by default: a script command's structure or script, whose checksums tools can name) |
| `watch_from` / `watch_to` | 0 / `watch_from` | the frames whose skater update is watched; each write is a `watch:` line in physrec_hook.log - the instruction after it, the new value, the stack's return addresses into the exe |
| `watch_span` | 0 | 1: the registers stay armed from the `watch_from` update to the end of the `watch_to` one - writes between the skater updates too (spawned scripts, the score) |
| `replay_random` | 1 | with `replay`: the run's random streams (`rng.*`) put each frame (0: the game's own) |
| `skip_movies` | 1 | the game's PlayMovie script command returns at once (in memory): no start-up logos or intro movies, no movie a level plays |

Play normally to record your own runs (`record=hotkey`, F9 in the game). Note: the games write their own options and
saves into their folders - record in a copy of the install if that matters (the proof runs used copies).

### Replaying a run in the original

`replay=<run.physrec>` plays a run back in the game that recorded it - the noise floor for the tolerances (how close
the original comes to itself):

```
[physrec]
replay=C:\path\run.physrec
quit_after=1
```

The game starts the run's level (its `level` and `settle_frames` from the header), puts the skater at frame 0's state -
position, velocity, matrix, display matrix, physics state, stance, stats, the random streams - plays the run's `in.*`
columns into the pad from frame 1 on and records again as `<run>.orig-replay.physrec` beside it, as long as the run.
Frame 0 is `settle_frames` skater updates after the skater was put at the level's start (round PHYS20: the load's gap is real time - the update after it may come a frame before the placement -, and a career's level may put the skater in after its intro: any placement in the settle starts it again; give a career run a settle longer than its intro). Each frame's streams go in where they were noted: at the start of the skater's update (THPS4's College career has an
object drawing every other frame between two skater updates - put at the end of the update before, a self-replay's
`rng.*` came out a row off).
Then `compare.ts <run> <run.orig-replay>`. With `replay_start=k` the replay starts at frame k (`<run>.from<k>.orig-replay`,
with `max_frames` a part of it: a new run of the original from a spot of a long one - a wall ride, a lip trick); with
`script=` too, the script's pad from there instead (`<run>.from<k>`). The header says `replay_of`; every run's header
also says its `game_type` (freeskate, career...), its `career` (round PHYS20, THPS4: the goal manager's goal points, total goal points and every goal's id, `won` or `not_won`, as the run began - what decides whether a goal starts; round PHYS21, THPS3: the current skater's Career words - `goal_flags`, `level_flags`, `global_flags` and the first skater's `first_global_flags` - which the replayer maps through the career's save import as an imported save's) and its `skater`: the profile's name checksum, its stance and its trick
set (the skater's trick mapping structure, key combo -> trick checksums, specials first).

### Input scripts

The script's pad goes into port 0's control data just before the game's device update hands it to the port's
handlers (round PHYS22: THPS3 0x004C0F10's call of 0x00410D40, THPS4 0x00428B90's call of 0x00406670), so the front
end's menu events and the skater read the same pad. The words are the game's own: +0x10 held, +0x14 pressed (held
and not held the frame before), +0x18 released, +0x1C changed, +0x20 current, +0x24 previous - a held button is one
press, as on a real pad. Runs recorded before round PHYS22 had the held buttons in the pressed word too: each held
frame was a new press (a menu event every frame - THPS4's goal start was accepted three times -, a trick button
pressed again each frame); record them again.

One line per step: `<frames> [buttons held] [lx=0..255 ly= rx= ry=]` - buttons `select l3 r3 start up right down
left l2 r2 l1 r1 triangle circle cross square`, and for THUG2 `black white` (the control data's extra buttons byte,
wire bits 16 / 17: black is the PC game's step off the board and back on, SwitchControl_Trigger's Xbox trigger); `#`
starts a comment. Examples in `scripts/` (`walk.txt`: THUG2 off the board, walking, a jump, back on). Round PHYS19's:
`t3_vert.txt` / `t3_lipseq.txt` / `t3_wallride.txt` (THPS3, `replay=` a Foundry run with `replay_start=` 1740 / 2142 /
2496 - the spot their first comment names -, `script=` and `game_type=freeskate`), `t4_career_goal.txt` (THPS4, `level=load_sch`
`game_type=career`: from the career's start to College's high score pro, talks to him and skates ~40 s in his goal),
`t3_career_can.txt` with `t3_career_can_settle.txt` as `settle_script=` (THPS3, `level=load_can` `game_type=career`
`settle_frames=600`: the goals screen closed, then ~20 s of pushes, turns, ollies and tricks from Canada's start).

THUG2's rows: the row is taken at the end of the adjust-physics update, or - while the skater walks (its core physics
and adjust physics suspended) - at the end of the Walk component's update. Its `rng.*` are the streams as the skater's
core physics update (or, walking, the Walk update) found them - before the frame's balance shake; the header says
`"rng_at":"core_physics"` and the replayer puts them there too. THUG2 runs recorded before (no `rng_at`) noted them at
the adjust-physics update, after the balance: re-record them. `cam_pos` / `cam_mat` (round PHYS11) are the skater's camera
object (skatercam0: on foot its WalkCamera moves it, on the board its skater camera) as the last frame left it - the
camera updates after the skater, so a row holds the camera of the frame before; ours writes the same, and they are
compared (tolerances 0.01 / 0.0001).

### The file

`physrec 1`, a JSON header (game, exe, level, the fields with the address each comes from), a tab-separated column line,
one row a frame, `# end ...`. The fields are listed in `recorder/thps3.fields` / `thps4.fields` - add a line there
(`<column> <base> <offset> <type> <source>`) to record more, no rebuild needed. Columns named like ours (`pos`, `vel`,
`mat`, `state`, `dt`, `flipped`, `stat.n`, `in.*`) are compared; `t3.*` / `t4.*` are the game's own. THPS4's stats are ten (+0x34A4..+0x34C8; there is no stat.10 - an old recording's is ignored). `stat.n` is the base
stat, before the special's bonus. The `.raw` file
keeps the whole skater block's changes every frame (`dump` lines), for fields not named yet.

## Replaying in our game

In `thug2-decomp.ini`:

```
[debug]
physrec_replay=C:\path\run.physrec
physrec_dt=original        ; original: the original's frame lengths; fixed: our 1/60 s
physrec_segment=0          ; N: the skater put back at the original's state every N seconds
physrec_quit=1             ; close the game when the run has played
physrec_settle=120         ; frame 0 this many skater updates after the level's start (default: the recorder's)
physrec_autokick=1         ; the skater kicks on its own, as in the originals (0: not)
physrec_settle_autokick=1  ; the same through the settle before frame 0 (default physrec_autokick's) - a recording that
                           ; switched the original's autokick off at frame 0 kicked up to speed in its settle
physrec_mode=freeskate     ; freeskate: the career's skater, physics and stats in free skate; career: the career itself
physrec_x87=               ; on / off: the game thread's x87 values at 24 / 53 bits for the run (empty: the game's own - 24)
physrec_draws=1            ; every draw from the random streams while the run plays, written to <ours>.draws.txt
```

or `thug2-decomp.exe -physrec <file> [-physrec-dt fixed] [-physrec-segment N] [-physrec-settle N] [-physrec-autokick 0] [-physrec-settle-autokick 1]
[-physrec-mode career|freeskate] [-physrec-x87 on|off] [-physrec-draws] [-physrec-quit]`. A THUG2 run plays in THUG2's own free skate
(the level as `-level` starts it, the skater the game has, the recorded stats where the profile set any). The game starts the recorded level with the recorded game's skater,
physics and stats (THPS3 or THPS4) - in free skate unless the header's `game_type` is `career` or `-physrec-mode
career` asks for the career itself (without its first-visit intro cameras, as a retry skips them: the recorder starts the level without them, and the level's scripts would run on while they held the skater); nothing is saved - puts the skater at the recorded first frame's position,
speed and facing with the recorded stats - with the header's `skater` as the career's chosen skater and its trick set,
whatever the career's save holds (a run from before the recorder wrote it keeps the save's; the career's file is never
written while a replay runs) - and in a career run (round PHYS20) with the header's `career` as the career's progress: every goal
unbeaten, then the recorded ones won and the recorded goal points (ported_career::put_replay_progress), the career's file
left as it was - and plays the recorded pad only (your keyboard and controller do nothing
meanwhile). Ours is written beside the recording: `<run>.ours-original.physrec` / `.ours-fixed.physrec`.
The recorded random streams (`rng.*`) are put where the recorder noted them: a THUG2 run's at the start of the skater's
core physics (`rng_at`), a THPS3 / THPS4 run's where its skater's update began - ours' Trick component's update, before
the trick checks and the career's script (round PHYS18; put at the end of the row before, the draws of the objects
updated in between - THUG2's ped AI, which drives the port's people - shifted the skater's balance draws). Ours writes
`special` (the special on) as the originals do. With `physrec_draws` (round PHYS19) every draw from the game's random
streams is a line of `<run>.ours-original.draws.txt`: the recorded frame, the stream (`rnd0` the first, `rnd1` the
second), the limit and the result, the running script and its object (checksums) and the drawing code's return
addresses (module offsets: `tools/standalone/addr2sym.py <exe> <rva>...` names them) - who draws between the skater's
draws. Draws a ported career's rule gives streams of their own (its stand-ins' ped AI) aren't the game's and aren't
listed.
Besides the compared columns it has our own `ours.*` (not compared): what decides a push, the rail nodes, vert
ground / air, and (round PHYS12) `ours.anim_t` / `ours.anim_end` - the first animation channel's time and end as the row is
taken, before that frame's animation update - and `ours.wait` / `ours.script`, the skater's script's wait (its BlockReason:
6 the animation) and name checksum; (round PHYS25) `ours.rolling`, the rolling friction the ground step's wheel drag
uses (SetRollingFriction's; THPS4's skater +0x37B4 - the recorder's `watch=37B4` shows THPS4's writes).

## Comparing

```
node tools/physrec/compare.ts <run.physrec> <run.ours-original.physrec> [--tol pos=0.5,vel=2] [--fields pos,vel]
     [--all] [--segment N] [--json out.json]
```

Per field: OK, or the first frame it leaves its tolerance, the values, how many frames fail and the largest difference,
with the skater's state (and which physics step that is in each game) and the buttons held. Then the first difference
of all - where the runs part. Frame 0's `in.*` and `dt` are not compared: frame 0 is the update before the run (the
replayer puts its state after it). Default tolerances: position 0.01, velocity 0.05, matrix 0.0001, dt 1e-7, the rest exact.
Ours' header says the `game_type` it ran in (`freeskate` / `career`); when the recording's says another - or says none
(a run from before the recorder wrote it, replayed in free skate unless `physrec_mode` says otherwise) -, the verdict
line ends with a NOTE - a level's scripts differ between the two (objects created, moving, killed), so such a run can
part where the physics doesn't differ: replay a run in its own mode (leave `physrec_mode` empty).
Exit code 0 when everything is within tolerance, 1 when not, 2 when the files can't be compared.

## Twin sessions: an original game (THUG1, THPS4, THPS3) and ours side by side

The recorder has a THUG1 target too (THUG1's PartyMod build, `THUGPM.exe`, found by its code; addresses in
recorder/physrec_hook.cpp and recorder/twin_thug1.cpp, the members it reads in recorder/thug1.fields). A twin session
runs the original THUG1 and our game at the same time, in real time, from one pad:

Since round TWINTH4 the twin's original side is one layer for every game - recorder/twin_side.cpp (the channel, the
lockstep and its barrier, the start gate, the keyed random streams, the pads, the traces, the shots, the window) - and
a *profile* per game (recorder/twin_profiles.h): THUG1's in recorder/twin_thug1.cpp (with its K line's step notes
wa= gc= fe= vb= gg= vw= and its member function C lines), THPS4's and THPS3's in recorder/twin_thps.cpp (their random
streams, Rnd / Rnd2 / THPS4's inlined spread, the script start, the running script, the level, the skater's rows).
THPS3 / THPS4 take the pad at the device update's handler dispatch (physrec_hook.cpp twin_pad_thps - the payload turned
into the PS2 control bytes and back) and gate the skater's update in its update hook. `--game-side thps4` / `thps3`:

```
node tools/game/twin.ts --game-side thps4 [--original C:\Games\THPS4-twin1] [--original-source C:\Games\THPS4\Game]
     [--level sch] [--original-level load_sch] [--skater hawk] [--skater-career thps4] ...
node tools/game/twin.ts --game-side thps3 [--original C:\Games\THPS3-twin1] [--original-source C:\Games\THPS3]
     [--level foun] [--original-level load_foun] [--skater-career thps3] ...
```

The same options otherwise (`--original*` are the `--thug1*` ones' general names, which still work). Ours skates the
career's skater layer (`-twin-career thps4`: THPS4's own physics and stats) and names the original in its notices
(`-twin-original THPS4`). (round TWINTH21) With `--career`, THPS4's side runs THPS4's career and ours starts the level in THPS4's ported career too (`-twin-career-mode portedcareer`: PortedCareer_Begin, change_gamemode_portedcareer, the first-visit intro skipped, level_select_change_level - the physics replayer's career start), so both make the career's goal peds, cash icons and career scripts; each game plays its own career save's progress (not yet copied from the original's). THPS3 refuses `--career`; THUG1's `--career` leaves ours in free skate. The original's trace is `<copy>\twin\twin-thps4.trace` (`game=THPS4` in its header -
twin_compare.ts and twin_bits.ts label their output by it). (round TWINTH7) THPS4's K line has the ground check's and the frame-end feeler's
gc= / fe= notes (THPS4.exe 0x004BBD40 at 0x004C05BB, 0x004C7D00 at 0x004C9B76; THUG1's and ours' keys - twin_bits.ts
compares only the note kinds the original's trace writes); (round TWINTH8) and the wall-ahead check's wa= (0x004BDA70 at 0x004C05A0). The traced commands' C lines come from the THPS sides too:
their start-up has registered the commands before the recorder is in, so the wrapper goes into each registered symbol
(THPS4: found by its function and name in memory; THPS3: its symbol table 0x0087D8F8 - Profile::command_slot). Both
sides log the main loop's pass of each traced command outside the sim frames and of the skater's first update in a
level (`twin: pass N: ...` in physrec_hook.log / thug2-decomp.log) - the order of a level's start in each game.
What the THPS sides don't have yet: THUG1's other step notes (their
K line is the physics state, the ground step's push / friction inputs by ours' K names - auto_kick=, rolling=, THPS4's
no_kick= box= crouched= crouched_at= tense= -, the skater's stats= and the pb= / ub= / fb= rows), script parameters (`{?}`
- their structures' layout isn't read yet, so S / C lines compare by name), THUG1's profile flags and score (T lines),
THPS3's vblank count (ours keeps its clock), THPS3's skater choice (its save's current skater must be `--skater`'s);
THPS4 selects `--skater` with its own load_pro_skater. (round TWINTH5) The original's skater's stats are put on ours:
the THPS sides publish them (twin_channel.h Side::stats, version 6) from the skater that updates in the epoch, and ours
puts them on its skater at the first sim frame they are there (frame 0 or 1) - the save's skater as it is, upgraded or
not (THPS4's hawk: ollie 3, where the career's start stats gave 5 and every jump was 10 higher). THPS3 / THPS4 read
only the d-pad for the air lean (and the other direction buttons the skater's records take): our hub works the d-pad
from the left stick (0x0044EA30), theirs doesn't - a pad with the left stick held parts the games there.
(round TWINTH10) `-twin-objects` (ini `[debug] twin_objects=1`) makes ours write an `O <epoch> <frame> <id> <x> <y> <z>`
line (the position's float bits) for each object with a motion or rigid body component, in the object list's order,
each sim frame: ours alone (twin_compare / twin_bits skip them), to run ours twice on one pad recording and find the
first frame a world object parts.
(round TWINTH14) The THPS sides and ours write `sf=` notes in the side feelers (each side's sum of hit normals and
nearest hit, the push after its set_length, the velocity before / after its align, the turn angle, the last step and
the facing after) and `vb=fric` (the velocity after the friction); twin_bits compares them.

```
node tools/game/twin.ts [--game <our game folder>] [--thug1 <THUG1 copy>] [--thug1-source <THUG1 install>\Game]
     [--level nj] [--thug1-level load_nj] [--career] [--seed N] [--rng keyed|frame|epoch|off] [--record <pads>]
     [--replay <pads>] [--calls a,b,...] [--monitor N] [--size WxH] [--no-layout] [--shots <folder>]
     [--shot-seconds 5] [--shot-distance 100] [--no-shots] [--thug1-sound]
```

The THUG1 copy (default `C:\Games\THUG1-twin`, made once from `--thug1-source`; the install itself is never written)
gets a windowed partymod.ini and `physrec-twin.ini`; the injector starts it with the recorder, our game starts with
`-twin`. Play in our window: THUG1 gets our pad (its own devices only while its window has the focus, in menus).
Closing our game closes THUG1 too (its trace ends with ours; the recorder's `[twin] end_with_host=0` keeps it running).
Closing THUG1 ends the session in ours (round T1TWIN4): THUG1's trace ends `# ended: THUG1 closed`, ours `# ended: THUG1 has
gone ... at its frame N` (ours may have run that one frame more - the lockstep lets it run frame k once THUG1 has taken
k - 1), and ours plays on without the twin (`TWIN OVER` on screen). Before, ours ran on alone and its trace counted frames
THUG1 never ran. A THUG1 that stops answering mid-epoch holds ours (`TWIN: THUG1 doesn't answer`) instead of running alone.

- **Side by side.** Both windows on one monitor (`--monitor N`, Windows' order; default the primary), THUG1 left, ours
  right, each client area 16:9 - both games draw a level at their window's aspect (PartyMod's THUG1 too; only its front
  end is held at 4:3 with bars) - as large as fit together inside the work area with their frames and title bars
  (Windows' metrics at the monitor's DPI). `--size WxH` sets the client size instead; `--no-layout` leaves both where
  they open. Ours gets `-window-rect x,y,w,h` (this run only; the ini isn't written), THUG1 partymod.ini's resolution
  and the recorder's `window_rect` (it moves its window so the client area lands there).
- **Paired shots** (`--shots`, default `<game>\twin-shots\<date-time>`; `--no-shots`): both games take a picture of
  the same sim frame - the host marks the frame in the pad it publishes (twin_channel.h `kShotByte`), THUG1 reads the
  mark with the pad. Every `--shot-seconds` of sim frames, at each epoch's first frame, and when the skaters are more
  than `--shot-distance` apart (THUG1 publishes its skater's position each frame; then again at twice the distance):
  `e<epoch>_f<frame>_<timer|start|apart>_ours.png` / `_thug1.png`. Ours is the frame's own present; THUG1's its window
  at the end of the same pass (PrintWindow). `twin_compare.ts --shots <folder>` makes `_pair.png` (side by side) and
  names the nearest pair after each difference it lists.

- **Start gate (round T1TWIN3).** After a level load (and at each epoch start) neither game runs its skater's first update
  until both are at the barrier: ours refuses the skater's tick (`GameEntity::set_skater_gate`) and THUG1 its update hook
  (the attempt is counted - it tells the next pass the skater is ready) until the pass was let through; no timeout while
  the other's process lives. The held side says so (ours on screen, THUG1 in its window title: `TWIN: waiting for ours`).
  Input from either window drives both: THUG1 publishes its own devices' pad while its window has the focus, the host merges
  it into each frame's pad (`merge_pads`: buttons OR, each stick the larger deflection) and publishes the one result.
  twin.ts compares the channel version stamped into our exe and the recorder DLL before it starts anything.
- **One pad, frame by frame.** Shared memory `Local\thug-twin-<session>` (src/devtools/twin_channel.h - the contract
  both sides build from). A *sim frame* is a pass in which the local skater updated in a level that isn't a front-end
  one (round TWINTH5: on the original's side the level its update found - a pass whose level was asked for after the
  front end's skater updated isn't one); consecutive sim frames make an *epoch*. Our game writes the pad of each sim frame into a ring; THUG1 takes
  frame k's pad before its own frame k and waits for it while our game is in that level (lockstep - a pause or a hitch
  in either holds the other, for as long as it lasts: neither runs a frame without the other while both are in the
  epoch's level). Our game holds its loop while THUG1 is behind. A load, a level change or a gap starts a
  new epoch: both meet at a barrier and start frame 0 together (the resync).
- **Random numbers** (`--rng`, default `keyed`): every draw in a sim frame comes from its consumer's own stream - the
  running script and the object it runs on (a ped, a car), or with no script the object updating - seeded the same in
  both games at the epoch's start. An extra or missing draw anywhere (a particle, a sound, engine code the other game
  doesn't have) then moves only that consumer's numbers; the peds' n-th choice is the same in both games, whichever
  frame it comes on. `frame` seeds one shared stream each frame, `epoch` once an epoch, `off` leaves the games' own.
- **Traces**, one line format from both (F lines also carry `v=` the skater's velocity and `sticks=` the pad's stick
  bytes; ours adds a `K` line a frame - the skater's speed stat, kick speed, push, auto kick, no kick, crouched,
  physics state and whether it may push - and `P` for each shot), (`twin-ours.trace` beside our exe, `twin-thug1.trace` in the copy's `twin`
  folder): `E` an epoch (its shared number, synced or alone, the level), `F` a frame (the skater's position, the
  buttons, the draws), `S` a script started (name, object, parameters), `C` a script command of the traced list (the
  goal manager's, text and HUD ones - kDefaultCalls; `--calls` another), `D` a random draw (consumer, limit, value),
  `N` a name (ours: the names its debug table knows).
- `--record` writes the pads of every sim frame (`P <epoch> <frame> <21 bytes hex>`) - by default (round T1TWIN4) every
  session keeps them in `<game>\twin-pads\<stamp>.pads` (`--no-record`: none; not while replaying); `--replay` feeds them
  back into both games, frame by frame, instead of the controller. A session without them: `node tools/physrec/twin_pads.ts
  <twin-ours.trace> <out.pads>` rebuilds them from the trace's F lines (buttons, sticks; a button down at full pressure -
  byte-identical to a recorded session's pads).

```
node tools/physrec/twin_compare.ts <twin-thug1.trace> <twin-ours.trace> [--names <file or folder>,...] [--window 2]
     [--params] [--ignore regex] [--max N] [--json out.json] [--shots <folder>]
```

Matches the epochs by their shared number, then per epoch: the frames each ran, the script starts and commands only
one game made (within `--window` frames; `--params` compares their parameters too), on which frames the pads
differed (buttons and sticks), how far apart the skaters got (context - drift is expected), the first frame the
skaters' velocities part (with the next frames' speeds and ours' K line there), and per random consumer its first draw that
differs or how many each drew. `--names` names checksums from the words of the files given (the ported career's
scripts: `<game>\thug2-decomp-thug1`). Exit code 0 when nothing differs, 1 when something does, 2 when the traces
can't be compared.

## Spot pictures: an original game and ours photographed at the same places (round TWINSPOT)

For measuring the original's look against ours: given a list of spots, the skater is put at each one in both games,
held still, both drawn from the original's own camera, and one picture saved from each. The original is the truth:
its camera as drawn (position, direction, up, field of view) is read and ours is put there.

```
node tools/game/twin.ts --game-side thps3 --game C:\Games\THUG2-4 --spots <file> [--out <folder>] [--tod noon,night]
     [--settle-frames 300] [--graphics-from <ini>] [--size 1280x720] [--monitor N] [--level foun]
     [--original-level load_foun] [--hold-frames 120] [--lift 12]
node tools/game/twin.ts --game-side thps3 --game C:\Games\THUG2-4 --ours-only <an earlier run's folder> [--tod ...]
```

The spots file: a line a spot, `<name> <x> <y> <z> <heading>` (degrees, 0 = +z, 90 = +x - ours' `teleport`), `#`
comments; after the heading `camera <x> <y> <z> <dx> <dy> <dz>` gives the spot a camera of its own (the original's
profile must be able to put its camera: THPS3's can't yet - refused). Or a JSON list of
`{"name", "at": [x, y, z], "look_towards_xz": [x, z]}` (heading = atan2(dx, dz) towards the point).

The two games run one after the other (no twin session):
1. **The original** (the side's copy, the recorder's `[spots]` section - recorder/twin_spots.h). Per spot: the
   skater's position and last position put `lift` above the spot, its physics and display matrices to the heading's
   standing rows (ours' test_view.cpp standing_rows), no velocity; its own updates bring it down onto the ground (3
   updates in a row in the ground state; a spot that slides more than 24 units or hasn't stood after 240 updates
   fails); then held where it landed (position, last position and velocity put back after each of `hold_frames`
   updates, while its camera settles behind it; leaving the ground fails it); then the world held by the game's own
   pause (THPS3: PauseGame's 0x00449EB0 - no menu), the HUD off (THPS3: TogglePanel's flag), 30 passes drawn, the
   camera read twice (it must not move), the window's client area saved (PrintWindow): `original\<spot>_original.png`
   and `.json` (the skater's position, heading and state, the camera, the game's own gamma / brightness, what keeps
   moving). The game closes when the list is done.
2. **Ours** (the automation channel): the same skater as the original's - `skater <career> <name>` in the front end
   (the side's ported career's skater layer and roster skater, the level in its free-skate form; a side without one is
   refused - `--thug2-skater` takes the save's), then `level`; `console hud off` (the clean picture - no HUD, the
   skater drawn); per spot `teleport <where the original's skater landed> board` with `still <hold-frames>` (held as
   the original's: its position put back and no velocity each frame while its own update runs), the original's moving
   objects `still_object <id> <x> <y> <z>` (by id - their nodes' checksums - those ours has too), then `console
   measure on` (the world frozen, every frame drawn), `camera <the original's> fov <its horizontal angle> up <its up>`;
   per time of day `console rt tod <t>`, `--settle-frames` frames drawn (the exposure, white balance and light build
   up), `where` (our skater and camera as drawn), `objects` and `screenshot <path>` (the frame as presented, PNG).
3. Per spot (and time of day): `<spot>[_<tod>]_original.png`, `_ours.png`, `_pair.png` (the original left) and
   `<spot>[_<tod>].json` (both games' skater and camera, the differences, our build, the time of day, our [Graphics]
   settings, the light file and its sha256, the two games' moving objects compared by id: how many both have, those more
   than 1 unit apart, those only one has - objects on paths keep their path's motion, ours' hold doesn't stop them).
   A pair over the limits (skaters more than 1 unit apart, cameras not the
   same, pictures of different sizes) goes into `bad\`, listed in report.txt with why.

`--ours-only <run>` does steps 2 and 3 again at that run's stored cameras against its saved originals (into
`<run>\ours-<time>`): what to run after a light change. A game side whose profile lacks a piece the spots need
(twin_side.h `Spots`: the skater's fields, the drawn camera, the hold, the HUD) is refused, naming it - THPS4's and
THUG1's have none yet.
