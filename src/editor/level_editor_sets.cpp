// NOT ORIGINAL - the level editor's sets (level_editor_sets.h).

#include "editor/level_editor_sets.h"
#include "editor/level_editor_lang.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_goals.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_names.h"
#include "editor/level_editor_node_create.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_set_rules.h"
#include "engine/script/cscript.h"
#include "engine/script/load.h"
#include "engine/script/qb.h"
#include "imgui.h"
#include "platform/run_log.h"

namespace frontend::level_editor::sets {

namespace {

using set_rules::Set;

constexpr const char* kScriptsFile = "editor\\thug2_decomp_sets.qb";
constexpr const char* kInstallScript = "ed_goalsets_install";
constexpr int kBitsPerByte = 8;
constexpr std::size_t kNameBoxSize = 32;

struct SetsState {
    std::vector<Set> sets;
    std::vector<std::string> pieces;       // setpiece: the copies in sets (their LevelGeometry nodes' names)
    std::vector<std::string> previewed;    // "Show as in goal": taken away while editing (not saved)
    std::vector<GoalHooks> hooks;          // the goals in play that own sets
    std::vector<uint8_t> defined;          // the scripts' QB as loaded last
    std::vector<std::function<void()>> queue;
    std::array<char, kNameBoxSize> new_name{};
};

SetsState& state()
{
    static core::NoDestroy<SetsState> sets_state;
    return sets_state.get();
}

uint32_t hash_of(const std::string& name) { return checksums::hash_from_text(name.c_str()); }

bool same(const std::string& a, const std::string& b) { return rules::same_name(a, b); }

std::string on_script(const std::string& set) { return "ed_set_on_" + set; }
std::string off_script(const std::string& set) { return "ed_set_off_" + set; }

bool starts_on(const std::string& name)
{
    const Set* set = find_set(name);
    return set == nullptr || set->starts_on;
}

// --- the scripts (QB tokens: engine/script/qb.h) ---

struct Writer {
    std::vector<uint8_t> out;
    std::vector<std::pair<uint32_t, std::string>> names;

