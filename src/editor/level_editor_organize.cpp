// NOT ORIGINAL - the level editor's organising: the Outliner's per-row toggles, groups and labels, type filters, box
// select, select similar, layout snapshots (ours). See level_editor_organize.h.

#include "editor/level_editor_counted.h"
#include "editor/level_editor_organize.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_snap.h"

#include <cstddef>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ios>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <array>
#include <vector>

#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "editor/level_editor.h"
#include "editor/level_editor_actions.h"
#include "editor/level_editor_fields.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_nav.h"
#include "editor/level_editor_node_edit.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_picking.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_view.h"
#include "engine/objects/entity.h"
#include "platform/run_log.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/maths/vec2.h"
#include <span>

namespace frontend::level_editor::organize {

// --- the pure parts --------------------------------------------------------------------------------------------------

namespace {

constexpr std::size_t kHexTextSize = 16; // an 8-digit hex id
constexpr std::size_t kHexDigits = 8;
constexpr std::size_t kMemberTextLength = 10; // "<o|s|n>:<8 hex digits>"
constexpr float kSizeTolerance = 0.5F;          // two boxes this close in every axis count as the same size
constexpr std::size_t kMeshVertices = 65536;     // Select Similar "mesh": the vertices read of a piece at most
constexpr std::size_t kMaxSetNameLength = 32; // the longest saved selection name
constexpr float kFarthest = 1e30F;          // the nearest-node search starts from this distance
constexpr float kBoxDragThreshold = 6.0F;   // pixels the mouse moves before a click becomes a box drag

std::string get_lower(std::string text)
{
    for (char& character : text) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return text;
}

std::string hex_text(uint32_t value)
{
    std::array<char, kHexTextSize> text{};
    text::format_to(text, "%08X", value);
    return text.data();
}

bool parse_hex8(const std::string& text, uint32_t* value)
{
    if (text.size() != kHexDigits) {
        return false;
    }
    for (const char character : text) {
        if (std::isxdigit(static_cast<unsigned char>(character)) == 0) {
            return false;
        }
    }
    *value = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, kHexBase));
    return true;
}

bool same_groups(const std::vector<GroupSet>& a, const std::vector<GroupSet>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (core::at(a, i).name != core::at(b, i).name || core::at(a, i).members != core::at(b, i).members) {
            return false;
        }
    }
    return true;
}

} // namespace

bool same_state(const State& a, const State& b)
{
    return same_groups(a.groups, b.groups) && a.labels == b.labels && a.locked == b.locked &&
           a.unpickable == b.unpickable && a.snapshot == b.snapshot && a.layers == b.layers &&
           a.parents == b.parents;
}

std::string write_records(const State& state)
{
    std::string out;
    for (const GroupSet& group : state.groups) {
        out += "group " + fields::escape(group.name) + " ";
        if (group.members.empty()) {
            out += "-";
        }
        for (size_t i = 0; i < group.members.size(); ++i) {
            out += (i != 0U) ? "," : "";
            out += core::at(group.members, i).kind;
            out += ":" + hex_text(core::at(group.members, i).id);
        }
        out += "\n";
    }
    for (const auto& label : state.labels) {
        out += "label " + hex_text(label.first) + " " + fields::escape(label.second) + "\n";
    }
    for (const uint32_t id : state.locked) {
        out += "edlock " + hex_text(id) + "\n";
    }
    for (const uint32_t id : state.unpickable) {
        out += "nopick " + hex_text(id) + "\n";
    }
    if (!state.snapshot.empty()) {
        out += "snapshot " + state.snapshot + "\n";
    }
    for (const Layer& layer : state.layers) {
        out += "layer " + layer_record(layer, fields::escape(layer.name)) + "\n";
    }
    for (const Parent& parent : state.parents) {
        out += "parent " + member_text(parent.child) + " " + member_text(parent.parent) + "\n";
    }
    return out;
}

bool is_record(const std::string& keyword)
{
    return keyword == "group" || keyword == "label" || keyword == "edlock" || keyword == "nopick" ||
           keyword == "snapshot" || keyword == "layer" || keyword == "parent";
}

bool read_record(const std::string& line, State* state)
{
    std::istringstream in(line);
    std::string keyword;
    std::string first;
    std::string second;
    if (!(in >> keyword) || !is_record(keyword) || !(in >> first)) {
        return false;
    }
    if (keyword == "group") {
        GroupSet group_set;
        std::string name;
        if (!(in >> second) || !fields::unescape(first, &name) || !clean_name(name, &group_set.name)) {
            return false;
        }
        if (second != "-") {
            std::istringstream list(second);
            std::string item;
            while (std::getline(list, item, ',')) {
                Member member;
                if (item.size() != kMemberTextLength || core::at(item, 1) != ':' ||
                    (core::at(item, 0) != 'o' && core::at(item, 0) != 's' && core::at(item, 0) != 'n' &&
                     core::at(item, 0) != 'c') ||
                    !parse_hex8(item.substr(2), &member.id)) {
                    return false;
                }
                member.kind = core::at(item, 0);
                if (std::ranges::find(group_set.members, member) == group_set.members.end()) {
                    group_set.members.push_back(member);
                }
            }
        }
        for (const GroupSet& other : state->groups) {
            if (other.name == group_set.name) {
                return false;
            }
        }
        state->groups.push_back(group_set);
        return true;
    }
    if (keyword == "layer") {
        std::string name;
        std::string list;
        Layer layer;
        if (!(in >> second >> list) || !fields::unescape(first, &name) ||
            !read_layer_record(name, second, list, state->layers, &layer)) {
            return false;
        }
        state->layers.push_back(layer);
        return true;
    }
    if (keyword == "parent") {
        Parent parent;
        std::string why;
        return (in >> second) && member_of_text(first, &parent.child) && member_of_text(second, &parent.parent) &&
               parent_of(state->parents, parent.child) == nullptr &&
               set_parent(&state->parents, parent.child, parent.parent, &why);
    }
    if (keyword == "snapshot") {
        if (!valid_snapshot_name(first)) {
            return false;
        }
        state->snapshot = first;
        return true;
    }
    uint32_t id = 0;
    if (!parse_hex8(first, &id)) {
        return false;
    }
    if (keyword == "label") {
        std::string text;
        std::string clean;
        if (!(in >> second) || !fields::unescape(second, &text) || !clean_name(text, &clean)) {
            return false;
        }
        set_label(state, id, clean);
        return true;
    }
    set_flag(keyword == "edlock" ? &state->locked : &state->unpickable, id, true);
    return true;
}

