// A ported career's story - THUG1's chapters and stages (ported_career_story.h). The addresses are THUG1's (THUG.exe),
// read for round T1STORY; THUG2's commands of the same names (goal_manager_cfuncs3.cpp) are hollow and stay so.

#include "game/skate/ported_career_story.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/goals/goal_manager.h"
#include "game/goals/goal_names.h"
#include "game/goals/objective.h"
#include "game/online/net_game_state.h"
#include "game/skate/game_mode.h"
#include "game/skate/ported_career.h"
#include "platform/run_log.h"

namespace ported_career::story {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

// The entry's story and its tables (THUG1's own global names - the keys - and the career's - the values).
const uint32_t kStory = name_hash("story");
const uint32_t kTables = name_hash("tables");
const uint32_t kChapters = name_hash("chapters");
const uint32_t kOpen = name_hash("open");
const uint32_t kLoad = name_hash("load");
const uint32_t kChapterGoals = name_hash("CHAPTER_GOALS");
const uint32_t kGoalsToComplete = name_hash("CHAPTER_NUM_GOALS_TO_COMPLETE");
const uint32_t kCompletionScripts = name_hash("CHAPTER_COMPLETION_SCRIPTS");
const uint32_t kChapterStatus = name_hash("CHAPTER_STATUS");
// (the career's file: its `story`)
const uint32_t kChapterKey = name_hash("chapter");
const uint32_t kStageKey = name_hash("stage");
const uint32_t kStatusKey = name_hash("status");
// (THUG1's names its commands read and write)
const uint32_t kGoalId = name_hash("goal_id");
const uint32_t kScriptName = name_hash("script_name");
const uint32_t kCurrentChapter = name_hash("currentChapter");
const uint32_t kCurrentStage = name_hash("currentStage");
const uint32_t kLevel = name_hash("level");
const uint32_t kHasBeaten = name_hash("hasBeaten");
constexpr uint32_t kAlwaysInitializeGoal = 0x4E863E93; // always_initialize_goal
constexpr uint32_t kForce = 0x68977CD7;                // force
constexpr uint32_t kAdvanceGoal = 0x5D82C486;          // (a goal id AdvanceStage reads - its name unknown)
constexpr uint32_t kIsCreateGoals = 0x353961D7;        // is_creategoals
constexpr uint32_t kSk3KillSkater = 0xDEA3057B;        // SK3_KillSkater
constexpr uint32_t kSk3KillSkaterFinish = 0x0B38ED6B;  // SK3_KillSkater_Finish
constexpr uint32_t kKillBlur = 0xBDA66E7D;             // kill_blur
constexpr uint32_t kResetGoalTrigger = 0x17C2E09F;     // GoalManager_ResetGoalTrigger

struct State {
    bool on = false;
    int chapter = 0;
    int stage = 0;
    std::vector<int> status; // CHAPTER_STATUS, kept between levels
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

// The active career's story structure, null without one.
script::Struct* story_entry()
{
    script::Struct* entry = active_entry();
    script::Struct* story = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kStory, &story, 0)) {
        return nullptr;
    }
    return story;
}

// The career's global that THUG1 names `table` (CHAPTER_GOALS...): null when the career's entry names none or the
// level's career .qb doesn't define it (THUG1's code asserted on a missing table; the front end has none).
script::Array* table(uint32_t table_name)
{
    script::Struct* story = story_entry();
    script::Struct* tables = nullptr;
    uint32_t global = 0;
    if (story == nullptr || !story->read_sub_struct(kTables, &tables, 0) || tables == nullptr ||
        !tables->read_hash_value(table_name, &global, 0)) {
        return nullptr;
    }
    return script::fetch_list(global);
}