    void byte(script::QbToken token) { out.push_back(script::token_byte(token)); }
    void put4(uint32_t value)
    {
        for (int i = 0; i < 4; ++i) {
            out.push_back(static_cast<uint8_t>(value >> (kBitsPerByte * i)));
        }
    }
    void name(const std::string& text)
    {
        const uint32_t checksum = hash_of(text);
        byte(script::QbToken::kName);
        put4(checksum);
        if (std::ranges::none_of(names, [&](const auto& entry) { return entry.first == checksum; })) {
            names.emplace_back(checksum, text);
        }
    }
    void line() { byte(script::QbToken::kEndOfLine); }
    void string_value(const std::string& text)
    {
        byte(script::QbToken::kString);
        put4(static_cast<uint32_t>(text.size() + 1));
        out.insert(out.end(), text.begin(), text.end());
        out.push_back(0);
    }
    // create prefix="<set>" / kill prefix="<set>": the engine's prefix is the part of a node's name before a '_' (a
    // prefix= given as a string is hashed whole - "Ramps_" would find nothing; the levels write prefix="MorningOff")
    void op(const set_rules::SetOp& set_op)
    {
        name(set_op.create ? "create" : "kill");
        name("prefix");
        byte(script::QbToken::kEquals);
        string_value(set_op.set);
        line();
    }
    void begin(const std::string& script)
    {
        byte(script::QbToken::kScriptStart);
        name(script);
        line();
    }
    void end()
    {
        byte(script::QbToken::kScriptEnd);
        line();
    }
    // if GoalManager_HasWonGoal name=<goal> (nothing) else <ops> endif - the jumps as the trigger scripts write them
    // (level_editor_triggers_records.cpp proxim_body).
    void unless_won(const std::string& goal, const std::vector<set_rules::SetOp>& ops)
    {
        byte(script::QbToken::kShortIf);
        const std::size_t if_offset = out.size();
        out.push_back(0);
        out.push_back(0);
        name("GoalManager_HasWonGoal");
        name("name");
        byte(script::QbToken::kEquals);
        name(goal);
        line();
        byte(script::QbToken::kShortElse);
        const std::size_t else_offset = out.size();
        out.push_back(0);
        out.push_back(0);
        line();
        const auto to_else = static_cast<uint16_t>(else_offset + 2 - if_offset);
        core::at(out, if_offset) = static_cast<uint8_t>(to_else);
        core::at(out, if_offset + 1) = static_cast<uint8_t>(to_else >> kBitsPerByte);
        for (const set_rules::SetOp& set_op : ops) {
            op(set_op);
        }
        byte(script::QbToken::kEndIf);
        const auto to_end = static_cast<uint16_t>(out.size() - else_offset);
        core::at(out, else_offset) = static_cast<uint8_t>(to_end);
        core::at(out, else_offset + 1) = static_cast<uint8_t>(to_end >> kBitsPerByte);
        line();
    }
    // SpawnScript <script>, then (in the spawned script) Wait 1 gameframe - a goal's win is recorded only after its
    // deactivate hook has run (Objective::win: disengage, then mark_won - the original's order), so a keep goal's end
    // hook looks a frame later.
    void spawn(const std::string& script)
    {
        name("SpawnScript");
        name(script);
        line();
    }
    void wait_a_frame()
    {
        name("Wait");
        byte(script::QbToken::kInteger);
        put4(1);
        name("gameframe");
        line();
    }
    // GoalManager_EditGoal name=<goal> params={goal_start_script=<start> goal_deactivate_script=<end>}: the goal's own
    // start / deactivate hooks (goal_utilities.qb's goal_start / goal_deactivate call them) - Create-a-Goal's goals have
    // none of their own.
    void hooks_of(const GoalHooks& goal)
    {
        name("GoalManager_EditGoal");
        name("name");
        byte(script::QbToken::kEquals);
        name(goal.goal_id);
        name("params");
        byte(script::QbToken::kEquals);
        byte(script::QbToken::kStructStart);
        name("goal_start_script");
        byte(script::QbToken::kEquals);
        name(start_hook(goal.index));
        name("goal_deactivate_script");
        byte(script::QbToken::kEquals);
        name(end_hook(goal.index));
        byte(script::QbToken::kStructEnd);
        line();
    }
    std::vector<uint8_t> finish()
    {
        for (const auto& [checksum, text] : names) {
            byte(script::QbToken::kChecksumName);
            put4(checksum);
            out.insert(out.end(), text.begin(), text.end());
            out.push_back(0);
        }
        out.push_back(0);
        return out;
    }
};

// The sets' scripts and the goals' hooks, defined (loaded again only when they changed).
void write_scripts()
{
    if (state().sets.empty() && state().hooks.empty()) {
        return;
    }
    Writer writer;
    for (const Set& set : state().sets) {
        writer.begin(on_script(set.name));
        writer.op({.create = true, .set = set.name});
        writer.end();
        writer.begin(off_script(set.name));
        writer.op({.create = false, .set = set.name});
        writer.end();
    }
    for (const GoalHooks& goal : state().hooks) {
        writer.begin(start_hook(goal.index));
        for (const set_rules::SetOp& set_op : set_rules::start_ops(goal.sets)) {
            writer.op(set_op);
        }
        writer.end();
        writer.begin(end_hook(goal.index));
        const std::vector<set_rules::SetOp> back = set_rules::end_ops(goal.sets, starts_on);
        if (goal.sets.keep) {
            writer.spawn(end_hook(goal.index) + "_won");
        } else {
            for (const set_rules::SetOp& set_op : back) {
                writer.op(set_op);
            }
        }
        writer.end();
        if (goal.sets.keep) {
            writer.begin(end_hook(goal.index) + "_won");
            writer.wait_a_frame();
            writer.unless_won(goal.goal_id, back);
            writer.end();
        }
    }
    writer.begin(kInstallScript);
    for (const GoalHooks& goal : state().hooks) {
        writer.hooks_of(goal);
    }
    writer.end();
    std::vector<uint8_t> file = writer.finish();
    if (file == state().defined) {
        return;
    }
    script::load_qb_data(kScriptsFile, file, 0, 0, 0);
    state().defined = file;
    get_log("level editor: sets' scripts defined (%u sets, %u goals' hooks)", static_cast<unsigned>(state().sets.size()),
            static_cast<unsigned>(state().hooks.size()));
}

void run(const std::string& script)
{
    write_scripts();
    if (!script::script_exists(hash_of(script))) {
        get_log("level editor: ERROR - the sets' script %s isn't defined - not run", script.c_str());
        return;
    }
    script::launch_script(script.c_str(), nullptr, nullptr, false);
    get_log("level editor: ran %s", script.c_str());
}

// --- the pieces: a set's copies and their level geometry nodes ---

// A piece's copy is there: made this load, and shown - or taken away by its set (not deleted).
bool piece_live(const std::string& piece)
{
    const uint32_t checksum = hash_of(piece);
    return scenery::is_clone(checksum) && (!scenery::get_hidden(checksum) || keeps_hidden(checksum));
}

node_create::Spec piece_spec(const std::string& piece)
{
    node_create::Spec spec;
    spec.name = piece;
    spec.cls = "LevelGeometry";
    spec.owned = true;
    node_create::Prop created{.type = node_create::Prop::kFlag, .key = ""};
    created.text = "CreatedAtStart";
    spec.extra.push_back(created);
    return spec;
}

// The pieces' nodes as the copies are now: one for each copy that's there (a copy deleted since takes its node with
// it - Create would show it again in play), none left for a copy that's gone.
void sync_pieces()
{
    std::vector<uint32_t> drop;
    std::vector<node_create::Spec> make;
    for (const std::string& piece : state().pieces) {
        const bool live = piece_live(piece);
        const bool has_node = node_create::is_added(hash_of(piece));
        if (live && !has_node) {
            make.push_back(piece_spec(piece));
        } else if (!live && has_node) {
            drop.push_back(hash_of(piece));
        }
    }
    if (!drop.empty()) {
        node_create::drop_out_all(drop);
    }
    if (!make.empty()) {
        std::string message;
        node_create::create_all(make, &message);
    }
}

// --- the layout's text, changed and put in place (one undo step) ---

struct Edit {
    layout::FileLoad file;
    std::vector<std::pair<std::string, std::string>> renames;
};

bool begin_edit(Edit* edit, std::string* message)
{
    std::string text;
    int line = 0;
    if (!layout::capture_text(&text) || !layout::get_take_in(text, &edit->file, &line)) {
        *message = "Not in a level";
        return false;
    }
    return true;
}

bool finish_edit(const Edit& edit, const char* label, std::string* message)
{
    const std::string text = names::renamed(layout::emit_out(edit.file), edit.renames);
    return apply_layout_step(text, label, message);
}

bool is_word_line(const std::string& line, const char* word)
{
    std::istringstream in(line);
    std::string first;
    return (in >> first) && first == word;
}

// The file's sets / pieces (its extension lines) read, and written back in their place.
std::vector<Set> file_sets(const layout::FileLoad& file)
{
    std::vector<Set> out;
    for (const std::string& line : file.extra) {
        Set set;
        if (set_rules::read_set_record(line, &set)) {
            out.push_back(set);
        }
    }
    return out;
}
std::vector<std::string> file_pieces(const layout::FileLoad& file)
{
    std::vector<std::string> out;
    for (const std::string& line : file.extra) {
        std::string piece;
        if (set_rules::read_piece_record(line, &piece)) {
            out.push_back(piece);
        }
    }
    return out;
}
void put_records(layout::FileLoad* file, const std::vector<Set>& sets_now, const std::vector<std::string>& pieces)
{
    std::erase_if(file->extra, [](const std::string& line) { return is_word_line(line, "nodeset") || is_word_line(line, "setpiece"); });
    for (const Set& set : sets_now) {
        file->extra.push_back(set_rules::set_record(set));
    }
    for (const std::string& piece : pieces) {
        file->extra.push_back(set_rules::piece_record(piece));
    }
}

// What a selected node is, for a set: a chain point drawn by the editor (its whole chain goes), a proximity node or a
// sound emitter of the editor's; null when it can be a member.
const char* why_not_member(const nodes::Elem& node)
{
    if (!node.added) {
        return "The level's own nodes can't join a set - copy it first";
    }
    if (const char* fixed = names::why_fixed(node.name)) {
        return fixed;
    }
    switch (node.family) {
    case nodes::Family::kRail:
    case nodes::Family::kLadder:
        return nullptr;
    default:
        break;
    }
    static const uint32_t kProxim = hash_of("ProximNode");
    static const uint32_t kEmitter = hash_of("EmitterObject");
    if (node.cls == kProxim || node.cls == kEmitter) {
        return nullptr;
    }
    return "Sets switch rails, ladders, ledges, proximity nodes, sounds and scenery";
}

// The names of the nodes a selected node brings into a set: a chain's every point (each one the editor's).
bool member_nodes(const nodes::Elem& node, std::vector<std::string>* out, std::string* message)
{
    if (const char* why = why_not_member(node)) {
        *message = why;
        return false;
    }
    std::vector<uint32_t> points = {node.name};
    if (node.family == nodes::Family::kRail || node.family == nodes::Family::kLadder) {
        points = chains::chain_of(node.name);
    }
    for (const uint32_t point : points) {
        const std::string name = names::added_name(point);
        if (name.empty()) {
            *message = "Part of the level's own rail - copy it first";
            return false;
        }
        out->push_back(name);
    }
    return true;
}

std::string fresh_piece(const std::string& set, const std::vector<std::string>& taken_now)
{
    return node_create::fresh_name(set + "_piece", [&](const std::string& name) {
        return node_create::name_taken(name) ||
               std::ranges::any_of(taken_now, [&](const std::string& other) { return same(other, name); });
    });
}

std::string piece_of_sector(uint32_t sector, const std::vector<std::string>& pieces)
{
    for (const std::string& piece : pieces) {
        if (hash_of(piece) == sector) {
            return piece;
        }
    }
    return "";
}

// Scenery into `set` (each piece a copy named in it - a level piece's place taken by its copy, the piece hidden).
void scenery_into(Edit* edit, const std::string& set, const std::vector<uint32_t>& sectors, std::vector<std::string>* pieces)
{
    std::vector<std::string> made;
    for (const uint32_t sector : sectors) {
        const std::string old_piece = piece_of_sector(sector, *pieces);
        const std::string piece = fresh_piece(set, made);
        made.push_back(piece);
        auto clone = std::ranges::find_if(edit->file.clones, [&](const layout::CloneRecord& record) { return record.id == sector; });
        if (clone != edit->file.clones.end()) {
            clone->id = hash_of(piece); // (a copy already: the same copy, named in the set)
            std::erase_if(*pieces, [&](const std::string& other) { return same(other, old_piece); });
        } else {
            layout::CloneRecord record;
            record.source = sector;
            for (const scenery::SectorState& moved : edit->file.sectors) {
                if (moved.checksum == sector) {
                    record.placement = moved.placement; // (where the piece is now)
                }
            }
            record.id = hash_of(piece);
            edit->file.clones.push_back(record);
            auto moved = std::ranges::find_if(edit->file.sectors, [&](const scenery::SectorState& entry) { return entry.checksum == sector; });
            if (moved != edit->file.sectors.end()) {
                moved->hidden = true;
            } else {
                edit->file.sectors.push_back({.checksum = sector, .placement = {}, .hidden = true});
            }
        }
        pieces->push_back(piece);
    }
}

void queue_with_message(std::function<bool(std::string*)> action);

} // namespace

// --- the sets ---

const std::vector<Set>& all_sets() { return state().sets; }

const Set* find_set(const std::string& name)
{
    for (const Set& set : state().sets) {
        if (same(set.name, name)) {
            return &set;
        }
    }
    return nullptr;
}

std::vector<std::string> set_names()
{
    std::vector<std::string> out;
    for (const Set& set : state().sets) {
        out.push_back(set.name);
    }
    return out;
}

std::vector<std::string> members(const std::string& set)
{
    std::vector<std::string> out;
    for (const node_create::Spec& spec : node_create::at_hand()) {
        if (set_rules::is_member(spec.name, set) && !spec.owned) {
            out.push_back(spec.name);
        }
    }
    for (const chains::Point& point : chains::at_hand().points) {
        // (a chain's point is in the overlay's list too: once)
        if (set_rules::is_member(point.name, set) &&
            std::ranges::none_of(out, [&](const std::string& name) { return same(name, point.name); })) {
            out.push_back(point.name);
        }
    }
    for (const std::string& piece : state().pieces) {
        if (set_rules::is_member(piece, set) &&
            std::ranges::none_of(out, [&](const std::string& name) { return same(name, piece); })) {
            out.push_back(piece);
        }
    }
    return out;
}

void prepare_all()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    layout::Extension extension;
    extension.keywords = {"nodeset", "setpiece"};
    extension.capture = []() {
        std::vector<std::string> lines;
        for (const Set& set : state().sets) {
            lines.push_back(set_rules::set_record(set));
        }
        for (const std::string& piece : state().pieces) {
            if (piece_live(piece)) {
                lines.push_back(set_rules::piece_record(piece));
            }
        }
        return lines;
    };
    extension.apply = [](const std::vector<std::string>& lines) {
        state().sets.clear();
        state().pieces.clear();
        for (const std::string& line : lines) {
            Set set;
            std::string piece;
            if (set_rules::read_set_record(line, &set)) {
                if (find_set(set.name) == nullptr) {
                    state().sets.push_back(set);
                }
            } else if (set_rules::read_piece_record(line, &piece)) {
                script::note_qb_name(hash_of(piece), piece.c_str());
                state().pieces.push_back(piece);
            } else {
                get_log("level editor: a layout's set record isn't readable - skipped: %s", line.c_str());
            }
        }
        sync_pieces();
        write_scripts();
        std::erase_if(state().previewed, [](const std::string& name) { return find_set(name) == nullptr; });
        if (!live_now()) {
            // (the edited copy played: each set as it starts)
            for (const Set& set : state().sets) {
                if (!set.starts_on) {
                    run(off_script(set.name));
                }
            }
        } else {
            for (const std::string& name : state().previewed) {
                run(off_script(name));
            }
        }
        if (!state().sets.empty()) {
            get_log("level editor: the layout's %u sets in place (%u pieces)", static_cast<unsigned>(state().sets.size()),
                    static_cast<unsigned>(state().pieces.size()));
        }
    };
    extension.reset = []() {
        state().sets.clear();
        state().pieces.clear(); // (the goals' hooks stay: the goals in play say them again - define_goal_hooks)
    };
    layout::add_extension(extension);
}

