// NOT ORIGINAL - the level editor's node names (level_editor_names.h).

#include "editor/level_editor_names.h"
#include "editor/level_editor_lang.h"

#include <algorithm>
#include <array>
#include <functional>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_goals.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_node_create.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_set_rules.h"
#include "imgui.h"
#include "platform/run_log.h"

namespace frontend::level_editor::names {

namespace {

uint32_t hash_of(const std::string& name) { return checksums::hash_from_text(name.c_str()); }

bool starts_with(const std::string& text, const char* start)
{
    const std::string prefix(start);
    return text.size() >= prefix.size() && rules::same_name(text.substr(0, prefix.size()), prefix);
}

} // namespace

std::string added_name(uint32_t node)
{
    for (const node_create::Spec& spec : node_create::at_hand()) {
        if (hash_of(spec.name) == node) {
            return spec.owned ? std::string() : spec.name; // (an owned node: its module's - a goal's, a set's piece)
        }
    }
    for (const chains::Point& point : chains::at_hand().points) {
        if (hash_of(point.name) == node) {
            return point.name;
        }
    }
    return "";
}

const char* why_fixed(uint32_t node)
{
    const std::string name = added_name(node);
    if (name.empty()) {
        return "The level's own nodes keep their names";
    }
    if (goal_edit::is_goal_point(node) || starts_with(name, "TRG_EditedGoal")) {
        return "Named by its goal";
    }
    if (starts_with(name, "TRG_CTF_") || node_create::is_lobby_flag(name)) {
        return "The game finds it by this name";
    }
    return nullptr;
}

const char* why_not_name(const std::string& to, const std::vector<std::string>& renaming)
{
    if (!node_create::valid_name(to)) {
        return "Letters, numbers and _ only (63 at most)";
    }
    if (std::ranges::any_of(renaming, [&](const std::string& name) { return rules::same_name(name, to); })) {
        return nullptr; // (one of the names being changed now: free once it is)
    }
    if (node_create::name_taken(to)) {
        return "That name is taken";
    }
    return nullptr;
}

std::string renamed(const std::string& text, const std::vector<std::pair<std::string, std::string>>& pairs)
{
    // (through a name no layout has first, so that a swap - a to b, b to a - doesn't merge them)
    std::string out = text;
    std::vector<std::string> middles;
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        const std::string middle = "ed_renaming_" + std::to_string(i) + "_x";
        middles.push_back(middle);
        out = set_rules::renamed_in_text(out, core::at(pairs, i).first, middle, hash_of(core::at(pairs, i).first), hash_of(middle));
    }
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        out = set_rules::renamed_in_text(out, core::at(middles, i), core::at(pairs, i).second, hash_of(core::at(middles, i)), hash_of(core::at(pairs, i).second));
    }
    return out;
}

bool rename(const std::vector<std::pair<std::string, std::string>>& pairs, const char* label, std::string* message)
{
    if (pairs.empty()) {
        *message = "Nothing to rename";
        return false;
    }
    std::vector<std::string> from;
    for (const auto& [old_name, new_name] : pairs) {
        from.push_back(old_name);
    }
    for (const auto& [old_name, new_name] : pairs) {
        if (const char* why = why_not_name(new_name, from)) {
            *message = std::string(why) + ": " + new_name;
            return false;
        }
    }
    std::string text;
    if (!layout::capture_text(&text)) {
        *message = "Not in a level";
        return false;
    }
    if (!apply_layout_step(renamed(text, pairs), label, message)) {
        return false;
    }
    for (const auto& [old_name, new_name] : pairs) {
        get_log("level editor: renamed %s to %s", old_name.c_str(), new_name.c_str());
    }
    *message = pairs.size() == 1 ? "Renamed " + pairs.front().second
                                 : "Renamed " + std::to_string(pairs.size()) + " nodes";
    return true;
}

bool rename_node(uint32_t node, const std::string& to, std::string* message)
{
    if (const char* why = why_fixed(node)) {
        *message = why;
        return false;
    }
    const std::string name = added_name(node);
    if (rules::same_name(name, to)) {
        *message = "Same name";
        return false;
    }
    return rename({{name, to}}, "Rename", message);
}