// An array's element array / structure (null past its end or of another kind - Array's accessors check the kind).
script::Array* sub_array(script::Array* array, int index)
{
    if (array == nullptr || index < 0 || static_cast<uint32_t>(index) >= array->extent()) {
        return nullptr;
    }
    return array->array_at(static_cast<uint32_t>(index));
}
script::Struct* sub_struct(script::Array* array, int index)
{
    if (array == nullptr || index < 0 || static_cast<uint32_t>(index) >= array->extent()) {
        return nullptr;
    }
    return array->struct_at(static_cast<uint32_t>(index));
}
int extent_of(script::Array* array) { return array == nullptr ? 0 : static_cast<int>(array->extent()); }

bool creating_goals() { return goals::game_mode()->is_true(kIsCreateGoals); }

const uint32_t kNone = name_hash("none");
const uint32_t kLevels = name_hash("levels");
const uint32_t kLoadScript = name_hash("load_script");
const uint32_t kFlag = name_hash("flag");

script::Array* chapter_list()
{
    script::Struct* story = story_entry();
    script::Array* chapters = nullptr;
    if (story == nullptr || !story->fetch_list(kChapters, &chapters, 0)) {
        return nullptr;
    }
    return chapters;
}

// The levels the story has reached opened: each level of an open chapter (its status above 0 - THUG1's chapter menu
// browses those, and changes level to theirs) or of the current one - its career flag (the entry's level `flag`,
// ported_career_open_<level>) set, as the career's level list reads it (saved with the career's next write).
void open_reached_levels()
{
    script::Array* chapters = chapter_list();
    script::Struct* entry = active_entry();
    script::Array* levels = nullptr;
    if (chapters == nullptr || entry == nullptr || !entry->fetch_list(kLevels, &levels, 0)) {
        return;
    }
    const State& s = state();
    for (int c = 0; c < extent_of(chapters); ++c) {
        const bool reached = c <= s.chapter || (static_cast<size_t>(c) < s.status.size() && s.status[static_cast<size_t>(c)] > 0);
        uint32_t load = 0;
        script::Struct* chapter = sub_struct(chapters, c);
        if (!reached || chapter == nullptr || !chapter->read_hash_value(kLoad, &load, 0) || load == kNone) {
            continue;
        }
        for (int l = 0; l < extent_of(levels); ++l) {
            script::Struct* level = sub_struct(levels, l);
            uint32_t level_load = 0;
            uint32_t flag = 0;
            if (level != nullptr && level->read_hash_value(kLoadScript, &level_load, 0) && level_load == load &&
                level->read_hash_value(kFlag, &flag, 0)) {
                open_flag(flag);
            }
        }
    }
}

// The kept chapter status put into the level's CHAPTER_STATUS / taken from it.
void put_status()
{
    script::Array* global = table(kChapterStatus);
    if (global == nullptr || global->kind_tag() != script::QbValueKind::kInteger) {
        return;
    }
    const std::vector<int>& status = state().status;
    for (uint32_t i = 0; i < global->extent() && i < status.size(); ++i) {
        global->set_element(i, static_cast<uint32_t>(status[i]));
    }
}
void take_status()
{
    script::Array* global = table(kChapterStatus);
    if (global == nullptr || global->kind_tag() != script::QbValueKind::kInteger) {
        return;
    }
    std::vector<int>& status = state().status;
    status.resize(global->extent());
    for (uint32_t i = 0; i < global->extent(); ++i) {
        status[i] = static_cast<int>(global->fetch_part(i));
    }
}

// The goal of id `id` and its topmost parent (THUG1's walk up a goal's first parent; null where a parent isn't loaded):
// `root_id` the last id reached.
goals::Objective* root_of(goals::GoalManager* manager, uint32_t id, uint32_t* root_id)
{
    goals::Objective* goal = manager->goals().get_pull(id);
    *root_id = id;
    while (goal != nullptr && goal->parents() != nullptr && goal->parents()->objective_key_ != 0U) {
        *root_id = goal->parents()->objective_key_;
        goal = manager->goals().get_pull(*root_id);
    }
    return goal;
}