bool make_set(const std::string& name, bool on, std::string* message)
{
    std::string why;
    if (!set_rules::valid_set_name(name, &why)) {
        *message = why;
        return false;
    }
    if (find_set(name) != nullptr) {
        *message = "There's a set called " + name + " already";
        return false;
    }
    for (const nodes::Elem& node : nodes::get_all()) {
        const char* text = object_edit::get_name_of(node.name);
        if (!node.added && text && set_rules::is_member(text, name)) {
            *message = std::string("The level has nodes named ") + name + "_ already";
            return false;
        }
    }
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    std::vector<Set> sets_now = file_sets(edit.file);
    sets_now.push_back({.name = name, .starts_on = on});
    put_records(&edit.file, sets_now, file_pieces(edit.file));
    if (!finish_edit(edit, "New Set", message)) {
        return false;
    }
    *message = "Set " + name + " made";
    return true;
}

bool delete_set(const std::string& name, std::string* message)
{
    const Set* set = find_set(name);
    if (!set) {
        *message = "No set called " + name;
        return false;
    }
    const std::string kept = set->name;
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    const std::vector<std::string> names_now = set_names();
    for (const std::string& member : members(kept)) {
        if (std::ranges::none_of(state().pieces, [&](const std::string& piece) { return same(piece, member); })) {
            edit.renames.emplace_back(member, set_rules::name_out_of_set(member, names_now));
        }
    }
    std::vector<Set> sets_now = file_sets(edit.file);
    std::erase_if(sets_now, [&](const Set& other) { return same(other.name, kept); });
    std::vector<std::string> pieces = file_pieces(edit.file);
    std::erase_if(pieces, [&](const std::string& piece) { return set_rules::is_member(piece, kept); });
    put_records(&edit.file, sets_now, pieces);
    for (goal_edit::Goal& goal : edit.file.goals) {
        std::erase_if(goal.owned.appear, [&](const std::string& other) { return same(other, kept); });
        std::erase_if(goal.owned.hidden, [&](const std::string& other) { return same(other, kept); });
    }
    if (!finish_edit(edit, "Delete Set", message)) {
        return false;
    }
    *message = "Set " + kept + " deleted";
    return true;
}

