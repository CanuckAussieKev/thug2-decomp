# Round THUG1CAREER - THUG1's story mode as a ported career (round 1: plan + converter skeleton), 2026-12-19

Agent round THUG1CAREER. No engine C++ this round. No game run. Nothing of THUG1's committed. No leaked source read.
THUG1's data read from C:\Games\THUG1\Game\Data\pre (decompiled with ns into the scratchpad, never into the game
folder). Every fact below names its source line (the decompiled .ns line of THUG1's own .qb).

## 1. THUG1's story, from its data

### 1.1 Chapters and stages
- `scripts\game\menu\chapter_info.qb` holds the story's tables (ns lines 1-504):
  - `CHAPTER_GOALS` (:214): 27 chapters, each a list of stages, each a list of entries
    `{text="Help Eric" goal_id=NJ_Goal_Collect5 [final] [no_ped_cam targetOffset positionOffset] [level=...]}`.
    Two chapters hold no goals: chapter 9 "JOIN A TEAM" (the sponsor pick: `{text="Join Birdhouse"
    sponsor=sponsor_birdhouse}` x5 + `{text="View Sponsor Videos Again" replay_videos}`) and chapter 24 "PICK YOUR TEAM
    MEMBERS" (13 `{text="BOB BURNQUIST" pro=burnquist movie=MOVIE_UNLOCKED_BURNQUIST}`). 121 goal entries in all.
  - `CHAPTER_NUM_GOALS_TO_COMPLETE` (:7): goals needed per stage (e.g. chapter 0: [1, 3, 1]).
  - `CHAPTER_COMPLETION_SCRIPTS` (:66): per stage `{script_name=NJ_StageSwitch_0_to_1_1}` - run when the stage ends.
  - `STAGE_TOD_SETTINGS` (:37): per stage the time-of-day action (set_tod_day, set_tod_nj_evening...).
  - `CHAPTER_LEVELS` (:117): per chapter `{text="NEW JERSEY" checksum=load_nj num=1}`; chapters 9 / 24 / 25 are
    `checksum=everywhere` (SPONSOR PICK, TEAM PICK, EVERYWHERE).
  - `LEVEL_CHAPTER_MAP` (:146): load_nj=0 ny=3 fl=6 sd=10 hi=13 vc=16 sj=17 ru=19 (the first chapter of each level).
  - `CHAPTER_TITLES` (:156), `CHAPTER_DESCRIPTIONS` (:185), `CHAPTER_STATUS` (:4: 1 open, 0 locked; 2 done - set by
    goal_utilities' goal_mark_chapter_complete), `LEVEL_PEDS_HIDE` (:95), `total_num_goals = 129` (:36),
    `dont_lock_goals` (:106, the unlock_all_chapters cheat).
- The story's level order (CHAPTER_LEVELS, first appearance): NJ, NY, FL, (sponsor pick), SD, HI, VC, SJ, VC, RU, NJ,
  (team pick), (everywhere), NJ. Eight story levels: New Jersey, Manhattan, Tampa, San Diego, Hawaii, Vancouver,
  Slam City Jam, Moscow; plus the NJ skate shop (`load_boardshop`, NJ_Load_Skateshop :804).

### 1.2 How a stage ends and the next starts
- A goal's success (goal_utilities.qb goal_success, ns :994-1048): `GoalManager_GetCurrentChapterAndStage`, then
  `if GoalManager_AdvanceStage` (the engine counts the stage's won goals against CHAPTER_NUM_GOALS_TO_COMPLETE) ->
  `SpawnScript <CHAPTER_COMPLETION_SCRIPTS[chapter][stage].script_name> params={... just_won_goal}`; at a chapter's last
  stage `goal_mark_chapter_complete` (CHAPTER_STATUS[c] = 2, [c+1] = 1). Else, the team-pick chapter (25 / 0) opens
  the chapter menu.
- The stage switch scripts (chapter_info.qb, ~100 of them, :516-1858) do the story: create / kill the next stage's
  objects (`create prefix=...`), change the time of day (`script_change_tod`, `start_dynamic_tod`), play the goal camera
  and the cutscene (`PlayCutscene name="cutscenes\NJ_04.cut" exitScript=...`), set the VIEWED_CUTSCENE_* flags, unlock
  things (decks, clothes, LEVEL_UNLOCKED_*), ask for a save (`goal_want_to_save` + WaitForEvent goal_wait_for_save) and
  move to the next level (`change_level level=load_ny next_level_script=NY_Intro_play_cutscene`, :822).
- A level's load (Levels.qb load_level, :526-650): with `auto_change_chapter_and_stage = 1`, chapter := LEVEL_CHAPTER_MAP
  of the level, stage 0; `GoalManager_SetGoalChaptersAndStages` (outside net games: each goal's chapter / stage from
  CHAPTER_GOALS), `GoalManager_InitializeAllGoals`, then in career mode, when CHAPTER_LEVELS[current chapter] is this
  level, `GoalManager_RunLastStageScript` (re-runs the stage's completion script without just_won_goal: the world as
  the stage left it - objects, time of day).
- The goal's start (goal_utilities :240-260, :572-590): in career mode the stage's TOD (STAGE_TOD_SETTINGS) is put on
  when a goal of another stage is started, and put back after.
- THUG1's engine side (survey, THUG.exe): SetGoalChaptersAndStages 0x004EC490 (each goal's chapter +0x64 / stage
  +0x68), AdvanceStage 0x004EC590, RunLastStageScript 0x004EC7D0, Get/SetCurrentChapterAndStage (+0x3C / +0x40),
  0x004F00B0 (auto_change_chapter_and_stage). **Which goals are live in a stage (locked / unlocked by chapter and
  stage) is engine code still to read** - round T1STORY reads it from THUG.exe (its goal activation's reads of
  +0x64 / +0x68), not guessed here.

### 1.3 Level travel, menus
- No free level select in retail (skateshop.qb :602 `if ! cd { Level Select }` - development builds only). Travel is
  the story's: CONTINUE STORY loads CHAPTER_LEVELS[current chapter] (NJ for 9 / 24 / 25, skateshop.qb :610-618), the
  stage scripts' change_level, and the chapter menu (chapter_menu.qb): every open chapter (CHAPTER_STATUS > 0) with its
  stages' goals, a goal of another level `chapter_menu_change_level_and_start_goal` (:1018 - loads its level and starts
  it), the goal's preview camera (targetOffset / positionOffset), crossed-out won goals, the final goal's sprite.
- Story front end (skateshop.qb :602-640): CONTINUE STORY / START NEW STORY / LOAD STORY (CAREER_STARTED flag),
  START NEW STORY -> the difficulty menu, then CAS (`level=load_cas`).
- Pause-menu / progress screens: chapter_menu.qb (the chapter list, launch_chapter_menu), game_progress_menu,
  cutscenemenu.qb (replay the cutscenes seen - VIEWED_CUTSCENE_* flags), ShownChapterTitle (the chapter's title card,
  create_chapter_intro_title :1191).

### 1.4 Difficulty
- skateshop.qb create_career_difficulty_menu (:759-870): TOO EASY ("Easy physics and fewer bails for first time Tony
  Hawk players"), BEGINNER, NORMAL, SICK (SICK only at a new story, not from the skate-shop menu). set_career_difficulty
  (:957): TOO EASY = level 0 + the global flag DIFFICULTY_MODE_TOO_EASY (+ _STORY in career mode); else the flag
  cleared; `GoalManager_SetDifficultyLevel <dif>`; a new story resets the stats / deck (ResetAllToDefaultStats,
  ResetDeck) and goes to CAS.
- What it changes: each goal's `difficulty_level_params=[{beginner} {normal} {sick}]` (every AddGoal_* call in the
  levels' _scripts, e.g. NJ_AddGoal_HelpEricAtStart: unlimited time / 60 s / 45 s), level scripts' `switch
  <difficulty_level>` (FL_scripts :1442...), and the goal list itself (NJ_Goals: EricChallenge2of3 only at SICK).
  TOO EASY's "easy physics, fewer bails": the flag's readers are THUG1's skater scripts / engine - round T1SKATER.
- THUG2 has GoalManager_SetDifficultyLevel / GetDifficultyLevel (goal_manager_cfuncs3.cpp, the skill tier): the
  career's difficulty must be its own (saved with it, THUG2's put aside).

### 1.5 Cash, betting, minigames
- THUG1 keeps THPS4's cash commands: `GoalManager_GetCash` (goal_utilities :2340, the HUD's cash_text),
  `GoalManager_SpendCash boardshop_deck_price` (NJ_Skateshop_scripts :376 - buying a deck in the boardshop),
  `GoalManager_AddCash 5000` (gamemenu :4869, a cheat), the bet guy (minigame_bet.qb: BetIsActive / StartBetAttempt /
  AddCash <BetAmount>), minigame_fountain / height / timedcombo / basketball / baseball / pong / timer
  (scripts\game\minigames, 9 files), goal_rewards.qb's `goal_rewards = {}` (empty: no cash per goal).
