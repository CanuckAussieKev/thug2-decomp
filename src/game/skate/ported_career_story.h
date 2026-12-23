#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace script {
class Struct;
class Context;
} // namespace script

namespace goals {
class GoalManager;
} // namespace goals

// NOT ORIGINAL (round T1STORY) - a ported career's story: THUG1's chapters and stages, played as THUG1's goal manager
// played them, in the career only. A career has a story when its ported_careers entry has `story` (make_menu_level,
// from the converter's careers JSON `story` - THUG1's chapter_info.qb):
//   story={tables={CHAPTER_GOALS=<global> CHAPTER_NUM_GOALS_TO_COMPLETE=<global> CHAPTER_COMPLETION_SCRIPTS=<global>
//          CHAPTER_STATUS=<global> CHAPTER_LEVELS=<global> ...}   - THUG1's story globals by their career names (the
//                                                                    career's .qb of each level defines them)
//          chapters=[{load=<load script>|none open=0|1 title=".." ...} ..]}  - per chapter: its level (none: THUG1's
//                                                                    "everywhere"), CHAPTER_STATUS at a new story
// What THUG1's goal manager kept (THUG.exe's CGoalManager +0x3C / +0x40, F11 in the round's record) is this module's:
// the current chapter and stage; and the chapters' status (CHAPTER_STATUS: 1 open, 2 done, 0 locked - a global THUG1's
// scripts change, which THUG1 saved), kept here between levels and saved in the career's file (`story`). Each goal's
// chapter and stage are the goal's own (goals::Objective::story_chapter - THUG1's +0x64 / +0x68).
//
// The rules that differ from THUG2's, each THUG1's own (THUG.exe), each only while such a career is active:
//   - which goals are initialized (offered): a root goal not won whose chapter and stage are the current ones, or that
//     has always_initialize_goal / edited_goal (0x004EB530 - GoalManager_InitializeAllGoals and every stage advance);
//     THUG2's lock rule is not THUG1's (prepare_goals);
//   - goal locks: read nowhere in THUG1 (its lock byte is set by unlocked_by_another / pro_goal and the save, and only
//     UnlockGoal reads it; GoalManager_GoalIsLocked answers false, the save writes isLocked=0): locks_ignored.
// The script commands - THUG1's GoalManager_ chapter / stage commands as the career's (THUG2's of those names are hollow
// and stay as they are for THUG2's modes; the converter renames THUG1's calls):
//   PortedCareer_GetChapterAndStage      - currentChapter (clamped to CHAPTER_GOALS' last) / currentStage (0x004EEE20).
//                                          (round TWIN6) career=<id> - a level of that career's game outside its career
//                                          mode (free skate...: the converter keeps THUG1's call so): the career's saved
//                                          story, a completed one when it has none.
//   PortedCareer_SetChapterAndStage chapter=<n> stage=<n> - (0x004EEE80; each missing one kept).
//   PortedCareer_SetGoalChaptersAndStages - each loaded goal CHAPTER_GOALS names given its chapter and stage (0x004EC490).
//   PortedCareer_AdvanceStage [force]    - condition: the stage's goals won (live goals' won state, other levels' saved
//                                          hasBeaten) at least CHAPTER_NUM_GOALS_TO_COMPLETE's, or force: the next
//                                          stage (past the chapter's last: the next chapter's first), every goal
//                                          uninitialized and the new stage's initialized (0x004EEDD0 -> 0x004EC590).
//   PortedCareer_RunLastStageScript      - the completion script of the stage before the current one spawned (the
//                                          previous chapter's last at stage 0; nothing at chapter 0 stage 0) - the
//                                          world as the story left it (0x004EC7D0).
//   PortedCareer_RestartStage            - the active goal started again: stopped, the kill-skater scripts stopped,
//                                          kill_blur, its trigger reset when not won, started (0x004EFBE0).
//   PortedCareer_GetActiveGoalId         - condition: an active goal that isn't a network goal - its goal_id (0x004F1200).
// And the framework's own: PortedCareer_StoryTables (the career's .qb of the level just loaded: the kept chapter status
// put into its CHAPTER_STATUS global), PortedCareer_StoryLevel (the current chapter's level - `level`, its load script;
// a chapter of no level: the first chapter's, as THUG1's CONTINUE STORY loaded New Jersey), PortedCareer_HasStory
// (condition), PortedCareer_ChapterStatus chapter=<n> (`status`).
namespace ported_career::story {

// The active career has a story (its entry's `story`).
[[nodiscard]] bool active();
// The career's story begun - from its file's `story` (`saved`; null: a new story - chapter 0, stage 0, each chapter's
// status as its entry's `open`) - or ended.
void begin(script::Struct* entry, script::Struct* saved);
void end();
// The story as the career's file keeps it (chapter, stage, status) into `out`; the chapter status taken from the
// level's CHAPTER_STATUS global first, when the level has it.
void write(script::Struct* out);
// The level is being unloaded: the chapter status its scripts changed (its CHAPTER_STATUS global) kept.
void level_leaving();
// THUG1's goal initialization (0x004EB530) over the level's goals.
void prepare_goals(goals::GoalManager* manager);
// While a story career is active THUG1's rule: no goal is locked once loaded.
[[nodiscard]] bool locks_ignored();
// What the career's progress screen and log show: the current chapter and stage.
[[nodiscard]] int chapter();
[[nodiscard]] int stage();

// (the new front end's difficulty menu - newfe_ported_difficulty_vmenu) the active career's difficulty rows, in order
// (its entry's difficulty: THUG1's skateshop.qb rows - text, level, description); none without them.
struct DifficultyRow {
    std::string text;
    int level = 0; // (-1: TOO EASY - level 0 with its flags)
    std::string description;
};
[[nodiscard]] std::vector<DifficultyRow> difficulty_rows();

// (the new front end's chapter menu - THUG1's chapter_menu.qb chap_vmenu) the chapter the story's chapter menu shows (its
// entry's story.menu.chapter global, 1 the first - THUG1's current_chapter), with what THUG1's menu showed of it:
// number, level, title, description, status, each stage's goals in order (won or not) and the goals still needed to go
// on (calculate_chapter_goals_to_continue: the current stage's needed less those won, in the current chapter only).
struct ChapterGoal {
    std::string text;
    bool won = false;
    bool final = false; // (the stage's last goal - THUG1's final_goal_focus)
};
struct ChapterStage {
    int needed = 0;
    std::vector<ChapterGoal> goals;
};
struct ChapterRead {
    int index = 0; // (0 the first)
    int num = 0;   // (its level's number - THUG1's CHAPTER_LEVELS num)
    std::string title, description, level_title;
    int status = 0; // (0 locked, 1 open, 2 done)
    bool current = false;
    int current_stage = 0;
    int to_continue = 0;
    std::vector<ChapterStage> stages;
};
[[nodiscard]] std::optional<ChapterRead> read_menu_chapter();

void register_script_functions();

} // namespace ported_career::story