bool rename_set(const std::string& name, const std::string& to, std::string* message)
{
    const Set* set = find_set(name);
    if (!set) {
        *message = "No set called " + name;
        return false;
    }
    std::string why;
    if (!set_rules::valid_set_name(to, &why)) {
        *message = why;
        return false;
    }
    if (find_set(to) != nullptr && !same(to, name)) {
        *message = "There's a set called " + to + " already";
        return false;
    }
    const std::string old = set->name;
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    for (const std::string& member : members(old)) {
        edit.renames.emplace_back(member, to + member.substr(old.size()));
    }
    std::vector<Set> sets_now = file_sets(edit.file);
    for (Set& other : sets_now) {
        if (same(other.name, old)) {
            other.name = to;
        }
    }
    std::vector<std::string> pieces = file_pieces(edit.file);
    for (std::string& piece : pieces) {
        if (set_rules::is_member(piece, old)) {
            piece = to + piece.substr(old.size());
        }
    }
    put_records(&edit.file, sets_now, pieces);
    for (goal_edit::Goal& goal : edit.file.goals) {
        for (std::vector<std::string>* list : {&goal.owned.appear, &goal.owned.hidden}) {
            for (std::string& other : *list) {
                if (same(other, old)) {
                    other = to;
                }
            }
        }
    }
    if (!finish_edit(edit, "Rename Set", message)) {
        return false;
    }
    *message = "Set renamed " + to;
    return true;
}

