// NOT ORIGINAL - the level editor's script file, its blocks and the script goals (level_editor_script.h).

#include "editor/level_editor_script.h"

#include "editor/level_editor_library.h"
#include "editor/level_editor_gap_wizard.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_cameras.h"
#include "editor/level_editor_goals.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_import.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_script_panel.h"
#include "editor/level_editor_script_text.h"
#include "editor/level_editor_set_rules.h"
#include "editor/level_editor_sets.h"
#include "editor/level_editor_triggers.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/objects/entity.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/load.h"
#include "engine/script/param_struct.h"
#include "engine/script/cell.h"
#include "game/goals/goal_manager_cfuncs.h"
#include "imgui.h"
#include "platform/child_process.h"
#include "platform/run_log.h"
#include "platform/sdl_time.h"
#include <gsl/pointers>

namespace frontend::level_editor::script_file {

namespace {

using script_rules::Block;
using script_rules::Do;
using script_rules::Step;
using script_rules::When;

constexpr uint32_t kLookEveryMs = 500;      // the file looked at twice a second
constexpr uint32_t kGenerateEveryMs = 1000; // the regions made again (the goals change elsewhere) once a second
constexpr std::size_t kBoxSize = 64;
constexpr std::size_t kSayBoxSize = 100;
constexpr std::size_t kSettingSize = 1024;
constexpr float kFieldEms = 9.0F;
constexpr float kMaxSpeed = 1000.0F;
constexpr uint32_t kName = 0xA1DC81F9; // name
constexpr INT_PTR kShellOk = 32;       // (ShellExecute: above it, opened)
constexpr const char* kCompileTool = "pipeline\\node_modules\\thug2-level-converter-core\\level_port\\qbts\\compile_qb.js";

struct ScriptState {
    uint32_t key = 0; // the copy the state is of
    std::vector<Block> blocks;
    uint64_t ts_time = 0; // the .ts's write time when last compiled (or found compiled)
    uint32_t next_look = 0, next_generate = 0;
    bool dirty = true; // the regions to be written again
    int child = 0;     // the compile running
    uint64_t child_ts_time = 0;
    std::vector<std::string> child_scripts; // the scripts the text being compiled defines (loaded with it)
    std::string output;
    bool run_due = false;                  // a load done: the setup (and goals) to run
    std::vector<std::string> goals_wanted; // the script goals in play
    std::vector<std::string> goals_added;  // those whose add script has run
    Status status;
    std::vector<std::function<void()>> queue;
    std::array<char, kBoxSize> owner_box{}; // (the UI's)
    int new_when = 0;
};

ScriptState& state()
{
    static core::NoDestroy<ScriptState> script_state;
    return script_state.get();
}

uint32_t hash_of(const std::string& name) { return checksums::hash_from_text(name.c_str()); }

std::wstring wide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

// [editor] <key> in thug2-decomp.ini.
std::string setting(const char* key)
{
    std::array<wchar_t, kSettingSize> value{};
    const DWORD length = GetPrivateProfileStringW(L"editor", wide(key).c_str(), L"", value.data(),
                                                  static_cast<DWORD>(value.size()),
                                                  wide(game_folder_path("thug2-decomp.ini")).c_str());
    std::string out;
    if (length > 0) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(length), nullptr, 0, nullptr, nullptr);
        out.resize(static_cast<std::size_t>(bytes));
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(length), out.data(), bytes, nullptr, nullptr);
    }
    return out;
}

std::string loaded_name() { return "editor\\" + make_rules::key_text(state().key) + ".editor.qb"; }

std::string node_text(uint32_t checksum)
{
    if (const char* name = object_edit::get_name_of(checksum)) {
        return name;
    }
    std::array<char, 16> hex{};
    text::format_to(hex, "_0x%08x", checksum);
    return hex.data();
}

bool is_live_object(const std::string& name)
{
    const objects::Entity* object = objects::find_object(hash_of(name));
    return object != nullptr && (object->object_flags() & objects::kObjectFlagDead) == 0U;
}

bool is_trigger_name(const std::string& name) { return triggers::is_trigger(hash_of(name)); }

// Whether the object has the component a step's command works on. One not in the world yet (a node a script
// creates) is taken as able: its components are known once it's made.
bool object_has(const std::string& name, script_rules::Needs needs)
{
    auto* object = core::down_cast<objects::GameEntity>(objects::find_object(hash_of(name)));
    if (object == nullptr || needs == script_rules::Needs::kNothing) {
        return true;
    }
    constexpr uint32_t kMotion = 0x0A015E17;       // the motion component (Obj_MoveToRelPos, Obj_FollowPath...)
    constexpr uint32_t kAnimBlender = 0x7149B753; // the animation component (Obj_PlayAnim)
    const uint32_t type = needs == script_rules::Needs::kMotion ? kMotion : kAnimBlender;
    return object->fetch_module(type) != nullptr;
}

// (round EDSCRIPT2) Whether the object walks a path of its own (script_rules::Writer::walks_path): one in the world with
// a ped logic component, else a Pedestrian node (made later by a script - a goal's ped).
bool walks_own_path(const std::string& name)
{
    if (name.empty()) {
        return false;
    }
    const uint32_t key = hash_of(name);
    if (auto* object = core::down_cast<objects::GameEntity>(objects::find_object(key))) {
        constexpr uint32_t kPedLogic = 0x6EFDDFB8; // the ped logic component (PedLogic: Ped_StopMoving...)
        return object->fetch_module(kPedLogic) != nullptr;
    }
    static const uint32_t kPedestrian = hash_of("Pedestrian"); // (the node's class)
    const int index = nodes::get_find(key);
    return index >= 0 && core::at(nodes::get_all(), index).cls == kPedestrian;
}

