# Career differences

The ported careers play another Tony Hawk game's career mode in its converted levels, beside THUG2's own story and
classic modes (CAREER in the front end). Everything is made from your own copy of the source game each time you
convert it: its levels, goals, unlock rules, scripts, people and sounds. Where the port plays differently from the
source game, it is either a design decision (listed under "Design differences") or something THUG2 can't do or the
port doesn't bring yet (listed under "Left out" - made from each career's own records, see below).

## Every ported career

- **One save per career**, apart from THUG2's: a career's progress (goals, points, cash, stats, unlocked levels) is
  its own file, and THUG2's progress is put aside while you play it. The career saves itself after every goal won -
  there is no "save now?" question.
- **Your THPS3 / THPS4 save can start the career**: the career's menu offers IMPORT THPS3 SAVE / IMPORT THPS4 SAVE
  when the converted game's save is there - goals won, medals, unlocked levels, points, cash, stats, trick bindings and
  the skater chosen come over (docs/careers/save-import.md). The source game's save is only read.
- **A goal's rewards are given once per career** - on its first win. YOUR OPTIONS > RESET LEVEL GOALS puts a level's
  goals back to unplayed; won again, they show their success but give nothing more. A beaten goal can be played again
  (VIEW GOALS, RETRY LAST GOAL) without changing anything.
- **Ambient speech is held during goals**: while a goal runs, or a goal's intro or success is on screen, only the goal's
  own cast speaks - its giver and the characters the goal's own scripts use (SF's sea lions and shark, the Zoo's
  gorilla, London's Stompy...); the level's other people talk again afterwards. (The source games let any ped's
  chatter play over a goal's dialogue.) A goal without a giver - THPS3's two-minute runs - holds nobody's speech.
- **One goal on offer at a time**: while a goal runs, the other goal givers stay where they are but have no arrow and
  don't offer their goals; both come back when the goal ends. (THPS4 kept offering every other goal during a goal.)
- **No sticker slap** for careers of games without it (THPS2, THPS3, THPS4 - it came with THUG1): the air and vert
  wallplants are off while the career runs (CAREER RULES can bring it back).
- **A stat point shows one message** - the source game's own ("3 of 5 Stat Points", "You got a stat point"), with its
  sound; THUG2's stat point message isn't added.
- **No skating tools in career menus**: the pause menu has no level editor, BMX, teleports or debug items in a career,
  and their hotkeys are off.
- **No walking** for careers of games without it (THPS2, THPS3, THPS4): the skater never steps off the board, as in
  those games (CAREER RULES can bring it back).
- **The source game's skater physics and stats**: while a career runs, the skater rides on its game's own physics -
  its physics.qb's values (speeds, jumps, spins, balance, gravity) and the ways its engine used them that THUG2's
  doesn't (hang time, below) - and has its game's stats, no others: THPS3's nine (with Hangtime, no Run or Flip Speed),
  THPS4's ten (with Hangtime and Flip Speed, no Run), on the stats screen with their game's labels and order. THUG2's
  physics and stats come back when the career ends; THUG2's own modes, free skate of the ported levels, network games
  and competitions always play on THUG2's. See "Skater physics" below.
- **Movies are the source game's own or none**: a movie a career plays (THPS4's pro videos after a pro challenge) is
  looked for only as its game's own file, `data\movies\bik\<game>_<name>.bik` (e.g. `thps4_hawk.bik`) - never THUG2's
  movie of the same name. No such file: the movie is skipped (the log says so) and the level reloads as after it.
- **Kill zones are the source game's own**: falling in the water or out of bounds runs the source game's script for
  that zone, so during a goal it puts you back at the goal's own restart (THPS4 Alcatraz's tram goal: at the tram
  again), as the source game did. Free skate and network games of the ported levels keep the levels' own kill zones
  (THUGPRO's where THUGPRO changed them).
- The pause menu resumes the music the way the source game did (THPS3 and THPS4 let the music play on after the pause
  menu, whatever had paused it).
- **The pause menu is the source game's list**, in its order and with its words (THPS3's: CONTINUE, RETRY, EDIT TRICKS,
  VIEW GOALS, SOUND OPTIONS, YOUR OPTIONS, END RUN, END COMPETITION in a competition; THPS4's: CONTINUE, VIEW GOALS,
  CHANGE LEVEL, OPTIONS, VIEW GAPS, YOUR OPTIONS, QUIT). YOUR OPTIONS is THUG2's own screen in every career; items for
  things THUG2 doesn't have (saving a replay, cheats) are left out.

- **The menus wear the career's colours**: the new front end's look (accent colours, grit, wear, motion) follows the
  career that is running - THPS3's and THPS4's careers have their own skins; the menus are still the new front end's,
  not the source game's screens, and use THUG2's menu sounds and fonts.