bool set_starts_on(const std::string& name, bool on, std::string* message)
{
    const Set* set = find_set(name);
    if (!set) {
        *message = "No set called " + name;
        return false;
    }
    if (set->starts_on == on) {
        *message = on ? "Already on at start" : "Already off at start";
        return false;
    }
    const std::string kept = set->name;
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    std::vector<Set> sets_now = file_sets(edit.file);
    for (Set& other : sets_now) {
        if (same(other.name, kept)) {
            other.starts_on = on;
        }
    }
    put_records(&edit.file, sets_now, file_pieces(edit.file));
    if (!finish_edit(edit, on ? "Set On at Start" : "Set Off at Start", message)) {
        return false;
    }
    *message = kept + (on ? " is there at the start" : " starts off");
    return true;
}

bool add_selection(const std::string& name, std::string* message)
{
    const Set* set = find_set(name);
    if (!set) {
        *message = "No set called " + name;
        return false;
    }
    const std::string kept = set->name;
    const edit::Selected selected = edit::get_selection();
    if (selected.ids.empty()) {
        *message = "Select something first";
        return false;
    }
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    std::vector<std::string> pieces = file_pieces(edit.file);
    const std::vector<std::string> names_now = set_names();
    int count = 0;
    if (selected.kind == edit::Kind::kScenery) {
        scenery_into(&edit, kept, selected.ids, &pieces);
        count = static_cast<int>(selected.ids.size());
    } else if (selected.kind == edit::Kind::kElem) {
        const int index = nodes::get_find(selected.ids.front());
        if (index < 0) {
            *message = "Select something first";
            return false;
        }
        std::vector<std::string> node_names;
        if (!member_nodes(core::at(nodes::get_all(), index), &node_names, message)) {
            return false;
        }
        for (const std::string& node : node_names) {
            if (!set_rules::is_member(node, kept)) {
                edit.renames.emplace_back(node, set_rules::name_in_set(node, kept, names_now));
                ++count;
            }
        }
    } else {
        *message = "Sets take scenery, rails, ladders, ledges, proximity nodes and sounds";
        return false;
    }
    if (count == 0) {
        *message = "Already in " + kept;
        return false;
    }
    put_records(&edit.file, file_sets(edit.file), pieces);
    if (!finish_edit(edit, "Add to Set", message)) {
        return false;
    }
    *message = "Added to " + kept;
    return true;
}