// The first active goal (THUG1's 0x004EF8E0; `skip_net`: not a network goal), null with none.
goals::Objective* first_active(goals::GoalManager* manager, bool skip_net)
{
    for (int i = 0; i < manager->goals().num(); ++i) {
        goals::Objective* goal = manager->goals().get_by_index(i);
        if ((!skip_net || !goal->is_online_objective()) && goal->is_operative()) {
            return goal;
        }
    }
    return nullptr;
}

// 0x004EC590: the stage advanced (see the header). `goal` the goal just won (0: none) - counted won even before its
// win is recorded.
bool advance_stage(bool force, uint32_t goal)
{
    State& s = state();
    if (creating_goals()) {
        return false;
    }
    script::Array* chapter_goals = table(kChapterGoals);
    script::Array* to_complete = table(kGoalsToComplete);
    if (chapter_goals == nullptr || to_complete == nullptr || s.chapter >= extent_of(chapter_goals)) {
        return false;
    }
    script::Array* stage_goals = sub_array(sub_array(chapter_goals, s.chapter), s.stage);
    script::Array* needed_of_chapter = sub_array(to_complete, s.chapter);
    if (needed_of_chapter == nullptr || s.stage >= extent_of(needed_of_chapter)) {
        get_log("ported career story: ERROR - chapter %d has no stage %d in CHAPTER_NUM_GOALS_TO_COMPLETE", s.chapter,
                s.stage);
        return false;
    }
    const int needed = static_cast<int>(needed_of_chapter->fetch_part(static_cast<uint32_t>(s.stage)));
    const int stages = extent_of(needed_of_chapter);
    goals::GoalManager* manager = goals::get_objective_board();
    uint32_t won_root = 0;
    if (goal != 0U) {
        root_of(manager, goal, &won_root);
    }
    int won = 0;
    for (int i = 0; i < extent_of(stage_goals); ++i) {
        uint32_t id = 0;
        script::Struct* entry = sub_struct(stage_goals, i);
        if (entry == nullptr || !entry->read_hash_value(kGoalId, &id, 0)) {
            continue;
        }
        uint32_t root_id = 0;
        goals::Objective* root = root_of(manager, id, &root_id);
        if (root == nullptr) {
            // (a goal of another level - or a parent not loaded: its saved state)
            script::Struct* saved = nullptr;
            int beaten = 0;
            if (manager->goal_data()->read_sub_struct(root_id, &saved, 0) && saved != nullptr) {
                saved->fetch_int_value(kHasBeaten, &beaten, 0);
                won += beaten != 0 ? 1 : 0;
            }
            continue;
        }
        if ((root_id == won_root && won_root != 0U) || root->has_won()) {
            ++won;
        }
    }
    if (won < needed && !force) {
        return false;
    }
    if (s.stage + 1 == stages) {
        ++s.chapter;
        s.stage = 0;
    } else {
        ++s.stage;
    }
    get_log("ported career story: chapter %d stage %d (%d of %d goals won%s)", s.chapter, s.stage, won, needed,
            force ? ", forced" : "");
    manager->release_every_objective();
    prepare_goals(manager);
    open_reached_levels();
    return true;
}

// (round TWIN6, port decision D-51 / item 1 of the round) career=<id>: a level of that career's game played outside its
// career mode (free skate, a net game, the skater layer of the physics replayer or a twin session) - as THUG1's free
// skate read its goal manager's chapter and stage, loaded with the profile: the career's saved story, or with no file
// or no story in it a completed one (past the last chapter's last stage, as advance_stage leaves it). Without career=
// (the career's own scripts: the converter renames THUG1's call) or in that career's mode: the live story.
bool saved_chapter_and_stage(uint32_t career, int* chapter, int* stage)
{
    script::Struct* entry = entry_of(career);
    script::Struct* story = nullptr;
    script::Array* chapters = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kStory, &story, 0) || story == nullptr ||
        !story->fetch_list(kChapters, &chapters, 0) || chapters == nullptr) {
        return false;
    }
    const int count = extent_of(chapters);
    const script::StructPtr saved = script::make_struct();
    if (ported_career::saved_story(career, saved.get())) {
        saved->fetch_int_value(kChapterKey, chapter, 0);
        saved->fetch_int_value(kStageKey, stage, 0);
    } else {
        *chapter = count;
        *stage = 0;
    }
    // (THUG1's clamp, 0x004EEE20: to CHAPTER_GOALS' last - the entry's chapters are its chapters)
    if (count > 0 && *chapter >= count) {
        *chapter = count - 1;
    }
    return true;
}