std::string get_label_of(const State& state, uint32_t id)
{
    for (const auto& label : state.labels) {
        if (label.first == id) {
            return label.second;
        }
    }
    return "";
}

void set_label(State* state, uint32_t id, const std::string& text)
{
    auto it = std::ranges::find_if(state->labels, [&](const auto& label) { return label.first == id; });
    if (text.empty()) {
        if (it != state->labels.end()) {
            state->labels.erase(it);
        }
        return;
    }
    if (it != state->labels.end()) {
        it->second = text;
    } else {
        state->labels.emplace_back(id, text);
    }
}

bool get_has(std::span<const uint32_t> list, uint32_t id) { return std::ranges::find(list, id) != list.end(); }

void set_flag(std::vector<uint32_t>* list, uint32_t id, bool on)
{
    auto it = std::ranges::find(*list, id);
    if (on && it == list->end()) {
        list->push_back(id);
    } else if (!on && it != list->end()) {
        list->erase(it);
    }
}

bool family_of_word(const std::string& word, nodes::Family* family)
{
    std::string w = get_lower(word);
    if (w.empty()) {
        return false;
    }
    // (a few words of our own beside the families' names)
    if (w == "restart" || w == "restarts") {
        w = "spawns";
    } else if (w == "ped" || w == "peds" || w == "car" || w == "cars") {
        w = "objects";
    } else if (w == "proxim" || w == "proximity") {
        w = "triggers";
    } else if (w == "piece" || w == "pieces") {
        w = "scenery";
    }
    for (int family_index = 0; family_index < nodes::kFamilies; ++family_index) {
        std::string name = get_lower(nodes::family_name(static_cast<nodes::Family>(family_index)));
        const std::string singular = !name.empty() && name.back() == 's' ? name.substr(0, name.size() - 1) : name;
        if (w == name || w == singular) {
            *family = static_cast<nodes::Family>(family_index);
            return true;
        }
    }
    return false;
}

Filter parse_filter(const std::string& search)
{
    Filter filter;
    std::istringstream in(search);
    std::string word;
    std::string rest;
    while (in >> word) {
        const size_t colon = word.find(':');
        if (colon != std::string::npos && colon > 0) {
            const std::string key = get_lower(word.substr(0, colon));
            const std::string value = word.substr(colon + 1);
            nodes::Family family{};
            if (key == "group") {
                filter.group = value;
                // ("group:Name With Spaces" - the rest of the words up to the next filter belong to it)
                continue;
            }
            if (key == "label" || key == "labeled" || key == "labelled") {
                filter.labeled = true;
                if (!value.empty()) {
                    rest += (rest.empty() ? "" : " ") + value;
                }
                continue;
            }
            if (key == "locked") {
                filter.locked = true;
                continue;
            }
            if (key == "hidden") {
                filter.hidden = true;
                continue;
            }
            if (family_of_word(key, &family)) {
                filter.families |= nodes::get_bit(family);
                if (!value.empty()) {
                    rest += (rest.empty() ? "" : " ") + value;
                }
                continue;
            }
        }
        rest += (rest.empty() ? "" : " ") + word;
    }
    filter.text = rest;
    return filter;
}

bool row_passes(const Filter& filter, nodes::Family family, const std::string& name, const std::string& label,
                bool in_group, bool locked, bool hidden)
{
    if ((filter.families != 0U) && ((filter.families & nodes::get_bit(family)) == 0U)) {
        return false;
    }
    if (!filter.group.empty() && !in_group) {
        return false;
    }
    if (filter.labeled && label.empty()) {
        return false;
    }
    if (filter.locked && !locked) {
        return false;
    }
    if (filter.hidden && !hidden) {
        return false;
    }
    if (filter.text.empty()) {
        return true;
    }
    const std::string haystack = get_lower(name + " " + label);
    std::istringstream words(get_lower(filter.text));
    for (std::string word; words >> word;) {
        if (haystack.find(word) == std::string::npos) {
            return false;
        }
    }
    return true;
}

bool group_passes(const Filter& filter, const std::string& group_name)
{
    if ((filter.families != 0U) || filter.labeled || filter.locked || filter.hidden) {
        return false;
    }
    const std::string name = get_lower(group_name);
    if (!filter.group.empty() && get_lower(filter.group) != name) {
        return false;
    }
    std::istringstream words(get_lower(filter.text));
    for (std::string word; words >> word;) {
        if (name.find(word) == std::string::npos) {
            return false;
        }
    }
    return true;
}

Rect2 rect_of(float ax, float ay, float bx, float by)
{
    return {.x0 = std::min(ax, bx), .y0 = std::min(ay, by), .x1 = std::max(ax, bx), .y1 = std::max(ay, by)};
}

bool crossing_drag(float origin_coord_x, float last_column) { return last_column < origin_coord_x; }

bool box_takes(const Rect2& box, const Rect2& thing, bool crossing)
{
    if (crossing) {
        return thing.x0 <= box.x1 && thing.x1 >= box.x0 && thing.y0 <= box.y1 && thing.y1 >= box.y0;
    }
    return thing.x0 >= box.x0 && thing.x1 <= box.x1 && thing.y0 >= box.y0 && thing.y1 <= box.y1;
}

std::vector<uint32_t> combine(const std::vector<uint32_t>& current, std::span<const uint32_t> found, int op)
{
    std::vector<uint32_t> out;
    auto add = [&](uint32_t id) {
        if (!get_has(out, id)) {
            out.push_back(id);
        }
    };
    if (op == 0) {
        for (const uint32_t id : found) {
            add(id);
        }
    } else if (op == 1) {
        for (const uint32_t id : current) {
            add(id);
        }
        for (const uint32_t id : found) {
            add(id);
        }
    } else {
        for (const uint32_t id : current) {
            if (!get_has(found, id)) {
                add(id);
            }
        }
    }
    return out;
}

