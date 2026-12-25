// NOT ORIGINAL - (round EDSETS2) the level editor's layers and parenting on the game side: the Outliner's Layers
// section, Parent to Active / Clear Parent, what a selection's children are, and their automation commands
// (level_editor_organize.h; the records and the pure rules are in level_editor_organize.cpp).

#include "editor/level_editor_organize.h"
#include "editor/level_editor_lang.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_actions.h"
#include "editor/level_editor_counted.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_scenery.h"
#include "engine/objects/entity.h"
#include "imgui.h"
#include "platform/run_log.h"

#include <SDL3/SDL_scancode.h>

namespace frontend::level_editor::organize {

namespace {

constexpr std::size_t kNameBoxSize = 41; // (a layer's name: 40 characters at most - clean_name)

struct LayersState {
    std::array<char, kNameBoxSize> new_name{};
    std::vector<std::function<void()>> queue; // (the panel's clicks, run at the editor's next tick)
    int act_parent_ = -1;
    int act_unparent_ = -1;
};

LayersState& layers_state()
{
    static core::NoDestroy<LayersState> state;
    return state.get();
}

bool object_alive(uint32_t id)
{
    const auto* object = core::down_cast<objects::GameEntity>(objects::find_object(id));
    return object && ((object->object_flags() & objects::kObjectFlagDead) == 0U);
}

// Whether a member is in the level now (an object alive, a piece there, a node).
bool member_there(const Member& member)
{
    if (member.kind == 'o') {
        return object_alive(member.id);
    }
    if (member.kind == 's') {
        OrientedBox box{};
        return scenery::cuboid(member.id, &box);
    }
    return nodes::get_find(member.id) >= 0;
}

SelectionIds ids_of(const std::vector<Member>& members)
{
    SelectionIds ids;
    for (const Member& member : members) {
        if (!member_there(member)) {
            continue;
        }
        (member.kind == 'o' ? ids.objects : member.kind == 's' ? ids.sectors : ids.nodes).push_back(member.id);
    }
    return ids;
}

std::string caption_of(const Member& member)
{
    return member.kind == 'n' ? nodes::caption(member.id) : object_edit::caption(member.id);
}

void queue_with_message(std::function<std::string()> action)
{
    layers_state().queue.emplace_back([action = std::move(action)] {
        const std::string message = action();
        if (!message.empty()) {
            hud::get_message(message);
        }
    });
}

std::string new_layer(const std::string& name)
{
    State next = at_hand();
    std::string why;
    if (!make_layer(&next.layers, name, &why)) {
        return why;
    }
    // (made from the selection: what is selected goes into it)
    put_in_layer(&next.layers, static_cast<int>(next.layers.size()) - 1, selection_members());
    get_change(next, "New Layer");
    return "Layer " + next.layers.back().name + " made";
}

std::string layer_flag(int index, bool shown, bool locked)
{
    State next = at_hand();
    if (index < 0 || std::cmp_greater_equal(index, next.layers.size())) {
        return "No such layer";
    }
    core::at(next.layers, index).shown = shown;
    core::at(next.layers, index).locked = locked;
    get_change(next, locked != core::at(at_hand().layers, index).locked ? (locked ? "Lock Layer" : "Unlock Layer")
                                                                        : (shown ? "Show Layer" : "Hide Layer"));
    return "";
}

std::string add_to_layer(int index)
{
    const std::vector<Member> members = selection_members();
    if (members.empty()) {
        return "Select something first";
    }
    State next = at_hand();
    put_in_layer(&next.layers, index, members);
    get_change(next, "Move to Layer");
    return index < static_cast<int>(next.layers.size()) ? "Moved to " + core::at(next.layers, index).name
                                                        : "Taken out of its layer";
}

std::string rename_layer(int index, const std::string& wanted)
{
    State next = at_hand();
    std::string name;
    if (index < 0 || std::cmp_greater_equal(index, next.layers.size()) || !clean_name(wanted, &name)) {
        return "Give the layer a name";
    }
    if (std::ranges::any_of(next.layers, [&](const Layer& layer) { return layer.name == name; })) {
        return "There's a layer called " + name + " already";
    }
    core::at(next.layers, index).name = name;
    get_change(next, "Rename Layer");
    return "Layer renamed " + name;
}

std::string delete_layer(int index)
{
    State next = at_hand();
    if (index < 0 || std::cmp_greater_equal(index, next.layers.size())) {
        return "No such layer";
    }
    const std::string name = core::at(next.layers, index).name;
    next.layers.erase(next.layers.begin() + index);
    get_change(next, "Delete Layer");
    return "Layer " + name + " deleted";
}

int layer_index(const std::string& name)
{
    for (size_t i = 0; i < at_hand().layers.size(); ++i) {
        if (core::at(at_hand().layers, i).name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// A member named by an automation word: a node's name, else an object's, else a scene sector's (or 8 hex digits).
bool member_of_word(const std::string& word, Member* member)
{
    const uint32_t id = checksums::hash_from_text(word.c_str());
    for (const char kind : {'n', 'o', 's'}) {
        const Member candidate = {.kind = kind, .id = id};
        if (member_there(candidate)) {
            // (a node of an object / piece: the thing itself, as a click on it takes it)
            if (kind == 'n') {
                const int index = nodes::get_find(id);
                const nodes::Family family = core::at(nodes::get_all(), index).family;
                if (family == nodes::Family::kObject && object_alive(id)) {
                    *member = {.kind = 'o', .id = id};
                    return true;
                }
                OrientedBox box{};
                if (family == nodes::Family::kScenery && scenery::cuboid(id, &box)) {
                    *member = {.kind = 's', .id = id};
                    return true;
                }
            }
            *member = candidate;
            return true;
        }
    }
    return false;
}

std::string describe(const SelectionIds& ids)
{
    std::string out = "objects " + std::to_string(ids.objects.size()) + " scenery " + std::to_string(ids.sectors.size()) +
                      " nodes " + std::to_string(ids.nodes.size());
    for (const uint32_t name : ids.nodes) {
        out += " n:" + nodes::caption(name);
    }
    for (const uint32_t id : ids.objects) {
        out += " o:" + object_edit::caption(id);
    }
    for (const uint32_t id : ids.sectors) {
        out += " s:" + object_edit::caption(id);
    }
    return out;
}

} // namespace

std::vector<Member> selection_members()
{
    const SelectionIds ids = current_selection();
    std::vector<Member> members;
    for (const uint32_t id : ids.objects) {
        members.push_back({.kind = 'o', .id = id});
    }
    for (const uint32_t id : ids.sectors) {
        members.push_back({.kind = 's', .id = id});
    }
    for (const uint32_t id : ids.nodes) {
        members.push_back({.kind = 'n', .id = id});
    }
    return members;
}

SelectionIds children_to_take()
{
    if (at_hand().parents.empty()) {
        return {};
    }
    return ids_of(descendants(at_hand().parents, selection_members()));
}

void parent_to_active()
{
    const std::vector<Member> members = selection_members();
    if (members.size() < 2) {
        hud::get_message("Select two or more things - the first is the parent");
        return;
    }
    // (the first thing selected - the primary: an object, else the first node, else the first piece - is the parent)
    const SelectionIds ids = current_selection();
    Member parent = members.front();
    if (ids.objects.empty() && !ids.nodes.empty()) {
        parent = {.kind = 'n', .id = ids.nodes.front()};
    }
    State next = at_hand();
    int made = 0;
    std::string why;
    for (const Member& child : members) {
        if (child == parent) {
            continue;
        }
        if (set_parent(&next.parents, child, parent, &why)) {
            ++made;
        }
    }
    if (made == 0) {
        hud::get_message(why.empty() ? std::string("Nothing to parent") : why);
        return;
    }
    get_change(next, "Parent to Active");
    hud::get_message(level_editor::counted(static_cast<std::size_t>(made), "child", "children") + " of " +
                     caption_of(parent));
    get_log("level editor: parent - %d children of %c:%08X", made, parent.kind, parent.id);
}

void clear_selection_parents()
{
    State next = at_hand();
    int cleared = 0;
    for (const Member& member : selection_members()) {
        if (parent_of(next.parents, member)) {
            clear_parent(&next.parents, member);
            ++cleared;
        }
    }
    if (cleared == 0) {
        hud::get_message("No parent to clear");
        return;
    }
    get_change(next, "Clear Parent");
    hud::get_message("Parent cleared");
}

void layers_section(ImFont* small_font)
{
    LayersState& own = layers_state();
    ImGui::Spacing();
    std::array<char, kNameBoxSize + 24> header{};
    std::snprintf(header.data(), header.size(), "%s (%d)###layersSection", lang::tr("Layers"),
                  static_cast<int>(at_hand().layers.size()));
    if (!ImGui::TreeNodeEx(header.data(), ImGuiTreeNodeFlags_SpanAvailWidth)) {
        return;
    }
    if (small_font) {
        ImGui::PushFont(small_font);
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5F);
    ImGui::InputTextWithHint("##newlayer", lang::tr("Layer name"), own.new_name.data(), own.new_name.size());
    ImGui::SameLine();
    if (ImGui::SmallButton(lang::tr("New Layer"))) {
        const std::string name = own.new_name.data();
        queue_with_message([name] { return new_layer(name); });
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("From the selection");
    }
    if (at_hand().layers.empty()) {
        gui::text_disabled("No layers");
    }
    for (size_t i = 0; i < at_hand().layers.size(); ++i) {
        const Layer& layer = core::at(at_hand().layers, i);
        const int index = static_cast<int>(i);
        ImGui::PushID(index);
        const bool open = ImGui::TreeNodeEx("##layer", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap,
                                            "%s (%d)", layer.name.c_str(), static_cast<int>(layer.members.size()));
        ImGui::SameLine();
        bool shown = layer.shown;
        if (ImGui::Checkbox(lang::tr("Show"), &shown)) {
            const bool locked = layer.locked;
            queue_with_message([index, shown, locked] { return layer_flag(index, shown, locked); });
        }
        ImGui::SameLine();
        bool locked = layer.locked;
        if (ImGui::Checkbox(lang::tr("Lock"), &locked)) {
            const bool keep = layer.shown;
            queue_with_message([index, keep, locked] { return layer_flag(index, keep, locked); });
        }
        if (open) {
            if (ImGui::SmallButton(lang::tr("Select"))) {
                const std::vector<Member> members = layer.members;
                own.queue.emplace_back([members] { set_selection(ids_of(members)); });
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Move Selection Here"))) {
                queue_with_message([index] { return add_to_layer(index); });
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Rename"))) {
                const std::string to = own.new_name.data();
                queue_with_message([index, to] { return rename_layer(index, to); });
            }
            if (ImGui::IsItemHovered()) {
                gui::tooltip("To the name typed above");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Delete"))) {
                queue_with_message([index] { return delete_layer(index); });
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

void prepare_layers()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    auto make = [](const char* id, const char* name, std::vector<actions::Chord> keys, const char* tip) {
        actions::ActStep act_step;
        act_step.id = id;
        act_step.name = name;
        act_step.category = "Select";
        act_step.kind = actions::Kind::kPress;
        act_step.defaults = keys;
        act_step.keys = std::move(keys);
        act_step.tip = tip;
        return actions::enrol(act_step);
    };
    layers_state().act_parent_ =
        make("parent_to_active", "Parent to Active", {{.scancode = SDL_SCANCODE_P, .mods = actions::kCtrl}},
             "The selection's other things become children of its first");
    layers_state().act_unparent_ =
        make("clear_parent", "Clear Parent", {{.scancode = SDL_SCANCODE_P, .mods = actions::kAlt}},
             "The selected things lose their parents");
}

void tick_layers()
{
    LayersState& own = layers_state();
    std::vector<std::function<void()>> queue;
    queue.swap(own.queue);
    for (auto& action : queue) {
        action();
    }
    if (change_under_way()) {
        return;
    }
    if (actions::squeezed(own.act_parent_)) {
        parent_to_active();
    }
    if (actions::squeezed(own.act_unparent_)) {
        clear_selection_parents();
    }
}

std::string automation(const std::vector<std::string>& words)
{
    // words: "select" | "layer" | "parent", then the verb's own
    const std::string verb = words.empty() ? std::string() : words.front();
    const std::string what = words.size() > 1 ? words.at(1) : std::string();
    if (verb == "select") {
        // select <name>... (a mixed selection: nodes, objects and pieces by name); select (none: what is selected);
        // select similar mesh|class|family|type (EDSCRIPT: the Select Similar menu's items)
        static const std::array<std::pair<const char*, Similar>, 4> kSimilar = {{{"mesh", Similar::kMesh},
                                                                              {"class", Similar::kClass},
                                                                              {"family", Similar::kFamily},
                                                                              {"type", Similar::kKindTag}}};
        if (words.size() == 3 && what == "similar") {
            const auto by = std::ranges::find_if(kSimilar, [&](const auto& item) { return words.at(2) == item.first; });
            if (by == kSimilar.end()) {
                return "error: select similar mesh|class|family|type";
            }
            select_similar(by->second);
            return "ok " + describe(current_selection());
        }
        if (words.size() > 1) {
            SelectionIds ids;
            for (size_t i = 1; i < words.size(); ++i) {
                Member member;
                if (!member_of_word(words.at(i), &member)) {
                    return "error: nothing called " + words.at(i);
                }
                (member.kind == 'o' ? ids.objects : member.kind == 's' ? ids.sectors : ids.nodes).push_back(member.id);
            }
            set_selection(ids);
        }
        return "ok " + describe(current_selection());
    }
    if (verb == "layer") {
        // layer list | new <name> | show <name> on|off | lock <name> on|off | move <name> | delete <name>
        if (what == "list") {
            std::string out = "ok";
            for (const Layer& layer : at_hand().layers) {
                out += " " + layer.name + (layer.shown ? "" : "[hidden]") + (layer.locked ? "[locked]" : "") + "=" +
                       std::to_string(layer.members.size());
            }
            return out;
        }
        if (words.size() < 3) {
            return "error: layer list | new <name> | show <name> on|off | lock <name> on|off | move <name> | delete <name>";
        }
        const std::string& name = words.at(2);
        if (what == "new") {
            return "ok " + new_layer(name);
        }
        const int index = layer_index(name);
        if (index < 0) {
            return "error: no layer " + name;
        }
        const Layer& layer = core::at(at_hand().layers, index);
        const bool on = words.size() > 3 && words.at(3) == "on"; // (on / off: a last number is the channel's timeout)
        if (what == "show") {
            return "ok " + layer_flag(index, on, layer.locked);
        }
        if (what == "lock") {
            return "ok " + layer_flag(index, layer.shown, on);
        }
        if (what == "move") {
            return "ok " + add_to_layer(index);
        }
        if (what == "delete") {
            return "ok " + delete_layer(index);
        }
        return "error: no layer verb " + what;
    }
    if (verb == "parent") {
        // parent set (the selection's others children of its first) | clear | of <name> | list
        if (what == "set") {
            parent_to_active();
            return "ok";
        }
        if (what == "clear") {
            clear_selection_parents();
            return "ok";
        }
        if (what == "list") {
            std::string out = "ok " + std::to_string(at_hand().parents.size());
            for (const Parent& parent : at_hand().parents) {
                out += " " + caption_of(parent.child) + "<" + caption_of(parent.parent);
            }
            return out;
        }
        return "error: parent set | clear | list";
    }
    return "error: select | layer | parent";
}

} // namespace frontend::level_editor::organize