bool cfunc_get_chapter_and_stage(script::Struct* params, script::Context context)
{
    static const uint32_t kCareerKey = name_hash("career");
    uint32_t career = 0;
    params->read_hash_value(kCareerKey, &career, 0);
    int chapter = state().chapter;
    int stage = state().stage;
    if (career != 0U && !ported_career::in_career_mode_of(career)) {
        if (!saved_chapter_and_stage(career, &chapter, &stage)) {
            get_log("ported career story: ERROR - career %08x has no story for its levels' chapter and stage", career);
            return true;
        }
    } else if (script::Array* chapter_goals = table(kChapterGoals); chapter_goals != nullptr) {
        if (extent_of(chapter_goals) <= chapter) {
            chapter = extent_of(chapter_goals) - 1;
        }
    }
    context.args()->put_int(checksums::Name{kCurrentChapter}, chapter);
    context.args()->put_int(checksums::Name{kCurrentStage}, stage);
    return true;
}

bool cfunc_set_chapter_and_stage(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    params->fetch_int_value(kChapterKey, &s.chapter, 0);
    params->fetch_int_value(kStageKey, &s.stage, 0);
    get_log("ported career story: chapter %d stage %d (set)", s.chapter, s.stage);
    return true;
}

// 0x004EC490
bool cfunc_set_goal_chapters_and_stages(script::Struct* /*params*/, script::Context /*context*/)
{
    script::Array* chapter_goals = table(kChapterGoals);
    if (chapter_goals == nullptr) {
        return true;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    int placed = 0;
    for (int c = 0; c < extent_of(chapter_goals); ++c) {
        script::Array* chapter = sub_array(chapter_goals, c);
        for (int st = 0; st < extent_of(chapter); ++st) {
            script::Array* stage_goals = sub_array(chapter, st);
            for (int i = 0; i < extent_of(stage_goals); ++i) {
                uint32_t id = 0;
                script::Struct* entry = sub_struct(stage_goals, i);
                if (entry == nullptr || !entry->read_hash_value(kGoalId, &id, 0)) {
                    continue;
                }
                if (goals::Objective* goal = manager->goals().get_pull(id)) {
                    goal->set_story_place(c, st);
                    ++placed;
                }
            }
        }
    }
    get_log("ported career story: %d of the level's goals given their chapter and stage (now chapter %d stage %d)",
            placed, state().chapter, state().stage);
    return true;
}

// 0x004EEDD0
bool cfunc_advance_stage(script::Struct* params, script::Context /*context*/)
{
    uint32_t goal = 0;
    params->read_hash_value(kAdvanceGoal, &goal, 0);
    return advance_stage(params->has_bare_flag(kForce), goal);
}

// 0x004EC7D0
bool cfunc_run_last_stage_script(script::Struct* /*params*/, script::Context /*context*/)
{
    const State& s = state();
    script::Array* chapter_goals = table(kChapterGoals);
    if (chapter_goals == nullptr || s.chapter >= extent_of(chapter_goals) || creating_goals()) {
        return true;
    }
    script::Array* scripts = table(kCompletionScripts);
    int chapter = s.chapter;
    int stage = s.stage;
    if (stage == 0) {
        if (chapter == 0) {
            return true;
        }
        --chapter;
        stage = extent_of(sub_array(scripts, chapter));
    }
    script::Struct* entry = sub_struct(sub_array(scripts, chapter), stage - 1);
    uint32_t name = 0;
    if (entry != nullptr && entry->read_hash_value(kScriptName, &name, 0)) {
        get_log("ported career story: the last stage's script %s (chapter %d stage %d)",
                script::find_checksum_name_or_unknown(name), chapter, stage - 1);
        script::spawn_script(name, nullptr);
    }
    return true;
}

// 0x004EFBE0
bool cfunc_restart_stage(script::Struct* /*params*/, script::Context /*context*/)
{
    goals::GoalManager* manager = goals::get_objective_board();
    goals::Objective* goal = first_active(manager, false);
    if (goal == nullptr) {
        return true;
    }
    goal->set_quick_start();
    if (goal->is_operative()) {
        goal->disengage(false, false);
        script::stop_scripts_targeting(kSk3KillSkater);
        script::stop_scripts_targeting(kSk3KillSkaterFinish);
        script::launch_script(kKillBlur, nullptr, nullptr, false, nullptr);
        if (!goal->has_won()) {
            const script::StructPtr params = script::make_struct();
            params->put_name_key(checksums::Name{kGoalId}, goal->get_objective_key());
            script::launch_script(kResetGoalTrigger, params.get(), nullptr, false, nullptr);
        }
        goal->activate();
        goal->unset_quick_start();
    }
    return true;
}

// 0x004F1200
bool cfunc_get_active_goal_id(script::Struct* /*params*/, script::Context context)
{
    goals::Objective* goal = first_active(goals::get_objective_board(), true);
    if (goal == nullptr) {
        return false;
    }
    context.args()->put_name_key(checksums::Name{kGoalId}, goal->get_objective_key());
    return true;
}

bool cfunc_story_tables(script::Struct* /*params*/, script::Context /*context*/)
{
    if (!active()) {
        return false;
    }
    put_status();
    return true;
}

bool cfunc_story_level(script::Struct* params, script::Context context)
{
    script::Array* chapters = chapter_list();
    if (chapters == nullptr) {
        return false;
    }
    uint32_t load = 0;
    script::Struct* chapter = sub_struct(chapters, state().chapter);
    if (chapter == nullptr || !chapter->read_hash_value(kLoad, &load, 0) || load == kNone) {
        if (params->has_bare_flag(name_hash("own"))) {
            return false; // (`own`: the chapter's own level only - THUG1's CHAPTER_LEVELS checksum, everywhere for none)
        }
        script::Struct* first = sub_struct(chapters, 0);
        if (first == nullptr || !first->read_hash_value(kLoad, &load, 0)) {
            return false;
        }
    }
    context.args()->put_name_key(checksums::Name{kLevel}, load);
    return true;
}

bool cfunc_has_story(script::Struct* /*params*/, script::Context /*context*/) { return active(); }

bool cfunc_chapter_status(script::Struct* params, script::Context context)
{
    int chapter = 0;
    params->fetch_int_value(kChapterKey, &chapter, 1);
    take_status();
    const std::vector<int>& status = state().status;
    const int value = chapter >= 0 && static_cast<size_t>(chapter) < status.size() ? status[static_cast<size_t>(chapter)] : 0;
    context.args()->put_int(checksums::Name{kStatusKey}, value);
    return active();
}

} // namespace