// An object the blocks can name: one in the world now, or a node that makes one (a ped, a car, a game object - one
// not created at start is there once a script makes it).
bool is_object_name(const std::string& name)
{
    if (is_live_object(name)) {
        return true;
    }
    if (is_trigger_name(name)) {
        return false;
    }
    const int index = nodes::get_find(hash_of(name));
    if (index < 0) {
        return false;
    }
    const nodes::Elem& node = core::at(nodes::get_all(), static_cast<std::size_t>(index));
    static const std::array<uint32_t, 3> kObjectClasses = {checksums::hash_from_text("Pedestrian"),
                                                           checksums::hash_from_text("Vehicle"),
                                                           checksums::hash_from_text("GameObject")};
    return std::ranges::find(kObjectClasses, node.cls) != kObjectClasses.end();
}

// A path's nodes from its first, along each node's first link (stopping where it ends or comes round).
std::vector<std::string> path_nodes(const std::string& first)
{
    std::vector<std::string> out;
    const std::vector<nodes::Elem>& all = nodes::get_all();
    int at = nodes::get_find(hash_of(first));
    std::set<int> seen;
    while (at >= 0 && seen.insert(at).second) {
        const nodes::Elem& node = core::at(all, static_cast<std::size_t>(at));
        out.push_back(node_text(node.name));
        at = node.links.empty() ? -1 : node.links.front();
    }
    return out;
}

// --- the script goals as their add scripts are written ---

script_rules::GoalScript goal_script(const goal_edit::Goal& goal, const std::vector<goal_edit::Goal>& all)
{
    script_rules::GoalScript out;
    out.id = goal.id;
    out.kind = goal_edit::script_type_word(goal.script);
    out.params_global = goal_edit::script_params_global(goal.script);
    out.name = goal.name;
    out.text = goal.text;
    out.win = goal.win;
    out.time = goal.time;
    out.count = goal.count;
    out.score = goal.score;
    out.reward = goal.reward;
    out.laps = goal.laps;
    out.pro_node = goal_edit::script_play_node(goal, 0);
    out.restart_node = goal_edit::script_play_node(goal, 1);
    for (std::size_t k = 2; k < goal.points.size(); ++k) {
        out.checkpoints.push_back(goal_edit::script_play_node(goal, static_cast<int>(k)));
    }
    out.collect = goal.collect;
    out.gaps = goal.gaps;
    out.trick_set = goal.trick_set;
    out.locked = !goal.unlocked_by.empty();
    for (const goal_edit::Goal& other : all) {
        if (other.script != goal_edit::ScriptType::kNone && rules::same_name(other.unlocked_by, goal.id)) {
            out.unlocks.push_back(other.id);
        }
    }
    auto shot = [](const std::string& camera, script_rules::Cam* cam) {
        for (const cameras::ViewCam& view : cameras::get_all()) {
            if (rules::same_name(view.name, camera)) {
                const V3 target = cameras::target_of(view.pos, view.angles, view.distance);
                const V3 offset = cameras::position_offset(view.pos, view.angles, view.distance);
                cam->target = {.x = target.x, .y = target.y, .z = target.z};
                cam->position = {.x = offset.x, .y = offset.y, .z = offset.z};
                return true;
            }
        }
        return false;
    };
    out.has_start_cam = !goal.start_cam.empty() && shot(goal.start_cam, &out.start_cam);
    out.has_win_cam = !goal.win_cam.empty() && shot(goal.win_cam, &out.win_cam);
    for (const Block& block : state().blocks) {
        if (!script_rules::when_is_goal(block.when) || !rules::same_name(block.goal, goal.id)) {
            continue;
        }
        const script_rules::GoalScript::Spawn spawn = {.script = block.id,
                                                       .object = is_trigger_name(block.owner) ? std::string() : block.owner};
        if (block.when == When::kGoalStarted) {
            out.on_start.push_back(spawn);
        } else if (block.when == When::kGoalWon) {
            out.on_won.push_back(spawn);
        } else {
            out.on_lost.push_back(spawn);
        }
    }
    for (const set_rules::SetOp& op : set_rules::start_ops(goal.owned)) {
        out.start_sets.push_back({.create = op.create, .set = op.set});
    }
    auto starts_on = [](const std::string& name) {
        const set_rules::Set* set = sets::find_set(name);
        return set == nullptr || set->starts_on;
    };
    for (const set_rules::SetOp& op : set_rules::end_ops(goal.owned, starts_on)) {
        out.end_sets.push_back({.create = op.create, .set = op.set});
    }
    out.keep_sets = goal.owned.keep;
    return out;
}

bool has_object_blocks()
{
    return std::ranges::any_of(state().blocks, [](const Block& block) { return script_rules::when_needs_object(block.when); });
}

// `own_bound`: the commands the file's own lines bind (the commands region leaves them out).
std::vector<script_rules::Region> regions_now(const std::set<std::string>& own_bound)
{
    script_rules::Writer writer;
    writer.path_nodes = path_nodes;
    writer.is_object = [](const std::string& name) { return !is_trigger_name(name); };
    writer.walks_path = walks_own_path;
    std::vector<script_rules::Region> regions;
    for (const Block& block : state().blocks) {
        regions.push_back(script_rules::block_region(block, writer));
    }
    if (has_object_blocks()) {
        regions.push_back(script_rules::setup_region(state().blocks));
    }
    const std::vector<goal_edit::Goal> goals = goal_edit::get_all();
    for (const goal_edit::Goal& goal : goals) {
        if (goal.script != goal_edit::ScriptType::kNone) {
            regions.push_back(script_rules::goal_region(goal_script(goal, goals)));
        }
    }
    if (!regions.empty()) {
        regions.insert(regions.begin(), script_rules::commands_region(regions, own_bound));
    }
    return regions;
}

// --- the files ---

bool file_time(const std::string& path, uint64_t* time)
{
    fs::FileStat stat;
    if (path.empty() || !fs::disk().stat(path.c_str(), &stat) || stat.folder) {
        return false;
    }
    *time = stat.write_time;
    return true;
}

std::string level_title()
{
    const level_props::Props& props = level_props::at_hand();
    return props.name.empty() ? "Edited level " + make_rules::key_text(state().key) : props.name;
}

