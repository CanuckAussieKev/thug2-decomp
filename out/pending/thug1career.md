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

## 3. THUG1 vs THUG2 framework differences (the user's addition, 2026-12-19)
Method: THUG1's code read in THUG.exe (Ghidra project C:\Games\THUG1-ghidra\THUG1, read only, decompiled with a
script run offline - `uv --offline`, pyghidra; the exe has RTTI, so its classes' vtables are known: the goal base's at
0x00638D3C, 27 slots, and 12 goal classes), THUG2's in our source (src/game/goals, its `// 0x...` addresses are the
reference build's), THUG1's / THUG2's scripts in NeverScript (THUG1: the survey's dump; THUG2: the main install's
loose .ns, read only). A same name proved nothing: each row is behaviour read on both sides. The career runs
THUG1's scripts (renamed thug1_) on THUG2's C++, so a difference matters where THUG2's C++ does something THUG1's
didn't (or not what it did) - and where THUG2's C++ launches a script by name (it launches THUG2's, not THUG1's).

| # | Area | THUG1 (THUG.exe) | THUG2 (our source) | Player sees it? | The career must |
| --- | --- | --- | --- | --- | --- |
| F1 | Which goals are offered | Only the goals of the **current chapter and stage**: its "initialize all goals" 0x004EB530 (GoalManager_InitializeAllGoals 0x004ECBB0, and after every stage advance) initialises a root goal that isn't won and whose chapter / stage (+0x64 / +0x68, set by SetGoalChaptersAndStages 0x004EC490 from CHAPTER_GOALS) equal the manager's (+0x3C / +0x40) - or that has always_initialize_goal / edited_goal. No lock test. | prepare_every_objective 0x005583C0 (goal_manager.cpp:303): every root goal not won and **not locked** (is_latched); no chapter / stage at all | Yes: which goals have their pros / arrows / triggers out | Gate by chapter / stage (T1STORY's story state, scoped to the career); THUG2's modes keep the lock rule |
| F2 | Goal locks | Vestigial: the lock byte (+0x71) is set by unlocked_by_another / pro_goal (constructor 0x004E9900 end) and the save, cleared by UnlockGoal 0x004EAC30 (init + `unlock` script) - and **read nowhere else** (every `[reg+0x71]` in 0x4E0000-0x510000 listed: 0x4E7C05, 0x4E9B3B, 0x4E9B52, 0x4EAC33, 0x4EAC39). GoalManager_GoalIsLocked 0x004EDBE0 -> 0x004EBEF0 answers false for every loaded goal (0x00526720: `xor al,al; ret`); activation 0x004EB0F0 and SetGoalFlag 0x004ECD90 don't test it; the save writes isLocked=0 (0x004E7D10); TurnPro 0x004EBCF0 sets the pro byte, its unlock loop is dead (the same false function) | The lock gates everything: engage_objective 0x00557FC0 (goal_manager.cpp:169) refuses a locked goal, prepare skips it, set_flag 0x00556330 refuses it, GoalIsLocked 0x0055A400 reports it, the save keeps it (objective.cpp:436), TurnPro 0x0055A2A0 unlocks pro goals | Yes: THUG1's goals with unlocked_by_another / pro_goal (AddGoal_Null's null goals, goal_utilities.qb :2406; pro goals) would stay hidden and unstartable; the goal list (gamemenu.qb :6043) would show them locked | Ignore goal locks in the career (THUG1's rule: never locked once loaded), THUG2's modes unchanged - T1STORY |
| F3 | Chapter / stage commands | Real: Get / SetCurrentChapterAndStage 0x004EEE20 / 0x004EEE80 (clamped to CHAPTER_GOALS' size), SetGoalChaptersAndStages 0x004EC490, AdvanceStage 0x004EEDD0 -> 0x004EC590 (counts the stage's won goals - live goals' has_won, other levels' saved hasBeaten - against CHAPTER_NUM_GOALS_TO_COMPLETE, `force` skips it; stage + 1, or chapter + 1 / stage 0 past the last; then every goal uninitialised 0x004EB440 and F1's initialise 0x004EB530), RunLastStageScript 0x004EC7D0 (CHAPTER_COMPLETION_SCRIPTS [c][s-1], the previous chapter's last at s 0), RestartStage 0x004EFBE0 (the active goal: deactivated, kill scripts, GoalManager_ResetGoalTrigger, re-initialised), GetActiveGoalId 0x004F1200. CanRestartStage 0x004EED90 is a stub in THUG1 too | Stubs: 0x0055B260-0x0055B2C0 / 0x0055B580 (goal_manager_cfuncs3.cpp:415-445, 526), Get/SetCurrentChapterAndStage command_true, GetActiveGoalId command_false | Yes: the story can't move | T1STORY's PortedCareer_* commands (2.3) do exactly THUG1's; CanRestartStage stays false as in THUG1 |
| F4 | Score at a goal's start | Activation 0x004EA600 resets **every player's score** unless the goal is a `minigame` (no flag needed) | activate 0x00557360 (goal_life.cpp:268) resets it only with `reset_score` - which THUG1's scripts never pass | Yes: a THUG1 score / combo goal would start with the free-skate score already counted | Reset the score at every non-minigame goal's start in the career (engine, scoped) - T1GOALS |
| F5 | Goal types (AddGoal 0x004EF3A0 by flags) | competition, net, race, **minigame** (0x464 bytes, its own class), **betting_guy**, tetris, Horse, findGaps, Film, **create_a_trick** (CCatGoal), else the base | competition, net, race, tetris, Horse, findGaps, Film, TrickObjects, SkateTheLine, TimedScoreRun, TrickBeat (goal_manager_goals.cpp make_goal); minigame only as round T4MINI's THPS4 class | Yes: THUG1's minigames, bet guy and create-a-trick goals have no THUG2 class | T1CASH: THUG1's minigame / betting-guy classes (their own vtable slots 1, 2, 5-9, 11, 15, 22 differ from the base), not THPS4's; T1GOALS: create_a_trick |
| F6 | Registration in free skate | AddGoal 0x004EF3A0: in single-player free skate a goal is refused unless it is a `minigame` (minigames run in free skate); create-goals mode needs edited_goal | enrol_objective 0x0055BA10 refuses every goal in single-player free skate | Free skate only (not the career) | Nothing for the career; recorded for the free-skate port (a question: THUG1's minigames in free skate) |
| F7 | A won goal's reward | Win 0x004EA990 -> rewards 0x004E9580: one goal point to both counts (0x004EB010, unless edited_goal; runs GoalManager_ShowGoalPoints), reward_trickslot, goal_rewards, reward_stat, reward_cash -> rewards' `cash`; no reward points, no chapter check | get_win 0x005576D0 (goal_life.cpp:350): in THUG2's career RewardPoints -> deposit_money + CheckChapterAdvancementStatus, classic's counter; the framework's ported path (ported_career::goal_won) replaces both | Yes: points / cash | per_goal 1 (careers/thug1.json already); THUG2's story path never runs (the career's mode isn't is_career) - as built |
| F8 | Hard-coded goal | mark_won 0x004E8CA0: when HI_Goal_Counter3 is won (not in a net game) it runs `HI_Goal_Counter3_Deactivate` | none | Yes (Hawaii) | Run it in the career (engine, by THUG1's own rule: that goal id) - T1GOALS |
| F9 | Lose | lose 0x004E82F0: timesLost + 1, `fail` script, deactivate (1, 1) | lose 0x00554C70 (goal_run.cpp:159): no count | Only through the save / GetNumberOfTimesGoalStarted (THUG1-only CFunction, 0x004EE770) | Keep the counts - T1SAVE |
| F10 | A goal's save block | 0x004E7D10 / 0x004E7BB0: levelNum, isLocked (always 0), hasSeen, hasBeaten, win_record, timesLost, timesWon, timesStarted, team_pro | 0x00554770 / 0x00554610 (objective.cpp:432 / 385): levelNum, isLocked (real), hasSeen, hasBeaten, win_record, goal_flags (save_goal_flags), career / classic tag | Through the save | The career file keeps THUG1's fields - T1SAVE |
| F11 | Goal manager state | +0x24 / +0x28 goal points, +0x2C / +0x30 cash (left / total), +0x34 goals won, +0x38 pro, +0x39 can start, +0x3C / +0x40 chapter / stage, +0x44 sponsor, +0x48 team, +0x4C level structure name; ResetCareer 0x004EEB20 clears all (no parameter) | no cash (the framework's PortedCareer_* cash), no chapter / stage; ResetCareer 0x0055B0B0 takes a flag (reset_goal_data) | Yes: cash, story | The career file holds THUG1's state (T1STORY / T1CASH); ResetCareer in THUG1's form for the career |
| F12 | Cash commands | AddCash 0x004ED500 -> 0x004EBAB0: both counts + amount, GoalManager_ShowGoalPoints only when no goal is active; SpendCash 0x004ED540 succeeds when amount <= cash (0 too); GetCash `total` | none (PortedCareer_AddCash shows cash always; PortedCareer_SpendCash refuses amount <= 0 - ported_career.cpp:2865) | Small: when the cash display appears; a $0 purchase | T1CASH: THUG1's rules on the framework's commands (no display during a goal, $0 spend true) |
| F13 | Scripts THUG2's C++ launches by name | THUG1's: GoalManager_ShowGoalPoints (THUG1's also shows the cash sprite and amount), GoalManager_ResetGoalTrigger (SkaterInRadius, RunScriptOnObject goal_set_trigger_exceptions), ready_skater_for_early_end_current_goal | THUG2's of those names (goal_manager_cfuncs2.cpp:185, goal_manager_update.cpp:138, goal_manager_goals.cpp:181; goal_utilities.qb): no cash on the points display, ObjectInRadius + goal_trigger_wait_and_set_exceptions, returns early in classic. Only 11 names go through ported_career::hook_script (the script_prefix) today | Yes: the cash display; trigger exceptions | Route those launches through hook_script (thug1_ ones exist in the career) - T1GOALS (engine, the mechanism the framework has) |
| F14 | Deactivate | 0x004EA840: goal flags always reset | disengage 0x00557560 (goal_life.cpp:312): kept with save_goal_flags | No for THUG1's data (it never passes save_goal_flags) | Nothing |
| F15 | Activate / Win / Init / timers / records / expiry | 0x004EA600 / 0x004EA990 / 0x004EA530 (difficulty_level_params merged at init) / 0x004E8460 (timer, beeps, require_combo) / 0x004E8600 / 0x004E8350 | 0x00557360 / 0x005576D0 / 0x00557270 / tick_frame / expire / has_run_out (same steps; THUG2 adds dont_deactivate_upon_expiration and the active-goals list) | No (apart from F4 / F7) | Nothing |
| F16 | Difficulty, sponsor, team, IsPro | Get/SetDifficultyLevel 0x004EED20 / 0x004EECD0 (per game mode, 0 / 1 / 2, default 1; -1 reads as 1 - TOO EASY is script-side only), sponsor +0x44, team structure, IsPro = the pro byte | the same (goal_manager_cfuncs3.cpp:381-410, 464-506; IsPro all_unlocked_) | No | Use them as they are, the career's own values in its file (2.1) |

Not compared line by line (each a later round's own check, named in its row of section 4): the goal classes'
overrides (competition, race, Horse, tetris, findGaps, Film, net - 0x004E2A70-0x00502600, the slots listed by
vt.json: compared by size only, most are small), the goal peds and arrows (THUG1 has no virtual goal-ped class in its
RTTI; its ped logic is scripts + CGoalPed-free C++ - T1PEDS reads it), the pause / goal menus and the HUD / panel
messages (scripts: the career brings THUG1's own - gamemenu.qb's goal list, panel_message_* - renamed; THUG1-only
goal_utilities scripts: goal_check_chapter_flags*, goal_got_cash, goal_restart_stage, goal_turn_pro,
panel_message_new_goal ...; THUG2-only: goal_points_animation, goal_passive_start, the panel queue).

## 4. Rounds after this one
Each narrow; a fresh agent per round, briefed from this record. (P) = can run in parallel with the others marked (P)
once its inputs exist.
1. **T1STORY** (Opus, default effort - engine): the story state and commands of 2.3 exactly as section 3's F3
   (0x004EC490 / 0x004EC590 / 0x004EC7D0 / 0x004EFBE0 / 0x004F1200), F1 (goals offered by chapter / stage - 0x004EB530 -
   in the career only), F2 (no goal locks in the career), F11 / F16 (THUG1's manager state and ResetCareer in the career
   file), the career file's story fields, the difficulty
   (menu + its own level + TOO EASY's flag), make_menu_level's story menus in the new front end (RESUME CAREER /
   NEW CAREER -> difficulty -> CAS; the chapter menu with every piece of chapter_menu.qb's information in our style;
   the chapter title card), the converter's command table extended. Needs: this round. One load check.
2. **T1GOALS** (Opus): the goal audit (as THPS4's goal_audit.ts / goal_expected.json): every one of the 207 AddGoal_*
   registered, its nodes, peds, objects, models and camera animations there (survey P1: the missing goal models -
   FL 64, RU 35, NJ 22, SD 24, HI 16 - and the 25 G_*.ska goal cameras), the colliding scripts' callers checked, the
   left-out statements of the career translation driven to 0 or listed; section 3's F4 (score reset at every non-minigame
   goal's start), F8 (HI_Goal_Counter3_Deactivate), F13 (the C++'s script launches through hook_script), F5's
   create_a_trick, and the goal classes' overrides section 3 compared by size only. Needs: this round (F1 / F2 from
   T1STORY to see the goals offered). (P)
3. **T1CUT** (Opus - format work): the `.cut` converter (skins, models, animations, skeletons, the parameter structure;
   THUG2's cutscene_package.cpp is the reader), PlayCutscene kept in the career, the cutscene replay menu. Needs: this
   round. (P)
4. **T1CASH** (Sonnet medium after Opus reads THUG.exe's cash source - or one Opus round): cash (where THUG1 earns it),
   the boardshop deck purchase, the bet guy and the 9 minigames as THUG1's own classes (section 3 F5: CMinigame /
   CBettingGuy, not THPS4's minigame class), F12's cash rules, the sponsor / team
   pick (chapters 9 / 24) with its (empty) movies. Needs: T1STORY's commands.
5. **T1AUDIO** (Sonnet medium): THUG1's voice / story streams (pcm.wad by reference) and its 166 music tracks as the
   career's soundtrack (`music`), the skater voice rule. (P)
6. **T1SKATER** (Opus - physics / engine, after CAREERAUDIT's order): THUG1's trick set, moves (no spine transfer /
   acid drop / ... where THUG1 lacked them), special trick slots, physics.qb + engine differences, stats, its CAS (parts,
   models, animations, screens), skater scripts, HUD, TOO EASY's physics. Needs a game run before install
   (career-physics-no-blind-changes). (P)
7. **T1PEDS** (Sonnet medium after an Opus read of THUG1's goal-ped code - section 3 didn't compare it): the goal peds / pros as THUG1's own people (thug1_peds.ts already converts profiles),
   drivable cars following the career's goals, LEVEL_PEDS_HIDE. (P, after T1GOALS)
8. **T1SAVE** (Sonnet medium): the goals' save fields as THUG1's (section 3 F9 / F10: timesLost / timesWon /
   timesStarted, team_pro, isLocked 0), IMPORT THUG1 SAVE (save_import as THPS3 / THPS4: THUG1's save format read), cas_files.
   Needs T1STORY.
9. Play-through fixes, chapter by chapter, from the user's reports.

## 5. This round (B): what was built
NOT run in the game yet.

**Converter** (thug2-thug1-level-converter, clone C:\Dev\scratch-t1\t1, branch `thug1career`: accc6dc, 54f0b50; core
and compat unchanged):
- `thug1_levels/thug1_career.ts` (new) + `thug1_career.test.ts` (7 tests). `thug1_levels.ts convert` writes, with a
  career (default; `--no-career` leaves it out):
  - `careers/thug1.json`: format 1, id `thug1`, title "THUG1 STORY", flow `story`, script_prefix `thug1_`, points
    goal_points 1/goal, `story` (27 chapters from chapter_info.qb: title, description, level, level_title, num, open
    from CHAPTER_STATUS, stages with needed / tod / completion_script / goals {text, goal, final, extra}; level_chapter;
    total_goals; tables by career name), 12 levels, left_out (24 entries, each with its round).
  - Levels: the 8 the story names (CHAPTER_LEVELS) in its order - nj (chapter 0, open), ny 3, fl 6, sd 10, hi 13,
    vc 16, sj 17, ru 19 - unlock `{kind: "story", chapter, open}`; then the level select's other levels (gamemenu.qb
    level_select_menu_level_info, not DEVKIT_ONLY) - hh (Hotter Than Hell, LEVEL_UNLOCKED_SE: set at the story's end,
    HI_Endgame_show_messages_spawned), sc2, vn, hn (goal_oldskool.qb's flags) - unlock `{kind: "story", flag, open:
    false}`. Titles as THUG1's level select named them (Tampa, not Levels.qb's "Florida"). 203 goals (nj 41, ny 27,
    fl 25, sd 34, hi 21, vc 24, sj 9, ru 22; hh / sc2 / vn / hn: their <LV>_Goals add none outside net games - as THUG1).
  - Per career level `levels\<l>\<l>_career.qb`: THUG1's goal-system files' scripts and globals (CAREER_FILE:
    goal_*, chapter_info, chapter_menu, game_progress_menu, select_sponsor, mapguy, cutscene*, minigame_*) under
    `thug1_` (1832 names), `<LV>_Goals` as `<l>_career_goals` and every script it reaches, translated by the converter's
    Thug1Translator (career audit part); `<l>_career_nodes` (THUG1 nodes the free-skate level hasn't: 0 - every goal
    node is already in the free-skate level; NJ's one candidate is a moving object without a sector, left out and
    reported). Global flags and cash -> PortedCareer_GetFlag / SetFlag / UnSetFlag / AddCash / GetCash / SpendCash;
    `GameModeEquals is_career` -> is_ported_career. THUG1's 15 story commands (GoalManager_AdvanceStage,
    GetCurrentChapterAndStage...) kept by name and counted in left_out for T1STORY (they run THUG2's hollow ones).
  - D-144: with a profile, the career levels are converted again with `--compat none` (only those 12, and under the
    profile's level names - `--career-level-names`: hh for SE, the folder and Load_ script being the level's identity)
    and the difference made the career layer: 1515 nodes given their source form, 1 added, 69 left bare, 759 scripts;
    `_career.col.xbx` for hh, hn, ny, ru, sc2, sd, vc.
  - Not done here (deferred, in left_out / rounds): the goal models and goal camera animations (survey P1) -> T1GOALS;
    gameflow.qb was not taken into CAREER_FILE (section 2.2 listed it; THUG2's own gameflow runs the career - T1STORY
    decides); THUG1's level flags (SetFlag / UnsetFlag / GetFlag, 16 statements) -> T1STORY; cutscenes -> T1CUT;
    the left-out statements of the translation (die, script_change_tod, vehicle members...) -> T1GOALS.
- **Open: NJ and VC's scene files differ between the profile's conversion and the source's** (nj.scn.xbx 1080 bytes,
  vc.scn.xbx 23 KB): D-144 splits nodes, scripts and collision but not a scene - the career shows the profile's NJ / VC
  geometry. (Question to the user, in the report.)

**Core** (thug2-level-converter-core, clone C:\Dev\scratch-t1\core, branch `thug1career`: 3b18462, + test): the
IsAlive / ObjectExists guard round a member call put its line end and endif at the statement's first index, so an
argument random's closing jumps (to the statement's line end) landed past the endif - the branches never joined.
Found by the TS translation (tools/qbjs/unpack_game.ts refused nj_career.qb: NJ_Goal_Collect5_GotDeck's
`<part>:Obj_Hover Amp=random(...) Freq=random(...)`, QB offset 0x1a1d5 "random value jump does not target join
boundary"). Now the statement's own jumps land on the guarded line end; a jump from outside still lands past the endif.
THUG1's free-skate output is unchanged by it (`--no-career` before / after: identical); the other converters were not
reconverted (only THUG1's form, a bare object context, guards a node object - but the run-time-object guard,
ObjectExists, is everyone's: the lead's reconversion at the pin move shows any change). The core clone has no
node_modules: checked with the t1 clone's tsc / biome (typecheck, lint, 311 tests green); the fix was tried through a
copy built into t1's installed core (C:\Dev\scratch-t1\t1\node_modules\thug2-level-converter-core - patched in place,
not a link: reinstall it at the pin move). No version bumps or pins moved.

**Pipeline** (tools/pipeline, branch `worktree-agent-a544d3ef78221f8c9`: ecc710cc, d6524b0a): ported_careers.ts accepts
flow `story` (needs `story`) and the story unlock (chapter or flag, open); unlockText: open -> `unlock=start`, else
`unlock=story` (closed until its `ported_career_open_<level>` flag - the story engine, T1STORY, sets it). Test added.

**Checks**: converter typecheck / lint / test green (56 tests); pipeline ported_careers tests 53/53; worktree
typecheck + lint green; worktree `npm test` 1013 of 1014 - the one failure is deps.test.ts "one copy of each
repository", caused by the npm link to the clone (its own node_modules), not by the change. Full convert into
C:\Games\THUG2-1 (16 levels, rc 0) and `--no-career` into a scratch folder: every one of the 1992 files both write is
byte-identical (free skate and net games unchanged); the career adds only careers/thug1.json and the 12 `_career.qb`
+ 7 `_career.col.xbx`. make_menu_level --game C:\Games\THUG2-1: "Ported careers: thps4 (9 levels), thug1 (12 levels),
thps3 (9 levels)". The workspace was unpacked (ts_scripts): restored, converted, make_menu_level, unpacked again -
the unpack translates every .qb to TS: all 12 `_career.qb` translate (0 errors, after the core fix).
No game run (the TS translation is the load check of the files' form; that the career starts and its goals register
is for T1STORY's load check). One slip: a `npx biome` in the core clone (no node_modules) fetched an unrelated npm
package named "biome" from the registry - a network access the round forbids; nothing was sent but the download
request, nothing installed into a repo.