bool remove_selection(std::string* message)
{
    const edit::Selected selected = edit::get_selection();
    if (selected.ids.empty()) {
        *message = "Select something first";
        return false;
    }
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    std::vector<std::string> pieces = file_pieces(edit.file);
    const std::vector<std::string> names_now = set_names();
    int count = 0;
    if (selected.kind == edit::Kind::kScenery) {
        for (const uint32_t sector : selected.ids) {
            const std::string piece = piece_of_sector(sector, pieces);
            if (!piece.empty()) {
                std::erase_if(pieces, [&](const std::string& other) { return same(other, piece); });
                ++count; // (the copy stays where it is, no longer in a set)
            }
        }
    } else if (selected.kind == edit::Kind::kElem) {
        const int index = nodes::get_find(selected.ids.front());
        std::vector<std::string> node_names;
        if (index >= 0 && member_nodes(core::at(nodes::get_all(), index), &node_names, message)) {
            for (const std::string& node : node_names) {
                if (!set_rules::set_of(node, names_now).empty()) {
                    std::string out = set_rules::name_out_of_set(node, names_now);
                    if (node_create::name_taken(out)) {
                        out = node_create::fresh_name(out + "_", [](const std::string& other) { return node_create::name_taken(other); });
                    }
                    edit.renames.emplace_back(node, out);
                    ++count;
                }
            }
        }
    }
    if (count == 0) {
        *message = "Not in a set";
        return false;
    }
    put_records(&edit.file, file_sets(edit.file), pieces);
    if (!finish_edit(edit, "Remove from Set", message)) {
        return false;
    }
    *message = "Taken out of its set";
    return true;
}

bool preview(const std::string& name, bool shown, std::string* message)
{
    const Set* set = find_set(name);
    if (!set || !live_now()) {
        *message = set ? "Only while editing" : "No set called " + name;
        return false;
    }
    const std::string kept = set->name;
    std::erase_if(state().previewed, [&](const std::string& other) { return same(other, kept); });
    if (!shown) {
        state().previewed.push_back(kept);
    }
    run(shown ? on_script(kept) : off_script(kept));
    *message = kept + (shown ? " shown" : " taken away, as in its goal");
    return true;
}

bool previewed_off(const std::string& name)
{
    return std::ranges::any_of(state().previewed, [&](const std::string& other) { return same(other, name); });
}

bool keeps_hidden(uint32_t sector)
{
    for (const std::string& piece : state().pieces) {
        if (hash_of(piece) == sector) {
            const std::string set = set_rules::set_of(piece, set_names());
            return !live_now() || previewed_off(set);
        }
    }
    return false;
}

void kickoff()
{
    state().previewed.clear();
    // (each set there first: a piece its set took away while the copy played looks like a deleted copy once editing -
    // sync_pieces would drop its node, and Create would find nothing to bring back)
    for (const Set& set : state().sets) {
        run(on_script(set.name)); // (everything there to edit)
    }
    sync_pieces();
}

void halt()
{
    state().previewed.clear();
    sync_pieces();
    write_scripts();
    for (const Set& set : state().sets) {
        run(set.starts_on ? on_script(set.name) : off_script(set.name));
    }
    if (!state().sets.empty()) {
        get_log("level editor: %u sets as they start", static_cast<unsigned>(state().sets.size()));
    }
}

void define_goal_hooks(const std::vector<GoalHooks>& goals)
{
    state().hooks = goals;
    if (!goals.empty()) {
        run(kInstallScript);
        get_log("level editor: %u goals own sets - their hooks set", static_cast<unsigned>(goals.size()));
    }
}

bool link_goal(const std::string& goal_id, const std::string& name, Link link, std::string* message)
{
    const Set* set = find_set(name);
    if (!set) {
        *message = "No set called " + name;
        return false;
    }
    const std::string kept = set->name;
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    auto goal = std::ranges::find_if(edit.file.goals, [&](const goal_edit::Goal& other) { return other.id == goal_id; });
    if (goal == edit.file.goals.end()) {
        *message = "No goal " + goal_id;
        return false;
    }
    std::erase_if(goal->owned.appear, [&](const std::string& other) { return same(other, kept); });
    std::erase_if(goal->owned.hidden, [&](const std::string& other) { return same(other, kept); });
    if (link == Link::kAppear) {
        goal->owned.appear.push_back(kept);
    } else if (link == Link::kHidden) {
        goal->owned.hidden.push_back(kept);
    }
    // (a set that appears during a goal isn't there before it; one hidden during it is)
    std::vector<Set> sets_now = file_sets(edit.file);
    for (Set& other : sets_now) {
        if (same(other.name, kept) && link != Link::kNone) {
            other.starts_on = link == Link::kHidden;
        }
    }
    put_records(&edit.file, sets_now, file_pieces(edit.file));
    if (!finish_edit(edit, "Goal Set", message)) {
        return false;
    }
    *message = link == Link::kAppear   ? kept + " appears during the goal"
               : link == Link::kHidden ? kept + " is hidden during the goal"
                                       : kept + " no longer in the goal";
    return true;
}

bool set_keep(const std::string& goal_id, bool keep, std::string* message)
{
    Edit edit;
    if (!begin_edit(&edit, message)) {
        return false;
    }
    auto goal = std::ranges::find_if(edit.file.goals, [&](const goal_edit::Goal& other) { return other.id == goal_id; });
    if (goal == edit.file.goals.end()) {
        *message = "No goal " + goal_id;
        return false;
    }
    goal->owned.keep = keep;
    if (!finish_edit(edit, "Keep After Beating", message)) {
        return false;
    }
    *message = keep ? "Sets stay once it's beaten" : "Sets go back after the goal";
    return true;
}