- **END COMPETITION scores the heat you are in** (THPS3's scored nothing for it and went straight to the standings):
  it is judged as END RUN judges it, every heat you haven't skated scores 0, then the standings and final results come
  as after the third heat. In the third heat it is the same as END RUN.

## Career rules (optional differences)

A ported career's YOUR OPTIONS has CAREER RULES: a switch for each thing the career leaves out to play as its game did.
All are off in a new career; each is kept in the career's own save, and none touches THUG2's own modes. Each one turned
on is a difference you chose:

- **One switch per THUG2 move the career's game lacked** - only those, so the list differs per career. THPS3: ACID
  DROPS, SPINE TRANSFERS, SKITCHING, STICKER SLAP, WALL PUSHES, NATAS SPINS, POINT RAILS, FOCUS, THROWING, PRESSURE,
  CREATED TRICKS, AIR RECOVERY, MANUAL TURNAROUNDS, HIP TRANSFERS, WALKING, FREAK OUT. THPS4: ACID DROPS, STICKER
  SLAP, WALL PUSHES, NATAS SPINS, POINT RAILS, FOCUS, THROWING, PRESSURE, CREATED TRICKS, MANUAL TURNAROUNDS, HIP
  TRANSFERS, WALKING, FREAK OUT. On, the
  move works as in THUG2's modes. AIR RECOVERY is turning upright in the air with both triggers (THPS3 had none);
  HIP TRANSFERS is a transfer to a hip (a vert face that doesn't face back at the wall you left); off, the
  search for a transfer passes hips over, as THPS4's did (THPS3 had no transfers at all). MANUAL TURNAROUNDS is THUG2's way of turning a skater rolling backwards round - its turn-round scripts, in a manual
  the spin to face the way it rolls. Off, the skater is turned round at once and switches stance, in a manual too, as
  THPS3 and THPS4 did (THPS3.exe 0x0049D740, THPS4.exe 0x004BA3F0).
- **THUG2 HUD**: THUG2's score, meters and trick text in place of the career's game's.
- **THUG2 PHYSICS**: THUG2's skater physics and THUG2's ten stats (with Run and Flip Speed) on the stats screen, spent
  and used. Switching converts your stats both ways without making or losing a point: the stats both games have keep
  their values, Hangtime and Run swap, a stat the other set has no place for (Flip Speed going back to THPS3's nine)
  gives the points it has above its starting value back to spend, and a stat new to the set (Flip Speed in THPS3's
  career) starts at the career's starting value. Points given back are announced at once ("N STAT POINTS RETURNED. SET
  YOUR STATS."), the stats screen opens, the pause menu marks EDIT STATS and each run starts with a reminder until
  they are spent.

**Only the career's game's moves**: THUG2's own move tables and tricks the career's game had none of (its flips and
rolls - Frontflip, Backflip, the FS / BS Rolls -, its extra tricks and trigger tables) are set aside while the career
runs and come back when it ends.

Not switchable: the career's trick lists and trick animations (its goals name their tricks), the moves made only from
them (THPS3's lack of a powerslide), Edit Tricks, the stats screen's look, the pause menu and the goal flow.

**Deliberate difference - the stat floor is 5:** in a ported career no stat can be lowered below 5, under the
career's own physics or THUG2 PHYSICS. The source games let a stat go down to 0 (THPS3's stats element's range, and
THPS4's custom skater, whose stats a career starts from; THPS4's pros stopped at their own starting stats); 5 is a
choice made for the ports, not their games' rule. A stat the career's game hadn't, given under THUG2 PHYSICS, can't be
lowered below its starting value either.

## THPS4

### Design differences

- **Levels unlock exactly as in THPS4**: bought with goal points from THPS4's own level table (its costs and the levels
  that must be open first). Carnival and Chicago, which THPS4 sold for cash in its secrets shop, are sold in the
  career's level list at the shop's price.
- **Goals unlock in tiers within each level**: main goals -> pro goals -> Master goals.
  - *Main goals* are the level's ordinary goals.
  - *Pro goals* are THPS4's pro-specific challenges - all of the level's, playable by any skater (THPS4 showed each
    challenge only to the skater whose pro it was), with your own Edit Tricks: a challenge asks for every trick it
    checks to be bound (THPS4's "You do not have all the tricks" warning names the missing ones) and its trick list
    spells each trick from your binding (THPS4 wrote some as presses of its pro's map - Kona's Fingerflip as Up + flip).
  - *Master goals* are THPS4's pro goals (the red-arrow goals, e.g. College's "Get all 4 Master's Lip Gaps").
  - Winning all of a level's main goals opens its pro goals ("PRO GOALS UNLOCKED!"); winning all its pro goals opens its
    Master goals ("MASTER GOALS UNLOCKED!"). Nothing else gates them - not the 90 goal points, not turning pro, not
    other levels. In THPS4 the pro challenges opened at 90 goal points (only your pro's), and the Master goals - in every
    level at once - when you won your pro's challenge after that.
- **Pro and Master goals give no spendable goal points.** They still count as won goals - TOTAL GOALS, the 100% check,
  each level's goals won. THPS4 reached them only after 90 points, when every level bought with points (6 levels at 8
  points: 48) was already affordable, so their points never paced its level unlocks.
- **There is no "turning pro"**: the career has no pro status; the tiers above replace it.
- The goal clock shows for every goal with a time limit, and RETRY LAST GOAL works for every goal, as in THPS4.
- **"All goals" is the career's own total**: THPS4's "You beat all 190 goals" comes when every goal the career has is
  won (185 - its minigames and the tour aren't ported) and says that number.

### Left out

<!-- careers_doc: left_out thps4 -->
<!-- made by tools/careers_doc.ts from the career's left_out records - don't edit by hand -->
| Left out | Why | Where (the source game's files) |
| --- | --- | --- |
| sch: AddMinigame_Timer x1; sch: Sch_AddMinigame_Pong x1; sch: Sch_AddMinigame_Wires x1; sch: AddMinigame_Fountain x1; sch: AddMinigame_Fountain2 x1; sch: AddMinigame_trickspot x1; sch: AddMinigame_TimedCombo x1; sf2: SF2_AddMinigame_Generic x1; alc: AddMinigame_Height x1; alc: Alc_AddMinigame_TimedCombo x1; alc: Alc_AddMinigame_Baseball x1; lon: Lon_AddMinigame_Pimp x1; zoo: Zoo_AddMinigame_Eggdrop x1; zoo: Zoo_AddMinigame_RhinoBet x1; zoo: Zoo_AddMinigame_MonkeyPoo x1; zoo: AddMinigame_Height x1; cnv: CNV_AddMinigame_Sawing x1; cnv: CNV_AddMinigame_Shooting x1 | minigames and betting: THUG2 has no bet / minigame commands (StartBetAttempt, AddMinigameTime...) | scripts/goal_utilities.qb; levels/sch/sch_scripts.qb; levels/sf2/sf2_scripts.qb; levels/alc/alc_scripts.qb; levels/lon/lon_scripts.qb; levels/zoo/zoo_scripts.qb; levels/cnv/cnv_scripts.qb |
| kon: AddGoal_Tour x1 | the tour: THUG2 has no tour goal | scripts/goal_utilities.qb |
| level Created Park | not converted (no THPS4 level folder for it, or Created Park) | scripts/gamemenu.qb level_select_menu_level_info[9] (:4177) |
<!-- careers_doc: end -->

## THPS3

### Design differences

- **Classic rules**: two-minute runs, as THPS3's career; the career's levels open on goals and medals won, as THPS3's
  did.
- **The career has its own stats**: THPS3's nine, starting at THPS3's custom skater's stats and stat points, kept in
  its save; THUG2's stats come back when it ends.
- **Competitions** end as THPS3's did: the final results, the medal, the levels it opened announced ("New Level
  Unlocked"), then the run ends - you never get control back on the next run's clock. Between heats the skater waits at
  the start until you press X, and each heat's clock counts down from its start.
- **Levels opened by goals are announced at the run's end** (or after a competition's medal), with THPS3's own
  announcement, as THPS3 did - not the moment the goal counts.
- **Traffic is THUG2's cars**: THPS3's cars run their own THPS3 scripts (the snap to the road, the constant height),
  but they are THUG2 car models driven by THUG2's Car_Generic01, silent; their paths' THPS3 waypoint scripts stay off.
  Every THPS3 vehicle is solid (you land on it, or are pushed by it); a moving car doesn't knock you down as THPS3's did.
- **Goal peds run their THPS3 scripts**, including the peds a goal's scripts start (Cruise Ship's flying ped), and
  THPS3's own sounds play (each level's and the career's LoadSound files, converted from your THPS3 install).
- **On-screen messages keep THPS3's own styles and fonts** - their place, size, box, fades and timing
  (goal_scripts.qb's panel_message_goal...) in THPS3's own fonts, read from your THPS3 install. As in THPS3, a new
  message replaces the one in its place (its style's, or the shared one of messages without an id), so messages never
  draw over each other.
- **Secrets are given as THPS3 gave them**: every competition's gold and all the goals give the next secret (Darth
  Maul, Wolverine, the Warehouse, the cheats...) at the run's end, once for a pro and once more for a created skater -
  but the career's progress is one for every skater, so the pro's secret is given once per career, not once per pro.
- **Change Appearance locks what THPS3 locked for a pro**: the Face row (and THPS3's General page, not ported yet) can't
  be changed on a pro skater; the pages are titled EDIT SKATER for a pro, CREATE SKATER otherwise.

### Left out

<!-- careers_doc: left_out thps3 -->
<!-- made by tools/careers_doc.ts from the career's left_out records - don't edit by hand -->
| Left out | Why | Where (the source game's files) |
| --- | --- | --- |
| the stat points' bob and the pros' named points (Possession / Demerit / Mullet... Points) | the pick-ups spin as THPS3's (Obj_RotX 90, Obj_RotZ 250) without the Obj_MoveToRelPos bob; the named points are the pros' and secret skaters' - the custom skater's are Stat Points | scripts/goal_scripts.qb Goal_STAT_POINT, Got_STAT_POINT |
| deck icons (DECK_ICON1-3) | a deck unlock (GOAL_DECK, the skate shop's new deck), not a goal, and THUG2 has no deck unlock of the kind | scripts/goal_scripts.qb CreateDeckIcon, Goal_Deck_Icon |
| the pro skaters' own letter lines, trick spots and pick-up sets | THPS3 picks them by its pro (SetUpSkaterDefaults, ProfileEquals trickstyle); THUG2's skaters aren't THPS3's pros - the custom skater's set and the street trick spot are used | scripts/goal_scripts.qb SetUpSkaterDefaults; StartRunScript (ProfileEquals trickstyle) |
| pro videos and movies (Goal_CheckProVideoUnlock) | THPS3's unlockables outside the level list - the secrets (Goal_UnlockingSecrets: skaters, levels, cheats) are ported (round T3CAS5) | scripts/goal_scripts.qb Goal_CheckProVideoUnlock |
<!-- careers_doc: end -->

## Skater physics

Each career's physics is its game's physics.qb, made into the career's profile when the overlay is built
(`tools/pipeline/menu_level/career_physics.ts`); the engine reads the profile in place of THUG2's values while the
career runs (`src/game/rider/career_physics.h`). Nothing in it is chosen by hand:

- **Every value the source game has** is the source game's: its numbers, pairs and stat ranges (low/high by a stat,
  the switch factor, limits) and its balance tables (ManualParams, GrindParams, LipParams...).
- **Values the source game doesn't have** keep THUG2's: they belong to moves the older game didn't have (THPS3: no
  skitching, cess slides, spine transfers or lip side hops).
- **THUG2 values scaled by a stat the career hasn't** are held where the source game had them: the run timer
  (THUG2's Run stat) at the default stats; the flip speed factor (THUG2's Flip Speed stat - THUG2's FlipTrick
  multiplies a flip's speed by it) at 1 in THPS3's career, whose FlipTrick played flips at their own speed.
- **Hang time**: THUG2 divides the air gravity by a plain 1.0 (1.1 in vert air); THPS3 and THPS4 by their Hangtime
  stat's ranges, (1.0, 1.0) and in vert air (1.0, 1.1) - at Hangtime 10, 10% longer vert airs. The careers do so
  (THPS3.exe 0x004A25A0 via 0x0049F670; THPS4.exe 0x004C07E0 via 0x004BC790).
- **The same in all three games** (read from their engines): a stat range's value (THPS3.exe 0x0049F530, THPS4.exe
  0x004BC790: low + (high - low) x stat / 10, the switch factor riding switch, the limit), the skater's stats (unset:
  the default; the cheat 15), the jump (THPS4.exe 0x004BCAF0, THPS3.exe 0x0049F850: between the min and max jump speed
  by how long it was held, boneless and from-vert variants - but see below for THPS3's vert) and the air spin's ramp and
  tap turns (THPS4.exe 0x004B80E0, THPS3.exe 0x0049C4C0) read the same values the same way - only the values differ.
- **Where the engines' code differs** (the source executables' skater code read beside THUG2's, function by
  function): each difference is played in that career only - the career's `physics.engine` flags, which its converter
  states with the address (`src/game/rider/career_physics.h` EngineDifference). See "Engine differences" below.
- Not changed: which tricks and moves exist (reverts, wallplants, acid drops, spine transfers, caveman, skitching
  where the source game lacked them) - those are the tricks' and scripts' side, not the physics. The difficulty
  factors THUG2 added to stat ranges (`diff=`) aren't in the source games' values, so the careers have none.

The values that differ (THUG2's physics.qb, its skater_physics where it has the value; "-": the game has none):

| Value | THUG2 | THPS3 | THPS4 |
| --- | --- | --- | --- |
| BashMaxPercentSpeedup | 60 | 100 | 100 |
| cess_Friction | 0.06 | - | 0.06 |
| cess_turn_cap_speed | 500 | - | 500 |
| cess_turn_min_speed | 40 | - | 40 |
| cess_turn_multiplier | 1.5 | - | 3 |
| DefaultWobbleParams.SpazFactor | (1, 1) STATS_MANUAL | - | (1, 1) STATS_MANUAL |
| DefaultWobbleParams.WobbleAmpA | (0.05, 0.05) STATS_MANUAL | - | (0.05, 0.05) STATS_MANUAL |
| DefaultWobbleParams.WobbleAmpB | (0.04, 0.04) STATS_MANUAL | - | (0.04, 0.04) STATS_MANUAL |
| DefaultWobbleParams.WobbleK1 | (0.0022, 0.0022) STATS_MANUAL | - | (0.0022, 0.0022) STATS_MANUAL |
| DefaultWobbleParams.WobbleK2 | (0.0017, 0.0017) STATS_MANUAL | - | (0.0017, 0.0017) STATS_MANUAL |
| GrindParams.Instable_Rate | (0.104, 0.09) STATS_RAILBALANCE switch=(0.9, 1) | (0.11, 0.09) STATS_RAILBALANCE switch=(0.9, 1) | (0.11, 0.09) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.Lean_Acc | (10, 10) diff=(0.75, 1) STATS_RAILBALANCE switch=(0.9, 1) | (10, 10) STATS_RAILBALANCE switch=(0.9, 1) | (10, 10) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.Lean_Gravity_Stat | (0.02, 0.02) diff=(0.001, 1) STATS_RAILBALANCE switch=(0.9, 1) | (0.02, 0.02) STATS_RAILBALANCE switch=(0.9, 1) | (0.02, 0.02) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.Lean_Repeat_Multiplier | (0.607, 0.5) STATS_RAILBALANCE switch=(0.9, 1) | (0.65, 0.5) STATS_RAILBALANCE switch=(0.9, 1) | (0.65, 0.5) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.Lean_Rnd_Speed | (7.07, 6) limit=6 STATS_RAILBALANCE switch=(0.9, 1) | (7.5, 6) limit=6 STATS_RAILBALANCE switch=(0.9, 1) | (7.5, 6) limit=6 STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.New_Grind_Sub_Time | (-0.286, 0) STATS_RAILBALANCE switch=(0.9, 1) | (-0.4, 0) STATS_RAILBALANCE switch=(0.9, 1) | (-0.4, 0) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.Repeat_Multiplier | (0.31, 0.1) STATS_RAILBALANCE switch=(0.9, 1) | (0.4, 0.1) STATS_RAILBALANCE switch=(0.9, 1) | (0.4, 0.1) STATS_RAILBALANCE switch=(0.9, 1) |
| GrindParams.SpazFactor | - | (1, 1) STATS_RAILBALANCE switch=(0.9, 1) | - |
| GrindParams.WobbleAmpA | - | (0.05, 0.05) STATS_RAILBALANCE switch=(0.9, 1) | - |
| GrindParams.WobbleAmpB | - | (0.04, 0.04) STATS_RAILBALANCE switch=(0.9, 1) | - |
| GrindParams.WobbleK1 | - | (0.0022, 0.0022) STATS_RAILBALANCE switch=(0.9, 1) | - |
| GrindParams.WobbleK2 | - | (0.0017, 0.0017) STATS_RAILBALANCE switch=(0.9, 1) | - |
| Ground_stick_angle_forward | 30 | 60 | 60 |
| LanClientCollCoefficient | 100 | 20 | 90 |
| LanServerCollCoefficient | 55 | 20 | 90 |
| Lip_along_jump_speed | 100 | - | 100 |
| Lip_held_jump_along_time | 300 | - | 300 |
| Lip_held_jump_out_time | 300 | - | 300 |
| Lip_side_hop_speed | 10 | - | 10 |
| Lip_side_jump_speed | 200 | - | 200 |
| LipAllowAngle_Override | 60 | - | 60 |
| LipParams.Instable_Rate | (0.5, 0.2) STATS_LIPBALANCE switch=(0.9, 1) | (1, 0.5) STATS_LIPBALANCE switch=(0.9, 1) | (1, 0.5) STATS_LIPBALANCE switch=(0.9, 1) |
| LipParams.Lean_Acc | (10, 10) diff=(0.75, 1) STATS_LIPBALANCE switch=(0.9, 1) | (10, 10) STATS_LIPBALANCE switch=(0.9, 1) | (10, 10) STATS_LIPBALANCE switch=(0.9, 1) |
| LipParams.Lean_Gravity_Stat | (0.02, 0.02) diff=(0.001, 1) STATS_LIPBALANCE switch=(0.9, 1) | (0.02, 0.02) STATS_LIPBALANCE switch=(0.9, 1) | (0.02, 0.02) STATS_LIPBALANCE switch=(0.9, 1) |
| LipParams.Lean_Min_Speed | (10, 10) STATS_LIPBALANCE switch=(0.9, 1) | (5, 5) STATS_LIPBALANCE switch=(0.9, 1) | (5, 5) STATS_LIPBALANCE switch=(0.9, 1) |
| LipParams.SpazFactor | - | (1, 1) STATS_MANUAL | - |
| LipParams.WobbleAmpA | - | (0.05, 0.05) STATS_MANUAL | - |
| LipParams.WobbleAmpB | - | (0.04, 0.04) STATS_MANUAL | - |
| LipParams.WobbleK1 | - | (0.0022, 0.0022) STATS_MANUAL | - |
| LipParams.WobbleK2 | - | (0.0017, 0.0017) STATS_MANUAL | - |
| ManualParams.Instable_Rate | (0.099, 0.07) STATS_MANUAL switch=(0.9, 1) diff=(0.5, 2) | (0.11, 0.07) STATS_MANUAL switch=(0.9, 1) | (0.11, 0.07) STATS_MANUAL switch=(0.9, 1) |
| ManualParams.Lean_Acc | (10, 10) diff=(0.75, 1) STATS_MANUAL switch=(0.9, 1) | (10, 10) STATS_MANUAL switch=(0.9, 1) | (10, 10) STATS_MANUAL switch=(0.9, 1) |
| ManualParams.Lean_Gravity_Stat | (0.02, 0.02) diff=(0.001, 1) STATS_MANUAL switch=(0.9, 1) | (0.02, 0.02) STATS_MANUAL switch=(0.9, 1) | (0.02, 0.02) STATS_MANUAL switch=(0.9, 1) |
| ManualParams.SpazFactor | - | (1, 1) STATS_MANUAL switch=(0.9, 1) | - |
| ManualParams.WobbleAmpA | - | (0.05, 0.05) STATS_MANUAL switch=(0.9, 1) | - |
| ManualParams.WobbleAmpB | - | (0.04, 0.04) STATS_MANUAL switch=(0.9, 1) | - |
| ManualParams.WobbleK1 | - | (0.0022, 0.0022) STATS_MANUAL switch=(0.9, 1) | - |
| ManualParams.WobbleK2 | - | (0.0017, 0.0017) STATS_MANUAL switch=(0.9, 1) | - |
| ped_push_dist | 24 | - | 24 |
| ped_push_skater_speed | 400 | - | 400 |
| Physics_Air_hang_Stat | 1 | (1, 1) STATS_HANGTIME switch=(0.9, 1) | (1, 1) STATS_HANGTIME switch=(0.9, 1) |
| Physics_Air_Jump_Speed_Stat | (275, 275) STATS_AIR switch=(0.9, 1) | (220, 275) STATS_AIR switch=(0.9, 1) | (220, 275) STATS_AIR switch=(0.9, 1) |
| Physics_Air_Rotation_stat | (6.85, 7.75) STATS_SPIN switch=(0.9, 1) | (6.5, 7.75) STATS_SPIN switch=(0.9, 1) | (6.5, 7.75) STATS_SPIN switch=(0.9, 1) |
| Physics_air_tap_turn_speed_stat | (6.85, 7.75) STATS_SPIN switch=(0.9, 1) | (6.5, 7.75) STATS_SPIN switch=(0.9, 1) | (6.5, 7.75) STATS_SPIN switch=(0.9, 1) |
| Physics_Boneless_Air_Jump_Speed_Stat | (264, 325) STATS_AIR switch=(0.9, 1) | (240, 300) STATS_AIR switch=(0.9, 1) | (240, 325) STATS_AIR switch=(0.9, 1) |
| Physics_Boneless_Jump_Speed_Stat | (489, 525) STATS_OLLIE switch=(0.9, 1) | (475, 525) STATS_OLLIE switch=(0.9, 1) | (475, 525) STATS_OLLIE switch=(0.9, 1) |
| Physics_Brake_Acceleration | 900 | 700 | 900 |
| physics_break_air_forward_boost | - | 300 | - |
| physics_break_air_speed_scale | 0.75 | 0.5 | 0.75 |
| physics_break_air_up_scale | 0.75 | - | 0.75 |
| Physics_Crouching_Acceleration_stat | (1057, 1200) STATS_SPEED switch=(0.9, 1) | (1000, 1200) STATS_SPEED switch=(0.9, 1) | (1000, 1200) STATS_SPEED switch=(0.9, 1) |
| Physics_Ground_Snap_Down_Skitching | - | - | 150 |
| Physics_Ground_Snap_up_Skitching | - | - | 50 |
| Physics_Heavy_Air_Friction | 0.0001 | 0 | 0 |
| Physics_Jump_Speed_Stat | (414, 450) STATS_OLLIE switch=(0.9, 1) | (400, 450) STATS_OLLIE switch=(0.9, 1) | (400, 450) STATS_OLLIE switch=(0.9, 1) |
| Physics_recover_rate_stat | (2, 2) STATS_SPIN switch=(0.9, 1) | - | (2, 2) STATS_SPIN switch=(0.9, 1) |
| Physics_Spine_Lean_stat | - | - | (3, 3) STATS_SPIN switch=(0.9, 1) |
| Physics_Standing_Acceleration_Stat | (629, 700) STATS_SPEED switch=(0.9, 1) | (600, 700) STATS_SPEED switch=(0.9, 1) | (600, 700) STATS_SPEED switch=(0.9, 1) |
| Physics_Vert_hang_Stat | 1.1 | (1, 1.1) STATS_HANGTIME switch=(0.9, 1) | (1, 1.1) STATS_HANGTIME switch=(0.9, 1) |
| SkateInAble_LipDownOffset | 7 | - | 7 |
| SkateInAble_LipExtraCheckDownOffset | 2400 | - | 2400 |
| SkateInAble_LipExtraCheckHorizOffset | 13 | - | 13 |
| SkateInAble_LipHorizOffset | 20 | - | 24 |
| Skater_Cam_Focal_Length | - | 0.035 | - |
| Skater_Cam_Horiz_FOV | 72 | - | 72 |
| Skater_Flip_Speed_Stat | (1.16, 1.3) STATS_FLIPSPEED switch=(0.9, 1) | - | (1, 1.3) STATS_FLIPSPEED switch=(0.9, 1) |
| Skater_Max_Crouched_Kick_Speed_Stat | (532, 675) limit=900 STATS_SPEED switch=(0.8, 1) | (475, 675) limit=900 STATS_SPEED switch=(0.8, 1) | (475, 675) limit=900 STATS_SPEED switch=(0.8, 1) |
| Skater_Max_Max_Speed_Stat | (957, 1100) STATS_SPEED switch=(1, 1) | (900, 1100) STATS_SPEED switch=(1, 1) | (900, 1100) STATS_SPEED switch=(1, 1) |
| Skater_Max_Speed_Stat | (757, 900) STATS_SPEED switch=(1, 1) | (700, 900) STATS_SPEED switch=(1, 1) | (700, 900) STATS_SPEED switch=(1, 1) |
| Skater_Max_Standing_Kick_Speed_Stat | (394, 496) limit=900 STATS_SPEED switch=(0.8, 1) | (355, 496) limit=900 STATS_SPEED switch=(0.8, 1) | (355, 496) limit=900 STATS_SPEED switch=(0.8, 1) |
| Skater_Min_Distance_To_Wall | 8 | 10 | 8 |
| Skater_Origin_Offset | - | 3.5 | 0 |
| skitch_hold_time | 200 | - | 200 |
| Skitch_Max_Distance | 120 | - | 120 |
| Skitch_Offset | 27 | - | 27 |
| skitch_speed_match | 1 | - | 1 |
| skitch_suck_speed | 200 | - | 200 |
| SkitchParams.Cheese | (700, 700) | - | (700, 700) |
| SkitchParams.CheeseFrames | (1, 1) | - | (1, 1) |
| SkitchParams.Instable_Base | (0.5, 0.5) | - | (0.5, 0.5) |
| SkitchParams.Instable_Rate | (0.04, 0.04) | - | (0.04, 0.04) |
| SkitchParams.Lean_Acc | (8, 8) | - | (8, 8) |
| SkitchParams.Lean_Bail_Angle | (4000, 4000) | - | (4000, 4000) |
| SkitchParams.Lean_Gravity_Stat | (0.01, 0.01) | - | (0.01, 0.01) |
| SkitchParams.Lean_Min_Speed | (5, 5) | - | (5, 5) |
| SkitchParams.Lean_Repeat_Multiplier | (0.8, 0.8) | - | (0.8, 0.8) |
| SkitchParams.Lean_Rnd_Speed | (10, 10) | - | (10, 10) |
| SkitchParams.Repeat_Min | (1, 1) | - | (1, 1) |
| SkitchParams.Repeat_Multiplier | (0.25, 0.25) | - | (0.25, 0.25) |
| slomo_speed | 0.5 | - | 0.5 |
| SnowBoard_Friction | 0.3 | 0.04 | 0.3 |
| Snowboard_turn_multiplier | 2 | 1.5 | 2 |
| Spine_Max_Width | 800 | - | 800 |
| Wall_Bounce_Dont_Flail_Speed | 100 | - | 100 |
| Wall_Ride_Jump_Out_Speed | 40 | 70 | 40 |
| Wall_Ride_Jump_Up_Speed | 80 | 60 | 80 |
| Wall_Ride_Min_Speed | 75 | - | 200 |

## THUG1

Coming: THUG1's career isn't ported yet.

## How the "Left out" lists are made

Each converter writes its career as `careers/<id>.json` in its staging folder, with a `left_out` record for every part
of the source game's career it doesn't bring: what, why, and where it is in the source game's files. After converting
the careers, `node tools/careers_doc.ts --game <your THUG2 folder>` makes the lists on this page again from those
records; `npm test` checks that the page matches the main install's careers.

## Engine differences

Where the source game's skater code itself (not its values) worked differently from THUG2's, the career plays it the
source game's way (round PHYSDIFF). Each row is the source executable's code at the address given; THUG2's modes, free
skate and network games keep THUG2's.

| Difference | THUG2 | THPS3 | THPS4 |
| --- | --- | --- | --- |
| The balance animation's wobble | each wobble animation's own (manuals and lips DefaultWobbleParams / Manual_wobble_params, grinds grindwobble_params: amplitude 0.1, spaz 1.5) | always ManualParams' (amplitude 0.05, spaz 1), set at the skater's set-up and reset (0x004B29E0 from 0x004AB3A0 / 0x004ACA10) | as THUG2 |
| A grind's start on a robot rail (a run under half a second) | RobotRailAddTime and RobotRailNudge added | none (0x00489C30) | none (0x0049C9B0) |
| The speed limits (Skater_Max_Speed / Max_Max_Speed) | on the horizontal velocity | on the whole velocity, the horizontal part only in vert air (0x0049E260) | as THUG2 |
| The jump's air speeds | in vert air and from the ground on a vert face | only in vert air (0x0049F850) | as THUG2 |
| The air lean (up / down) | not in vert air | in vert air too (0x0049CB60) | as THUG2 |
| Kept upright in the air | not while facing steeper than 0.95 up or down | at any tilt (0x0049CE20) | as THUG2 |
| The bash speed-up | counts the presses but Triangle's | counts every press (0x004B4800) | counts every press (0x004D8210) |
| Down with left or right held, faster than 50 | brakes when rolling backwards | never brakes (0x0049D950) | never brakes (0x004BFE30) |
| A wall ride's feeler ahead finding a face that isn't a wall | lands on it when it faces up (over 0.9) | always leaves the wall into the air (0x004A38C0) | as THUG2 |

The same in the three engines (compared, no difference): the balance's update and start (THPS3.exe 0x00489E70 /
0x00489C30, THPS4.exe 0x0049CBF0 / 0x0049C9B0 - but the robot rail and the same-rail test), the ground turn (but its rounding, below), braking, pushing, the kick
speed limit, the stance and rolling friction, the turn down a slope, the ground normal's blend, the start of vert air
(the push out), the wall bounce and the wall's skatable angle. Not played (moves, not physics - the careers' moves
already refuse those the games lacked): the wall plant's ceiling grace, point rails. THUG2's manual turnaround and
recover in the air are moves with their own career rules (above).
| The air's spin and lean, each frame | the lean, then the spin | the spin, then the lean (0x004A25A0) | the spin, then the lean (0x004C0B70) |
| Pushing off a vert wall (up held) | the upward speed times physics_break_air_up_scale | the upward speed kept (0x0049D3F0) | as THUG2 (0x004B93A0) |
| Following a vert wall in the air, the wall not found at the height so far | ten feelers lower down (3 apart); the height never lowered | off the wall at once; the height where the feeler hit (0x004A25A0) | as THUG2 (0x004C0B70) |
| Following a vert wall in the air, the face found | kept only when its normal lies along the wall's (over 0.02) | any face (0x004A25A0) | any face (0x004C0B70) |
| Stepping up onto a ledge from the air | also while falling; onto the hit point plus its normal; landed on anyway when slower than 10 up and not steep | only while rising more than 0.1 a frame, onto the hit point; never landed on after it (0x004A0640, 0x004A25A0) | as THUG2 (0x004BDDF0) |
| Side feelers in the air (not vert) | as on the ground | none (0x004A1520 only from the ground update 0x004A2130) | as THUG2 (0x004BF170 from 0x004C0B70) |
| Slid along a ceiling into something | on the hit, 0.001 off it along its normal | on the hit itself (0x004A0F20) | on the hit, a whole unit off it along its normal (0x004BEB80) |
| A bonk in the air (not vert) | the facing nudged off the wall only; the skater left where it flew | the facing turned along the wall, then nudged; the skater back at the hit, Skater_Min_Distance_To_Wall off it (0x004A08A0) | as THPS3 (0x004BE050) |
| Rising upright into a flat-topped wall in the air | snapped up onto the ledge | none (0x004A08A0) | as THUG2 (0x004BE050) |
| A wall ride from the air | not while doing a trick or bailing | at any time (0x004A08A0) | at any time (0x004BE050, 0x004BF240) |
| Leaning against a wall, left and right both held | timed from left's press | timed from right's press (0x004A1160) | timed from right's press (0x004BEDC0) |
| The side feelers a script sets (left, right, forward, back) | a side probed only within 500 ms of the opposite side's hit | every side, every frame (0x004A1900) | as THUG2 (0x004BF830) |
| Riding into a skatable face at an angle to the ground | onto the hit, 0.1 off it along its normal | onto the hit itself (0x004A03D0) | as THUG2 (0x004BDA70) |
| A wall bounce on the ground (past Wall_Bounce_Dont_Slow_Angle), and into a corner | a flail only faster than Wall_Bounce_Dont_Flail_Speed | a flail at any speed (0x0049FF00) | as THUG2 (0x004BD370) |
| Off the end of a rail, onto another rail | the nearest rail ahead looked for and grinded onto | straight off: the next rail only in a custom park (0x004A4610) | as THUG2 (0x004C3910) |
| Grinding into something on the rail's last segment | off the rail at any face but those flagged 0x1000 (they count only in the park editor) | off the rail at any face (0x004A4A60) | as THUG2 (0x004C4030) |
| Grinding on towards the next segment | a feeler ahead when the next segment climbs as this one does: off the rail at what it hits | no feeler: only in a custom park (0x004A4A60) | as THUG2 (0x004C4030) |
| Grinding past a rail node onto a shorter segment | what went past the node dropped when the new segment is shorter than it | carried on along it (0x004A4A60) | carried on along it (0x004C4030) |
| Soon after leaving a rail, onto another | only a rail lining up within Rail_Corner_Leave_Angle | any rail: the angle asked for only in a custom park (0x004A60F0) | as THUG2 (0x004C6750) |
| Another rail within the rerail wait | new (no wait) only when its ends are all more than 6 from the last rail's | always new: the ends asked for only in a custom park (0x004A60F0) | as THUG2 (0x004C6750) |
| A lip trick: how far the skater must face up | facing up at all; LipAllowAngle_Override for nodes flagged 1 | facing up by more than LipAllowAngle; no override (0x004A60F0) | as THUG2 (0x004C6750) |
| Onto a rail fast (over 10 across) | the velocity turned level first (its speed kept), then along the rail: no height speed | along the rail as it is, the height speed kept (0x004A60F0) | as THUG2 (0x004C6750) |
| Falling straight down onto a rail (no move across) | the rail counts as lining up: reached within Rail_Max_Snap | counts as not lining up: reached within half of it (0x004965D0) | as THUG2 (0x004B06C0) |
| A grind on the rail of the combo's last grind | the same rail only on the very node ground before: Same_Grind_Add_Time added; anywhere else on it a new rail (New_Grind_Sub_Time taken off, the cheese dropped) | anywhere on that rail - its nodes linked either way - is the same rail (0x00496D70 from 0x00489C30) | as THPS3 (0x004B0DF0 from 0x0049C9B0) |
| DoBalanceTrick (a balance trick's start) | a manual and a nose manual one kind (no new start between them); a tap (IsATap) starts none; ClearCheese clears the balance; balance args replace the params | a new start whenever the kind changes - manual and nose manual two kinds; no tap, ClearCheese or balance args (0x004B052E) | as THPS3 (0x004D2BB3) |
| AdjustBalance | the balance in use | the manual's balance, whatever the trick (0x004B0220) | as THUG2 (0x004D29E2) |
| The skater's reset (KillSkater, a restart) | the balances kept (cleared only on landing and bailing) | every balance cleared (0x004ACFE0 from 0x004AD380) | every balance cleared (0x004CEA60) |
| An exception the skater takes (Ollied, GroundGone, a bail...) during a balance trick | the balance trick kept | the balance trick ended, but the one SetExceptionThatPreservesBalanceTrick names (0x0049A550) | as THPS3 (0x004B5CF0) |
| A bonk in the air into a moving object | the object's velocity pushes the skater (added, and carried into its position) when it moves into the skater | no push (0x004A08A0) | as THUG2 (0x004BE050) |
| The ground turn's step | the rate x the frame rounded to a float, the velocity turned by that | the rate a float (the 600 ms ramp too), the velocity turned by rate x frame unrounded, the matrices by it rounded (0x0049C130) | as THPS3 (0x004B7DA0) |
| Kept to the ground when the turn between the ground and the hit rounds past 1 | acos clamped: the reach is Physics_Ground_Snap_Down, so a skater further off leaves the ground | acos unclamped: its reach NaN, every test with it false, so the skater stays on the ground (0x0049ED30) - played without the NaN | as THPS3 (0x004BBD40) |
| Kept upright in the air while the display turns about x or z (a script's Rotate) | not kept upright | kept upright (only vert air stops it; 0x004A25A0) | as THUG2 (0x004C0B70) |
| A spine transfer's turn over the spine | an eased slerp to the target's orientation over the fall's time | no spine transfer (SPINE TRANSFERS rule) | a constant lean about the horizontal across the way from the skater's up to the target's normal, Physics_Spine_Lean_stat x frame each frame while the skater's up points less than a little down (y above -0.05) (0x004B8B90; the axis from 0x004B93A0). THPS4 had no hip transfer: a hip transfer keeps THUG2's slerp |
| A spine transfer's target and flight | feelers from 400 above the skater's height, for a vert face (normal less than 0.707 up) not facing the wall's own way (a hip unless it faces back at the wall within 30 degrees); a second look along the wall with left or right held; the flight time worked out in closed form; blocked: tried again next frame | no spine transfer | feelers from the skater's height, for any vert face whose normal points against the wall's, no second look; the flight stepped frame by frame, less two frames; blocked: tried again only while both triggers are held (0x004B93A0). With HIP TRANSFERS on, THUG2's search (which finds hips), the rest THPS4's for a spine |
| Landing from a spine transfer | the velocity turned to the transfer's heading, at least the acid drop's landing speed | no spine transfer | flattened onto the ground as any landing (0x004C0B70) |
| A script's Rotate turn (the skater turned over time) in the frame | stepped after the physics' whole update (the rotate component's own) - after the grind test | stepped right after the state's update, before the grind test (0x004A8620 -> 0x004A5C20, then 0x004A60F0) | as THPS3 (0x004C8ED0 -> 0x004C5970, then 0x004C6270) |
| A script's Rotate turn: each frame's step | the turn's rate x the frame, the last step cut so the turn ends exactly on its angle | (degrees / duration) x frame each frame until its time is up - the last step uncut (0x004A5C20) | as THPS3 (0x004C5970) |