bool active() { return state().on; }

void begin(script::Struct* entry, script::Struct* saved)
{
    State& s = state();
    s = State{};
    script::Struct* story = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kStory, &story, 0) || story == nullptr) {
        return;
    }
    s.on = true;
    script::Array* chapters = nullptr;
    if (story->fetch_list(kChapters, &chapters, 0) && chapters != nullptr) {
        for (int i = 0; i < extent_of(chapters); ++i) {
            int open = 0;
            if (script::Struct* chapter = sub_struct(chapters, i)) {
                chapter->fetch_int_value(kOpen, &open, 0);
            }
            s.status.push_back(open);
        }
    }
    if (saved != nullptr) {
        saved->fetch_int_value(kChapterKey, &s.chapter, 0);
        saved->fetch_int_value(kStageKey, &s.stage, 0);
        script::Array* status = nullptr;
        if (saved->fetch_list(kStatusKey, &status, 0) && status != nullptr &&
            status->kind_tag() == script::QbValueKind::kInteger) {
            s.status.resize(status->extent());
            for (uint32_t i = 0; i < status->extent(); ++i) {
                s.status[i] = static_cast<int>(status->fetch_part(i));
            }
        }
    }
    get_log("ported career story: %s - chapter %d stage %d, %zu chapters", saved != nullptr ? "resumed" : "a new story",
            s.chapter, s.stage, s.status.size());
    open_reached_levels();
}