Link link_of(const goal_edit::Goal& goal, const std::string& name)
{
    if (std::ranges::any_of(goal.owned.appear, [&](const std::string& other) { return same(other, name); })) {
        return Link::kAppear;
    }
    if (std::ranges::any_of(goal.owned.hidden, [&](const std::string& other) { return same(other, name); })) {
        return Link::kHidden;
    }
    return Link::kNone;
}

void goal_section(const goal_edit::Goal& goal)
{
    if (state().sets.empty()) {
        return;
    }
    if (!ImGui::TreeNodeEx(lang::tr("Sets###goalSets"), ImGuiTreeNodeFlags_SpanAvailWidth)) {
        return;
    }
    const std::string id = goal.id;
    for (const Set& set : state().sets) {
        const std::string name = set.name;
        ImGui::PushID(name.c_str());
        int link = static_cast<int>(link_of(goal, name));
        ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine();
        bool changed = ImGui::RadioButton(lang::tr("Off"), &link, static_cast<int>(Link::kNone));
        ImGui::SameLine();
        changed |= ImGui::RadioButton(lang::tr("Appears"), &link, static_cast<int>(Link::kAppear));
        if (ImGui::IsItemHovered()) {
            gui::tooltip("There only while the goal runs");
        }
        ImGui::SameLine();
        changed |= ImGui::RadioButton(lang::tr("Hidden"), &link, static_cast<int>(Link::kHidden));
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Gone while the goal runs");
        }
        if (changed) {
            const auto chosen = static_cast<Link>(link);
            queue_with_message([id, name, chosen](std::string* message) { return link_goal(id, name, chosen, message); });
        }
        ImGui::PopID();
    }
    bool keep = goal.owned.keep;
    if (ImGui::Checkbox(lang::tr("Keep After Beating"), &keep)) {
        queue_with_message([id, keep](std::string* message) { return set_keep(id, keep, message); });
    }
    ImGui::TreePop();
}

std::string start_hook(int index) { return "ed_goalsets_" + std::to_string(index) + "_start"; }
std::string end_hook(int index) { return "ed_goalsets_" + std::to_string(index) + "_end"; }

void tick_frame()
{
    std::vector<std::function<void()>> queue;
    queue.swap(state().queue);
    for (auto& action : queue) {
        action();
    }
}

namespace {

void queue_with_message(std::function<bool(std::string*)> action)
{
    state().queue.emplace_back([action = std::move(action)] {
        std::string message;
        action(&message);
        if (!message.empty()) {
            hud::get_message(message);
        }
    });
}

} // namespace

