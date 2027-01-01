#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "engine/script/param_struct.h"
#include "game/skate/career_import.h"

namespace script {
class Array;
class Context;
} // namespace script

// NOT ORIGINAL - the ported careers (round CAREER4): another game's career mode (THPS4's, THPS3's...) played in its
// converted levels, as its own career beside THUG2's story and classic modes. The careers themselves are data - the
// converters' careers/<id>.json, made into the overlay's `ported_careers` global, the game mode `portedcareer`
// (is_ported_career), each level's `ported_career_goals` script and the front end's menus by make_menu_level
// (thug2-content-pipeline). This is the one engine state they need: which career is being played, and its progress
// kept apart from THUG2's.
//
// A career's progress is what the goal manager keeps between levels (each goal's saved state - goal_data; the goal
// points both counts; the goals beaten; the pro flag) and the career's own flags (its level unlocks). While a career is
// active THUG2's are put aside, and put back when it ends; the career's are its own file,
// Save\thug2-decomp-careers\<id>.sav (a script structure, struct_buffer's format, with a version). Nothing of a ported
// career goes into THUG2's saves, nothing of THUG2's into the career's.
//
// The script commands (all return true unless they're a condition):
//   PortedCareer_LoadTexture "<name>" / PortedCareer_UnloadTexture "<name>" - (round GOALTRICKS 2) the career's screen
//                                      picture of that name (images\<the entry's `pictures`>\<name>: the source game's
//                                      own, which its screens name - THPS4's AddTextureToVram / RemoveTextureFromVram)
//                                      loaded unless a texture of the name is / unloaded if this loaded it.
//   PortedCareer_Begin career=<id>   - the career started: any other ended first, THUG2's progress put aside, the
//                                      career's loaded from its file (none: a new career).
//   PortedCareer_End                 - the career saved and ended, THUG2's progress back.
//   PortedCareer_Save                - the goals' states taken from the level's goals (as GoalManager_LevelUnload)
//                                      and the file written.
//   PortedCareer_Active [career=<id>]- condition: a career (that one) is active.
//   PortedCareer_SetFlag flag=<name> / PortedCareer_UnSetFlag flag=<name> - the career's flag set / cleared (saved).
//   PortedCareer_GetFlag flag=<name> - condition: the career's flag is set.
//     NOT ORIGINAL (round T3TUT2) - with career=<id> (these three and the level-flag ones) that career's flags while
//     it isn't the active one: its game's levels in free skate change and read their game's career, as their game did
//     (THPS3's flags were its skater's career's in every mode). A change is held and written into its file when the
//     level ends (a career with no file yet begins with the ones set); a read is the change held, else its file's.
//   PortedCareer_Reset career=<id>   - that career's file removed (a new career; if it is the active one, its
//                                      progress cleared too).
//   PortedCareer_HasSave career=<id> - condition: that career has a file (progress to resume - its menu offers
//                                      RESUME CAREER / NEW CAREER, round CAREERRESET).
//   PortedCareer_ResetLevelGoals     - (round CAREERRESET) the level's goals dropped and their saved states with them,
//                                      the file written: the level's next load (the caller reloads it) plays them as on
//                                      a first visit. Their rewards stay given (the reward record). False without a
//                                      career.
//   PortedCareer_GoalEverWon name=<goal> - condition: the goal is beaten now or was rewarded before (ever_won): the
//                                      career's progress, its level list and its levels' unlock rules count these.
//   PortedCareer_AddCash <amount>    - (round C4CASH) the career's money raised by the amount and saved; the overlay's
//                                      ported_career_show_cash then redraws the HUD's cash. THPS4's cash: its goals'
//                                      rewards (a goal's reward_cash, given with the goal's other rewards - once, the
//                                      reward record's gate) and its cash icons. False without a career.
//   PortedCareer_GetCash             - the career's money into the script's `cash` (true with a career that has money:
//                                      its entry's goal_cash).
//   PortedCareer_AddNodes nodes=<global> - the career's own nodes of the level (the global array the career's .qb
//                                      defines - load_level, before ParseNodeArray) appended to the level's node array:
//                                      copied, hashed, Position made pos (z negated, as add_node_array), the prefixes
//                                      made from their names (the career's .qb loaded with LoadQB ... KeepNames right
//                                      before: its names' table, freed here), the paths numbered. Their Links are
//                                      node names. False (nothing added) unless a career is active.
// The career's reward record (round CAREERRESET, career_rewards.h): a goal's rewards are given once per career - its
// first win. A goal reset (PortedCareer_ResetLevelGoals) and won again gets its success, not its rewards: the goal's
// win (Objective::get_win, ContestObjective::get_win) gives its reward_params only while reward_given is false, and
// the goals beaten count (GoalManager::complete_objective) counts a goal once. The file keeps the record (version 3);
// an older file's beaten goals count as rewarded.
// (rounds C4SPINE, GOALFLOW, CAREERMOVES) A career whose source game lacked one of THUG2's moves (walking, the
// wallplants - the sticker slap -, acid drops, spine transfers, the freak out...) plays without it: career_moves.h
// (move_allowed at an engine start point; flag_forced for THUG2's own off switches, FLAG_EXPERT_MODE_NO_WALKING...).
// The engine calls goal_won when a goal is won in the portedcareer game mode (Objective::win's reward, where
// career mode gives story cash and classic mode its counter) and ends the career when the game mode changes to any
// other (MatchRules::apply_match_style): one path for every way out of it (the main menu, a network game...).
namespace ported_career {

// The career being played (its id's checksum), 0: none.
[[nodiscard]] uint32_t active_career();
// (round CAREERPROFILE) A career's skater profile is its own (game/skate/career_profile.h: every skater's looks and info -
// trick bindings, specials, the profile's stats -, the skater chosen, the custom graphic's layers): THUG2's is put aside
// when the career begins and the career's made the live one - its file's (`profile`), or a new one: the game's new
// skaters with the career's defaults (its entry's skater_profile - the skater chosen, the source game's key bindings);
// a file from before keeps its stats and bindings - for its whole life; it is written into the career's file with its
// progress (every goal won, flag, run's end, its end, the game's quit) and THUG2's put back when it ends (every way: a
// game mode change, PortedCareer_End, a THUG2 save loaded, PortedCareer_Begin of another). Edit Skater / Edit Tricks
// inside a career change the career's; THUG2's saves written meanwhile hold THUG2's (Thug2ProfileInPlace). (round
// CAREERMOVES) Its trick set - the source game's tricks, Edit Tricks' ConfigurableTricks among them - is in use while it
// runs (career_moves.h).
//
// While one lives, THUG2's skater profile is in place - a THUG2 save written while a career runs (its pros, custom
// skater, skater chosen and graphic: save_contents' kSaveOptionsAndPros) holds THUG2's own -, the career's put back
// after. Nothing without an active career.
class Thug2ProfileInPlace {
public:
    Thug2ProfileInPlace();
    ~Thug2ProfileInPlace();
    Thug2ProfileInPlace(const Thug2ProfileInPlace&) = delete;
    Thug2ProfileInPlace& operator=(const Thug2ProfileInPlace&) = delete;
    Thug2ProfileInPlace(Thug2ProfileInPlace&&) = delete;
    Thug2ProfileInPlace& operator=(Thug2ProfileInPlace&&) = delete;

private:
    script::StructPtr career_; // (the career's profile while THUG2's is in place; null: no career)
};
// A THUG2 save's options and skaters are about to be loaded: an active career ends first (saved, THUG2's progress and
// profile back), so the load replaces THUG2's.
void thug2_save_loading();
// The game is quitting: an active career's file written (its progress and skater profile as they are now).
void game_quitting();
// (round T3CHEATS4) Whether career `career`'s flag `flag` (both checksums) is set - for its current skater (the one it
// was last played with), or with `any_skater` for any of its skaters (a career keeping flags per skater). The live
// state when it is the active career, else its file's; false without either. (The level select's source-game locks:
// THPS3's levelmenu.qb add_level_menu_item - a level open once its unlock flag is set for any pro.)
[[nodiscard]] bool saved_flag(uint32_t career, uint32_t flag, bool any_skater);
// (round TWIN6) Whether career `career` is being played in its career mode (begun, not the skater layer alone).
[[nodiscard]] bool in_career_mode_of(uint32_t career);
// (round TWIN6) Career `career`'s entry in the overlay's ported_careers global, null when it has none.
[[nodiscard]] script::Struct* entry_of(uint32_t career);
// (round TWIN6) Career `career`'s file's story (chapter, stage, status - ported_career_story.h) copied into `out`;
// false when it has no file or the file no story.
[[nodiscard]] bool saved_story(uint32_t career, script::Struct* out);
// (round T1STORY) The active career's flag `flag` set, unsaved (the next write of its file keeps it) - the story's
// levels opened as it reaches them (ported_career_story.h).
void open_flag(uint32_t flag);
// (round TWIN6) The active career's flag `flag` (a name of its game's - the bit's name taken: bit_flag) set or cleared,
// unlogged and unwritten (the twin session copies THUG1's profile flags at each epoch's start - devtools/twin.cpp).
void put_flag(uint32_t flag, bool on);
// The active career's entry in the overlay's ported_careers global (make_menu_level), null without a career or one.
[[nodiscard]] script::Struct* active_entry();
// (round T1GAP5) Whether the active career's game showed the HUD clock of every goal with a time limit (its entry's
// goal_clock=time_limit - THUG1's engine; THUG2's shows only goals with show_goal_timer). False without a career.
[[nodiscard]] bool goal_clock_shows_time_limit();
// (round CAREERUI2) The career whose screens are up - one career, one look on every one of its screens (the front end's
// skin, its fonts and sounds - the entry's `skin`, `skin_fonts`, `menu_sounds`): the active career's entry, else the
// career whose own menu the front end shows before it is begun (its NEW / IMPORT / RESUME CAREER menu and its dialogs:
// PortedCareer_ShowMenu career=<id>; PortedCareer_ShowMenu without one, PortedCareer_End - THUG2's main menu and CAREER
// menu end any career - and PortedCareer_Begin, which makes it the active one, end it).
// Null: none - THUG2's own screens. shown_career: that career's id (0: none) - round EDMAKE4: the entries live in
// Levels.qb, which an import / New Level reads again while a level is up: keep the id across frames (entry_of on
// use), never the entry.
[[nodiscard]] script::Struct* shown_entry();
[[nodiscard]] uint32_t shown_career();
bool cfunc_show_menu(script::Struct* params, script::Context context); // PortedCareer_ShowMenu
// (round SKATERUI) The stats the skater has now, as stat_names' entries ({name= string= [short_string=]}): the active
// career's own (its entry's stat_names: THPS3's nine, THPS4's ten) while they are the skater's - not under its THUG2
// Physics rule -, else THUG2's stat_names. Every screen that lists the skater's stats reads this one list (the stats
// screen's rows - PortedCareer_StatNames -, the skater select's panel). Null: no stat_names at all.
[[nodiscard]] script::Array* stat_names();
// (round C4RACE) The script the engine starts for a goal event it names itself - `name`, its checksum `original`
// (THUG2's script, run by every game mode): in a career whose entry has a `script_prefix` (the converter's rename of the
// source game's goal scripts: THPS4's "thps4_") the career's own version of it, when it has one. THPS4's goals' race
// waypoints, horse spots, ped arrows... are its scripts, not THUG2's of the same name (or, for the horse and tour spots,
// none at all).
[[nodiscard]] uint32_t hook_script(const char* name, uint32_t original);
// NOT ORIGINAL (round THPS4DRIFT) - the active career's `script_prefix` ("": no career, or one without), which the
// source game's data has in front of its names too (goals/goal_ped.cpp's animation lists).
[[nodiscard]] const char* source_name_prefix();
// NOT ORIGINAL (round TWINTH22) - hook_script the other way round: the source game's name of `script` when the active
// career's entry has a `script_prefix` and the script's name is that prefix + a name (thps4_GenericProWaiting ->
// GenericProWaiting, the converter's rename), else 0 (no career, no prefix, a name not known or not prefixed). For the
// twin's keyed random streams (devtools/twin.cpp source_name_of), which name a consumer as the source game does.
[[nodiscard]] uint32_t unprefixed_source_name(uint32_t script);
// THUG2's goals' saved states (its saves' GoalManagerParams): the goal manager's, or while a career is active the ones
// put aside.
[[nodiscard]] script::Struct* thug2_goal_data();
// (round C3STATS) A career with stats of its own (its ported_careers entry's `stats`: the source game's starting
// stats and stat points) puts them on the skater while it runs - in the career's info, RiderStoryProgress' CareerInfo,
// where classic rules read the skater's stats and spend the stat points (GetStatValue, AwardStatPoint, Rider::
// set_stats_from_profile) - and keeps them in its file; THUG2's are put aside and back. THUG2's save writes the career
// info through this: a copy holding THUG2's own stats while such a career is active, else null (the info itself).
[[nodiscard]] script::StructPtr thug2_career_info(script::Struct* info);
// (round C4GOALS) Where the skater's stats are kept: true when they are the career's (RiderStoryProgress' CareerInfo -
// classic rules, every is_classic mode; or a ported career with stats of its own on any rules: THPS4's career, career
// rules, owns its stats as THPS3's on classic rules does), false when they are the skater profile's. The one test of the
// stats' home - GetStatValue, AwardStatPoint, Rider::set_stats_from_profile, and the scripts' StatsInCareer (the
// stats screen: classic's, which raises a stat for a point).
[[nodiscard]] bool stats_in_career();
// (round CAREERSHOP2) Whether `load` (a level's load script) is a career's front-end level - an entry's front_end (THPS4's
// skate shop, where its menus run): a front end, not a level played (the new front end's Continue keeps the last level
// played - new_frontend_data.cpp note_level_loaded).
[[nodiscard]] bool is_front_end_level(uint32_t load);
// (round T1BEDROOM) Whether `load` is a level of the active career that its game made a front end - its level entry's
// frontend_level=1, from the source's level structure (THUG1's CAS room: its create options and Create-a-Skater run
// there, the room's own skater posed for them by the career's scripts). Only while that career runs: the same level in
// free skate is a level played. False without a career.
[[nodiscard]] bool is_career_front_end(uint32_t load);
// (round GOALFLOW) While another goal of a ported career runs (is operative), goal `goal` isn't offered: its giver
// keeps standing in the world, but GoalManager_CanStartGoal name=<goal> - the career's offer check (THPS4's
// goal_got_trigger) - is false and the 3D models floating over its giver (its arrow) are hidden. Both come back when
// the running goal ends. THPS4 kept offering every goal; a deliberate difference (docs/careers/differences.md).
// False without a career, for the running goal itself, and with no goal running.
[[nodiscard]] bool goal_offer_held(uint32_t goal);
// (round CAREERPHYSICS) The stat (its name's checksum) at stat index `index` (0-9: physics.qb's STATS_*) while the
// career's stats are the skater's: a career with its own (its entry's stat_names - THPS3's nine: air hangtime ollie
// speed spin - switch rail_balance lip_balance manual_balance; THPS4's ten, flip_speed at 5) gives its own, 0 for an
// index it has no stat at; otherwise THUG2's (air run ollie speed spin flip_speed switch rail_balance lip_balance
// manual_balance).
[[nodiscard]] uint32_t stat_at(int index);
// The active career gave goal `goal_id`'s rewards before (false without a career).
[[nodiscard]] bool reward_given(uint32_t goal_id);
// The goal counts as won in the active career's progress: beaten now, or rewarded before (false without a career).
[[nodiscard]] bool ever_won(uint32_t goal_id);
// A goal of the active career won (not again in the same visit: the game's first win of it; `place` a competition's
// place, else 0): recorded - on its first win in the career the overlay's ported_career_goal_won script run with
// goal_id / reward_points / career (its points, the levels it opens), later only a better medal kept -, then the
// career saved.
void goal_won(uint32_t goal_id, int reward_points, int place = 0);
// (round C4REPLAY) A goal already beaten won again: nothing is given (logged), it stays beaten.
void goal_won_again(uint32_t goal_id);
// (round T3CHEATS) A goal set won by the career's game's own career write (THPS3's SetGoal - its cheats): beaten, its
// rewards counted given (none run), a competition's better medal kept, counted once; saved. Nothing without a career.
void goal_set_won(uint32_t goal_id, int medal);

// (round REACH-T3GOALS, port decision D-146) THPS3's career goal commands, as its goal scripts (goal_scripts.qb,
// translated into the career's .qb by the converter) call them - over the career's own records:
//   PortedCareer_SetGoalWon name=<goal>     THPS3's SetGoal goal=GOAL_<x> (0x004BAF60): the level's goal set won
//                                           (goal_set_won), no success run - THPS3's Got_ scripts show their own.
//   PortedCareer_JustGotGoal name=<goal>    THPS3's JustGotGoal (0x004BB030): won since the level's goals and flags were
//                                           last noted - (round T3CEND2) THPS3's CareerStartLevel (the load script) and
//                                           RestartLevel (every run's start) both note them, 0x004BAEF0: level_restarted.
//   PortedCareer_JustGotFlag flag=<f> / PortedCareer_JustGotLevelFlag flag=<n>: THPS3's JustGotFlag (0x004BB330) - set
//                                           now and not when last noted (a career flag by name / a level flag by number).
//   PortedCareer_SetScoreGoal score=<n> GoalScript=<script> name=<goal> / PortedCareer_ClearScoreGoals: THPS3's
//                                           SetScoreGoal (0x00421630: a slot per goal number - score, script, goal) and
//                                           ClearScoreGoals (0x004215C0: every slot's score 0). THPS3 tests them each
//                                           time the run's total score changes (0x004360E4 -> 0x0049A420, career mode
//                                           only): a slot whose score the change reached (old < score <= new) and whose
//                                           goal isn't got sets the goal (SetGoal) and spawns its script.
// level_launched: a level loaded (Skate::enter_stage, after its load script - THPS3's CareerStartLevel 0x004205E0 ->
// 0x004BAEF0) - the flags noted (level_restarted), the score goals cleared. tick_score_goals: once a frame (the skate
// module's logic task).
void level_launched();
// (round T3CEND) level_restarted: the level restarted for a run (Skate::restart_level - THPS3's RestartLevel 0x00422400
// -> 0x00438C60 -> 0x004BAEF0, which GameFlow_Startup runs at every load and retry). (round T3CEND2) THPS3's one note:
// the career's flags noted and the goals won since forgotten - what every JustGotFlag / JustGotGoal compares with.
void level_restarted();
void tick_score_goals();
bool cfunc_set_goal_won(script::Struct* params, script::Context context);
bool cfunc_just_got_goal(script::Struct* params, script::Context context);
bool cfunc_just_got_flag(script::Struct* params, script::Context context);
bool cfunc_just_got_level_flag(script::Struct* params, script::Context context);
bool cfunc_set_score_goal(script::Struct* params, script::Context context);
bool cfunc_clear_score_goals(script::Struct* params, script::Context context);

// (rounds PROGOALS, PERSKATER) A career's goal tiers - its entry's `goal_tiers`, in order: each {flag=<goal flag>
// title="..." spendable=0|1 open_flag=<career flag> [skater_param=<goal parameter> skater_names=<global struct>]}
// (THPS4's: pro_specific_challenge - its pro challenges -, then pro_goal - its Master goals). A goal is of the first tier
// whose flag its registration carries, else of the main tier (0). A goal of a later tier starts locked (Objective's
// constructor - THPS4's goal constructor 0x004E5C10 locked pro_goal and pro_specific_challenge goals) and is unlocked
// when it was won before, or when its tier is open - the career's flag open_flag set (PortedCareer_OpenGoalTier: THPS4's
// GoalManager_UnlockProSpecificChallenges at 90 goal points, GoalManager_TurnPro after the skater's pro challenge after
// that, its goal_give_rewards' own steps, translated) - and, for a tier with skater_param, the goal is the skater chosen's
// own (THPS4's pro challenges: each pro's own only, 0x004F1E70 / 0x004EBD40).
// goal_tier: the tier of a goal by its parameters (0 without an active career or its tiers).
[[nodiscard]] int goal_tier(script::Struct* goal_params);
// The level's tier goals given their locks as those rules say: `initialize` (a tier just opened) unlocks each as
// Objective::get_unlock does (its trigger made); else (GoalManager_LevelLoad, before the level's goals are initialized -
// THPS4's level load 0x004EBD40 -, or another skater chosen) their locks are taken off, or put back on a goal the rules
// don't open (not one under way).
void open_goal_tiers(bool initialize);
// (round PERSKATER) PortedCareer_OpenGoalTier tier=<n> (the tier and every earlier one opened, saved),
// PortedCareer_GoalTierOpen tier=<n> (condition), PortedCareer_MarkSkaterWon skater=<name> (THPS4's
// GoalManager_MarkProSpecificChallengeBeaten: the skater's own tier goal won, kept in the file's skater_marks).
bool cfunc_open_goal_tier(script::Struct* params, script::Context context);
bool cfunc_goal_tier_open(script::Struct* params, script::Context context);
bool cfunc_view_goals_lists(script::Struct* params, script::Context context); // PortedCareer_ViewGoalsLists (round T4GOALS3)
bool cfunc_mark_skater_won(script::Struct* params, script::Context context);

// (round PERSKATER) Careers kept per skater, as their source games kept them - the career entry's `per_skater`
// {progress=0|1 stats=0|1 points_to_all=0|1 shared_flags=[..] start={<skater>={<stat>=<n> ..} ..}} (the converter's):
//   progress=1: each skater its own career - goals won, goal points, goals beaten, rewards, cash and every flag but
//     shared_flags (THPS3: each skater's Career, its global flags under FIRST_SHARED_GLOBAL_FLAG; those from it on - the
//     secret levels, skaters, cheats, movies - shared, THPS3.exe 0x00420FE0). progress=0: one career for every skater
//     (THPS4: one GoalManagerParams in a save).
//   stats=1: each skater its own stats and stat points, a new one starting from its own (start.<skater>: the source
//     game's roster's), else the career's `stats`; points_to_all=1: a stat point given goes to every skater (THPS4's
//     goal_give_rewards over master_skater_list - stat_points_given).
// The skater is the skater chosen (career_profile::current_skater): another chosen puts the last one's part aside and
// the chosen one's in its place, both kept in the career's file (version 7 - `skater` and `skaters`).
// skater_chosen: SelectCurrentSkater chose a skater - the career follows it.
void skater_chosen();
// (round T3LOAD) A saved skater file loaded onto the skater chosen (game/skate/career_cas_file.h): its own career
// replaced by the file's part - with per-skater progress its goals won (rewards given, goal points per goal), its own
// flags (shared ones kept), no cash; with per-skater stats its stats -, then saved. live_skater_part: the live skater's
// own part for such a file - its goals won (goal -> medal), its own flags set, its stats (the career's own).
void put_loaded_skater(const career_import::SkaterImport& part);
void live_skater_part(std::map<uint32_t, int>* won, script::Struct* flags, script::Struct* stats);
// AwardStatPoint gave the live skater `points`: in a career with points_to_all every other skater gets them too.
void stat_points_given(int points);
// The game mode changed: one without is_ported_career (`ported` false) ends an active career - at once in the front end;
// in a level, with the level (level_cleanup): the career's goals, scripts and skater are the level's until its Cleanup
// drops them, as the original's goals are (round B17FIX).
void game_mode_changed(bool ported);
// Cleanup (0x0059FE50) unloads the level: a career whose game mode was given up while in it ends now, before the level's
// goals are dropped (round B17FIX).
void level_cleanup();
// NOT ORIGINAL (round PHYS6) - the career's skater without its career mode, for the physics replayer
// (devtools/physrec.h): the career `career` begun as PortedCareer_Begin begins it - its stats, moves and trick set,
// skater, physics -, kept through game mode changes (a free skate run of its game plays in THUG2's free skate, the
// career's goals and intros not run: is_ported_career false), and never saved - its file is left as it was. Ended by
// end_skater_layer, another career's begin, or the game's end.
// (round TWIN18) `source_levels`: its game's levels are played in their source form too (plays_source_levels) - the
// THUG1 twin's free skate, paired with the source game's own free skate (devtools/twin.cpp); the physics replayer's
// skater layer keeps the levels' free-skate form.
bool begin_skater_layer(uint32_t career, bool source_levels = false);
void end_skater_layer();
// NOT ORIGINAL (round TWIN18) - whether a ported level plays in its source game's form (port decision D-144: the
// career's own layer - core level_port/career_source.ts): its `_career` collision, scene and model collision files
// (render::GameHooks::ported_career) and its career .qb and career nodes (load_level's dispatch, make_menu_level's
// ported_careers.ts QB_DISPATCH: `PortedCareer_Active source_levels`). True in a ported career's game mode
// (is_ported_career), or while a skater layer begun with source_levels runs; false otherwise. One answer for every
// part of the level, so no part of it is another form's.
[[nodiscard]] bool plays_source_levels();
// (round PHYS20) The physics replayer's career run (devtools/physrec.h): the active career's progress made the
// recording's - every goal unbeaten and unrewarded, its flags and cash cleared, then the recorded goals won (as
// goal_set_won marks them) and the goal points the recorded game had (what decides whether a goal starts: THPS4's
// goal_got_trigger gives no goal already won, College's intro ped runs only at no goal points) - and the career never
// saved from then until it ends: its file is left as it was. False without an active career.
// (round PHYS21) A THPS3 recording gives its career's bit arrays instead (`words`, has_words): mapped by the career's
// save_import as an imported save's are - its goals won with their medals, its flags (stat points, decks, global
// flags) - with the goal points an import gives (per_goal each).
struct ReplayProgress {
    std::vector<uint32_t> won;
    int goal_points = 0;
    int total_goal_points = 0;
    bool has_words = false;
    career_import::CareerWords words;
};
bool put_replay_progress(const ReplayProgress& progress);

// (round CAREERMENU) The active career's progress, as its GAME PROGRESS screen shows it (the new front end's progress
// screen, src/frontend): its title; each of its levels with its title, goals won / listed and whether it is open (its
// flag, or its unlock rule holding now - the overlay's ported_career_level_open, as the career's level list asks);
// the goal points (THPS4's career points - per_goal - buy its levels) and, for a career with stats of its own, the stat
// points left to spend. None without an active career or its ported_careers entry.
// (round CAREERUI) A level's records in the career - what THPS3's level screen showed under the level (its best run's
// score, best combo, the longest combo in tricks, the longest grind / manual / lip trick in hundredths of a second): the
// best of every run ended in the level (PortedCareer_RecordRun at the run's end - what UpdateRecords reads for THUG2's
// own records, kept in the career's file instead of THUG2's records).
struct LevelRecords {
    bool any = false;
    int high_score = 0;
    int best_combo = 0;
    int longest_combo = 0;
    int longest_grind = 0;
    int longest_manual = 0;
    int longest_lip = 0;
};
struct LevelProgress {
    std::string title;
    int goals_won = 0;
    int goals_total = 0;
    bool open = false;
    // (round CAREERLAYOUT) what unlocks it while it is closed: the career points it costs (0: none - goals or other
    // levels decide, as ported_career_price says), or the cash it is bought for (0: not a cash level).
    int points_price = 0;
    int cash_price = 0;
    // (round CAREERUI) what the source game's level screens said of it, from the career's data:
    //   why a closed level is closed - the goals still to win of a goals part of its rule (goals_needed), or of a part
    //   whose levels are all competitions its medals (medals_needed - THPS3's "1 more medal needed"); the levels a
    //   levels_open part waits for, by title (levels_first), with the source game's own words for it (locked_text -
    //   THPS4's PreReq_message "Visit Kona and the Shipyard first."); a cash level is bought in the shop (in_shop).
    int goals_needed = 0;
    int medals_needed = 0;
    // (round CASSETTE2) the medals that part asks for in all (its goals_needed - THPS3's UnlockRequirements' Medals):
    // THPS3 words the last one by it ("1 medal needed" when the rule asks for one, else "1 more medal needed")
    int medals_rule = 0;
    std::vector<std::string> levels_first;
    std::string locked_text;
    bool in_shop = false;
    //   its main goals alone (THPS4's num_am_goals - the level select's count until the skater turns pro; -1: a career
    //   without goal tiers), a competition level's best medal (1 gold - 3 bronze, 0 none), its stat point pick-ups and
    //   cash icons taken of those it has (the entry's stat_points / cash_icons flags), its deck taken (THPS3's deck icon:
    //   deck_flag; deck_known false without one), its gaps found of those seen there (gaps_total 0: never visited -
    //   THPS4's "0/??"), its records.
    int am_goals_won = 0;
    int am_goals_total = -1;
    bool competition = false;
    int medal = 0;
    int stat_points_got = 0;
    int stat_points_total = 0;
    int cash_icons_got = 0;
    int cash_icons_total = 0;
    bool deck_known = false;
    bool deck_got = false;
    int gaps_found = 0;
    int gaps_total = 0;
    LevelRecords records;
};
// (round CAREERUI) A goal tier's state (its title, open, its goals won / listed over the career's levels).
struct TierProgress {
    std::string title;
    bool open = false;
    int won = 0;
    int total = 0;
};
// (round CAREERUI) The skater chosen's own goal of a tier with skater_param (THPS4's pro challenge), as THPS4's level select
// said it: the pro's name, where it is (the entry's pro_challenge.places - level_select_pro_challenge_info), the career
// points still needed before the challenges open (pro_challenge.points - points_to_pro_challenge - less the total goal
// points), open, won.
struct ProChallenge {
    bool has = false;
    std::string pro;
    std::string where;
    int points_to_go = 0;
    bool open = false;
    bool done = false;
};
// (round CAREERUI) One skater of the career's roster (master_skater_list, in its order) as its progress stands: its goals
// won of the career's non-competition goals, its medals (each competition level's title and best medal), its own tier
// goal won (THPS4's pro challenge: 1 complete, 0 not finished, -1 a career without one or a secret skater), whether it is
// the skater chosen. With per-skater progress each skater's own; else the career's.
struct SkaterProgress {
    uint32_t name = 0;
    std::string display;
    bool current = false;
    bool secret = false;
    int goals_won = 0;
    int goals_total = 0;
    std::vector<std::pair<std::string, int>> medals;
    int own_goal = -1;
};
struct CareerProgress {
    std::string title;
    std::vector<LevelProgress> levels;
    int per_goal = 0;    // career points a goal gives (0: the career has none - THPS3)
    int goal_points = 0; // the goal manager's points (a ported career's own while it runs)
    bool has_cash = false; // (round C4CASH) the career has money (its entry's goal_cash: THPS4's)
    int cash = 0;
    bool own_stats = false;
    int stat_points_left = 0;
    // (round CAREERUI) the skater chosen's name as the roster shows it; the total goal points (THPS4's TOTAL GOALS) and
    // all the cash ever earned (TOTAL CASH); the goal tiers; turned pro (the last tier open - THPS4's isPro); the skater's
    // own tier goal; every skater of the roster.
    std::string skater;
    int total_goal_points = 0;
    int cash_earned = 0;
    std::vector<TierProgress> tiers;
    bool pro = false;
    ProChallenge pro_challenge;
    std::vector<SkaterProgress> skaters;
};
[[nodiscard]] std::optional<CareerProgress> read_progress();
// (round T4GOALS4) Whether the active career's VIEW GOALS counts the goals won - its entry's `view_goals_count` (0: the
// source game's list had no count - THPS4's GoalManager_AddViewGoalsList 0x004EC440 / create_view_goals_menu list the
// goals with their records only). True without a career or the field (THUG2's goals screen counts).
[[nodiscard]] bool view_goals_counted();
// (round CAREERUI) The active career's shop (its entry's `shop` - THPS4's secrets shop): each list's items as the shop shows
// them - name (name2 while the money earned is short of total_cash), price, description, bought (its flag set), for sale
// (not bought, not an empty list's line, its total_cash earned). None without a career or a shop.
struct ShopItem {
    std::string name;
    int price = 0;
    std::string description;
    bool bought = false;
    bool for_sale = false;
};
struct ShopList {
    std::string title;
    std::vector<ShopItem> items;
};
struct CareerShop {
    std::string title;
    std::vector<ShopList> lists;
    int cash = 0;
};
[[nodiscard]] std::optional<CareerShop> read_shop();
// (round CAREERUI) One roster skater's progress in the active career (the skater select's career lines), none without a
// career or a skater of that name in its roster.
[[nodiscard]] std::optional<SkaterProgress> skater_progress(uint32_t skater);
// (round CAREERUI) PortedCareer_RecordRun - the run just ended (classic's end of run, before its menus) kept in the level's
// records (LevelRecords): each value the best so far. False without a career or a career level loaded.
bool cfunc_record_run(script::Struct* params, script::Context context);
// (round T3CEND2) THPS3's level records (records.qb, its records module 0x00497xxx), kept in the career's file with the
// level's records (extras level_records <level>: `high_scores` / `best_combos` {rank_1..rank_5={initials value}} and
// `longest_<grind|manual|lip|combo>_initials` beside LevelRecords' bests) - each level's two tables of five (the high
// scores: the run's total; the best combos: its best combo's points), each entry's initials, and its four longest
// (grind, manual, lip in hundredths of a second; combo in tricks) with their initials. A table starts as THPS3's
// (0x004975C0: five of "XXX" 1000; a longest "XXX" 0); the career's initials (`initials` in extras) start as THPS3's
// DefaultInitials "ABC" (0x00498110).
//   PortedCareer_UpdateRecords - THPS3's UpdateRecords (0x00420860 -> 0x0043A8A0): the run's total and best combo into
//     the level's tables (0x00497980: above the first entry with fewer, the rest moved down, its initials "XXX"; every
//     entry's new mark cleared first), each longest kept when the run's is more (0x00497720: its initials left as they
//     were, marked new), LevelRecords' bests as PortedCareer_RecordRun keeps them; saved. False without a career level.
//   PortedCareer_NewRecord - THPS3's NewRecord (0x00425020: the records module's +0x49C, set by UpdateRecords): a table
//     took the run or a longest was beaten.
//   PortedCareer_GetInitials / PortedCareer_SetInitials string=<s> - THPS3's GetInitialsString (0x00424E50: `string`
//     into the caller's params) / SetInitialsString (0x00424EF0: its first three characters kept).
//   PortedCareer_UpdateInitials - THPS3's UpdateInitials (0x00424F80 -> 0x00497DE0): every entry marked new takes the
//     career's initials; saved.
bool cfunc_update_records(script::Struct* params, script::Context context);
bool cfunc_new_record(script::Struct* params, script::Context context);
bool cfunc_get_initials(script::Struct* params, script::Context context);
bool cfunc_set_initials(script::Struct* params, script::Context context);
bool cfunc_update_initials(script::Struct* params, script::Context context);
// (round T3CEND2) What THPS3's statistics and level records screens showed (records.qb statistics_display /
// records_display, their texts GetRecordText's - 0x0043AAA0): the run's statistics (label and value, in its order:
// Total Score, High Score - the level's best after UpdateRecords -, Longest Grind / Manual / Lip "%3.2f secs", Longest
// Combo "%d tricks", Best Combo "%s points in %d tricks"), the run's best combo's tricks (as its trick string showed
// them), and the level's records - its high scores and best combos (rank, initials, the number with commas) and its
// four longest (label, initials, value) - each with its new mark (THPS3 drew those in its second colour). None without a
// career level loaded.
struct RecordLine {
    std::string label;
    std::string initials;
    std::string value;
    bool fresh = false;
};
struct RunRecords {
    std::vector<RecordLine> statistics;
    std::vector<std::string> best_combo_tricks;
    std::vector<RecordLine> high_scores;
    std::vector<RecordLine> best_combos;
    std::vector<RecordLine> longest;
};
[[nodiscard]] std::optional<RunRecords> run_records();
// (round CAREERUI: PortedCareer_GetCash total - the cash ever earned, THPS4's GoalManager_GetCash total: its TOTAL CASH
// and its secret skater's $100,000 - into `cash` instead of the money held; cfunc_get_cash)

// (round CAREERMENU) Career_Has item=progress | stats | reset_goals | rules (round CAREERRULES: a ported career whose entry
// lists rules - YOUR OPTIONS' CAREER RULES) - condition: the game mode is a career with that data of its own
// (YOUR OPTIONS' GAME PROGRESS / VIEW STATS - one menu for every career, each item the active career's): THUG2's story
// and classic have both (theirs); a ported career has its progress (its own screen) and stats only when it owns stats
// (its entry's `stats` - THPS3's, THPS4's: else the item is hidden, never THUG2's stats shown). Not a career: false.
// reset_goals (round CAREERRESET: YOUR OPTIONS' RESET LEVEL GOALS): a ported career only - THUG2's story / classic keep
// no record of the rewards given. By the game mode's flags, not by game - THUG1's career, ported, gets the same.
bool cfunc_career_has(script::Struct* params, script::Context context);
// (round C4GOALS) StatsInCareer - condition: stats_in_career().
bool cfunc_stats_in_career(script::Struct* params, script::Context context);

bool cfunc_begin(script::Struct* params, script::Context context);      // PortedCareer_Begin
bool cfunc_end(script::Struct* params, script::Context context);        // PortedCareer_End
bool cfunc_save(script::Struct* params, script::Context context);       // PortedCareer_Save
bool cfunc_active(script::Struct* params, script::Context context);     // PortedCareer_Active
bool cfunc_set_flag(script::Struct* params, script::Context context);   // PortedCareer_SetFlag
bool cfunc_unset_flag(script::Struct* params, script::Context context); // PortedCareer_UnSetFlag
bool cfunc_get_flag(script::Struct* params, script::Context context);   // PortedCareer_GetFlag
// (round T1BRING) THUG1's level flags - a bit of the level being played, held as the career's
bool cfunc_set_level_flag(script::Struct* params, script::Context context);   // PortedCareer_SetLevelFlag
bool cfunc_unset_level_flag(script::Struct* params, script::Context context); // PortedCareer_UnSetLevelFlag
bool cfunc_get_level_flag(script::Struct* params, script::Context context);   // PortedCareer_GetLevelFlag
bool cfunc_reset(script::Struct* params, script::Context context);      // PortedCareer_Reset
bool cfunc_add_nodes(script::Struct* params, script::Context context);  // PortedCareer_AddNodes
// Whether the active career adds nodes of its own to the level of load script `load_script` (its level entry's
// career_nodes).
[[nodiscard]] bool adds_nodes(uint32_t load_script);
// Whether career `career` has a file of saved progress.
[[nodiscard]] bool has_save(uint32_t career);
bool cfunc_has_save(script::Struct* params, script::Context context);   // PortedCareer_HasSave
bool cfunc_reset_level_goals(script::Struct* params, script::Context context); // PortedCareer_ResetLevelGoals
// (round T3CHEATS2) PortedCareer_UnSetGoal name=<goal> - THPS3's UnSetGoal (its ResetLevelGoals): the goal unbeaten at
// once - its won state and its saved state dropped, the goals beaten and the career's goal points counted down by what its
// win counted (the career's per_goal; GoalManager::revoke_every_clear's three counts) - the level not loaded again; its
// reward record kept (won again: not given twice). Nothing without a career; false when the goal wasn't beaten.
bool cfunc_unset_goal(script::Struct* params, script::Context context);
bool cfunc_can_import_save(script::Struct* params, script::Context context); // PortedCareer_CanImportSave
bool cfunc_import_save(script::Struct* params, script::Context context);     // PortedCareer_ImportSave
bool cfunc_goal_ever_won(script::Struct* params, script::Context context);     // PortedCareer_GoalEverWon
bool cfunc_can_replay_goals(script::Struct* params, script::Context context);  // PortedCareer_CanReplayGoals (round C4REPLAY)
bool cfunc_can_replay_goal(script::Struct* params, script::Context context);   // PortedCareer_CanReplayGoal
bool cfunc_pick_replay_goal(script::Struct* params, script::Context context);  // PortedCareer_PickReplayGoal

bool cfunc_add_cash(script::Struct* params, script::Context context);   // PortedCareer_AddCash
// (round T4MINI) `amount` (> 0) added to the active career's cash (PortedCareer_AddCash's): saved, the HUD's cash
// redrawn. False without a career. THPS4's minigames pay through it (goal_minigame.h).
bool add_cash(int amount);
bool cfunc_get_cash(script::Struct* params, script::Context context);   // PortedCareer_GetCash
bool cfunc_spend_cash(script::Struct* params, script::Context context); // PortedCareer_SpendCash
// (round PROGOALS) PortedCareer_CountWonGoal: a won goal of a tier that pays no spendable points counted - the total
// goal points raised by one (THPS4's TOTAL GOALS, its 100% check: goal_give_rewards' GetNumberOfGoalPoints total), the
// spendable ones (GoalManager_AddGoalPoint's other count, which buys levels) not.
bool cfunc_count_won_goal(script::Struct* params, script::Context context);
// (round GOALFLOW) PortedCareer_GetGoalTotal: the number of goals the active career registers - every goal its entry's
// levels list - into the script's `goal_total`; false without a career. THPS4's "got all goals" (goal_give_rewards:
// the 190 goals THPS4 had) is checked against it: the career has fewer (its minigames aren't ported).
bool cfunc_get_goal_total(script::Struct* params, script::Context context);
bool cfunc_goals_won_more_than(script::Struct* params, script::Context context); // (round T3CAS5)
// (round CAREERPHYSICS) PortedCareer_StatNames: stat_list - the stats screen's rows (the active career's own stats, else THUG2's
// stat_names).
bool cfunc_stat_names(script::Struct* params, script::Context context);
// (round CAREERRULES) The CAREER RULES screen (YOUR OPTIONS - the overlay's ported_career_rules_menu_create, its rows the
// active career's entry's `rules`; career_rules.h):
//   PortedCareer_RuleOn rule=<name> - condition: the active career's rule is switched on.
//   PortedCareer_SetRule rule=<name> [on=0|1] - the rule switched (flipped without on=), what it rules made to follow at
//     once - the moves (career_moves.h), the HUD's data (career_hud.h; rebuild_hud=1 back: the script makes the panel
//     again), THUG2 Physics: the physics and the stat set, the stats converted (convert_stats: no point made or lost) -
//     and the career saved. points_returned=<n> back: the stat points the conversion gave back to spend (the script
//     says so and opens the stats screen); they are then marked to set (PortedCareer_StatsToSet) until spent.
//   PortedCareer_StatFloor name=<stat> - stat_floor: the lowest the stats screen lowers the stat to (stats_change_menu_
//     left). THUG2's modes and careers without stats of their own: 0, THUG2's. A ported career: its entry's stat_floor
//     for every stat, under either physics (the converters' STAT_FLOOR - 5, the user's choice; THPS3's and THPS4's own
//     is 0); a stat its game hadn't (THUG2's flip_speed in THPS3's career) not below the base it was given at either.
//   PortedCareer_StatsToSet - condition: stat points the rules gave back are still unspent; points=<n> (the pause menu's
//     marked EDIT STATS, the reminder at a run's start).
bool cfunc_rule_on(script::Struct* params, script::Context context);
bool cfunc_set_rule(script::Struct* params, script::Context context);
bool cfunc_stat_floor(script::Struct* params, script::Context context);
bool cfunc_stats_to_set(script::Struct* params, script::Context context);
// (round T3SHOP2) PortedCareer_RunStarted - a run started: skater::career_physics::run_started.
bool cfunc_run_started(script::Struct* params, script::Context context);
// (round C4CASHLVL) PortedCareer_SpendCash <amount> [flag=<name>] - condition: the career has the money: spent, the flag
// (a level bought) set in the same write, the HUD's cash redrawn. THPS4's Carnival and Chicago cost $15000 each
// (secrets_menu.qb secret_levels); the career's level list asks for a yes / no first (ported_careers.ts).

// (round C4CASHLVL) The debug cash hotkey's two calls (ported_career_cash_key.h): money added to the active career when
// it has cash (THPS4's), saved and the HUD redrawn - false with no such career; and its money now.
bool add_debug_cash(int amount);
int career_cash();

// Our script commands, registered after the game's own table.
void register_script_functions();

} // namespace ported_career