bool alike(const Thing& a, const Thing& b, Similar by)
{
    switch (by) {
    case Similar::kMesh:
        if (a.family == nodes::Family::kScenery || b.family == nodes::Family::kScenery) {
            if (a.family != b.family) {
                return false;
            }
            if ((a.source != 0U) && a.source == b.source) {
                return true;
            }
            if (a.mesh != 0U && b.mesh != 0U) {
                return a.mesh == b.mesh; // (the mesh itself - moved or turned, the same; another of the same box, not)
            }
            return std::fabs(a.size.x - b.size.x) <= kSizeTolerance && std::fabs(a.size.y - b.size.y) <= kSizeTolerance &&
                   std::fabs(a.size.z - b.size.z) <= kSizeTolerance;
        }
        return !a.model.empty() && get_lower(a.model) == get_lower(b.model);
    case Similar::kClass:
        return a.cls != 0 && a.cls == b.cls;
    case Similar::kFamily:
        return a.family == b.family;
    case Similar::kKindTag:
        return a.type != 0 && a.type == b.type;
    }
    return false;
}

bool valid_snapshot_name(const std::string& name)
{
    // (the editor's own files for a level sit beside the snapshots, as <scene>.<name>.txt: the autosave
    // (level_editor_layout.cpp), the camera bookmarks (level_editor_camera.cpp) and the play tests' trails
    // (level_editor_playtest.cpp) - never snapshots: listed, "Switch to" failed; saved as one, they were overwritten)
    static constexpr auto kReserved = std::to_array<std::string_view>({"autosave", "cameras", "trails"});
    if (name.empty() || name.size() > kMaxSetNameLength || std::ranges::find(kReserved, get_lower(name)) != kReserved.end()) {
        return false;
    }
    return std::ranges::all_of(name, [](const char character) {
        return (std::isalnum(static_cast<unsigned char>(character)) != 0) || character == '_' || character == '-';
    });
}

std::string snapshot_file_name(uint32_t scene, const std::string& name)
{
    return hex_text(scene) + "." + name + ".txt";
}

bool snapshot_of(const std::string& file_name, uint32_t scene, std::string* name)
{
    const std::string prefix = hex_text(scene) + ".";
    if (file_name.size() <= prefix.size() + 4 || get_lower(file_name.substr(0, prefix.size())) != get_lower(prefix) ||
        get_lower(file_name.substr(file_name.size() - 4)) != ".txt") {
        return false;
    }
    const std::string middle = file_name.substr(prefix.size(), file_name.size() - prefix.size() - 4);
    if (!valid_snapshot_name(middle)) {
        return false;
    }
    *name = middle;
    return true;
}

// --- the game side ---------------------------------------------------------------------------------------------------

