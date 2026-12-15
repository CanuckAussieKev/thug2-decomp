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

---

# Round CAREERPLAY2 - the career CAS's own Secret Gear / Board Options, the shop rows' Clothes / Decks

## Item 1: do today's CAS categories crash? Yes, both
Main's build at the start of the round (hc-x64, round-heapcrash) in THUG2-2, THPS4 career, Clothes and Gear:
- SECRET GEAR crashed: thug2-decomp-crash-2026-12-15_11-35-53.txt. The cause is the shop row's Clothes crash: a sprite
  with no window, ImageWidget::change_traits (sprite_element.cpp:234) via cfunc_create_screen_element.
- BOARD OPTIONS crashed: _11-36-28.txt. The cause is the shop row's Decks crash: `nodes: no node named 0x1681738E`
  (TRG_Deck_Main), then Struct::read_hash_value on a null node in commands::node_command.
The logs are in C:\Games\THUG2-2. The shop rows only exposed the bug: the CAS's own categories hit it too.

## The mechanism
The career's CAS is THUG2's screen with THPS4's categories in it. A THPS4 page ran without the screen THPS4 built it in.
- THPS4's pages build in its Create-a-Skater frame. skateshop.qb create_edit_skater_menu builds edit_skater_anchor,
  edit_skater_anchor_top, the top bar (select_skater_mainbar...) and then calls its main page
  (edit_skater_create_main_menu). A page then replaces the main page's block: edit_skater_create_menu_block destroys
  and rebuilds edit_skater_anchor_middle, and edit_skater_menu_create_tab places the tab on select_skater_mainbar.
- THUG2's screen has none of those elements. The Secret Gear page's sprites had no parent window, and the engine read
  through null.
- The deck page addresses THPS4's skate-shop objects (TRG_Deck_Main / MainTrucks / MainJets, the small decks
  TRG_Deck_01..10). They are not in the front end. The engine read a null node.

## The class (out\careerplay2\class_audit.py over THPS4's scripts; output in class_audit.txt)
- Of the 39 scripts the CAS set brings or names: 6 build on the frame's elements (create_edit_skater_menu,
  edit_skater_create_menu_block, edit_skater_menu_create_tab, edit_skater_create_scrolling_menu,
  edit_skater_create_secret_gear_menu, edit_skater_info_menu). 7 address the skate shop's objects (the boardshop
  pages: TRG_Deck_Main / MainTrucks / MainJets and the small decks; secret_bought: TRG_SS_SkaterChoosing).
- All six frame pages now run in THPS4's frame (below). The object ones no longer crash, but the objects aren't there
  (see "Question for the user").
- Engine readers of "no parent window": 2. The sprite crashed; the text element was already guarded
  (LabelWidget::set_viewports). Node commands reading a missing node: 7 (create, hide, alive, terrain, colour, shatter,
  node_command). All are guarded now.

## The fix
Engine (decomp worktree):
- ImageWidget::change_traits: a sprite whose parent doesn't exist keeps its pane and is drawn nowhere.
  UiWidget::change_traits logs `screen element: ERROR - its parent <name> (<id>) doesn't exist`.
- node_object_cfuncs.cpp: every node command on a missing node does nothing. fetch_vertex logs the name, and
  SetObjectColor logs a missing object.