void end() { state() = State{}; }

void write(script::Struct* out)
{
    State& s = state();
    if (!s.on) {
        return;
    }
    take_status();
    const script::StructPtr story = script::make_struct();
    story->put_int(checksums::Name{kChapterKey}, s.chapter);
    story->put_int(checksums::Name{kStageKey}, s.stage);
    const script::ArrayPtr status = script::make_array();
    status->configure_size_kind(static_cast<uint32_t>(s.status.size()), script::QbValueKind::kInteger);
    for (size_t i = 0; i < s.status.size(); ++i) {
        status->set_element(static_cast<uint32_t>(i), static_cast<uint32_t>(s.status[i]));
    }
    story->append_array_value(kStatusKey, status.get());
    out->put_sub_struct(kStory, story.get());
}

void level_leaving()
{
    if (state().on) {
        take_status();
        open_reached_levels();
    }
}

// 0x004EB530
void prepare_goals(goals::GoalManager* manager)
{
    const State& s = state();
    const bool net = online::online_hub()->in_net_game();
    int prepared = 0;
    for (int i = 0; i < manager->goals().num(); ++i) {
        goals::Objective* goal = manager->goals().get_by_index(i);
        if (net && !goal->is_online_objective()) {
            continue;
        }
        if (goal->has_won() || goal->parents()->objective_key_ != 0U) {
            continue;
        }
        script::Struct* params = goal->fetch_args();
        if ((goal->story_chapter() == s.chapter && goal->story_stage() == s.stage) ||
            params->has_bare_flag(kAlwaysInitializeGoal) || params->has_bare_flag(goals::goal_names::kEditedGoal)) {
            goal->prepare_all();
            ++prepared;
        }
    }
    get_log("ported career story: chapter %d stage %d - %d goals offered", s.chapter, s.stage, prepared);
}

bool locks_ignored() { return state().on; }

int chapter() { return state().chapter; }
int stage() { return state().stage; }

std::vector<DifficultyRow> difficulty_rows()
{
    std::vector<DifficultyRow> out;
    script::Struct* entry = active_entry();
    script::Struct* difficulty = nullptr;
    script::Array* rows = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(name_hash("difficulty"), &difficulty, 0) || difficulty == nullptr ||
        !difficulty->fetch_list(name_hash("rows"), &rows, 0)) {
        return out;
    }
    for (int i = 0; i < extent_of(rows); ++i) {
        script::Struct* row = sub_struct(rows, i);
        if (row == nullptr) {
            continue;
        }
        DifficultyRow one;
        const char* text = nullptr;
        if (row->fetch_text(name_hash("text"), &text, 0) && text != nullptr) {
            one.text = text;
        }
        row->fetch_int_value(name_hash("dif"), &one.level, 0);
        const char* description = nullptr;
        if (row->fetch_text(name_hash("description"), &description, 0) && description != nullptr) {
            one.description = description;
        }
        out.push_back(std::move(one));
    }
    return out;
}