namespace {

// NOT ORIGINAL grouping - level_editor_organize.cpp's state (were globals). Made on first use, never destroyed
// (level_editor_organize_state()).
struct LevelEditorOrganizeState {
    State state_{};
    std::vector<uint32_t> hidden_gizmos_; // (the eye on a node: its gizmo hidden while editing - kept for the next
                                          // session in <scene>.view.txt, not in the layout: level_editor.cpp)
    // (EDSETS2) what the hidden layers hide now (shown again when the layer is), and what the locked layers lock
    std::vector<uint32_t> layer_hidden_sectors_, layer_hidden_objects_, layer_hidden_nodes_;
    std::vector<uint32_t> layer_locked_;
};

LevelEditorOrganizeState& level_editor_organize_state()
{
    static core::NoDestroy<LevelEditorOrganizeState> state;
    return state.get();
}

struct BoxDrag {
    bool armed = false, pressed = false, active = false;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    uint8_t mods = 0;
};

BoxDrag& box_drag()
{
    static core::NoDestroy<BoxDrag> state;
    return state.get();
}

struct OrganizeStep : ModuleStep {
private:
    State state;

public:
    explicit OrganizeStep(State saved_state) : state(std::move(saved_state)) {}
    void get_restore() override
    {
        level_editor_organize_state().state_ = state;
        apply_layers();
    }
    [[nodiscard]] std::shared_ptr<ModuleStep> get_now() const override
    {
        return std::make_shared<OrganizeStep>(level_editor_organize_state().state_);
    }
};

std::string layouts_folder() { return game_folder_path("thug2-decomp-layouts"); }

// (the snapshots' key: the edited copy's - round EDMAKE, layout::file_key)
uint32_t scene_now()
{
    render::WorldScene* scene = scenery::main_scene();
    return scene ? layout::file_key(scenery::world_scene_key(scene)) : 0;
}

objects::GameEntity* live_object(uint32_t id)
{
    auto* object = core::down_cast<objects::GameEntity>(objects::find_object(id));
    return object && ((object->object_flags() & objects::kObjectFlagDead) == 0U) ? object : nullptr;
}

// Every object with a model the editor can select (the level's object nodes and the copies), once each.
std::vector<uint32_t> selectable_objects()
{
    std::vector<uint32_t> ids;
    auto add = [&](uint32_t id) {
        objects::GameEntity* object = live_object(id);
        OrientedBox box{};
        if (object && !get_has(ids, id) && !view::hidden_object(id) && !picking::latched(picking::kObjects, id) &&
            object_edit::model_box(object, &box)) {
            ids.push_back(id);
        }
    };
    for (const nodes::Elem& elem : nodes::get_all()) {
        if (elem.family == nodes::Family::kObject && (elem.name != 0U)) {
            add(elem.name);
        }
    }
    for (const object_edit::DupFrom& copy : object_edit::get_copies()) {
        add(copy.name);
    }
    return ids;
}

// Every scenery piece that moves (the level's movable pieces and the copies), not hidden, not locked.
std::vector<uint32_t> selectable_sectors()
{
    std::vector<uint32_t> ids;
    auto add = [&](uint32_t checksum) {
        if (!get_has(ids, checksum) && !scenery::why_not_movable(checksum) && !scenery::get_hidden(checksum) &&
            !view::hidden_sector(checksum) && !picking::latched(picking::kScenery, checksum)) {
            ids.push_back(checksum);
        }
    };
    for (const uint32_t checksum : scenery::movable_pieces()) {
        add(checksum);
    }
    for (const scenery::Replicate& clone : scenery::get_clones()) {
        add(clone.checksum);
    }
    return ids;
}

// Every point node the editor selects and moves by its gizmo (not an object's or a scenery piece's node - those select
// their thing), shown and pickable.
std::vector<uint32_t> selectable_nodes()
{
    std::vector<uint32_t> ids;
    for (const nodes::Elem& elem : nodes::get_all()) {
        if (!elem.has_pos_ || (elem.name == 0U) || elem.hidden || elem.family == nodes::Family::kObject ||
            elem.family == nodes::Family::kScenery || nodes::shape_of(elem.family) == nodes::Shape::kNone ||
            !node_edit::get_movable(elem) || gizmo_hidden(elem.name) || !gizmo_pickable(elem.name) ||
            get_has(ids, elem.name)) {
            continue;
        }
        ids.push_back(elem.name);
    }
    return ids;
}

// What a selection's counts read as: "2 objects, 1 scenery piece, 3 nodes" (none: "nothing").
std::string counted_kinds(size_t objects, size_t sectors, size_t node_count)
{
    std::string out;
    auto part = [&](size_t count, const char* one, const char* many) {
        if (count != 0) {
            out += (out.empty() ? "" : ", ") + level_editor::counted(count, one, many);
        }
    };
    part(objects, "object", "objects");
    part(sectors, "scenery piece", "scenery pieces");
    part(node_count, "node", "nodes");
    return out.empty() ? std::string("nothing") : out;
}

// A thing's screen box from a placed box's corners (false: a corner behind the camera when `whole`, none in front).
bool screen_box(const OrientedBox& box, bool whole, Rect2* rect)
{
    std::array<V3, kBoxCornerCount> corners{};
    box_corners(box.origin, box.axes, box.min, box.max, corners);
    bool any = false;
    Rect2 screen_rect = {.x0 = 0, .y0 = 0, .x1 = 0, .y1 = 0};
    for (const V3& corner : corners) {
        float x = 0.0F;
        float y = 0.0F;
        if (!project_to_back(corner, &x, &y)) {
            if (whole) {
                return false;
            }
            continue;
        }
        if (!any) {
            screen_rect = {.x0 = x, .y0 = y, .x1 = x, .y1 = y};
        }
        screen_rect = {.x0 = std::min(screen_rect.x0, x),
                       .y0 = std::min(screen_rect.y0, y),
                       .x1 = std::max(screen_rect.x1, x),
                       .y1 = std::max(screen_rect.y1, y)};
        any = true;
    }
    *rect = screen_rect;
    return any;
}

Thing thing_of(uint32_t id, bool sector, bool mesh = false)
{
    Thing thing;
    thing.id = id;
    int index = nodes::get_find(id);
    uint32_t source = id;
    if (sector) {
        thing.family = nodes::Family::kScenery;
        for (const scenery::Replicate& clone : scenery::get_clones()) {
            if (clone.checksum == id) {
                source = clone.source;
            }
        }
        thing.source = source;
        OrientedBox box{};
        if (scenery::cuboid(id, &box)) {
            thing.size = box_size(box);
        }
        if (mesh) {
            const std::vector<V3> vertices = snap::sector_vertices(checksums::Name{id}, kMeshVertices);
            thing.mesh = rules::mesh_signature(vertices);
        }
        if (index < 0) {
            index = nodes::get_find(source);
        }
    } else {
        thing.family = nodes::Family::kObject;
        for (const object_edit::DupFrom& copy : object_edit::get_copies()) {
            if (copy.name == id) {
                source = copy.source; // (a copy: as its source)
            }
        }
        if (index < 0) {
            index = nodes::get_find(source);
        }
        thing.model = object_edit::get_model_file(source);
    }
    if (index >= 0) {
        const nodes::Elem& elem = core::at(nodes::get_all(), index);
        thing.family = elem.family;
        thing.cls = elem.cls;
        thing.type = elem.type;
    }
    return thing;
}

// A node as Select Similar compares it: its family, class and type.
Thing node_thing(uint32_t name)
{
    Thing thing;
    thing.id = name;
    const int index = nodes::get_find(name);
    if (index >= 0) {
        const nodes::Elem& elem = core::at(nodes::get_all(), index);
        thing.family = elem.family;
        thing.cls = elem.cls;
        thing.type = elem.type;
    }
    return thing;
}

const char* similar_name(Similar by)
{
    switch (by) {
    case Similar::kMesh:
        return "mesh";
    case Similar::kClass:
        return "class";
    case Similar::kFamily:
        return "family";
    case Similar::kKindTag:
        return "type";
    }
    return "?";
}

std::string& outliner_search()
{
    static core::NoDestroy<std::string> outliner_search; // (asked for by Select similar on a node: the Outliner shows the family)
    return outliner_search.get();
}

} // namespace

std::string take_outliner_search()
{
    std::string text;
    text.swap(outliner_search());
    return text;
}

namespace {

// The copies of scenery as the layout writes them (its `clone` records: the copies shown, in the order they were made)
// - a copy's checksum is new each time the layout goes in, its record's place in that order isn't.
std::vector<uint32_t> clone_order()
{
    std::vector<uint32_t> order;
    for (const scenery::Replicate& clone : scenery::get_clones()) {
        Placement now;
        if (scenery::placement_now(clone.checksum, &now) && !scenery::get_hidden(clone.checksum)) {
            order.push_back(clone.checksum);
        }
    }
    return order;
}

// A group's copies of scenery are written by their checksums, which their clone records keep from load to load
// (EDSAFE B9); `c:<n>` - a clone record's place - is read from older layouts as the copy made from that record (a
// reverted record once moved every later one: from_clone_indexes).

void from_clone_indexes(State* state)
{
    const std::vector<uint32_t> order = clone_order();
    auto as_copy = [&](Member* member) {
        if (member->kind == 'c') {
            *member = member->id < order.size() ? Member{.kind = 's', .id = core::at(order, static_cast<int>(member->id))}
                                                 : Member{.kind = 'c', .id = 0};
        }
    };
    for (Layer& layer : state->layers) {
        for (Member& member : layer.members) {
            as_copy(&member);
        }
        std::erase_if(layer.members, [](const Member& member) { return member.kind == 'c'; });
    }
    for (Parent& parent : state->parents) {
        as_copy(&parent.child);
        as_copy(&parent.parent);
    }
    std::erase_if(state->parents, [](const Parent& parent) { return parent.child.kind == 'c' || parent.parent.kind == 'c'; });
    for (GroupSet& group : state->groups) {
        std::erase_if(group.members,
                      [&](const Member& member) { return member.kind == 'c' && member.id >= order.size(); });
        for (Member& member : group.members) {
            if (member.kind == 'c') {
                member = {.kind = 's', .id = core::at(order, static_cast<int>(member.id))};
            }
        }
    }
}

} // namespace