- ts_bridge.cpp fingerprint: a cell of a kind that holds a pointer (a script's code, a C function) is now mixed by its
  whole bits. x64 word() had aborted the game on Secret Gear's rows (gsl Expects, cell.h:59). This was a second crash
  that the first fix uncovered.

Pipeline (menu_level, by rule - nothing named by object or level):
- career_cas.ts casScreen: the source's CAS screen is the one script that calls the rig's main page as a statement
  (THPS4: create_edit_skater_menu). It is brought as `thps4_cas_screen`, and its main-page call becomes
  `thps4_cas_frame_page`, which runs the page asked for.
- A category whose page is its game's (THUG2 has no script of that name: Secret Gear, Board Options) opens through
  `thps4_cas_open` with page / page_params. thps4_cas_open unfocuses THUG2's category bar, then runs the screen. The
  bar was still focused and took the page's buttons. It stays up because the CAS skater and camera belong to it, and
  the new front end reads it.
- A brought call of THPS4's CAS screen (launch_secret_gear: skateshop_create_cas_menu) enters `thps4_cas_enter`. That
  makes the career's CAS ready only when it isn't already up. THPS4's script loaded no skater except from its main
  menu, and Secret Gear's buy calls it again from inside the CAS.
- THPS4's career commands and the set's screen renames are renamed in the source data before the translator reads it.
  This covers statements, bracketed conditions and values, but not a script's own name. CAREER_COMMANDS lists them
  (facts, mirroring the converter's thps4_cash.ts / thps4_points.ts): GoalManager_GetCash / SpendCash ->
  PortedCareer_GetCash / SpendCash; Get / Set / UnSetGlobalFlag -> PortedCareer_GetFlag / SetFlag / UnSetFlag.
  - Before this, secret_bought lost `SetGlobalFlag flag=$flag`, because the core's LEFT_OUT drops it from level
    scripts. `if NOT ( GetGlobalFlag ... )` read THUG2's flags, and a page's way back
    (`pad_back_script = edit_skater_create_main_menu`) named a script that doesn't exist.
- menuRowScripts follows every `<key>=<script>` value, not only pad_*_script keys. THPS4's deck page sets
  `buy_deck_script=boardshop_buy_deck` and runs it later: the deck buy was left out. This brought 11 more THPS4
  scripts, including the buy / not-enough-money dialogs, focus scripts and the small-deck spins.
- The shop rows' wiring from round CAREERPLAY is back: opens, the shop's global in_secrets_menu, to_secrets, and
  ported_career_shop_open. ported_career_cas_open is split into ported_career_cas_prepare + the screen.

## Question for the user (not decided): the deck page's 3D shop objects
THPS4's deck / griptape / wheel pages show the board on TRG_Deck_Main and the small decks in the skate shop. THPS4 had
no CAS outside the shop: its Create-a-Skater and its boardshop ran only in the skate shop level. In the port they run in
THUG2's front end, so the 3D board isn't there. The pages work and buy, and the missing objects are logged
(`nodes: no node named 0x1681738E...`, `ts: ... object not found`).
- A (recommended, as the original): the THPS4 career's menu, CAS and shop run in its own skate shop level
  (thps4_skateshop), the way THPS4's front end did. This is a bigger change: the career's front end becomes a level.
- B: the pages stay in THUG2's front end, and the new front end draws each deck's picture (deck_graphic's texture)
  beside the list.
Also found: the converter leaves TRG_Deck_Main / MainTrucks / MainJets / Low out of thps4_skateshop. thps4_scripts.ts's
second pass drops "made objects not there at the start that no brought script creates", and it doesn't see the CAS
set's brought scripts. TRG_Deck_01..10 are kept, but as ghost objects with their model forced to "none". Option A
needs both kept: a port drop, for the register.

## Checks
- Pipeline (tools/pipeline): menu_level career_cas / career_menu / ported_careers tests pass, 64 (new tests: casScreen,
  categoriesValue in the screen, screenAsTheSets / screenScripts, withCareerCommands, menuRowScripts,
  menuScreenScripts / appearanceScript). tsc clean. biome: one older warning (career_physics.ts).
- Root: npm run typecheck, npm run lint pass. npm test: 934/934, and the converters 804/807 (skipped 2), with only the known z-fighting gate failing (thps4 lon).
- x64 RelWithDebInfo build out\build\cp-x64 (-j2, THUG2_GAME_DIR=NONE, offline).
- Diff check: the hits are tests, QB field names (pad_choose_script, page, page_params) and facts (CAREER_COMMANDS,
  THPS4_PAGES, THUG2's CAS bar cas_category_anchor / cas_category_menu).

## Game runs (THUG2-2, muted, automation, lock owner careerplay2; pictures in out\careerplay2\shots)
Back is Circle (pad_back). Triangle did nothing on THPS4's pages; that was my keys, not the game.
- Main's build: both CAS categories crash (item 1). cas_menu-1.png is the CAS main page.
- CAS > SECRET GEAR: THPS4's page opens in its frame with 18 items and prices, the CAS skater shown.
  - Buy (yes): `$400 spent` and the flag saved (the save grows 6 bytes). A bought item gives no dialog again ("you
    already bought that", as THPS4).
  - The skater keeps his look after a buy (gear_12-52-37.png).
  - Back to the CAS main page (gear_done_back.png / gear_12-45-06.png), and back again to the career menu.
- CAS > BOARD OPTIONS: the pro's deck list (board_12-12-59.png). No crash; the shop deck objects are logged missing.
- Spend Cash > Clothes: THPS4's Secret Gear page. Buy: `$250 spent`, flag saved. Back to BUY SECRETS, then to the
  career menu (shopclothes_*).
- Spend Cash > Decks: THPS4's deck page from_secrets, "This deck is $50" (shopdecks_12-43-38.png). Buy: the
  "Boardshop" dialog, yes: `$50 spent`, flag saved. Back to BUY SECRETS, the career list, then out of the career
  (shopdecks_*).
- No crash in any run after the fixes. The lock is released at the end.

## What to check in the game (THPS4 career)
1. Clothes and Gear > SECRET GEAR: the list opens with prices. Buy an item: cash goes down and the item is put on.
   Choosing it again does nothing. Circle goes back to the categories.
2. Clothes and Gear > BOARD OPTIONS: the deck list. Choosing a deck changes the board. No 3D shop board (the question
   above).
3. Spend Cash > Clothes / Decks: THPS4's pages. Buy one of each. Back returns to BUY SECRETS.
4. The restyled lists don't mark bought items: THPS4 tinted them green, and the new front end shows plain rows. This is
   a follow-up for the new front end.
5. The shop's other rows (Levels, Skaters, Cheats, Movies) are unchanged.

## Commits (CAREERPLAY2)
- Decomp worktree, branch careerplay: f616571ce (engine). The submodule pointer and this record follow (git log).
- tools/pipeline, branch careerplay: ad0dee0.
- No converter change. The deck-object drop waits on the question.