namespace {

uint32_t key_of(const char* name) { return hash_of(name); }

bool is_identity_key(uint32_t key)
{
    for (const char* name : {"Name", "Class", "Type", "Pos", "Angles", "Links"}) {
        if (key == key_of(name)) {
            return true;
        }
    }
    return false;
}

const node_create::Spec* added_spec(uint32_t node, const node_create::LinkChain& specs)
{
    for (const node_create::Spec& spec : specs) {
        if (hash_of(spec.name) == node) {
            return &spec;
        }
    }
    return nullptr;
}

// A chain's point (a rail's, a path's, a ladder's): its own tools keep its fields.
bool same_name_class(const node_create::Spec& spec)
{
    return chains::is_chain_class(spec.cls);
}

// The node record's own keys for this kind of node.
bool in_node_record(const node_create::Spec& spec, uint32_t key)
{
    node_create::Kind kind{};
    if (!node_create::kind_of(spec, &kind)) {
        return false;
    }
    switch (kind) {
    case node_create::Kind::kSpawn:
    case node_create::Kind::kTeamSpawn:
        return key == key_of("restart_types");
    case node_create::Kind::kLight:
        return key == key_of("Color") || key == key_of("Brightness") || key == key_of("InnerRadius") ||
               key == key_of("OuterRadius");
    case node_create::Kind::kSound:
    case node_create::Kind::kProximityNode:
        return key == key_of("Radius");
    default:
        return false;
    }
}

std::vector<std::string> split_list(const std::string& text)
{
    std::vector<std::string> out;
    std::string word;
    for (const char letter : text + ",") {
        if (letter == ',' || letter == ' ' || letter == '\t') {
            if (!word.empty()) {
                out.push_back(word);
            }
            word.clear();
        } else {
            word.push_back(letter);
        }
    }
    return out;
}

} // namespace

namespace {

struct NamesState {
    std::vector<std::function<void()>> queue;
    uint32_t typing_for = 0;
    std::array<char, 64> typed{};
};

NamesState& names_state()
{
    static core::NoDestroy<NamesState> state;
    return state.get();
}

} // namespace

void name_row(uint32_t node)
{
    const std::string name = added_name(node);
    if (name.empty()) {
        return;
    }
    NamesState& state = names_state();
    if (state.typing_for != node) {
        state.typing_for = node;
        state.typed = {};
        std::copy_n(name.begin(), std::min(name.size(), state.typed.size() - 1), state.typed.begin());
    }
    const char* why = why_fixed(node);
    ImGui::BeginDisabled(why != nullptr);
    const bool entered = ImGui::InputText(lang::tr("Name##addedName"), state.typed.data(), state.typed.size(),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank);
    const bool left = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::EndDisabled();
    if (why != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", why);
    }
    const std::string to = state.typed.data();
    if ((entered || left) && !to.empty() && to != name) {
        state.queue.emplace_back([node, to] {
            std::string message;
            rename_node(node, to, &message);
            names_state().typing_for = 0; // (shown again from the node's name now)
            hud::get_message(message);
        });
    }
}

void tick_frame()
{
    std::vector<std::function<void()>> queue;
    queue.swap(names_state().queue);
    for (auto& action : queue) {
        action();
    }
}

const std::vector<std::string>& restart_type_names()
{
    // (the restart types the game reads - nodes.cpp restart_type_bit: one-player, two-player, any multiplayer game,
    // HORSE, CTF, team games, King of the Hill and the generic ones)
    static const std::vector<std::string> kNames = {"Player1", "Player2",       "MultiPlayer", "Horse",
                                                    "CTF",     "Team",          "KingOfTheHill", "Generic"};
    return kNames;
}

