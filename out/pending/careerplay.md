# Round CAREERPLAY - THPS4 Practice, the shop's Clothes / Decks rows

Worktree C:\Dev\thug2-decomp\.claude\worktrees\careerplay (branch careerplay), workspace C:\Games\THUG2-2.

## Item 1: THPS4 Practice (camera, START) - fixed

**Mechanism.** The career loads the practice level and starts nothing of the mode, so the level keeps what THPS4 set
up for its skate shop as the front end. THPS4's skate shop restart TRG_SS_Skater01 runs TRG_SS_Skater01Script:
`killskatercamanim all; PlaySkaterCamAnim {Skater 0 name SS_MenuCam} play_hold`. That is the front-end menu camera,
the fixed view through the fence. THUG2's handle_start_pressed (gamemenu_helpers) won't pause while a held skater cam
anim says `allow_pause = 0`. One cause, both symptoms. In THPS4 the Practice row ran skateshop.qb start_practice_run,
which our port never ran (ported_career_menu_row practice = `ported_career_play level=(practice)` only). Its parts:
- start_practice_run_skater: KillSkaterCamAnim all, the drop-in reset;
- SetUpSkateshopSkaters: the shop's pro peds, the chosen skater's own removed;
- SetGlobalFlag CAREER_STARTED;
- the pause key bound to skateshop_practice_start_pressed.

**Rule.** A career menu's mode rows (MODE_ACTIONS - today only `practice`) run their own source script once their
level is loaded, as the source game's menu ran it:
- career_menu.ts modeStarts lists the scripts.
- career_tricks.ts buildTrickSet brings each of them, run by no object (NONE), and reports brought / not brought. A
  script that isn't brought stops make_menu_level.
- The careers entry gets `practice_start=<script>`.
- ported_career_level_goals, for a level that is none of the career's levels, runs ported_career_mode_level. That
  spawns ported_career_mode_start: it waits for the skater, then one more frame, then runs the script.

**Pause key rule** (career_tricks.ts pauseKeyRewrite). A source script's binding of root_window's pad_start becomes
THUG2's pause key handler, handle_start_pressed. The port's pause is the new front end drawing the career's own
pause list for the mode: career_pause.ts already has THPS4's practice list, the items of
skateshop_practice_pause_menu (Continue, Quit Practice; View Models and Options only `if NOT cd`). THPS4's own
skateshop_practice_start_pressed opened its old-style menu. This is the established new-UI-only decision, not a new
one.

**Left out.** `SetPractice 1` is reported by the translator ("not in THUG2: SetPractice x1"). This is an engine fact:
- THPS4.exe's script command (0x511e10, string 0x5af9d8) sets one byte, [0xab5bad].
- Its only reader, 0x503d50, tests "level is Load_SkateShop and not practice" for the front end's state.
- In the port the skate shop level is never the front end, so the byte has nothing to tell apart.