// The regions written into the file - only when they or the file changed; a file that isn't there is made only when
// there is something to write, or `make` asks. False: not written (`why` says why).
bool write_regions(bool make, std::string* why_not = nullptr)
{
    const std::string path = ts_path();
    if (path.empty()) {
        if (why_not != nullptr) {
            *why_not = "no level";
        }
        return false;
    }
    std::string text;
    const bool exists = fs::read_text(path, &text);
    const std::string header = script_rules::file_header(level_title());
    const std::vector<script_rules::Region> regions = regions_now(script_text::own_bound_names(exists ? text : header));
    if (!exists && regions.empty() && !make) {
        state().status.by_hand.clear();
        return true;
    }
    const script_rules::Merged merged = script_rules::merge_file(exists ? text : std::string(), regions, header);
    if (!merged.ok) {
        state().status.failed = true;
        state().status.line = 0;
        state().status.error = "The script file can't be written: " + merged.why;
        get_log("level editor: script file %s - %s; not written", path.c_str(), merged.why.c_str());
        if (why_not != nullptr) {
            *why_not = state().status.error;
        }
        return false;
    }
    state().status.by_hand = merged.by_hand;
    std::erase(text, '\r');
    if (exists && merged.text == text) {
        return true;
    }
    std::string why;
    fs::disk().make_folder(layout::layouts_folder().c_str());
    if (!fs::write_whole(path, merged.text, {}, &why)) {
        get_log("level editor: ERROR - script file %s not written: %s", path.c_str(), why.c_str());
        if (why_not != nullptr) {
            *why_not = "the script file can't be written: " + why;
        }
        return false;
    }
    get_log("level editor: script file %s written (%u regions, %u edited by hand)", path.c_str(),
            static_cast<unsigned>(regions.size()), static_cast<unsigned>(merged.by_hand.size()));
    // (round EDSCRIPTPANEL) the Script panel's draft gets the same merge; no draft: the file's text - never asked about
    script_panel::regions_written(merged.text, regions, header);
    return true;
}

// What the file's text defines now (Status::defined) and its endless loops - read after each compile, done or failed;
// what is loaded (Status::scripts) changes only when a .qb is loaded.
void read_scripts_list()
{
    std::string text;
    const bool read = fs::read_text(ts_path(), &text);
    state().status.defined = read ? script_rules::script_names(text) : std::vector<std::string>{};
    // (round EDSCRIPT2) a hand-written loop that can never wait freezes the game, as it would the original
    auto is_command = [](const std::string& name) {
        const script::SymbolTableEntry* symbol = script::resolve_symbol(hash_of(name));
        return symbol != nullptr && symbol->type() == script::QbValueKind::kNativeFunc;
    };
    state().status.endless = read ? script_rules::endless_loops(text, is_command) : std::vector<std::string>{};
}

// The compiled .qb defined through the game's loader: `scripts`, those of the text it was compiled from (none given:
// the file's text as it is - a .qb found as new as its .ts).
bool load_compiled(const std::vector<std::string>* scripts = nullptr)
{
    std::string bytes;
    if (!fs::read_text(qb_path(), &bytes) || bytes.empty()) {
        get_log("level editor: ERROR - the script file's %s isn't readable", qb_path().c_str());
        return false;
    }
    std::vector<uint8_t> data(bytes.begin(), bytes.end());
    library::load_sounds_played(data); // (round EDCONTENT2: the sounds it plays, loaded if the level hasn't them)
    script::load_qb_data(loaded_name().c_str(), data, 0, 0, 0);
    state().status.loaded = true;
    state().run_due = true;
    read_scripts_list();
    state().status.scripts = scripts != nullptr ? *scripts : state().status.defined;
    get_log("level editor: script file %s defined (%u scripts)", qb_path().c_str(),
            static_cast<unsigned>(state().status.scripts.size()));
    return true;
}

bool tools_here()
{
    const std::string tools = import::tools_folder();
    return fs::disk().kind((tools + "\\node.exe").c_str()) == fs::PathKind::kFile &&
           fs::disk().kind((tools + "\\" + kCompileTool).c_str()) == fs::PathKind::kFile;
}

void start_compile(uint64_t ts_time)
{
    ScriptState& s = state();
    s.status.have_tools = tools_here();
    s.ts_time = ts_time; // (not tried again until the file changes)
    if (!s.status.have_tools) {
        s.status.failed = true;
        s.status.line = 0;
        s.status.error = "The editor's tools aren't installed (" + import::tools_folder() + ")";
        get_log("level editor: script file not compiled - %s", s.status.error.c_str());
        return;
    }
    const std::string folder = layout::layouts_folder();
    const std::string base = make_rules::key_text(s.key) + ".editor";
    sys::child_process::Command command;
    command.program = import::tools_folder() + "\\node.exe";
    command.arguments = {import::tools_folder() + "\\" + kCompileTool, base + ".ts", base + ".qb"};
    const std::string lang = game_folder_path("Data\\lang\\en.json");
    if (fs::disk().kind(lang.c_str()) == fs::PathKind::kFile) {
        command.arguments.insert(command.arguments.end(), {"--lang", lang});
    }
    command.folder = folder;
    command.environment = {{"NO_COLOR", "1"}, {"NODE_NO_WARNINGS", "1"}};
    std::string text;
    s.child_scripts = fs::read_text(ts_path(), &text) ? script_rules::script_names(text) : std::vector<std::string>{};
    std::string why;
    s.output.clear();
    s.child = sys::child_process::start(command, &why);
    s.child_ts_time = ts_time;
    s.status.compiling = s.child != 0;
    if (s.child == 0) {
        s.status.failed = true;
        s.status.error = "Couldn't start the editor's tools - " + why;
        get_log("level editor: script file - %s", s.status.error.c_str());
        return;
    }
    get_log("level editor: compiling %s\\%s.ts", folder.c_str(), base.c_str());
}