void prepare_all()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    layout::Extension extension;
    extension.keywords = {"group", "label", "edlock", "nopick", "snapshot", "layer", "parent"};
    extension.capture = []() {
        std::vector<std::string> lines;
        const State& written = level_editor_organize_state().state_;
        std::istringstream in(write_records(written));
        for (std::string line; std::getline(in, line);) {
            lines.push_back(line);
        }
        return lines;
    };
    extension.apply = [](const std::vector<std::string>& lines) {
        State next;
        for (const std::string& line : lines) {
            if (!read_record(line, &next)) {
                get_log("level editor: a layout's editor record isn't readable - skipped: %s", line.c_str());
            }
        }
        from_clone_indexes(&next);
        level_editor_organize_state().state_ = next;
        apply_layers();
    };
    extension.reset = []() {
        level_editor_organize_state().state_ = State{};
        level_editor_organize_state().hidden_gizmos_.clear();
        apply_layers();
    };
    layout::add_extension(extension);
}

const State& at_hand() { return level_editor_organize_state().state_; }

void get_change(const State& next, const char* label)
{
    if (same_state(next, level_editor_organize_state().state_)) {
        return;
    }
    push_module_undo_labelled(std::make_shared<OrganizeStep>(level_editor_organize_state().state_), label);
    level_editor_organize_state().state_ = next;
    apply_layers();
}

void apply_layers()
{
    LevelEditorOrganizeState& own = level_editor_organize_state();
    std::vector<uint32_t> sectors;
    std::vector<uint32_t> objects;
    std::vector<uint32_t> node_names;
    own.layer_locked_.clear();
    for (const Layer& layer : own.state_.layers) {
        for (const Member& member : layer.members) {
            if (layer.locked) {
                own.layer_locked_.push_back(member.id);
            }
            if (layer.shown) {
                continue;
            }
            (member.kind == 's' ? sectors : member.kind == 'o' ? objects : node_names).push_back(member.id);
        }
    }
    // (shown again: what a layer hid that no hidden layer holds now; then what the hidden ones hold, hidden)
    std::vector<uint32_t> show_sectors;
    std::vector<uint32_t> show_objects;
    for (const uint32_t id : own.layer_hidden_sectors_) {
        if (!get_has(sectors, id)) {
            show_sectors.push_back(id);
        }
    }
    for (const uint32_t id : own.layer_hidden_objects_) {
        if (!get_has(objects, id)) {
            show_objects.push_back(id);
        }
    }
    if (!show_sectors.empty() || !show_objects.empty()) {
        view::get_show(show_sectors, show_objects);
    }
    if (!sectors.empty() || !objects.empty()) {
        view::conceal(sectors, objects);
    }
    own.layer_hidden_sectors_ = sectors;
    own.layer_hidden_objects_ = objects;
    own.layer_hidden_nodes_ = node_names;
}

bool hidden_in_editor(const nodes::Elem& node)
{
    if (node.family == nodes::Family::kObject) {
        return view::hidden_object(node.name);
    }
    if (node.family == nodes::Family::kScenery) {
        return view::hidden_sector(node.name);
    }
    return get_has(level_editor_organize_state().hidden_gizmos_, node.name);
}

void set_hidden_in_editor(const nodes::Elem& node, bool hidden)
{
    if (node.family == nodes::Family::kObject || node.family == nodes::Family::kScenery) {
        const std::vector<uint32_t> one = {node.name};
        const std::vector<uint32_t> none;
        const bool object = node.family == nodes::Family::kObject;
        if (hidden) {
            view::conceal(object ? none : one, object ? one : none);
        } else {
            view::get_show(object ? none : one, object ? one : none);
        }
        return;
    }
    set_flag(&level_editor_organize_state().hidden_gizmos_, node.name, hidden);
}

bool latched(uint32_t id)
{
    return get_has(level_editor_organize_state().state_.locked, id) ||
           get_has(level_editor_organize_state().layer_locked_, id); // (a locked layer's member: EDSETS2)
}

void set_locked(uint32_t id, bool locked)
{
    State next = level_editor_organize_state().state_;
    set_flag(&next.locked, id, locked);
    get_change(next, locked ? "Lock (no changes)" : "Unlock");
}

bool get_selectable(const nodes::Elem& node)
{
    if (node.family == nodes::Family::kObject) {
        return !picking::latched(picking::kObjects, node.name);
    }
    if (node.family == nodes::Family::kScenery) {
        return !picking::latched(picking::kScenery, node.name);
    }
    return !get_has(level_editor_organize_state().state_.unpickable, node.name);
}

void set_selectable(const nodes::Elem& node, bool selectable)
{
    if (node.family == nodes::Family::kObject || node.family == nodes::Family::kScenery) {
        const uint32_t kind = node.family == nodes::Family::kObject ? picking::kObjects : picking::kScenery;
        if (picking::latched(kind, node.name) == !selectable) {
            return;
        }
        push_locks_undo_labelled(selectable ? "Selectable" : "Unselectable");
        picking::set_locked(kind, node.name, !selectable);
        return;
    }
    State next = level_editor_organize_state().state_;
    set_flag(&next.unpickable, node.name, !selectable);
    get_change(next, selectable ? "Selectable" : "Unselectable");
}

std::vector<uint32_t> hidden_gizmos() { return level_editor_organize_state().hidden_gizmos_; }

void set_hidden_gizmos(const std::vector<uint32_t>& names) { level_editor_organize_state().hidden_gizmos_ = names; }