**Found while testing, fixed.** ported_career_quit_to (the pause's QUIT PRACTICE since CAREERFIX) ran
level_select_change_level_quit with no `level`. menu_confirm_quit's Yes passes level=Load_MainMenu itself, but the
pause row calls quit_to straight. The quit changed to no level, its server stopped and joined again, and the game showed
"The host decided to start the game without you" in the practice level. quit_to now defaults level=Load_MainMenu.
Callers: 2. The confirm one passed a level already.

**Class counts.**
- Mode rows: THPS4 1 (Practice: start_practice_run brought), THPS3 0.
- Pause-key bindings in the brought career scripts: 1, start_practice_run's. THPS4's other two, in gamemenu.qb under
  `LevelIs load_skateshop`, are in THUG2-replaced menu scripts and are not brought.
- Quit callers without a level: 1 of 2.

The translated script (overlay Levels.qb, thps4_set_start_practice_run):
SetScoreDegradation 0; SetUpSkateshopSkaters; SpawnSkaterScript start_practice_run_skater; SetGlobalFlag
Flag=CAREER_STARTED; SetScreenElementProps {id=root_window tags={menu_state=off} event_handlers=[{pad_start
handle_start_pressed}] replace_handlers}.

## Item 2: the shop's Clothes and Decks rows - NOT done (blocked, a question for the user)

THPS4: create_secrets_menu's Clothes row runs `secrets_menu_exit index=3 new_script=launch_secret_gear`, and Decks
runs `index=4 new_script=launch_secret_decks from_secrets`. Each opens a page of THPS4's own Create-a-Skater:
- launch_secret_gear: skateshop_create_cas_menu + edit_skater_create_secret_gear_menu, the edit_skater_secret_gear
  items, bought green, a buy dialog;
- launch_secret_decks: launch_boardshop_menu + boardshop_create_deck_menu.

The row wiring was built and run in the game. Kept in out\careerplay\careerplay_full.patch, the pipeline part; the
converter part is committed. The wiring was:
- ShopList.opens;
- the career CAS bringing the menu rows' scripts;
- THPS4's screens renamed to the port's;
- in_secrets_menu held by the shop;
- edit_skater_menu_exit's to_secrets back to the shop.

**Finding.** THPS4's CAS pages need THPS4's own CAS frame and its skate shop level:
- Clothes crashed. edit_skater_menu_create_tab / edit_skater_create_menu_block place themselves on
  select_skater_mainbar / edit_skater_anchor_middle, which only THPS4's skateshop_create_cas_menu builds.
  GetStackedScreenElementPosOnY found no select_skater_mainbar, and a SpriteElement with no parent window crashed in
  ImageWidget::change_traits (sprite_element.cpp:234 - the original reads through null there too).
- Decks crashed in node_command_by_name (node_object_cfuncs.cpp:951). launch_boardshop_menu addresses the skate shop's
  objects, which the front end doesn't have.

The port's CAS is THUG2's frame with THPS4's categories, so the career CAS's own categories Secret Gear
(edit_skater_create_secret_gear_menu from_level_1) and Board Options (launch_boardshop_menu) run the same scripts
and very likely crash today too. This was not run, and it is not new in this round.

**Question.** How should THPS4's Secret Gear and deck pages be shown?
- (A) The port's own pages in the new front end's CAS: the items THPS4's pages list (edit_skater_secret_gear; the
  boardshop's decks with their flags and prices), bought as THPS4 bought them (secret_bought: the flag, the cash). The
  shop's Clothes / Decks rows and the CAS categories open them. Recommended: "all the source's info, in our own
  style".
- (B) The same items as lists in the career's shop (ported_career_shop_list), with no CAS page.

Either way, the CAS categories Secret Gear and Board Options need the same answer.

## Changed

Pipeline (tools/pipeline, branch careerplay):
- career_menu.ts: MODE_ACTIONS, modeStarts.
- career_tricks.ts: the modeStarts parameter, PAUSE_KEY_HANDLER / pauseKeyRewrite, counts.modeStarts.
- ported_careers.ts:
  - the report line, practice_start in the careers entry;
  - ported_career_mode_level / ported_career_mode_start, ported_career_level_goals' call;
  - the quit_to level default.
- Tests: career_menu.test.ts (modeStarts), career_tricks.test.ts (pauseKeyRewrite).

thug2-thps4-level-converter clone (out\repos, branch careerplay):
- thps4_shop.ts secretsMenuRows: the rows that open a screen, by list index, and the shop's global, into
  ShopList.opens / CareerShop.menu_global.
- Test thps4_shop.test.ts.
- These are facts for item 2. The pipeline ignores them until item 2 is answered. Pins are not moved.

## Checks
- Root: typecheck, lint pass; npm test: 927/927 + 804/807 (only the known z-fighting gate thps4 lon).
- Pipeline menu_level tests pass (90).
- thps4 converter: typecheck and lint pass. npm test passes 161/163, except the known z-fighting gate (thps4 lon).
- Diff check: the hits are facts: THUG2's names (handle_start_pressed, root_window, pad_start, SetScreenElementProps),
  and create_secrets_menu / index / new_script / change from THPS4's secrets_menu.qb.
- x64 build out\build\cp-x64, unchanged C++.

## Game runs (THUG2-2, muted, automation)
Pictures are in out\careerplay\shots.
- Practice from the career menu (run newfe_ported_career_begin career=thps4; choose the Practice row):
  - the log says "ported career: the mode's own start";
  - the camera is on the skater at the drop-in (practice_dropin.png) and follows them skating (practice_skating.png).
- START: the new front end's pause, "Paused", 2 rows: CONTINUE and QUIT PRACTICE (practice_pause.png).
- QUIT PRACTICE:
  - before the quit_to fix: the "host decided to start the game without you" notice, in the level
    (quit_before_fix.png);
  - after: the career's menu in the front end (quit_career_menu.png).
- Item 2's wiring, the version kept in the patch: Spend Cash > Clothes crashed and Decks crashed (see Item 2).
  thug2-decomp-crash-2026-12-15_11-19-17.txt and _11-21-16.txt are in C:\Games\THUG2-2.
- The game lock was released.

## What to check in the game
1. THPS4 career, Practice: the camera follows the skater from the drop-in, not the fixed view through the fence. The
   shop's pro peds stand there, without the chosen skater's own.
2. START: the pause shows CONTINUE and QUIT PRACTICE. Continue goes back to skating.
3. QUIT PRACTICE: straight back to the career's menu, with no "host decided to start the game without you".
4. Spend Cash > Clothes / Decks: unchanged (their empty lists). Item 2 waits for the answer above.

## Commits
- tools/pipeline (thug2-content-pipeline), branch careerplay: bb414df.
- out\repos\thug2-thps4-level-converter, branch careerplay: 4541d54. These are item 2's facts; no pins were moved.
- Decomp worktree, branch careerplay: the submodule pointer and this record (see git log).