void finish_compile()
{
    ScriptState& s = state();
    s.output += sys::child_process::take_output(s.child);
    int code = 0;
    if (!sys::child_process::finished(s.child, &code)) {
        return;
    }
    sys::child_process::release(s.child);
    s.child = 0;
    s.status.compiling = false;
    if (code == 0) {
        s.status.failed = false;
        s.status.line = 0;
        s.status.error.clear();
        load_compiled(&s.child_scripts);
        return;
    }
    s.status.failed = true;
    int line = 0;
    std::string message;
    if (script_rules::parse_fault(s.output, &line, &message)) {
        s.status.line = line;
        s.status.error = message;
    } else {
        s.status.line = 0;
        std::string last = s.output;
        while (!last.empty() && (last.back() == '\n' || last.back() == '\r')) {
            last.pop_back();
        }
        const std::size_t cut = last.find_last_of('\n');
        s.status.error = cut == std::string::npos ? last : last.substr(cut + 1);
    }
    read_scripts_list();
    get_log("level editor: ERROR - the script file didn't compile (line %d): %s", s.status.line, s.status.error.c_str());
}

// --- running ---

bool goal_command(script::NativeFunction command, uint32_t goal)
{
    gsl::owner<script::Struct*> params = script::new_struct();
    params->put_name_key(checksums::Name{kName}, goal);
    const bool result = command(params, script::Context());
    params->get_clear();
    script::delete_struct(params);
    return result;
}

// False (and logged): no script of that name is loaded.
bool run_named(const std::string& name)
{
    if (!script::script_exists(hash_of(name))) {
        get_log("level editor: ERROR - the script file has no %s - not run", name.c_str());
        return false;
    }
    script::launch_script(name.c_str(), nullptr, nullptr, false);
    get_log("level editor: ran %s", name.c_str());
    return true;
}

// The goals added before a reload taken out of the goal manager (their pros too: InitializeGoal makes them again).
void remove_added_goals()
{
    for (const std::string& id : state().goals_added) {
        const uint32_t goal = hash_of(id);
        if (goal_command(&goals::cfunc_goal_manager_goal_exists, goal)) {
            if (goal_command(&goals::cfunc_goal_manager_goal_is_active, goal)) {
                goal_command(&goals::cfunc_goal_manager_deactivate_goal, goal);
            }
            goal_command(&goals::cfunc_goal_manager_remove_goal, goal);
        }
        objects::Entity* pro = objects::find_object(hash_of(id + "_play_pro"));
        if (pro && (pro->object_flags() & objects::kObjectFlagDead) == 0U) {
            pro->flag_as_dead();
        }
    }
    state().goals_added.clear();
}

void run_due_scripts()
{
    ScriptState& s = state();
    if (!s.status.loaded || live_now()) {
        return;
    }
    if (s.run_due) {
        s.run_due = false;
        if (has_object_blocks()) {
            run_named(script_rules::kSetupScript);
        }
        remove_added_goals(); // (a reload: added again from the new file)
    }
    for (const std::string& id : s.goals_wanted) {
        if (std::ranges::find(s.goals_added, id) != s.goals_added.end()) {
            continue;
        }
        s.goals_added.push_back(id);
        run_named(script_rules::goal_add_script(id));
        if (goal_command(&goals::cfunc_goal_manager_goal_exists, hash_of(id))) {
            get_log("level editor: script goal %s in play", id.c_str());
        } else {
            get_log("level editor: ERROR - script goal %s isn't in the goal manager after its add script", id.c_str());
        }
    }
}

void forget()
{
    ScriptState& s = state();
    if (s.child != 0) {
        sys::child_process::stop(s.child);
        sys::child_process::release(s.child);
        s.child = 0;
    }
    s.status = {};
    s.ts_time = 0;
    s.dirty = true;
    s.run_due = false;
    s.goals_added.clear();
}

// --- the layout's records (each change one undo step) ---

bool is_block_line(const std::string& line)
{
    std::istringstream in(line);
    std::string word;
    in >> word;
    return word == "block";
}

bool edit_blocks(const std::function<bool(std::vector<Block>*, layout::FileLoad*)>& change, const char* label,
                 std::string* message)
{
    std::string text;
    int line = 0;
    layout::FileLoad file;
    if (!layout::capture_text(&text) || !layout::get_take_in(text, &file, &line)) {
        *message = "Not in a level";
        return false;
    }
    std::vector<Block> blocks;
    for (const std::string& record : file.extra) {
        Block block;
        std::string why;
        if (is_block_line(record) && script_rules::read_block_record(record, &block, &why)) {
            blocks.push_back(block);
        }
    }
    if (!change(&blocks, &file)) {
        return false;
    }
    std::erase_if(file.extra, is_block_line);
    for (const Block& block : blocks) {
        file.extra.push_back(script_rules::block_record(block));
    }
    return apply_layout_step(layout::emit_out(file), label, message);
}

void queue(std::function<void()> action) { state().queue.push_back(std::move(action)); }

} // namespace

void prepare_all()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    layout::Extension extension;
    extension.keywords = {"block"};
    extension.capture = []() {
        std::vector<std::string> lines;
        for (const Block& block : state().blocks) {
            lines.push_back(script_rules::block_record(block));
        }
        return lines;
    };
    extension.apply = [](const std::vector<std::string>& lines) {
        state().blocks.clear();
        for (const std::string& line : lines) {
            Block block;
            std::string why;
            if (script_rules::read_block_record(line, &block, &why)) {
                if (std::ranges::none_of(state().blocks, [&](const Block& b) { return rules::same_name(b.id, block.id); })) {
                    state().blocks.push_back(block);
                }
            } else {
                get_log("level editor: a layout's block record isn't readable (%s) - skipped: %s", why.c_str(), line.c_str());
            }
        }
        state().dirty = true;
        state().run_due = state().status.loaded; // (the handlers set again on the objects as they are now)
        if (!state().blocks.empty()) {
            get_log("level editor: the layout's %u blocks in place", static_cast<unsigned>(state().blocks.size()));
        }
    };
    extension.reset = []() {
        state().blocks.clear();
        state().dirty = true;
    };
    layout::add_extension(extension);
}

std::string ts_path()
{
    const uint32_t key = layout::copy_key();
    return key == 0U ? std::string() : layout::layouts_folder() + "\\" + make_rules::key_text(key) + ".editor.ts";
}

std::string qb_path()
{
    const uint32_t key = layout::copy_key();
    return key == 0U ? std::string() : layout::layouts_folder() + "\\" + make_rules::key_text(key) + ".editor.qb";
}

const Status& status() { return state().status; }