bool gizmo_hidden(uint32_t name)
{
    const LevelEditorOrganizeState& own = level_editor_organize_state();
    return (!own.hidden_gizmos_.empty() && get_has(own.hidden_gizmos_, name)) ||
           (!own.layer_hidden_nodes_.empty() && get_has(own.layer_hidden_nodes_, name)); // (a hidden layer's: EDSETS2)
}
bool gizmo_pickable(uint32_t name) { return level_editor_organize_state().state_.unpickable.empty() || !get_has(level_editor_organize_state().state_.unpickable, name); }

bool selection_locked(bool say)
{
    if (level_editor_organize_state().state_.locked.empty() && level_editor_organize_state().layer_locked_.empty()) {
        return false; // (nothing locked: neither by hand nor by a locked layer - EDSETS2)
    }
    const SelectionIds selection_ids = current_selection();
    bool locked = false;
    for (const uint32_t id : selection_ids.nodes) {
        locked = locked || latched(id);
    }
    for (const uint32_t id : selection_ids.objects) {
        locked = locked || latched(id);
    }
    for (const uint32_t id : selection_ids.sectors) {
        locked = locked || latched(id);
    }
    if (locked && say) {
        show_message("Locked: unlock in the Outliner to edit");
    }
    return locked;
}

// --- groups ---

void make_group(const std::string& wanted)
{
    const SelectionIds selection_ids = current_selection();
    GroupSet group_set;
    for (const uint32_t id : selection_ids.objects) {
        group_set.members.push_back({.kind = 'o', .id = id});
    }
    for (const uint32_t id : selection_ids.sectors) {
        group_set.members.push_back({.kind = 's', .id = id});
    }
    for (const uint32_t id : selection_ids.nodes) {
        group_set.members.push_back({.kind = 'n', .id = id});
    }
    if (group_set.members.empty()) {
        show_message("Nothing selected");
        return;
    }
    std::string name;
    if (!clean_name(wanted, &name)) {
        name = "Group";
    }
    // (a name of its own: "Group 2" when "Group" is taken)
    const std::string base = name;
    for (int suffix = 2;; ++suffix) {
        const bool taken =
            std::ranges::any_of(level_editor_organize_state().state_.groups,
                                [&](const GroupSet& existing_group) { return existing_group.name == name; });
        if (!taken) {
            break;
        }
        name = base + " " + std::to_string(suffix);
    }
    group_set.name = name;
    State next = level_editor_organize_state().state_;
    next.groups.push_back(group_set);
    get_change(next, "Make group");
    show_message("Created group \"" + name + "\" (" + std::to_string(group_set.members.size()) + ")");
}

void select_group(int index)
{
    if (index < 0 || std::cmp_greater_equal(index, level_editor_organize_state().state_.groups.size())) {
        return;
    }
    SelectionIds ids;
    int missing = 0;
    for (const Member& member : core::at(level_editor_organize_state().state_.groups, index).members) {
        if (member.kind == 'o') {
            if (live_object(member.id)) {
                ids.objects.push_back(member.id);
            } else {
                ++missing;
            }
        } else if (member.kind == 's') {
            OrientedBox box{};
            if (scenery::cuboid(member.id, &box)) {
                ids.sectors.push_back(member.id);
            } else {
                ++missing;
            }
        } else if (nodes::get_find(member.id) >= 0) {
            ids.nodes.push_back(member.id);
        } else {
            ++missing;
        }
    }
    // (every member together - objects, scenery and nodes select as one: F4)
    set_selection(ids);
    show_message("Group \"" + core::at(level_editor_organize_state().state_.groups, index).name + "\" selected" +
                 ((missing != 0) ? " - " + std::to_string(missing) + " missing" : ""));
}

void delete_group(int index)
{
    if (index < 0 || std::cmp_greater_equal(index, level_editor_organize_state().state_.groups.size())) {
        return;
    }
    State next = level_editor_organize_state().state_;
    next.groups.erase(next.groups.begin() + index);
    get_change(next, "Delete group");
}

void rename_group(int index, const std::string& wanted)
{
    std::string name;
    if (index < 0 || std::cmp_greater_equal(index, level_editor_organize_state().state_.groups.size()) ||
        !clean_name(wanted, &name)) {
        return;
    }
    for (int i = 0; std::cmp_less(i, level_editor_organize_state().state_.groups.size()); ++i) {
        if (i != index && core::at(level_editor_organize_state().state_.groups, i).name == name) {
            show_message("Group name already in use");
            return;
        }
    }
    State next = level_editor_organize_state().state_;
    core::at(next.groups, index).name = name;
    get_change(next, "Rename group");
}

void add_to_group(int index)
{
    if (index < 0 || std::cmp_greater_equal(index, level_editor_organize_state().state_.groups.size())) {
        return;
    }
    const SelectionIds selection_ids = current_selection();
    State next = level_editor_organize_state().state_;
    std::vector<Member>& members = core::at(next.groups, index).members;
    auto add = [&](char kind, uint32_t id) {
        const Member member = {.kind = kind, .id = id};
        if (std::ranges::find(members, member) == members.end()) {
            members.push_back(member);
        }
    };
    for (const uint32_t id : selection_ids.objects) {
        add('o', id);
    }
    for (const uint32_t id : selection_ids.sectors) {
        add('s', id);
    }
    for (const uint32_t id : selection_ids.nodes) {
        add('n', id);
    }
    get_change(next, "Add to group");
}

void ungroup_selection()
{
    const SelectionIds selection_ids = current_selection();
    auto selected = [&](const Member& member) {
        if (member.kind == 'o') {
            return get_has(selection_ids.objects, member.id);
        }
        if (member.kind == 's') {
            return get_has(selection_ids.sectors, member.id);
        }
        return member.kind == 'n' && get_has(selection_ids.nodes, member.id);
    };
    State next = level_editor_organize_state().state_;
    std::vector<std::string> names;
    std::erase_if(next.groups, [&](const GroupSet& group_set) {
        if (nav::is_quick_set(group_set.name) || std::ranges::none_of(group_set.members, selected)) {
            return false;
        }
        names.push_back(group_set.name);
        return true;
    });
    if (names.empty()) {
        show_message("The selection isn't in a group");
        return;
    }
    get_change(next, "Ungroup");
    show_message(names.size() == 1 ? "Ungrouped \"" + names.front() + "\""
                                   : "Ungrouped " + std::to_string(names.size()) + " groups");
}