- The framework already has THPS4's: PortedCareer_AddCash / GetCash / SpendCash, the bet and minigame commands
  (PortedCareer_BetIsActive, StartBetAttempt, InitializeAllMinigames...). Where THUG1's cash comes from (it has no
  goal_rewards cash) is THUG.exe's CGoal win (survey 0x004F00B0 "with cash") - round T1CASH reads it.

### 1.6 Sponsor / team pick
- Chapter 9 (select_sponsor.qb): the five sponsor videos (`playmovie_script "teasers\bird"` ...), the sponsor chosen
  (`GoalManager_SetSponsor`, `Sponsor_StageSwitch_SponsorChosen`), then San Diego. Chapter 24: pick the pros
  (select_team_choose / select_team_chosen_five: `GoalManager_SetTeamMember`, team_selected_store_name), the team movies.
  THUG2 has SetSponsor / GetSponsor / GetTeam / SetTeamMember / KillTeamMembers / SetTeamName (goal_manager_cfuncs3.cpp
  ~460-540, THUG2's own story's) - the career needs them as its own state (saved with it, THUG2's put aside).
- **The user's THUG1 has 39 zero-byte movies** (Data\movies\bik: the intro, credits, the sponsor teasers and the pro
  videos). Nothing is stood in: the scripts call them as THUG1 does; a zero-byte movie plays nothing (round T1STORY
  checks that the game's movie player returns at once on an empty file instead of hanging - a check, not a stand-in).

### 1.7 Cutscenes, streams, music
- 43 `.cut` cutscenes in Data\cutscenes (+ .dep); 32 distinct `PlayCutscene name=` calls in the story scripts; the
  cutscene replay menu (cutscenemenu.qb). Same container as THUG2's; the skins / models / animations need converting
  (survey 3) - round T1CUT.
- Voice / story streams: streams\pcm\pcm.wad (2,385 streams, 2,127 THUG1-only), music: 166 streams\music\*.bik - read
  by reference as THPS4's music / voice are (round T1AUDIO).

### 1.8 Drivable cars
- The story unlocks the cars (PC-THUG1-22 drivable_cars.ts already reads THUG1's own rules: the goals whose win makes
  each car - NY's taxi..., Moscow's Lada). In the career they follow the career's goals (memory "THUG1 drivable cars":
  free skate today has all of them; in the career the story wins them).