void tick()
{
    ScriptState& s = state();
    const uint32_t key = layout::copy_key();
    if (key != s.key) {
        forget();
        s.key = key;
        s.goals_wanted.clear();
    }
    if (!script_rules::may_use_file(key, layout::copy_play_refused() != nullptr, layout::editing_copy())) {
        return;
    }
    if (s.child != 0) {
        finish_compile();
    }
    const uint32_t now = platform::ticks_ms();
    if (s.child == 0 && (s.dirty || now >= s.next_generate)) {
        s.dirty = false;
        s.next_generate = now + kGenerateEveryMs;
        write_regions(false);
    }
    if (s.child == 0 && now >= s.next_look) {
        s.next_look = now + kLookEveryMs;
        uint64_t ts_time = 0;
        if (file_time(ts_path(), &ts_time) && ts_time != s.ts_time) {
            uint64_t qb_time = 0;
            if (!s.status.loaded && file_time(qb_path(), &qb_time) && qb_time >= ts_time) {
                s.ts_time = ts_time; // (compiled already: as it is - no tools needed)
                load_compiled();
            } else {
                start_compile(ts_time);
            }
        }
    }
    run_due_scripts();
}

bool reload_now(std::string* why_not)
{
    const bool written = write_regions(true, why_not);
    state().ts_time = 0; // (compiled again even if it didn't change)
    state().next_look = 0;
    return written;
}

void kickoff() { state().dirty = true; }

void halt()
{
    state().dirty = true;
    state().run_due = state().status.loaded;
}

void play_goals(const std::vector<std::string>& ids)
{
    state().goals_wanted = ids;
    state().dirty = true;
    if (ids.empty()) {
        state().goals_added.clear(); // (goal_edit took them out)
    }
}

void ensure_file() { write_regions(true); }