void outliner_section(ImFont* small_font)
{
    ImGui::Spacing();
    std::array<char, kNameBoxSize + 16> header{};
    text::format_to(header, "%s (%d)###setsSection", lang::tr("Sets"), static_cast<int>(state().sets.size()));
    const bool open = ImGui::TreeNodeEx(header.data(), ImGuiTreeNodeFlags_SpanAvailWidth);
    if (!open) {
        return;
    }
    if (small_font) {
        ImGui::PushFont(small_font);
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5F);
    ImGui::InputTextWithHint("##newset", lang::tr("Set name"), state().new_name.data(), state().new_name.size());
    ImGui::SameLine();
    if (ImGui::SmallButton(lang::tr("New Set"))) {
        const std::string name = state().new_name.data();
        queue_with_message([name](std::string* message) { return make_set(name, false, message); });
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Starts off - a goal brings it in");
    }
    if (state().sets.empty()) {
        gui::text_disabled("No sets");
    }
    for (const Set& set : state().sets) {
        const std::string name = set.name;
        const std::vector<std::string> list = members(name);
        ImGui::PushID(name.c_str());
        const bool set_open = ImGui::TreeNodeEx("##set", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap,
                                                "%s (%d)", name.c_str(), static_cast<int>(list.size()));
        ImGui::SameLine();
        bool on = set.starts_on;
        if (ImGui::Checkbox(lang::tr("On at Start"), &on)) {
            queue_with_message([name, on](std::string* message) { return set_starts_on(name, on, message); });
        }
        ImGui::SameLine();
        bool shown = !previewed_off(name);
        if (ImGui::Checkbox(lang::tr("Show"), &shown)) {
            queue_with_message([name, shown](std::string* message) { return preview(name, shown, message); });
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Off: see the level as its goal leaves it");
        }
        if (set_open) {
            if (ImGui::SmallButton(lang::tr("Add Selection"))) {
                queue_with_message([name](std::string* message) { return add_selection(name, message); });
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Remove Selection"))) {
                queue_with_message([](std::string* message) { return remove_selection(message); });
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Rename"))) {
                const std::string to = state().new_name.data();
                queue_with_message([name, to](std::string* message) { return rename_set(name, to, message); });
            }
            if (ImGui::IsItemHovered()) {
                gui::tooltip("To the name typed above");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Delete"))) {
                queue_with_message([name](std::string* message) { return delete_set(name, message); });
            }
            for (const std::string& member : list) {
                if (ImGui::Selectable(member.c_str())) {
                    const uint32_t id = hash_of(member);
                    state().queue.emplace_back([id] { go_to_thing(id); });
                }
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (small_font) {
        ImGui::PopFont();
    }
    ImGui::TreePop();
}

std::string automation(const std::vector<std::string>& words)
{
    // words: "set", <verb>, ...
    const std::string verb = words.size() > 1 ? core::at(words, 1) : std::string();
    const auto arg = [&](std::size_t i) { return words.size() > i ? core::at(words, i) : std::string(); };
    std::string message;
    bool done = false;
    if (verb == "list") {
        std::string out = "ok " + std::to_string(state().sets.size()) + " sets";
        for (const Set& set : state().sets) {
            out += "; " + set.name + (set.starts_on ? " on" : " off") + (previewed_off(set.name) ? " (hidden)" : "") + " " +
                   std::to_string(members(set.name).size());
            get_log("level editor: set %s %s - %u members", set.name.c_str(), set.starts_on ? "on" : "off",
                    static_cast<unsigned>(members(set.name).size()));
        }
        return out;
    }
    if (verb == "probe") {
        // (each piece of the set as the game has it now: shown or taken away - its prefix's create / kill seen)
        std::string out = "ok";
        for (const std::string& piece : state().pieces) {
            if (set_rules::is_member(piece, arg(2))) {
                const bool gone = scenery::get_hidden(hash_of(piece));
                out += " " + piece + (gone ? "=gone" : "=there");
                get_log("level editor: set piece %s %s", piece.c_str(), gone ? "taken away" : "there");
            }
        }
        return out;
    }
    if (!live_now() && verb != "list" && verb != "members" && verb != "run") {
        return "refused: only while editing";
    }
    if (verb == "members") {
        std::string out = "ok";
        for (const std::string& member : members(arg(2))) {
            out += " " + member;
        }
        return out;
    }
    if (verb == "make") {
        done = make_set(arg(2), arg(3) == "on", &message);
    } else if (verb == "delete") {
        done = delete_set(arg(2), &message);
    } else if (verb == "rename") {
        done = rename_set(arg(2), arg(3), &message);
    } else if (verb == "start") {
        done = set_starts_on(arg(2), arg(3) == "on", &message);
    } else if (verb == "add") {
        done = add_selection(arg(2), &message);
    } else if (verb == "remove") {
        done = remove_selection(&message);
    } else if (verb == "select") {
        // (a test's selection: a node, object or sector by name, or 8 hex digits)
        const std::string& which = arg(2);
        const bool hex = which.size() == 8 && std::ranges::all_of(which, [](char letter) {
                             return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f') ||
                                    (letter >= 'A' && letter <= 'F');
                         });
        const uint32_t id = hex ? static_cast<uint32_t>(std::strtoul(which.c_str(), nullptr, 16)) : hash_of(which);
        return go_to_thing(id) ? "ok selected " + which : "error: nothing called " + which;
    } else if (verb == "rail") {
        // (a test's rail: x,y,z for each point - drawn and selected, as the Add Rail tool makes one)
        std::vector<V3> points;
        for (std::size_t i = 2; i < words.size(); ++i) {
            V3 point{};
            if (std::sscanf(core::at(words, i).c_str(), "%f,%f,%f", &point.x, &point.y, &point.z) != 3) {
                return "error: rail x,y,z x,y,z ...";
            }
            points.push_back(point);
        }
        uint32_t select = 0;
        if (points.size() < 2 || !chains::add_rail(points, 0, &message, &select)) {
            return "refused: " + (message.empty() ? std::string("two points at least") : message);
        }
        const std::string first = names::added_name(select);
        get_log("level editor: a test's rail drawn - %s", first.c_str());
        return "ok rail " + first;
    } else if (verb == "link") {
        const std::string how = arg(4);
        const Link link = how == "appear" ? Link::kAppear : how == "hidden" ? Link::kHidden : Link::kNone;
        done = link_goal(arg(2), arg(3), link, &message);
    } else if (verb == "keep") {
        done = set_keep(arg(2), arg(3) == "on", &message);
    } else if (verb == "preview") {
        done = preview(arg(2), arg(3) == "on", &message);
    } else if (verb == "run") {
        // (a set's own script run now, as a goal's hook would: on / off - a test's way to see the engine's create / kill)
        if (find_set(arg(2)) == nullptr) {
            return "error: no set " + arg(2);
        }
        run(arg(3) == "on" ? on_script(find_set(arg(2))->name) : off_script(find_set(arg(2))->name));
        return "ok ran " + std::string(arg(3) == "on" ? "create" : "kill") + " prefix=" + find_set(arg(2))->name;
    } else {
        return "error: set list|members <set>|make <name> [on|off]|delete <set>|rename <set> <to>|start <set> on|off|"
               "add <set>|remove|link <goal> <set> appear|hidden|none|keep <goal> on|off|preview <set> on|off|"
               "run <set> on|off";
    }
    return (done ? "ok " : "refused: ") + message;
}

} // namespace frontend::level_editor::sets