bool in_group(const std::string& group, const nodes::Elem& node)
{
    for (const GroupSet& group_set : level_editor_organize_state().state_.groups) {
        if (get_lower(group_set.name).compare(0, group.size(), get_lower(group)) != 0) {
            continue;
        }
        for (const Member& member : group_set.members) {
            if (member.id == node.name) {
                return true;
            }
        }
    }
    return false;
}

// --- box select ---

void arm_box()
{
    box_drag().armed = true;
    show_message("Box Select: drag in the view");
}
bool box_armed() { return box_drag().armed; }

void box_press(maths::Vec2 at, uint8_t mods)
{
    const auto x = at.x;
    const auto y = at.y;
    box_drag().armed = false;
    box_drag().pressed = true;
    box_drag().active = false;
    box_drag().x0 = box_drag().x1 = x;
    box_drag().y0 = box_drag().y1 = y;
    box_drag().mods = mods;
}

namespace {

void apply_box()
{
    const Rect2 box = rect_of(box_drag().x0, box_drag().y0, box_drag().x1, box_drag().y1);
    const bool crossing = crossing_drag(box_drag().x0, box_drag().x1);
    int op = 0; // (Shift adds: 1; Ctrl removes: 2; plain: 0)
    if ((box_drag().mods & actions::kShift) != 0) {
        op = 1;
    } else if ((box_drag().mods & actions::kCtrl) != 0) {
        op = 2;
    }
    const uint32_t filter = pick_filter_now();
    std::vector<uint32_t> objects;
    std::vector<uint32_t> sectors;
    std::vector<uint32_t> node_names;
    if ((filter & picking::kObjects) != 0U) {
        for (const uint32_t id : selectable_objects()) {
            OrientedBox ob{};
            Rect2 rect{};
            if (object_edit::model_box(live_object(id), &ob) && screen_box(ob, !crossing, &rect) &&
                box_takes(box, rect, crossing)) {
                objects.push_back(id);
            }
        }
    }
    if ((filter & picking::kScenery) != 0U) {
        for (const uint32_t checksum : selectable_sectors()) {
            OrientedBox ob{};
            Rect2 rect{};
            if (scenery::cuboid(checksum, &ob) && screen_box(ob, !crossing, &rect) && box_takes(box, rect, crossing)) {
                sectors.push_back(checksum);
            }
        }
    }
    if (!sectors.empty()) {
        sectors = scenery::box_units(sectors, crossing); // (as a click takes them: the units, or the pieces)
    }
    if ((filter & picking::kNodes) != 0U) {
        // (a node is a point: in the box or not, either way the box is dragged)
        for (const uint32_t name : selectable_nodes()) {
            const int index = nodes::get_find(name);
            float x = 0.0F;
            float y = 0.0F;
            if (index >= 0 && project_to_back(core::at(nodes::get_all(), index).pos, &x, &y) && x >= box.x0 &&
                x <= box.x1 && y >= box.y0 && y <= box.y1) {
                node_names.push_back(name);
            }
        }
    }
    const char* how = crossing ? "crossing" : "inside";
    if (objects.empty() && sectors.empty() && node_names.empty()) {
        if (op == 0) {
            set_selection(SelectionIds{});
            show_message(text::format("Box (%s): nothing there", how));
        }
        return; // (adding / removing nothing: the selection stays)
    }
    // (every kind together - F4: objects, scenery and nodes in one selection)
    const SelectionIds now = current_selection();
    SelectionIds next;
    next.objects = combine(now.objects, objects, op);
    next.sectors = combine(now.sectors, sectors, op);
    next.nodes = combine(now.nodes, node_names, op);
    set_selection(next);
    const SelectionIds made = current_selection();
    show_message(text::format("Box (%s): %s - %d selected", how,
                              counted_kinds(objects.size(), sectors.size(), node_names.size()).c_str(),
                              static_cast<int>(made.objects.size() + made.sectors.size() + made.nodes.size())));
}

} // namespace

void box_track(bool down, float x, float y)
{
    if (!box_drag().pressed) {
        return;
    }
    if (down) {
        box_drag().x1 = x;
        box_drag().y1 = y;
        if (!box_drag().active && std::fabs(x - box_drag().x0) + std::fabs(y - box_drag().y0) >= kBoxDragThreshold) {
            box_drag().active = true;
        }
        return;
    }
    box_drag().pressed = false;
    if (box_drag().active) {
        apply_box();
    }
    box_drag().active = false;
}

bool box_active() { return box_drag().pressed && box_drag().active; }

bool box_outline(Rect2* rect, bool* crossing)
{
    if (!box_active()) {
        return false;
    }
    *rect = rect_of(box_drag().x0, box_drag().y0, box_drag().x1, box_drag().y1);
    *crossing = crossing_drag(box_drag().x0, box_drag().x1);
    return true;
}

// --- select similar / all / invert ---

void select_similar(Similar by)
{
    const SelectionIds selection_ids = current_selection();
    if (selection_ids.objects.empty() && selection_ids.sectors.empty() && selection_ids.nodes.empty()) {
        show_message("Nothing selected");
        return;
    }
    // (each kind's own likeness, all kinds together - F4; a node has no mesh: its family stands for it)
    const Similar node_by = by == Similar::kMesh ? Similar::kFamily : by;
    auto similar = [&](const std::vector<uint32_t>& chosen_ids, const std::vector<uint32_t>& candidates, bool sectors,
                       bool node_kind) {
        std::vector<Thing> chosen;
        for (const uint32_t id : chosen_ids) {
            chosen.push_back(node_kind ? node_thing(id) : thing_of(id, sectors, by == Similar::kMesh));
        }
        std::vector<uint32_t> out;
        if (chosen.empty()) {
            return out;
        }
        for (const uint32_t id : candidates) {
            const Thing thing = node_kind ? node_thing(id) : thing_of(id, sectors, by == Similar::kMesh);
            if (std::ranges::any_of(chosen, [&](const Thing& chosen_thing) {
                    return alike(chosen_thing, thing, node_kind ? node_by : by);
                })) {
                out.push_back(id);
            }
        }
        // (the selection's own first: the primary stays)
        return combine(chosen_ids, out, 1);
    };
    SelectionIds next;
    next.objects = similar(selection_ids.objects, selectable_objects(), false, false);
    next.sectors = similar(selection_ids.sectors, selectable_sectors(), true, false);
    next.nodes = similar(selection_ids.nodes, selectable_nodes(), false, true);
    set_selection(next);
    show_message("Selected " + counted_kinds(next.objects.size(), next.sectors.size(), next.nodes.size()) +
                 " of the same " + similar_name(by));
}