AddedField added_field(uint32_t node, uint32_t key, const char** why)
{
    static const char* kNodeType = "Set by the node type";
    const node_create::LinkChain specs = node_create::at_hand();
    const node_create::Spec* spec = added_spec(node, specs);
    if (spec == nullptr) {
        *why = "Set by the rail tools"; // (an added node not in the overlay's own list: a chain's point)
        return AddedField::kRefused;
    }
    if (spec->owned || goal_edit::is_goal_point(node)) {
        *why = "Set by its goal or set";
        return AddedField::kRefused;
    }
    if (same_name_class(*spec)) {
        *why = "Set by the rail tools";
        return AddedField::kRefused;
    }
    if (is_identity_key(key)) {
        *why = kNodeType;
        return AddedField::kRefused;
    }
    *why = nullptr;
    return in_node_record(*spec, key) ? AddedField::kNodeRecord : AddedField::kField;
}

bool set_in_node_record(uint32_t node, uint32_t key, const std::string& text, bool removed, std::string* message)
{
    const char* why = nullptr;
    if (added_field(node, key, &why) != AddedField::kNodeRecord) {
        *message = why ? why : "Not a field of the node record";
        return false;
    }
    std::string layout_text;
    int line = 0;
    layout::FileLoad file;
    if (!layout::capture_text(&layout_text) || !layout::get_take_in(layout_text, &file, &line)) {
        *message = "Not in a level";
        return false;
    }
    auto spec = std::ranges::find_if(file.added, [&](const node_create::Spec& one) { return hash_of(one.name) == node; });
    if (spec == file.added.end()) {
        *message = "Not in the layout";
        return false;
    }
    const std::vector<std::string> words = split_list(text);
    auto number = [&](float* out) {
        char* end = nullptr;
        const float value = std::strtof(text.c_str(), &end);
        if (removed || text.empty() || end == text.c_str() || !std::isfinite(value) || value < 0.0F) {
            return false;
        }
        *out = value;
        return true;
    };
    bool ok = true;
    if (key == key_of("restart_types")) {
        for (const std::string& word : words) {
            if (std::ranges::none_of(restart_type_names(), [&](const std::string& one) { return rules::same_name(one, word); })) {
                *message = "Not a restart type: " + word;
                return false;
            }
        }
        if (removed || words.empty()) {
            *message = "A restart needs a type";
            return false;
        }
        spec->types = words;
    } else if (key == key_of("Color")) {
        ok = !removed && words.size() == 3;
        for (std::size_t i = 0; ok && i < 3; ++i) {
            const int value = std::atoi(core::at(words, i).c_str());
            ok = value >= 0 && value <= 255;
            if (ok) {
                core::at(spec->colour, i) = value;
            }
        }
    } else if (key == key_of("Brightness")) {
        ok = number(&spec->brightness);
    } else if (key == key_of("InnerRadius")) {
        ok = number(&spec->inner);
    } else if (key == key_of("OuterRadius")) {
        ok = number(&spec->outer);
    } else if (key == key_of("Radius")) {
        ok = number(&spec->radius);
    }
    if (!ok) {
        *message = "Not a value for this field";
        return false;
    }
    if (!apply_layout_step(layout::emit_out(file), "Edit Field", message)) {
        return false;
    }
    *message = "Field set";
    return true;
}

std::string automation(const std::vector<std::string>& words)
{
    if (words.size() >= 4 && core::at(words, 1) == "order") {
        // node order <goal point node> -1|1: a goal's point moved among its kind
        std::string id;
        int point = -1;
        std::string message;
        const bool done = goal_edit::point_of_node(hash_of(core::at(words, 2)), &id, &point) &&
                          goal_edit::move_point(id, point, std::atoi(core::at(words, 3).c_str()), &message);
        return (done ? "ok " : "refused: ") + (message.empty() ? std::string("not a goal's point") : message);
    }
    if (words.size() >= 4 && core::at(words, 1) == "types") {
        std::string message;
        const bool done = set_in_node_record(hash_of(core::at(words, 2)), key_of("restart_types"), core::at(words, 3), false,
                                             &message);
        return (done ? "ok " : "refused: ") + message;
    }
    // words: "node", "rename", <old>, <new>
    if (words.size() < 4 || core::at(words, 1) != "rename") {
        return "error: node rename <old> <new> | node types <node> <type,type...> | node order <point> -1|1";
    }
    std::string message;
    const bool done = rename_node(hash_of(core::at(words, 2)), core::at(words, 3), &message);
    return (done ? "ok " : "refused: ") + message;
}

} // namespace frontend::level_editor::names
