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
  wallplants are off while the career runs.
- **A stat point shows one message** - the source game's own ("3 of 5 Stat Points", "You got a stat point"), with its
  sound; THUG2's stat point message isn't added.
- **No skating tools in career menus**: the pause menu has no level editor, BMX, teleports or debug items in a career,
  and their hotkeys are off.
- **No walking** for careers of games without it (THPS2, THPS3, THPS4): the skater never steps off the board, as in
  those games.
- The pause menu resumes the music the way the source game did (THPS3 and THPS4 let the music play on after the pause
  menu, whatever had paused it).

## THPS4

### Design differences

- **Levels unlock exactly as in THPS4**: bought with goal points from THPS4's own level table (its costs and the levels
  that must be open first). Carnival and Chicago, which THPS4 sold for cash in its secrets shop, are sold in the
  career's level list at the shop's price.
- **Goals unlock in tiers within each level**: main goals -> pro goals -> Master goals.
  - *Main goals* are the level's ordinary goals.
  - *Pro goals* are THPS4's pro-specific challenges - all of the level's, playable by any skater (THPS4 showed each
    challenge only to the skater whose pro it was).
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
- **The career has its own stats**: it starts the skater with THPS3's custom skater's stats and stat points and keeps
  them in its save; THUG2's stats come back when it ends.
- **Competitions** end as THPS3's did: the final results, then the run ends.
- **On-screen messages keep THPS3's own styles** - their place, size, fades and timing (goal_scripts.qb's
  panel_message_goal...) - in THUG2's nearest fonts (THPS3's title and large fonts as THUG2's title font, its small
  font as THUG2's small one).

### Left out

<!-- careers_doc: left_out thps3 -->
<!-- made by tools/careers_doc.ts from the career's left_out records - don't edit by hand -->
| Left out | Why | Where (the source game's files) |
| --- | --- | --- |
| the hangtime stat | THUG2's skaters have no hangtime stat (its ten: stat_names); the career's stats are THUG2's, run and flip_speed starting at the custom skater's mean | scripts/skater_profile.qb master_skater_list |
| the stat points' bob and the pros' named points (Possession / Demerit / Mullet... Points) | the pick-ups spin as THPS3's (Obj_RotX 90, Obj_RotZ 250) without the Obj_MoveToRelPos bob; the named points are the pros' and secret skaters' - the custom skater's are Stat Points | scripts/goal_scripts.qb Goal_STAT_POINT, Got_STAT_POINT |
| deck icons (DECK_ICON1-3) | a deck unlock (GOAL_DECK, the skate shop's new deck), not a goal, and THUG2 has no deck unlock of the kind | scripts/goal_scripts.qb CreateDeckIcon, Goal_Deck_Icon |
| the pro skaters' own letter lines, trick spots and pick-up sets | THPS3 picks them by its pro (SetUpSkaterDefaults, ProfileEquals trickstyle); THUG2's skaters aren't THPS3's pros - the custom skater's set and the street trick spot are used | scripts/goal_scripts.qb SetUpSkaterDefaults; StartRunScript (ProfileEquals trickstyle) |
| pro videos, movies, secret levels and secret skaters (golds in every competition, 54 goals) | THPS3's unlockables outside the level list | scripts/goal_scripts.qb Goal_CheckProVideoUnlock, Goal_UnlockingSecrets |
<!-- careers_doc: end -->

## THUG1

Coming: THUG1's career isn't ported yet.

## How the "Left out" lists are made

Each converter writes its career as `careers/<id>.json` in its staging folder, with a `left_out` record for every part
of the source game's career it doesn't bring: what, why, and where it is in the source game's files. After converting
the careers, `node tools/careers_doc.ts --game <your THUG2 folder>` makes the lists on this page again from those
records; `npm test` checks that the page matches the main install's careers.