void select_family() { select_similar(Similar::kFamily); }

void select_all()
{
    // (everything the pick filter takes: objects, scenery and nodes together - F4)
    const SelectionIds selection_ids = current_selection();
    const uint32_t filter = pick_filter_now();
    SelectionIds next;
    next.objects = (filter & picking::kObjects) != 0U ? combine(selection_ids.objects, selectable_objects(), 1)
                                                      : selection_ids.objects;
    next.sectors = (filter & picking::kScenery) != 0U ? combine(selection_ids.sectors, selectable_sectors(), 1)
                                                      : selection_ids.sectors;
    next.nodes = (filter & picking::kNodes) != 0U ? combine(selection_ids.nodes, selectable_nodes(), 1)
                                                  : selection_ids.nodes;
    set_selection(next);
    show_message("Selected " + counted_kinds(next.objects.size(), next.sectors.size(), next.nodes.size()));
}

void invert_selection()
{
    const SelectionIds selection_ids = current_selection();
    const uint32_t filter = pick_filter_now();
    SelectionIds next;
    auto inverted = [](const std::vector<uint32_t>& now, const std::vector<uint32_t>& all) {
        std::vector<uint32_t> out;
        for (const uint32_t id : all) {
            if (!get_has(now, id)) {
                out.push_back(id);
            }
        }
        return out;
    };
    if ((filter & picking::kObjects) != 0U) {
        next.objects = inverted(selection_ids.objects, selectable_objects());
    }
    if ((filter & picking::kScenery) != 0U) {
        next.sectors = inverted(selection_ids.sectors, selectable_sectors());
    }
    if ((filter & picking::kNodes) != 0U) {
        next.nodes = inverted(selection_ids.nodes, selectable_nodes());
    }
    set_selection(next);
    show_message("Inverted: " + counted_kinds(next.objects.size(), next.sectors.size(), next.nodes.size()));
}

// --- snapshots ---

std::vector<std::string> snapshots()
{
    std::vector<std::string> names;
    const uint32_t scene = scene_now();
    if (scene == 0U) {
        return names;
    }
    fs::list((layouts_folder() + "\\" + hex_text(scene) + ".*.txt").c_str(), [&](const fs::Found& found) {
        std::string name;
        if (!found.folder && snapshot_of(found.name, scene, &name)) {
            names.push_back(name);
        }
        return true;
    });
    std::ranges::sort(names);
    return names;
}

std::string active_snapshot() { return level_editor_organize_state().state_.snapshot; }

namespace {

bool write_snapshot_file(const std::string& name, std::string* message)
{
    std::string text;
    if (!layout::capture_text(&text)) {
        *message = "Not in a level";
        return false;
    }
    fs::disk().make_folder(layouts_folder().c_str());
    const std::string path = layouts_folder() + "\\" + snapshot_file_name(scene_now(), name);
    // (whole or not at all; a snapshot saved again keeps the one it replaces as <file>.bak)
    std::string why;
    if (!fs::write_whole(path, text, {.keep_previous = true}, &why)) {
        *message = why;
        get_log("ERROR - level editor: layout snapshot %s not written - %s", name.c_str(), why.c_str());
        return false;
    }
    get_log("level editor: layout snapshot %s written - %s", name.c_str(), path.c_str());
    return true;
}

} // namespace

bool save_snapshot(const std::string& name, std::string* message)
{
    if (!valid_snapshot_name(name)) {
        *message = "Invalid name: use letters, digits, _ and - (max 32)";
        return false;
    }
    const std::string before = level_editor_organize_state().state_.snapshot;
    level_editor_organize_state().state_.snapshot = name; // (the layout knows which snapshot it is: the active one)
    if (!write_snapshot_file(name, message)) {
        level_editor_organize_state().state_.snapshot = before;
        return false;
    }
    *message = "Snapshot \"" + name + "\" saved";
    return true;
}

bool switch_snapshot(const std::string& name, std::string* message)
{
    const std::string path = layouts_folder() + "\\" + snapshot_file_name(scene_now(), name);
    std::string text;
    const bool read = fs::read_text(path, &text);
    if ((scene_now() == 0U) || !read) {
        *message = "No snapshot \"" + name + "\" for this level";
        return false;
    }
    // (the layout as it is now kept first: in the active snapshot, else in "previous")
    const std::string keep = level_editor_organize_state().state_.snapshot.empty() || level_editor_organize_state().state_.snapshot == name ? "previous" : level_editor_organize_state().state_.snapshot;
    if (keep != name) {
        const std::string kept = level_editor_organize_state().state_.snapshot;
        level_editor_organize_state().state_.snapshot = keep;
        std::string why;
        if (!write_snapshot_file(keep, &why)) {
            get_log("level editor: the layout before the switch couldn't be kept - %s", why.c_str());
        }
        level_editor_organize_state().state_.snapshot = kept;
    }
    if (!apply_layout_step(text, "Switch snapshot", message)) {
        return false;
    }
    level_editor_organize_state().state_.snapshot = name;
    actions::fire_off(actions::kSave); // (saved as the edited copy's layout - the (EDITED) entry's: the active one)
    *message = "Snapshot \"" + name + "\" loaded (previous kept as \"" + keep + "\")";
    return true;
}

bool delete_snapshot(const std::string& name, std::string* message)
{
    const std::string path = layouts_folder() + "\\" + snapshot_file_name(scene_now(), name);
    if (!valid_snapshot_name(name) || !fs::disk().remove(path.c_str())) {
        *message = "Couldn't delete the snapshot \"" + name + "\"";
        return false;
    }
    if (level_editor_organize_state().state_.snapshot == name) {
        level_editor_organize_state().state_.snapshot.clear();
    }
    *message = "Snapshot \"" + name + "\" deleted";
    return true;
}

} // namespace frontend::level_editor::organize