### 1.9 Save contents
- THUG1's story save (memcard.qb :152, :952): chapter / stage (GoalManager_GetCurrentChapterAndStage), every goal's
  state, CHAPTER_STATUS, the global flags (VIEWED_CUTSCENE_*, LEVEL_UNLOCKED_*, deck / clothes unlocks, CAREER_STARTED,
  DIFFICULTY_*), the sponsor and team, cash, the difficulty, the skater. THUG1's global flag numbers are its own
  (global_flags.qb: LEVEL_UNLOCKED_NY = 102 ...; 116 of 327 equal THUG2's): the career keeps them as its own flags by
  name (PortedCareer_SetFlag, as THPS4's GetGlobalFlag / SetGlobalFlag already are - thps4_points.ts NAME_EDITS).

## 2. Framework extension: the story flow (an addition to career-framework.md)

### 2.1 Careers JSON (format 1, new optional keys; written by thug1_levels convert, read by make_menu_level)
```
"flow": "story",                       // new third flow (career | classic | story); the mode stays portedcareer
"script_prefix": "thug1_",             // as THPS4's: THUG1's goal-system scripts and globals, renamed
"story": {
  "chapters": [                        // CHAPTER_GOALS / _NUM_GOALS_TO_COMPLETE / _COMPLETION_SCRIPTS / STAGE_TOD_SETTINGS /
    {                                  // CHAPTER_LEVELS / CHAPTER_TITLES / CHAPTER_DESCRIPTIONS, one entry per chapter
      "title": "HOMETOWN HIJINKS", "description": "...",
      "level": "nj" | null,            // CHAPTER_LEVELS[c] made the career level's name; null = "everywhere"
      "level_title": "NEW JERSEY", "num": 1,
      "open": true,                    // CHAPTER_STATUS[c] at a new story (1)
      "stages": [ { "needed": 1, "tod": "set_tod_day", "completion_script": "NJ_StageSwitch_0_to_1_1",
                    "goals": [ { "text": "Help Eric", "goal": "NJ_Goal_Collect5", "final": false,
                                 "extra": { ...the entry's other fields (no_ped_cam, targetOffset, sponsor, pro, movie...) } } ] } ]
    } ],
  "level_chapter": { "nj": 0, "ny": 3, ... },   // LEVEL_CHAPTER_MAP by career level
  "total_goals": 129,
  "tables": { "CHAPTER_GOALS": "thug1_CHAPTER_GOALS", ... },  // THUG1's globals by their career names (prefixed)
  "source": "scripts/game/menu/chapter_info.qb"
},
"difficulty": { "levels": [ {"title": "TOO EASY", "level": 0, "flag": "DIFFICULTY_MODE_TOO_EASY", "description": "..."},
                            {"title": "BEGINNER", "level": 0, ...}, {"title": "NORMAL", "level": 1}, {"title": "SICK", "level": 2, "new_story_only": true} ],
                "source": "scripts/game/menu/skateshop.qb create_career_difficulty_menu" }   // (round T1STORY writes it)
```
- Levels: one entry per story level in story order, `unlock: { "kind": "story" }` (new kind: open when the story has
  reached it - a chapter of that level is open, or the stage scripts set its LEVEL_UNLOCKED_* career flag; the story's
  own travel, never a points / cash purchase). `goals` = every goal `<LV>_Goals` registers (CHAPTER_GOALS lists 121 of
  them; the others are THUG1's side goals - film, CAT, tetris, secret tapes...). career_qb / career_nodes as THPS4's.
- Written now (this round): flow, script_prefix, story (without difficulty - round T1STORY adds it with the menu),
  levels with `unlock: {kind: "story"}`, left_out. The pipeline must accept `flow: "story"` and the `story` unlock
  (pipeline change of this round: make_menu_level validates them and treats the career's levels as reachable only
  through the story - no level list purchases; menus come in T1STORY).

### 2.2 Who writes / reads what
- Converter (thug1_career.ts): the JSON above; per story level `levels\<l>\<l>_career.qb` with THUG1's goal nodes
  (`<l>_career_nodes`), `<l>_career_goals` (THUG1's `<LV>_Goals`), the level's goal scripts and THUG1's goal-system
  files (goal_utilities, goals\*, goalattack / goal_editor*, chapter_info, chapter_menu, cutscene*, gameflow,
  game_progress_menu, select_sponsor, mapguy, minigames\*) under `thug1_` (their globals too - thug1_CHAPTER_GOALS...).
  THUG1's story commands rewritten to the framework's (2.3).
- make_menu_level (ported_careers.ts): `ported_careers` entry gets `flow=story`, the `story` structure (chapters as
  arrays of structures, the goal / script names as names), unlock `story`; the career menu's story items (T1STORY).
- Engine (ported_career.cpp + a new story part, T1STORY): the story state - current chapter, stage, each chapter's
  status, each goal's chapter / stage - read from the entry's `story`, saved in the career file (version bump: fields
  `story_chapter`, `story_stage`, `story_status[]`, `difficulty`, `sponsor`, `team`); nothing of it in THUG2's save.

### 2.3 Commands (engine, T1STORY) - the career's own, THUG2's CFunctions untouched
THUG2's own scripts call none of the eight hollow chapter / stage CFunctions except GoalManager_GetActiveGoalId
(THUG2 data, checked: goal_special.qb :113 / :121, SK4_Scripts.qb :224, gamemenu_debug.qb :1365 - command_false in
THUG2, command_table.cpp :1052, which they rely on). So THUG2's commands stay as they are; the converter renames
THUG1's calls (a table, as thps4_points.ts TIER_COMMANDS):
| THUG1's call | the career's | what (THUG1's, read from THUG.exe in T1STORY) |
| --- | --- | --- |
| GoalManager_GetCurrentChapterAndStage | PortedCareer_GetChapterAndStage | currentChapter / currentStage into the script |
| GoalManager_SetCurrentChapterAndStage chapter= stage= | PortedCareer_SetChapterAndStage | |
| GoalManager_SetGoalChaptersAndStages | PortedCareer_SetGoalChaptersAndStages | each goal's chapter / stage from `story` |
| GoalManager_AdvanceStage [force] | PortedCareer_AdvanceStage | condition: the stage's won goals >= needed (or force) - stage + 1 |
| GoalManager_RunLastStageScript | PortedCareer_RunLastStageScript | the stage's completion script without just_won_goal |
| GoalManager_RestartStage | PortedCareer_RestartStage | (THUG1's 0x... - T1STORY) |
| GoalManager_GetActiveGoalId | PortedCareer_GetActiveGoalId | the active goal's id |
| GoalManager_SetDifficultyLevel / Get... | PortedCareer_SetDifficulty / GetDifficulty | the career's own difficulty |
| GoalManager_SetSponsor / GetSponsor / team commands | PortedCareer_SetSponsor ... | the career's own sponsor / team |
| GoalManager_AddCash / GetCash / SpendCash | PortedCareer_AddCash / GetCash / SpendCash (exist) | |
| GetGlobalFlag / SetGlobalFlag / UnSetGlobalFlag | PortedCareer_GetFlag / SetFlag / UnSetFlag (exist) | THUG1's global flags by name |
| GameModeEquals is_career | GameModeEquals is_ported_career | THUG1's career-mode tests (thps4_career.ts careerMode's rule) |
This round's converter already applies the rows whose commands exist (flags, cash, is_career); the rest are listed in
`left_out` with their call counts until T1STORY adds the commands, then the converter's table grows by data.

## 3. Rounds after this one
Each narrow; a fresh agent per round, briefed from this record. (P) = can run in parallel with the others marked (P)
once its inputs exist.
1. **T1STORY** (Opus, default effort - engine): the story state and commands of 2.3 (THUG1's 0x004EC490 / 0x004EC590 /
   0x004EC7D0 / 0x004F00B0 and the goal lock rule read from THUG.exe), the career file's story fields, the difficulty
   (menu + its own level + TOO EASY's flag), make_menu_level's story menus in the new front end (RESUME CAREER /
   NEW CAREER -> difficulty -> CAS; the chapter menu with every piece of chapter_menu.qb's information in our style;
   the chapter title card), the converter's command table extended. Needs: this round. One load check.
2. **T1GOALS** (Opus): the goal audit (as THPS4's goal_audit.ts / goal_expected.json): every one of the 207 AddGoal_*
   registered, its nodes, peds, objects, models and camera animations there (survey P1: the missing goal models -
   FL 64, RU 35, NJ 22, SD 24, HI 16 - and the 25 G_*.ska goal cameras), the colliding scripts' callers checked, the
   left-out statements of the career translation driven to 0 or listed. Needs: this round. (P)
3. **T1CUT** (Opus - format work): the `.cut` converter (skins, models, animations, skeletons, the parameter structure;
   THUG2's cutscene_package.cpp is the reader), PlayCutscene kept in the career, the cutscene replay menu. Needs: this
   round. (P)
4. **T1CASH** (Sonnet medium after Opus reads THUG.exe's cash source - or one Opus round): cash (where THUG1 earns it),
   the boardshop deck purchase, the bet guy and the 9 minigames on the framework's THPS4 commands, the sponsor / team
   pick (chapters 9 / 24) with its (empty) movies. Needs: T1STORY's commands.
5. **T1AUDIO** (Sonnet medium): THUG1's voice / story streams (pcm.wad by reference) and its 166 music tracks as the
   career's soundtrack (`music`), the skater voice rule. (P)
6. **T1SKATER** (Opus - physics / engine, after CAREERAUDIT's order): THUG1's trick set, moves (no spine transfer /
   acid drop / ... where THUG1 lacked them), special trick slots, physics.qb + engine differences, stats, its CAS (parts,
   models, animations, screens), skater scripts, HUD, TOO EASY's physics. Needs a game run before install
   (career-physics-no-blind-changes). (P)
7. **T1PEDS** (Sonnet medium): the goal peds / pros as THUG1's own people (thug1_peds.ts already converts profiles),
   drivable cars following the career's goals, LEVEL_PEDS_HIDE. (P, after T1GOALS)
8. **T1SAVE** (Sonnet medium): IMPORT THUG1 SAVE (save_import as THPS3 / THPS4: THUG1's save format read), cas_files.
   Needs T1STORY.
9. Play-through fixes, chapter by chapter, from the user's reports.

## 4. This round (B): what was built
(filled below as the work lands)