bool edit_script(std::string* message)
{
    const std::string path = ts_path();
    if (path.empty()) {
        *message = "Not in a level";
        return false;
    }
    write_regions(true);
    const std::wstring file = wide(path);
    const std::wstring quoted = L"\"" + file + L"\"";
    const std::string editor = setting("script_editor");
    HINSTANCE opened = nullptr;
    if (!editor.empty()) {
        opened = ShellExecuteW(nullptr, L"open", wide(editor).c_str(), quoted.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        opened = ShellExecuteW(nullptr, L"edit", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(opened) <= kShellOk) { // (a .ts with no edit verb - often a video file's: Notepad)
            opened = ShellExecuteW(nullptr, L"open", L"notepad.exe", quoted.c_str(), nullptr, SW_SHOWNORMAL);
        }
    }
    if (reinterpret_cast<INT_PTR>(opened) <= kShellOk) {
        *message = "Couldn't open the script";
        get_log("level editor: ERROR - %s not opened (ShellExecute %d)", path.c_str(),
                static_cast<int>(reinterpret_cast<INT_PTR>(opened)));
        return false;
    }
    *message = "Script open - save it to reload";
    get_log("level editor: script file %s opened", path.c_str());
    return true;
}

const std::vector<Block>& blocks() { return state().blocks; }

bool add_block(const std::string& owner, When when, std::string* id, std::string* message)
{
    const bool trigger = is_trigger_name(owner);
    if (!script_rules::valid_name(owner) || (!trigger && !is_object_name(owner))) {
        *message = "Pick an object or a trigger";
        return false;
    }
    if (script_rules::when_needs_object(when) && trigger) {
        *message = "That needs an object";
        return false;
    }
    if (when == When::kEntered && !trigger) {
        *message = "That needs a trigger";
        return false;
    }
    std::string made;
    const bool ok = edit_blocks(
        [&](std::vector<Block>* blocks, layout::FileLoad* file) {
            Block block;
            block.id = script_rules::fresh_block_id(*blocks);
            block.owner = owner;
            block.when = when;
            if (when == When::kEvent) {
                block.event = "ED_" + owner;
            }
            made = block.id;
            blocks->push_back(block);
            if (when == When::kEntered) {
                // (the trigger runs the block: Run a Script with its script - in the same undo step)
                for (triggers::Placed& placed : file->triggers) {
                    if (rules::same_name(placed.spec.name, owner)) {
                        placed.spec.kind = triggers::Kind::kScripts;
                        placed.spec.script = block.id;
                    }
                }
            }
            return true;
        },
        "Add Block", message);
    if (ok) {
        *id = made;
        *message = "Block added";
        get_log("level editor: block %s on %s (%s)", made.c_str(), owner.c_str(), script_rules::when_word(when));
    }
    return ok;
}

bool set_block(const Block& changed, std::string* message)
{
    bool same = false;
    const bool ok = edit_blocks(
        [&](std::vector<Block>* blocks, layout::FileLoad* /*file*/) {
            for (Block& block : *blocks) {
                if (rules::same_name(block.id, changed.id)) {
                    same = script_rules::same_block(block, changed);
                    block = changed;
                    return !same;
                }
            }
            *message = "No such block";
            return false;
        },
        "Edit Block", message);
    if (same) {
        *message = "No change";
    }
    return ok;
}

bool delete_block(const std::string& id, std::string* message)
{
    const bool ok = edit_blocks(
        [&](std::vector<Block>* blocks, layout::FileLoad* /*file*/) {
            const auto removed = std::erase_if(*blocks, [&](const Block& block) { return rules::same_name(block.id, id); });
            if (removed == 0) {
                *message = "No such block";
            }
            return removed != 0;
        },
        "Delete Block", message);
    if (ok) {
        *message = "Block deleted";
    }
    return ok;
}

bool take_back(const std::string& region, std::string* message)
{
    std::string text;
    if (!fs::read_text(ts_path(), &text)) {
        *message = "No script file";
        return false;
    }
    if (!script_rules::drop_region(&text, region)) {
        *message = "Nothing to write again";
        return false;
    }
    script_panel::region_taken_back(region); // (the Script panel's draft loses its hand edit too: Write Again asked)
    std::string why;
    if (!fs::write_whole(ts_path(), text, {}, &why)) {
        *message = "The script can't be written";
        return false;
    }
    write_regions(true); // (written again from the editor's records)
    *message = "Written again from the blocks";
    get_log("level editor: script file region %s written again (the hand edit dropped)", region.c_str());
    return true;
}

std::vector<std::string> file_scripts() { return state().status.defined; }

std::vector<Problem> problems()
{
    std::vector<Problem> out;
    const Status& s = state().status;
    if (s.failed) {
        out.push_back({.error = true,
                       .text = s.line > 0 ? "Script line " + std::to_string(s.line) + ": " + s.error : "Script: " + s.error,
                       .node = {},
                       .line = s.line,
                       .region = {}});
    }
    for (const std::string& region : s.by_hand) {
        out.push_back({.error = false, .text = "Script: " + region + " edited by hand - the editor leaves it", .node = {}, .line = 0, .region = region});
    }
    for (const std::string& where : s.endless) {
        out.push_back({.error = true, .text = "Script: " + where + " loops for ever without a wait - the game would freeze",
                       .node = {},
                       .line = script_text::line_in(where),
                       .region = {}});
    }
    script_rules::Facts facts;
    facts.is_object = is_object_name;
    facts.is_trigger = is_trigger_name;
    const std::vector<goal_edit::Goal> goals = goal_edit::get_all();
    facts.is_goal = [&](const std::string& id) {
        return std::ranges::any_of(goals, [&](const goal_edit::Goal& goal) {
            return goal.script != goal_edit::ScriptType::kNone && rules::same_name(goal.id, id);
        });
    };
    facts.is_counter_goal = [&](const std::string& id) {
        return std::ranges::any_of(goals, [&](const goal_edit::Goal& goal) {
            return goal.script == goal_edit::ScriptType::kCounter && rules::same_name(goal.id, id);
        });
    };
    facts.has = object_has;
    for (const Block& block : state().blocks) {
        const std::string why = script_rules::block_problem(block, facts);
        if (!why.empty()) {
            out.push_back({.error = false, .text = "Block " + block.id + ": " + why, .node = block.owner, .line = 0, .region = "block " + block.id});
        }
    }
    return out;
}

void tick_frame()
{
    std::vector<std::function<void()>> actions;
    actions.swap(state().queue);
    for (const auto& action : actions) {
        action();
    }
}

// --- the Inspector's Scripts section ---

namespace {

float field_width() { return ImGui::GetFontSize() * kFieldEms; }

// A name typed, applied when let go.
void name_box(const char* label, std::string* value, bool* changed)
{
    std::array<char, kBoxSize> box{};
    text::format_to(box, "%s", value->c_str());
    ImGui::SetNextItemWidth(field_width());
    ImGui::InputText(label, box.data(), box.size());
    if (ImGui::IsItemDeactivatedAfterEdit() && *value != box.data()) {
        *value = box.data();
        *changed = true;
    }
}

void number_box(const char* label, float* value, bool* changed)
{
    ImGui::SetNextItemWidth(field_width());
    ImGui::InputFloat(label, value);
    *changed |= ImGui::IsItemDeactivatedAfterEdit();
}

// (round EDSCRIPT2) A move / path of the owner: a ped walks on along its own path afterwards (Step::walk_on). Not for
// another object's move (not waited for).
void walk_on_box(Step* step, bool* changed)
{
    if (!step->target.empty()) {
        *changed |= step->walk_on;
        step->walk_on = false;
        return;
    }
    *changed |= ImGui::Checkbox(lang::tr("Then Walk On"), &step->walk_on);
    ImGui::SetItemTooltip("%s", lang::tr("A ped stops for the move, then carries on along its path - back on the ground: a walking ped keeps to it"));
}

void step_editor(Step* step, bool* changed, bool* removed)
{
    ImGui::SetNextItemWidth(field_width());
    if (ImGui::BeginCombo("##do", lang::tr(script_rules::do_title(step->what)))) {
        for (int k = 0; k < script_rules::kDos; ++k) {
            const auto what = static_cast<Do>(k);
            if (ImGui::Selectable(lang::tr(script_rules::do_title(what)), what == step->what)) {
                step->what = what;
                *changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("X")) {
        *removed = true;
    }
    const char* on_label = lang::tr("On (blank: this)");
    switch (step->what) {
    case Do::kAnim:
        name_box(lang::tr("Animation"), &step->name, changed);
        *changed |= ImGui::Checkbox(lang::tr("Loop"), &step->cycle);
        name_box(on_label, &step->target, changed);
        break;
    case Do::kSound:
        name_box(lang::tr("Sound"), &step->name, changed);
        name_box(on_label, &step->target, changed);
        break;
    case Do::kPath:
        name_box(lang::tr("First Node"), &step->name, changed);
        number_box(lang::tr("Speed (mph)"), &step->amount, changed);
        name_box(on_label, &step->target, changed);
        walk_on_box(step, changed);
        break;
    case Do::kMove: {
        std::array<float, 3> offset = {step->offset.x, step->offset.y, step->offset.z};
        ImGui::SetNextItemWidth(field_width());
        if (ImGui::InputFloat3(lang::tr("By"), offset.data())) {
            step->offset = {.x = core::at(offset, 0), .y = core::at(offset, 1), .z = core::at(offset, 2)};
        }
        *changed |= ImGui::IsItemDeactivatedAfterEdit();
        number_box(lang::tr("Speed (mph)"), &step->amount, changed);
        name_box(on_label, &step->target, changed);
        walk_on_box(step, changed);
        break;
    }
    case Do::kSetOn:
    case Do::kSetOff:
        name_box(lang::tr("Set"), &step->name, changed);
        break;
    case Do::kSend:
        name_box(lang::tr("Event"), &step->name, changed);
        name_box(lang::tr("To"), &step->target, changed);
        break;
    case Do::kCount:
        name_box(lang::tr("Goal"), &step->name, changed);
        break;
    case Do::kSay: {
        std::array<char, kSayBoxSize> box{};
        text::format_to(box, "%s", step->text.c_str());
        ImGui::SetNextItemWidth(field_width());
        ImGui::InputText(lang::tr("Line"), box.data(), box.size());
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            step->text = script_rules::clean_say(box.data());
            *changed = true;
        }
        break;
    }
    case Do::kWait:
        number_box(lang::tr("Seconds"), &step->amount, changed);
        break;
    }
}

void block_editor(const Block& shown)
{
    Block block = shown;
    bool changed = false;
    ImGui::PushID(block.id.c_str());
    const std::string title = block.id + ": " + block.owner + " - " + lang::tr(script_rules::when_title(block.when));
    if (ImGui::TreeNode("##block", "%s", title.c_str())) {
        if (block.when == When::kNear || block.when == When::kTouched) {
            number_box(lang::tr("Radius (feet)"), &block.radius, &changed);
        }
        if (block.when == When::kEvent) {
            name_box(lang::tr("Event"), &block.event, &changed);
        } else if (script_rules::when_is_goal(block.when)) {
            name_box(lang::tr("Goal"), &block.goal, &changed);
        }
        std::size_t remove_at = block.steps.size();
        for (std::size_t i = 0; i < block.steps.size(); ++i) {
            bool removed = false;
            ImGui::PushID(static_cast<int>(i));
            step_editor(&core::at(block.steps, i), &changed, &removed);
            ImGui::PopID();
            if (removed) {
                remove_at = i;
            }
        }
        if (remove_at < block.steps.size()) {
            block.steps.erase(block.steps.begin() + static_cast<std::ptrdiff_t>(remove_at));
            changed = true;
        }
        if (ImGui::SmallButton(lang::tr("Add Step"))) {
            block.steps.push_back({.what = Do::kWait, .amount = 1.0F});
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Show Code"))) {
            const std::string region = "block " + block.id;
            queue([region] { script_panel::open_at_region(region); });
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Delete Block"))) {
            const std::string id = block.id;
            queue([id] {
                std::string message;
                delete_block(id, &message);
                hud::get_message(message);
            });
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    if (changed) {
        for (Step& step : block.steps) {
            if ((step.what == Do::kMove || step.what == Do::kPath) && !(step.amount > 0.0F && step.amount <= kMaxSpeed)) {
                step.amount = script_rules::kDefaultSpeed;
            }
        }
        if (!(block.radius > 0.0F)) {
            block.radius = script_rules::kDefaultRadius;
        }
        queue([block] {
            std::string message;
            if (!set_block(block, &message) && message != "No change") {
                hud::get_message(message);
            }
        });
    }
}

} // namespace

void inspector_section(ImFont* mono, ImFont* small_font)
{
    ImGui::Spacing();
    ImGui::Separator();
    if (!ImGui::CollapsingHeader(lang::tr("Scripts###scripts"))) {
        return;
    }
    const Status& s = state().status;
    if (ImGui::Button(lang::tr("Edit Script"))) {
        queue([] { script_panel::edit_script(); }); // (the Script panel, or the outside program - Preferences)
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Reload"))) {
        queue([] { reload_now(); });
    }
    ImGui::PushFont(small_font);
    if (s.compiling) {
        gui::text_disabled("%s", lang::tr("Compiling..."));
    } else if (s.failed) {
        const std::string where = s.line > 0 ? std::string(lang::tr("Line")) + " " + std::to_string(s.line) + ": " : std::string();
        gui::text_wrapped("%s%s", where.c_str(), s.error.c_str());
    } else if (s.loaded) {
        gui::text_disabled("%s %d", lang::tr("Scripts loaded:"), static_cast<int>(s.scripts.size()));
    }
    for (const std::string& region : s.by_hand) {
        ImGui::PushID(region.c_str());
        gui::text_disabled("%s %s", region.c_str(), lang::tr("(edited by hand)"));
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Show Code"))) {
            const std::string key = region;
            queue([key] { script_panel::open_at_region(key); });
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Write Again"))) {
            const std::string key = region;
            queue([key] {
                std::string message;
                take_back(key, &message);
                hud::get_message(message);
            });
        }
        ImGui::PopID();
    }
    ImGui::PopFont();
    // A new block on the object or trigger named.
    ImGui::SetNextItemWidth(field_width());
    ImGui::InputText(lang::tr("Owner"), state().owner_box.data(), state().owner_box.size());
    ImGui::SetNextItemWidth(field_width());
    if (ImGui::BeginCombo("##when", lang::tr(script_rules::when_title(static_cast<When>(state().new_when))))) {
        for (int k = 0; k < script_rules::kWhens; ++k) {
            if (ImGui::Selectable(lang::tr(script_rules::when_title(static_cast<When>(k))), k == state().new_when)) {
                state().new_when = k;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("New Block"))) {
        const std::string owner = state().owner_box.data();
        const auto when = static_cast<When>(state().new_when);
        queue([owner, when] {
            std::string id;
            std::string message;
            add_block(owner, when, &id, &message);
            hud::get_message(message);
        });
    }
    ImGui::PushFont(mono);
    for (const Block& block : state().blocks) {
        block_editor(block);
    }
    ImGui::PopFont();
}

// --- automation ---

std::string automation(const std::vector<std::string>& words)
{
    // words: "script", <verb>, ...
    const std::string verb = words.size() > 1 ? words.at(1) : std::string("status");
    const Status& s = state().status;
    auto joined = [&](std::size_t from) {
        std::string out;
        for (std::size_t i = from; i < words.size(); ++i) {
            out += (out.empty() ? "" : " ") + words.at(i);
        }
        return out;
    };
    std::string message;
    if (verb == "status") {
        std::string out = "ok file=" + (ts_path().empty() ? std::string("-") : ts_path()) + " loaded=" + (s.loaded ? "1" : "0") +
                          " compiling=" + (s.compiling ? "1" : "0") + " failed=" + (s.failed ? "1" : "0");
        if (s.failed) {
            out += " line=" + std::to_string(s.line) + " error=" + s.error;
        }
        return out + " blocks=" + std::to_string(state().blocks.size()) + " scripts=" + std::to_string(s.scripts.size()) +
               " byhand=" + std::to_string(s.by_hand.size()) + " goals=" + std::to_string(state().goals_added.size());
    }
    if (verb == "gap") {
        // (EDSCRIPT2: a gap between two nodes, its ends on rail points / pieces - level_editor_gap_wizard.h)
        return gap_wizard::automation(std::vector<std::string>(words.begin() + 1, words.end()));
    }
    if (verb == "write" || verb == "reload") {
        // (written - the compile follows: `script status` says how it went)
        return reload_now(&message) ? "ok written" : "refused: " + message;
    }
    if (verb == "edit") {
        return edit_script(&message) ? "ok " + message : "refused: " + message;
    }
    if (verb == "panel") {
        // (`script panel line=<n>`: a bare last number of an `fe editor` command is taken as its timeout -
        // devtools/automation_parse.cpp - so the line is named)
        if (ts_path().empty()) {
            return "refused: no level"; // (the panel would show "No level")
        }
        if (words.size() > 2 && words.at(2).starts_with("line=")) {
            script_panel::open_at_line(std::atoi(words.at(2).c_str() + 5));
        } else {
            script_panel::open();
        }
        return "ok panel";
    }
    if (verb == "scripts") {
        // what is loaded; then what the file's text defines that isn't (it doesn't compile yet)
        std::string list;
        for (const std::string& name : s.scripts) {
            list += " " + name;
        }
        std::string waiting;
        for (const std::string& name : s.defined) {
            if (std::ranges::find(s.scripts, name) == s.scripts.end()) {
                waiting += " " + name;
            }
        }
        return "ok" + list + (waiting.empty() ? std::string() : " | not loaded:" + waiting);
    }
    if (verb == "problems") {
        const std::vector<Problem> found = problems();
        std::string list;
        for (const Problem& problem : found) {
            list += " | " + problem.text;
        }
        return "ok " + std::to_string(found.size()) + list;
    }
    if (verb == "takeback" && words.size() > 3) {
        return take_back(words.at(2) + " " + words.at(3), &message) ? "ok " + message : "refused: " + message;
    }
    // goal add <type>: a new script goal where the view looks (its id back); goal set <id> count|name|text <value>.
    if (verb == "goal" && words.size() > 3 && words.at(2) == "add") {
        goal_edit::ScriptType type = goal_edit::ScriptType::kNone;
        if (!goal_edit::script_type_of(words.at(3), &type)) {
            return "refused: no goal type " + words.at(3);
        }
        const std::vector<goal_edit::Goal> before = goal_edit::get_all();
        if (!goal_edit::fabricate_script(type)) {
            return "refused: no view";
        }
        for (const goal_edit::Goal& goal : goal_edit::get_all()) {
            if (std::ranges::none_of(before, [&](const goal_edit::Goal& old) { return old.id == goal.id; })) {
                return "ok " + goal.id;
            }
        }
        return "refused: not made";
    }
    if (verb == "goal" && words.size() > 5 && words.at(2) == "set") {
        const std::string& id = words.at(3);
        const std::string& field = words.at(4);
        for (goal_edit::Goal goal : goal_edit::get_all()) {
            if (goal.id != id) {
                continue;
            }
            if (field == "count") {
                goal.count = std::atoi(words.at(5).c_str());
            } else if (field == "name") {
                goal.name = joined(5);
            } else if (field == "text") {
                goal.text = joined(5);
            } else {
                return "refused: goal set <id> count|name|text <value>";
            }
            return goal_edit::get_edit(id, goal, true) ? "ok " + goal_edit::write_record(goal) : "refused: not changed";
        }
        return "refused: no goal " + id;
    }
    if (verb == "run" && words.size() > 2) {
        if (live_now()) {
            return "refused: editing";
        }
        return run_named(words.at(2)) ? "ok ran" : "refused: no script " + words.at(2) + " is loaded";
    }
    if (verb == "blocks") {
        std::string list;
        for (const Block& block : state().blocks) {
            list += " | " + script_rules::block_record(block);
        }
        return "ok " + std::to_string(state().blocks.size()) + list;
    }
    if (verb == "block" && words.size() > 3) {
        const std::string& what = words.at(2);
        const std::string& id = words.at(3);
        if (what == "add" && words.size() > 4) {
            When when = When::kNear;
            if (!script_rules::when_from_word(words.at(4), &when)) {
                return "refused: no when called " + words.at(4);
            }
            std::string made;
            if (!add_block(id, when, &made, &message)) {
                return "refused: " + message;
            }
            if (words.size() > 5) {
                for (const Block& block : state().blocks) {
                    if (block.id == made) {
                        Block changed = block;
                        if (when == When::kEvent) {
                            changed.event = words.at(5);
                        } else if (script_rules::when_is_goal(when)) {
                            changed.goal = words.at(5);
                        } else {
                            changed.radius = std::strtof(words.at(5).c_str(), nullptr);
                        }
                        if (!set_block(changed, &message)) {
                            return "refused: " + made + " made, its " + words.at(5) + " not set - " + message;
                        }
                        break;
                    }
                }
            }
            return "ok " + made;
        }
        const Block* found = nullptr;
        for (const Block& block : state().blocks) {
            if (rules::same_name(block.id, id)) {
                found = &block;
            }
        }
        if (!found) {
            return "refused: no block " + id;
        }
        Block changed = *found;
        if (what == "step") {
            Step step;
            std::string why;
            if (!script_rules::read_step(joined(4), &step, &why)) {
                return "refused: " + why;
            }
            changed.steps.push_back(step);
            return set_block(changed, &message) ? "ok " + script_rules::block_record(changed) : "refused: " + message;
        }
        if (what == "clear") {
            changed.steps.clear();
            return set_block(changed, &message) ? "ok cleared" : "refused: " + message;
        }
        if (what == "delete") {
            return delete_block(id, &message) ? "ok deleted" : "refused: " + message;
        }
        if (what == "show") {
            return "ok " + script_rules::block_record(*found);
        }
    }
    return "refused: script status|write|reload|edit|panel [line]|scripts|problems|blocks|block add <owner> <when> [arg]|"
           "block step <id> <step>|block clear <id>|block delete <id>|block show <id>|takeback <kind> <key>|run <script>|"
           "goal add <type>|goal set <id> count|name|text <value>";
}

} // namespace frontend::level_editor::script_file