std::optional<ChapterRead> read_menu_chapter()
{
    script::Struct* story = story_entry();
    script::Struct* menu = nullptr;
    uint32_t global = 0;
    script::Array* chapters = chapter_list();
    if (story == nullptr || chapters == nullptr || !story->read_sub_struct(name_hash("menu"), &menu, 0) ||
        menu == nullptr || !menu->read_hash_value(kChapterKey, &global, 0)) {
        return std::nullopt;
    }
    ChapterRead out;
    out.index = script::fetch_int_value(global) - 1;
    script::Struct* chapter = sub_struct(chapters, out.index);
    if (chapter == nullptr) {
        return std::nullopt;
    }
    const auto text_of = [](script::Struct* from, const char* name) {
        const char* text = nullptr;
        return from->fetch_text(name_hash(name), &text, 0) && text != nullptr ? std::string(text) : std::string();
    };
    out.title = text_of(chapter, "title");
    out.description = text_of(chapter, "description");
    out.level_title = text_of(chapter, "level_title");
    chapter->fetch_int_value(name_hash("num"), &out.num, 0);
    take_status();
    const State& s = state();
    if (static_cast<size_t>(out.index) < s.status.size()) {
        out.status = s.status[static_cast<size_t>(out.index)];
    }
    out.current = out.index == s.chapter;
    out.current_stage = s.stage;
    goals::GoalManager* manager = goals::get_objective_board();
    script::Array* stages = nullptr;
    chapter->fetch_list(name_hash("stages"), &stages, 0);
    bool has_ids = true; // (THUG1 counts nothing to go on in a stage with a goal of no id - a sponsor's pick)
    for (int st = 0; st < extent_of(stages); ++st) {
        script::Struct* stage = sub_struct(stages, st);
        if (stage == nullptr) {
            continue;
        }
        ChapterStage one;
        stage->fetch_int_value(name_hash("needed"), &one.needed, 0);
        script::Array* list = nullptr;
        stage->fetch_list(name_hash("goals"), &list, 0);
        for (int g = 0; g < extent_of(list); ++g) {
            script::Struct* goal = sub_struct(list, g);
            if (goal == nullptr) {
                continue;
            }
            ChapterGoal row;
            row.text = text_of(goal, "text");
            has_ids = has_ids && goal->has_entry_named(name_hash("goal"));
            row.final = goal->has_bare_flag(name_hash("final"));
            uint32_t id = 0;
            if (goal->read_hash_value(name_hash("goal"), &id, 0)) {
                if (goals::Objective* live = manager->goals().get_pull(id)) {
                    row.won = live->has_won();
                } else {
                    script::Struct* saved = nullptr;
                    int beaten = 0;
                    if (manager->goal_data()->read_sub_struct(id, &saved, 0) && saved != nullptr) {
                        saved->fetch_int_value(kHasBeaten, &beaten, 0);
                    }
                    row.won = beaten != 0;
                }
            }
            one.goals.push_back(std::move(row));
        }
        out.stages.push_back(std::move(one));
    }
    if (out.current && has_ids && static_cast<size_t>(s.stage) < out.stages.size()) {
        const ChapterStage& now = out.stages[static_cast<size_t>(s.stage)];
        const auto won = std::ranges::count_if(now.goals, [](const ChapterGoal& g) { return g.won; });
        out.to_continue = std::max(0, now.needed - static_cast<int>(won));
    }
    return out;
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "PortedCareer_GetChapterAndStage", .function = &cfunc_get_chapter_and_stage},
        {.name = "PortedCareer_SetChapterAndStage", .function = &cfunc_set_chapter_and_stage},
        {.name = "PortedCareer_SetGoalChaptersAndStages", .function = &cfunc_set_goal_chapters_and_stages},
        {.name = "PortedCareer_AdvanceStage", .function = &cfunc_advance_stage},
        {.name = "PortedCareer_RunLastStageScript", .function = &cfunc_run_last_stage_script},
        {.name = "PortedCareer_RestartStage", .function = &cfunc_restart_stage},
        {.name = "PortedCareer_GetActiveGoalId", .function = &cfunc_get_active_goal_id},
        {.name = "PortedCareer_StoryTables", .function = &cfunc_story_tables},
        {.name = "PortedCareer_StoryLevel", .function = &cfunc_story_level},
        {.name = "PortedCareer_HasStory", .function = &cfunc_has_story},
        {.name = "PortedCareer_ChapterStatus", .function = &cfunc_chapter_status},
    });
    script::install_script_functions(kFunctions);
}

} // namespace ported_career::story
