// NOT ORIGINAL - the level editor's saved layouts and autosave (ours). See level_editor_layout.h. This file holds
// capturing and applying a layout, the files, the autosave, the modes and the script commands; the layout text (how
// a layout is written and read back) is level_editor_layout_text.cpp.

#include "editor/level_editor_layout.h"
#include "editor/level_editor_library.h"
#include "editor/level_editor_make_rules.h"
#include "engine/ext/extension.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_counted.h"
#include "editor/level_editor_props.h"
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>
#include <array>
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "editor/level_editor_cameras.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_clusters.h"
#include "editor/level_editor_entities.h"
#include "editor/level_editor_faces.h"
#include "editor/level_editor_fields.h"
#include "editor/level_editor_goals.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_links.h"
#include "editor/level_editor_node_create.h"
#include "editor/level_editor_notes.h"
#include "editor/level_editor_picking.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_sets.h"
#include "editor/level_editor_triggers.h"
#include "editor/level_editor_walls.h"
#include "base/core/checksums.h"
#include "editor/level_editor.h"
#include "game/skate/edited_copy_career.h"
#include "editor/level_editor_checks.h"
#include "editor/level_editor_node_edit.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_scale.h"
#include "engine/gfx/screen.h"
#include "base/maths/mat4.h"
#include "game/online/gamenet_manager.h"
#include "engine/net/net_manager.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/node_manager.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "game/skate/game_mode.h"
#include "platform/crash.h"
#include "platform/run_log.h"
#include "game/skate/skate_module.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "game/online/net_game_state.h"

namespace frontend::level_editor::layout {
namespace {

constexpr std::size_t kFileNameSize = 32; // "XXXXXXXX.autosave.txt" with room
constexpr std::size_t kSavedFileNameLength = 12; // "XXXXXXXX.txt"
constexpr int kSceneNameDigits = 8; // the scene checksum's hex digits in a file name
constexpr int kTemporarySuffixRoom = 8; // room after the path for ".tmp"
constexpr std::size_t kSummarySize = 360; // the layout-applied summary line
constexpr std::size_t kRefusalTextSize = 256; // the "refused" message text
constexpr float kRefusalPositionY = 70.0F;
constexpr int kRefusalMilliseconds = 5000; // how long it stays
constexpr int kMostUnreadableKept = 100;      // <scene>.unreadable-<n>.txt: the most kept aside

} // namespace

// --- the autosave's names and times (pure) ---------------------------------------------------------------------

std::string saved_file_name(uint32_t scene)
{
    std::array<char, kFileNameSize> name{};
    text::format_to(name, "%08X.txt", scene);
    return name.data();
}

std::string autosave_file_name(uint32_t scene)
{
    std::array<char, kFileNameSize> name{};
    text::format_to(name, "%08X.autosave.txt", scene);
    return name.data();
}

std::string autosave_later_name(uint32_t scene)
{
    std::array<char, kFileNameSize> name{};
    text::format_to(name, "%08X.autosave.later.txt", scene);
    return name.data();
}

std::string unreadable_name(uint32_t scene, int number)
{
    std::array<char, kFileNameSize> name{};
    if (number <= 1) {
        text::format_to(name, "%08X.unreadable.txt", scene);
    } else {
        text::format_to(name, "%08X.unreadable-%d.txt", scene, number);
    }
    return name.data();
}

bool only_carried(const std::vector<FileLoad::Unread>& unread, const std::vector<std::string>& carried)
{
    return std::ranges::all_of(unread, [&](const FileLoad::Unread& line) {
        return std::ranges::find(carried, line.text) != carried.end();
    });
}

bool autosave_newer(bool have_autosave, uint64_t autosave_time, bool have_saved, uint64_t saved_time)
{
    return have_autosave && (!have_saved || autosave_time > saved_time);
}

// --- the edited copy (pure) --------------------------------------------------------------------------------------

bool apply_edited_copy(uint32_t request, uint32_t level_load, bool network)
{
    return !network && request != 0 && request == level_load;
}

uint32_t request_after_load(uint32_t request, uint32_t level_load, bool network)
{
    return network || request != level_load ? 0 : request;
}

uint32_t request_from_pick(uint32_t load, bool edited, bool network) { return edited && !network ? load : 0; }

bool network_session(bool online, bool net_game, bool net_scene) { return online || net_game || net_scene; }

const char* mode_refusal(const ModeFlags& mode)
{
    if (!mode.known) {
        return "no game mode";
    }
    if (mode.net) {
        return "a network game mode";
    }
    if (mode.career) {
        return "story mode";
    }
    if (mode.classic) {
        return "classic mode";
    }
    if (mode.park_editor_) {
        return "the park editor";
    }
    if (mode.create_goals_) {
        return "create-a-goal";
    }
    if (mode.freeskate || mode.single_session_) {
        return nullptr;
    }
    return "a competitive game mode";
}

std::string edited_text(const char* text)
{
    return std::string(text && (*text != '\0') ? text : "LEVEL") + " (EDITED)";
}

std::string edited_title(const char* level_text, const std::string& name)
{
    return name.empty() ? edited_text(level_text) : name;
}

std::string sign_label(const std::string& name)
{
    if (name.empty()) {
        return "EDITED";
    }
    if (name.size() <= kSignLabelMax) {
        return name;
    }
    return name.substr(0, kSignLabelMax - 1) + ".";
}

bool saved_layout_scene(const std::string& file_name, uint32_t* scene)
{
    // (exactly "XXXXXXXX.txt": "XXXXXXXX.autosave.txt" and "XXXXXXXX.txt.tmp" aren't)
    if (file_name.size() != kSavedFileNameLength ||
        !rules::same_name(file_name.substr(kSceneNameDigits), ".txt")) { // (standard C++, not the C runtime's)
        return false;
    }
    uint32_t value = 0;
    for (int i = 0; i < kSceneNameDigits; ++i) {
        const char character = core::at(file_name, i);
        const int digit = hex_digit(character);
        if (digit < 0) {
            return false;
        }
        value = value << 4 | static_cast<uint32_t>(digit);
    }
    *scene = value;
    return true;
}

uint32_t scene_of_level_text(const char* level)
{
    return level && (*level != '\0') ? checksums::hash_from_text(level) : 0;
}

namespace {

constexpr uint32_t kSkater = 0x5B8AB877; // Skater (the local skater's alias)
constexpr int kSettleFrames = 60;        // (a level's objects and rails are made after its scenes: wait a second)

// NOT ORIGINAL grouping - level_editor_layout.cpp's state (were globals). Made on first use, never destroyed
// (level_editor_layout_state()).
struct LevelEditorLayoutState {
    bool pending_{};
    int wait_{};
    int level_loads_{};
};

LevelEditorLayoutState& level_editor_layout_state()
{
    static core::NoDestroy<LevelEditorLayoutState> state;
    return state.get();
}

// Other modules' records (add_extension).
std::vector<Extension>& get_extensions()
{
    static std::vector<Extension> extensions;
    return extensions;
}
void reset_extensions()
{
    for (const Extension& extension : get_extensions()) {
        if (extension.reset) {
            extension.reset();
        }
    }
}
// (the extensions whose records make objects - `makes_objects` - or the others)
void apply_extensions(const std::vector<std::string>& extra, bool makes_objects)
{
    for (const Extension& extension : get_extensions()) {
        if (!extension.apply || extension.makes_objects != makes_objects) {
            continue;
        }
        std::vector<std::string> mine;
        for (const std::string& line : extra) {
            const std::string word = line.substr(0, line.find(' '));
            if (std::ranges::find(extension.keywords, word) != extension.keywords.end()) {
                mine.push_back(line);
            }
        }
        extension.apply(mine);
    }
}

// NOT ORIGINAL grouping - the layout's snapshot, autosave, the offer and request, the scene switch (were globals). Made
// on first use, never destroyed (layout_save()).
struct LayoutSave {
    // The autosave: the text made by the last Snapshot and where it goes (plain memory the crash hook can write without
    // allocating: `ready` is false while they change), whether it has been written since, whether this run wrote (or
    // restored) this level's autosave, and whether an older one is being offered (nothing written over it meanwhile).
    std::string snapshot_;
    std::array<char, MAX_PATH> snapshot_path_{};
    std::array<char, MAX_PATH> snapshot_folder_{};
    volatile bool snapshot_ready_{};
    volatile bool snapshot_written_ = true;
    bool autosave_ours_{};
    bool offer_pending_{};
    // (EDSAFE) the autosave offered: its path - the autosave itself, or the one put off by Later (autosave_later_name) -
    // what Restore reads and Discard removes.
    std::string offered_path_;
    // The edited copy: the level picked as edited (its load script; 0: none - LevelEditor_PickLevel), whether the level
    // loaded now is its edited copy, whether the last scene was loaded for a network game, and a switch asked for in place
    // (the level picked is the one loaded: +1 to the edited copy, -1 back to the level as shipped) and its wait.
    uint32_t request_{};
    // (round EDMAKE) the copy picked for a level: its key and the level's scene (0: the level's first copy - its files
    // under the scene); and the copy whose layout is in place now (0: none)
    uint32_t copy_key_{};
    uint32_t copy_scene_{};
    uint32_t live_key_{};
    bool edited_copy_{};
    bool net_scene_{};
    int switch_{};
    int switch_wait_{};
    // (round EDMAKE3) a LAN session's edited level: the level (its load script; 0 none), the copy's key on this machine,
    // its play hash and name, and whether this machine is the host that picked it
    struct SessionCopy {
        uint32_t load = 0;
        uint32_t key = 0;
        uint32_t hash = 0;
        std::string name;
        bool host = false;
    };
    SessionCopy session_;
};

LayoutSave& layout_save()
{
    static core::NoDestroy<LayoutSave> state;
    return state.get();
}

// The network game (online::Hub 0x007CCE14, 0x0044E4F0: a network game is on - host or client).
bool in_net_game()
{
    void* net = online::net_game_state().online_hub();
    return (net != nullptr) && static_cast<online::Hub*>(net)->in_net_game();
}

// The level loaded: its load script (the skate module 0x007CE478, +0x378 - as automation.h and the node layer read it).
uint32_t current_load()
{
    const modules::Skate* skate = modules::Skate::sole();
    return skate ? skate->level() : 0;
}

std::string get_folder() { return game_folder_path("thug2-decomp-layouts"); }

// (round EDMAKE: a level's files under the key of its copy picked - file_key)
uint32_t key_of(uint32_t scene)
{
    return layout_save().copy_key_ != 0U && layout_save().copy_scene_ == scene ? layout_save().copy_key_ : scene;
}
std::string path_for(uint32_t scene) { return get_folder() + "\\" + saved_file_name(key_of(scene)); }
std::string autosave_path_for(uint32_t scene) { return get_folder() + "\\" + autosave_file_name(key_of(scene)); }
std::string autosave_later_path_for(uint32_t scene) { return get_folder() + "\\" + autosave_later_name(key_of(scene)); }
std::string file_part(const std::string& path) { return path.substr(path.find_last_of('\\') + 1); }

// (round EDMAKE3) A copy's layout file's play hash (make_rules::play_hash; false: no such file).
bool file_play_hash(uint32_t key, uint32_t* hash)
{
    std::string text;
    if (!fs::read_text(get_folder() + "\\" + saved_file_name(key), &text)) {
        return false;
    }
    *hash = make_rules::play_hash(text);
    return true;
}

// A file's last-write time (false: no such file).
bool write_time(const std::string& path, uint64_t* time)
{
    fs::FileStat data;
    if (!fs::disk().stat(path.c_str(), &data) || data.folder) {
        return false;
    }
    *time = data.write_time;
    return true;
}

// A file's folder and its path.
struct FilePlace {
    const char* folder{};
    const char* path{};
};

// `size` bytes written to `path` through `path`.tmp (a crash while writing leaves the last autosave whole), the folder
// made first. No allocation: the crash hook uses it.
bool write_whole(FilePlace place, const char* data, size_t size)
{
    const auto* const folder = place.folder;
    const auto* const path = place.path;
    std::array<char, MAX_PATH + kTemporarySuffixRoom> temporary{};
    if (text::format_to(temporary, "%s.tmp", path) == 0) {
        return false;
    }
    fs::disk().make_folder(folder);
    fs::OwnedFile file(fs::disk().open(temporary.data(), {.access = fs::Access::kWrite, .sharing = fs::Sharing::kNone,
                                                          .disposition = fs::Disposition::kCreateAlways,
                                                          .hint = fs::Hint::kNormal}));
    if (!file) {
        return false;
    }
    uint32_t written = 0;
    bool ok = fs::disk().write(file.get(), data, static_cast<uint32_t>(size), &written) && written == size;
    file.reset(); // (closed before it's moved)
    ok = ok && fs::disk().replace(temporary.data(), path, false);
    if (!ok) {
        fs::disk().remove(temporary.data());
    }
    return ok;
}

void rows_of(const maths::Mat4& matrix, std::span<float, kRotationFloats> rows)
{
    for (int row = 0; row < 3; ++row) {
        core::at(rows, (row * 3) + 0) = core::at(matrix.row, row).x;
        core::at(rows, (row * 3) + 1) = core::at(matrix.row, row).y;
        core::at(rows, (row * 3) + 2) = core::at(matrix.row, row).z;
    }
}

object_edit::State state_of(uint32_t id, std::span<const float, 3> pos, std::span<const float, kRotationFloats> rows, V3 scale)
{
    object_edit::State state = {};
    state.id = id;
    state.scale = scale;
    state.pos = {.x = core::at(pos, 0), .y = core::at(pos, 1), .z = core::at(pos, 2), .w = 1.0F};
    for (int row = 0; row < 3; ++row) {
        core::at(state.matrix.row, row) = {.x = core::at(rows, (row * 3) + 0),
                                           .y = core::at(rows, (row * 3) + 1),
                                           .z = core::at(rows, (row * 3) + 2),
                                           .w = 0.0F};
        core::at(state.draw_matrix_.row, row) = core::at(state.matrix.row, row);
    }
    core::at(state.matrix.row, 3) = core::at(state.draw_matrix_.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return state;
}

objects::GameEntity* live_object(uint32_t id)
{
    auto* object = core::down_cast<objects::GameEntity>(objects::find_object(id));
    return object && ((object->object_flags() & objects::kObjectFlagDead) == 0U) ? object : nullptr;
}

// An object's edit as the layout saves it (EDSAFE B6): where it is while the editor runs; else - in play, or gone since
// (broken in play) - the editor's own record of it, kept as the editor stopped (object_edit::keep_records), never where
// play left it. False: no edit to save.
bool edit_now(uint32_t id, object_edit::State* edit)
{
    if (level_editor::live_now()) {
        if (objects::GameEntity* object = live_object(id)) {
            *edit = object_edit::store_away(object);
            return true;
        }
    }
    if (const object_edit::State* kept = object_edit::kept_record(id)) {
        *edit = *kept;
        return true;
    }
    return false;
}

// The level's changes as they are now (false: not in a level).
bool get_capture(FileLoad* file)
{
    // (an object the editor's preview is moving along its path: read where it stands - level_editor_entities.h)
    struct PreviewHold {
        PreviewHold(const PreviewHold&) = delete;
        PreviewHold& operator=(const PreviewHold&) = delete;
        PreviewHold() { entities::preview_suspend(); }
        ~PreviewHold() { entities::preview_resume(); }
    };
    const PreviewHold hold;
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene) {
        return false;
    }
    *file = FileLoad{};
    file->scene = scenery::world_scene_key(scene);
    file->sectors = scenery::changed_sectors();
    // (a prop pack's sectors as it loaded - hidden, for a drag's preview or an undone placement - aren't edits)
    std::erase_if(file->sectors, [](const scenery::SectorState& state) { return props::is_resting(state.checksum); });
    file->rails = scenery::changed_rails();
    // (a rail point the editor added: its `point` record has where it is now - not a `rail` offset)
    std::erase_if(file->rails,
                  [](const scenery::RailState& rail_state) { return node_create::is_added(rail_state.name); });
    std::vector<uint32_t> clone_order; // (UX7: the linked copies' clones by their records' order)
    for (const scenery::Replicate& clone : scenery::get_clones()) {
        Placement now;
        // (a set's copy its set took away is kept - EDSETS: level_editor_sets.h)
        if (scenery::placement_now(clone.checksum, &now) &&
            (!scenery::get_hidden(clone.checksum) || sets::keeps_hidden(clone.checksum))) {
            file->clones.push_back(
                {.source = clone.source, .placement = compose(now, clone.source_at_copy_), .id = clone.checksum});
            clone_order.push_back(clone.checksum);
        }
    }
    file->links = links::get_capture(clone_order);
    for (const uint32_t id : object_edit::get_touched()) {
        object_edit::State edit;
        if (!edit_now(id, &edit)) {
            continue;
        }
        ObjectRecord record = {.id = id, .pos = {edit.pos.x, edit.pos.y, edit.pos.z}, .rows = {}};
        rows_of(edit.matrix, record.rows);
        record.scale = edit.scale;
        file->objects.push_back(record);
    }
    for (const object_edit::DupFrom& copy : object_edit::get_copies()) {
        object_edit::State edit;
        if (!edit_now(copy.name, &edit)) {
            continue;
        }
        CopyRecord record = {.name = copy.name, .source = copy.source, .pos = {edit.pos.x, edit.pos.y, edit.pos.z}, .rows = {}};
        rows_of(edit.matrix, record.rows);
        record.scale = edit.scale;
        file->copies.push_back(record);
    }
    // Added nodes (as `node` records, where they are now; the crowns' order is theirs), hidden ones.
    // (rail / path points: the chains' `point` records; the level's points deleted: `drop`, not `hide`)
    file->chains = chains::at_hand();
    file->entities = entities::at_hand(); // (speeds, emitters' sounds)
    file->added = node_create::at_hand();
    // (a trigger volume's node: its own `trigger` record - level_editor_triggers.h)
    std::erase_if(file->added, [](const node_create::Spec& spec) { return spec.owned; });
    file->triggers = triggers::capture_added();
    file->proxims = triggers::capture_proxims();
    std::erase_if(file->added, [](const node_create::Spec& spec) { return chains::is_chain_class(spec.cls); });
    const std::vector<std::string> crowns = node_create::crown_order(file->added);
    if (crowns.size() > 1) {
        file->crown_order_ = crowns;
    }
    for (const uint32_t name : node_create::hidden_names()) {
        if (std::ranges::find(file->chains.dropped, name) == file->chains.dropped.end()) {
            file->hidden.push_back(name);
        }
    }
    file->locks = picking::get_locks();
    file->walls = walls::get_changed();
    for (const node_edit::LinkRecord& node : node_edit::get_changed()) {
        if (node_create::is_added(node.name)) {
            continue; // (its node record has its place)
        }
        const node_edit::Values& v = node.values;
        file->nodes.push_back(
            {.name = node.name, .has_pos_ = true, .has_angles_ = true, .pos = {v.pos.x, v.pos.y, v.pos.z}, .angles = {v.angles.x, v.angles.y, v.angles.z}});
    }
    // (phase 6) the Inspector's field edits: on the node's set record (one made for a node not moved)
    for (const fields::NodeEdits& node : fields::get_changed()) {
        auto it = std::ranges::find_if(file->nodes,
                                       [&](const SetRecord& set_record) { return set_record.name == node.name; });
        if (it == file->nodes.end()) {
            SetRecord record = {};
            record.name = node.name;
            file->nodes.push_back(record);
            it = file->nodes.end() - 1;
        }
        it->fields = node.edits;
    }
    file->level = level_props::at_hand();
    // (map3) collision faces' flags, scenery clusters, camera nodes (their nodes are owned: not `node` records)
    file->faces = faces::get_changed();
    file->clusters = clusters::get_changed();
    file->cameras = cameras::get_capture();
    file->goals = goal_edit::get_capture(); // (their points are owned nodes: not `node` records)
    for (const Extension& extension : get_extensions()) {
        if (!extension.capture) {
            continue;
        }
        for (const std::string& line : extension.capture()) {
            file->extra.push_back(line);
        }
    }
    file->notes = notes::get_capture(); // (UX5)
    // (UX5) the loaded layout's records that didn't resolve, kept unless captured again (level_editor_checks.h)
    file->carried = checks::carried_records(emit_out(*file));
    return true;
}

// A layout file of this level read (false: none - `message` - or not one; logged).
bool read_for(const std::string& path, uint32_t scene, FileLoad* file, std::string* message, const char* none)
{
    std::string text;
    if (!fs::read_text(path, &text)) {
        *message = none;
        return false;
    }
    int line = 0;
    if (!get_take_in(text, file, &line)) {
        *message = "Couldn't read " + file_part(path) + " (line " + std::to_string(line) + ")";
        get_log("ERROR - level editor: %s - %s", message->c_str(), path.c_str());
        return false;
    }
    if (file->scene != scene) {
        *message = "Couldn't read " + file_part(path) + " (another level's layout)";
        get_log("ERROR - level editor: %s - %s", message->c_str(), path.c_str());
        return false;
    }
    if (!file->unread.empty()) {
        get_log("level editor: %s - %d line(s) couldn't be read, kept (the first: line %d)", path.c_str(),
                static_cast<int>(file->unread.size()), file->unread.front().line);
    }
    return true;
}

// (EDSAFE) A file at `path` that isn't a layout of `scene` this build can read, moved aside before a save writes there -
// never written over (`kept`: its new name; empty when there was nothing to keep). False: it couldn't be moved (the
// save mustn't go on).
bool keep_unreadable(const std::string& path, uint32_t scene, std::string* kept, std::string* message)
{
    kept->clear();
    std::string text;
    if (fs::disk().kind(path.c_str()) != fs::PathKind::kFile || !fs::read_text(path, &text)) {
        return true;
    }
    FileLoad file;
    int line = 0;
    if (get_take_in(text, &file, &line) && file.scene == scene) {
        return true;
    }
    for (int number = 1; number < kMostUnreadableKept; ++number) {
        const std::string aside = get_folder() + "\\" + unreadable_name(key_of(scene), number);
        if (fs::disk().kind(aside.c_str()) != fs::PathKind::kNone) {
            continue;
        }
        if (!fs::disk().replace(path.c_str(), aside.c_str(), true)) {
            break;
        }
        *kept = file_part(aside);
        get_log("level editor: %s couldn't be read (line %d) - kept as %s, not saved over", path.c_str(), line,
                aside.c_str());
        return true;
    }
    *message = "Not saved: " + file_part(path) + " can't be read and couldn't be kept";
    get_log("ERROR - level editor: %s", message->c_str());
    return false;
}

// A layout put in place: copies of sectors made (each of its source as loaded - the sources aren't moved yet - then
// put where they were), sectors and rails placed, objects placed, copies of objects placed (made unless one of that
// name is already there).
std::string get_apply(const FileLoad& file)
{
    // (the prop packs it uses loaded first: their sectors are what its sector / clone records may name -
    // level_editor_props.h)
    props::load_from_layout(file.extra);
    std::vector<scenery::SectorState> clones;
    std::vector<uint32_t> clone_made;
    for (const CloneRecord& record : file.clones) {
        // (EDSAFE B9) The copy its id names, when this level load still has it (put back by an undo, a layout put back:
        // hidden by reset_to_level) - shown and placed again, the same copy: the undo steps, locks, labels and groups
        // that name it still do. Else made again with that id (a layout loading: nothing has it yet).
        uint32_t made = 0;
        Placement placement = record.placement;
        if (record.id != 0U && std::ranges::find(clone_made, record.id) == clone_made.end()) {
            for (const scenery::Replicate& clone : scenery::get_clones()) {
                // (only one taken away - a paste of a copy that's still there makes another)
                if (clone.checksum == record.id && clone.source == record.source && scenery::get_hidden(clone.checksum) &&
                    outer_of(record.placement, clone.source_at_copy_, &placement)) {
                    made = clone.checksum;
                }
            }
        }
        if (made == 0U) {
            placement = record.placement;
            made = scenery::get_duplicate(record.source, record.id);
        }
        clone_made.push_back(made); // (UX7: by the records' order, 0 for one not made - the linked copies)
        if (made != 0U) {
            clones.push_back({.checksum = made, .placement = placement, .hidden = false});
        }
    }
    scenery::apply_states(clones, {});
    scenery::apply_states(file.sectors, file.rails);
    // The objects: the level's placed, the new things made, then the copies - each kind after the kinds its records
    // may name as their source (make_rules::object_records_order: a copy of a new thing needs that thing made first).
    int objects = 0;
    int copies = 0;
    for (const make_rules::ObjectRecords kind : make_rules::object_records_order()) {
        switch (kind) {
        case make_rules::ObjectRecords::kLevelObjects:
            for (const ObjectRecord& record : file.objects) {
                if (object_edit::get_restore(state_of(record.id, record.pos, record.rows, record.scale))) {
                    object_edit::touch(record.id);
                    ++objects;
                }
            }
            break;
        case make_rules::ObjectRecords::kNewThings:
            apply_extensions(file.extra, true);
            break;
        case make_rules::ObjectRecords::kObjectCopies:
            for (const CopyRecord& record : file.copies) {
                const bool there = object_edit::is_copy(record.name) && (live_object(record.name) != nullptr);
                if ((there || (object_edit::make_copy(record.source,
                                                      {.x = core::at(record.pos, 0),
                                                       .y = core::at(record.pos, 1),
                                                       .z = core::at(record.pos, 2)},
                                                      record.name) != nullptr)) &&
                    object_edit::get_restore(state_of(record.name, record.pos, record.rows, record.scale))) {
                    ++copies;
                }
            }
            break;
        }
    }
    // Nodes added (in the overlay, in order: one re-registration), the added crowns' order, the level's nodes hidden.
    std::string message;
    const int added = file.added.empty() ? 0 : node_create::create_all(file.added, &message);
    if (!file.crown_order_.empty()) {
        node_create::apply_crown_order(file.crown_order_);
    }
    int hidden = 0;
    for (const uint32_t name : file.hidden) {
        if (node_create::conceal(name, true)) {
            ++hidden;
        }
    }
    // Level nodes moved / turned (a node the level no longer has is skipped).
    int nodes = 0;
    for (const SetRecord& record : file.nodes) {
        node_edit::Values values;
        if (!node_edit::get_take_in(record.name, &values)) {
            continue;
        }
        if (record.has_pos_) {
            values.pos = {.x = core::at(record.pos, 0), .y = core::at(record.pos, 1), .z = core::at(record.pos, 2)};
        }
        if (record.has_angles_) {
            values.angles = {.x = core::at(record.angles, 0), .y = core::at(record.angles, 1), .z = core::at(record.angles, 2)};
        }
        if ((record.has_pos_ || record.has_angles_) && node_edit::assign_value(record.name, values)) {
            ++nodes;
        }
    }
    // (phase 6) the Inspector's field edits (written into the nodes already if the edited copy's level array got them
    // as it loaded - on_node_array_added; the same values again here), the level's properties.
    std::vector<fields::NodeEdits> edits;
    for (const SetRecord& record : file.nodes) {
        if (!record.fields.empty()) {
            edits.push_back({.name = record.name, .edits = record.fields});
        }
    }
    const int fields = edits.empty() ? 0 : fields::get_apply(edits);
    for (const fields::NodeEdits& node : edits) {
        static const uint32_t kModel = checksums::hash_from_text("model");
        for (const fields::Edit& edit : node.edits) {
            if (edit.key == kModel) {
                entities::model_edited(node.name); // (a copy's own model: made again with it)
            }
        }
    }
    level_props::assign_value(file.level);
    picking::set_locks(file.locks);
    // Chains (phase 4): added rail / path points, relinked and dropped level points, terrains - the rail manager built
    // again with them; peds / cars whose path changed made again.
    if (!chains::vacant(file.chains)) {
        chains::change_phase(file.chains);
    }
    // Collision (level_editor_walls.h): invisible walls moved / switched off, drawn pieces' collision switched off - after
    // the sectors (a piece shown by them gets its switch back).
    walls::apply_states(file.walls);
    entities::change_phase(file.entities); // (after the nodes and copies: the emitters and objects they name)
    walls::tick();
    const int triggers = triggers::get_apply(file.triggers, &message);
    if (!message.empty()) {
        get_log("level editor: %s", message.c_str());
    }
    if (!file.proxims.empty()) {
        get_log("level editor: %d of the layout's %u proximity node edits in place",
                triggers::apply_proxims(file.proxims), static_cast<unsigned>(file.proxims.size()));
    }
    // (map3) collision faces' flags - after the sectors (a moved piece's shared collision took its faces along: theirs
    // are set there), scenery clusters (after the level's own registration), camera nodes.
    const int faces = faces::get_apply(file.faces);
    const int clusters = clusters::get_apply(file.clusters);
    const int cameras = cameras::get_apply(file.cameras);
    goal_edit::get_apply(file.goals); // (after the nodes: their points' nodes made; in play unless the editor runs)
    if (const int links =
            links::get_apply(file.links, clone_made)) { // (UX7: the linked copies - after their copies were made)
        get_log("level editor: the layout's %d linked-copy groups in place", links);
    }
    apply_extensions(file.extra, false); // (other modules' records: level_editor_organize.h)
    if ((faces != 0) || (clusters != 0) || (cameras != 0)) {
        get_log("level editor: the layout's %d collision faces, %d trick-object clusters, %d cameras put in place",
                faces, clusters, cameras);
    }
    if (const int notes = notes::get_apply(file.notes)) { // (UX5: note pins)
        get_log("level editor: the layout's %d notes put in place", notes);
    }
    checks::note_layout_applied(file); // (UX5: records that don't resolve - logged, listed, kept)
    std::array<char, kSummarySize> summary{};
    text::format_to(
        summary,
        "%u pieces, %u copies, %u rail points, %d objects, %d object copies, %d nodes, %d added, %d hidden, "
        "%u chain points, %u relinked, %u dropped, %u collision switches / walls, %d triggers, %d fields%s",
        static_cast<unsigned>(file.sectors.size()), static_cast<unsigned>(clones.size()),
        static_cast<unsigned>(file.rails.size()), objects, copies, nodes, added, hidden,
        static_cast<unsigned>(file.chains.points.size()), static_cast<unsigned>(file.chains.links.size()),
        static_cast<unsigned>(file.chains.dropped.size()), static_cast<unsigned>(file.walls.size()), triggers, fields,
        level_props::vacant(file.level) ? "" : ", level properties");
    return summary.data();
}

// Everything the editor has changed in this level put back as the level has it, before another layout goes in place
// of it: moved / hidden sectors and rails back, copies of sectors hidden (a layout leaves hidden copies out), moved
// objects back where they first were, copies of objects removed - but those named in `keep` (put in place again by
// Apply).
void reset_to_level(const FileLoad& keep)
{
    // (the chains first: added points removed, links and terrains as the level has them, dropped points shown, the
    // rail manager built again - then the moved rail points below are put back in it)
    chains::change_phase(chains::State{});
    std::vector<scenery::SectorState> sectors = scenery::changed_sectors();
    for (scenery::SectorState& state : sectors) {
        state.placement = {.quarters = 0, .offset = {.x = 0.0F, .y = 0.0F, .z = 0.0F}};
        state.hidden = false;
    }
    for (const scenery::Replicate& clone : scenery::get_clones()) {
        Placement now = {.quarters = 0, .offset = {.x = 0.0F, .y = 0.0F, .z = 0.0F}};
        scenery::placement_now(clone.checksum, &now);
        if (!scenery::get_hidden(clone.checksum)) {
            sectors.push_back({.checksum = clone.checksum, .placement = now, .hidden = true});
        }
    }
    std::vector<scenery::RailState> rails = scenery::changed_rails();
    for (scenery::RailState& state : rails) {
        state.placement = {.quarters = 0, .offset = {.x = 0.0F, .y = 0.0F, .z = 0.0F}};
        state.hidden = false;
    }
    scenery::apply_states(sectors, rails);
    walls::reset_all(); // (walls back where the level has them, every collision switch as the level had it)
    for (const uint32_t id : object_edit::get_touched()) {
        if (const object_edit::State* origin = object_edit::get_origin(id)) {
            object_edit::get_restore(*origin);
        }
    }
    // (a copy: removing a copy changes the list)
    const auto copies = std::vector<object_edit::DupFrom>(object_edit::get_copies());
    for (const object_edit::DupFrom& copy : copies) {
        bool kept = false;
        for (const CopyRecord& record : keep.copies) {
            kept = kept || record.name == copy.name;
        }
        if (!kept) {
            object_edit::remove_copy(copy.name);
        }
    }
    node_edit::reset_all();
    triggers::reset_all();    // (the editor's trigger volumes and their nodes removed, the level's turned on again)
    node_create::reset_all(); // (added nodes removed, hidden ones shown: Apply makes the layout's again)
    fields::reset_all();
    level_props::assign_value(level_props::Props{});
    entities::change_phase(entities::State{});
    // (map3) every face's flags and every piece's cluster back as the level has them; the cameras went with the added
    // nodes (node_create::reset_all) - Apply makes the layout's again
    faces::reset_all();
    clusters::reset_all();
    cameras::reset_all();
    goal_edit::reset_all(); // (out of play, their points' nodes removed - Apply makes the layout's again)
    links::reset_all();     // (UX7)
    reset_extensions();
    notes::reset_all();              // (UX5)
    checks::forget_layout_records(); // (UX5: Apply notes the next layout's again)
}

// The crash hook's write (no allocation; run_guarded catches a fault in it).
void write_snapshot()
{
    if (write_whole({.folder = layout_save().snapshot_folder_.data(), .path = layout_save().snapshot_path_.data()},
                    layout_save().snapshot_.data(), layout_save().snapshot_.size())) {
        layout_save().snapshot_written_ = true;
    }
}

} // namespace

void add_extension(const Extension& extension) { get_extensions().push_back(extension); }

bool store_away(std::string* message)
{
    FileLoad file;
    if (!get_capture(&file)) {
        *message = "No level loaded";
        return false;
    }
    // (EDSAFE) read back as the next load will read it: a record that wouldn't read again isn't written (the file
    // stays as it was)
    const std::string layout_text = emit_out(file);
    FileLoad again;
    int line = 0;
    if (!get_take_in(layout_text, &again, &line) || again.scene != file.scene || !only_carried(again.unread, file.carried)) {
        const int bad = again.unread.empty() ? line : again.unread.front().line;
        *message = "Not saved: line " + std::to_string(bad) + " wouldn't read back";
        get_log("ERROR - level editor: %s: %s", message->c_str(),
                again.unread.empty() ? "" : again.unread.front().text.c_str());
        return false;
    }
    fs::disk().make_folder(get_folder().c_str());
    const std::string path = path_for(file.scene);
    std::string kept;
    if (!keep_unreadable(path, file.scene, &kept, message)) {
        return false;
    }
    // (whole or not at all; the layout it replaces kept as <scene>.txt.bak - one generation)
    std::string why;
    if (!fs::write_whole(path, layout_text, {.keep_previous = kept.empty()}, &why)) {
        *message = "Not saved: " + why;
        get_log("ERROR - level editor: %s - %s", message->c_str(), path.c_str());
        return false;
    }
    std::array<char, kRefusalTextSize> text{};
    text::format_to(
        text,
        "Saved: %s, %s, %s, %s, %s, %s, %u added, %u hidden, %s",
        level_editor::counted(static_cast<std::size_t>(file.sectors.size()), "piece", "pieces").c_str(), level_editor::counted(static_cast<std::size_t>(file.clones.size()), "copy", "copies").c_str(),
        level_editor::counted(static_cast<std::size_t>(file.rails.size()), "rail point", "rail points").c_str(), level_editor::counted(static_cast<std::size_t>(file.objects.size()), "object", "objects").c_str(),
        level_editor::counted(static_cast<std::size_t>(file.copies.size()), "object copy", "object copies").c_str(), level_editor::counted(static_cast<std::size_t>(file.nodes.size()), "node", "nodes").c_str(),
        static_cast<unsigned>(file.added.size()), static_cast<unsigned>(file.hidden.size()),
        level_editor::counted(static_cast<std::size_t>(file.triggers.size()), "trigger", "triggers").c_str());
    *message = text.data();
    if (!kept.empty()) {
        *message += " (the old file couldn't be read: kept as " + kept + ")";
    }
    get_log("level editor: %s - %s", message->c_str(), path.c_str());
    // (saved: the autosave's changes are in the layout now, or the user chose these over them - one put off by Later
    // too)
    for (const std::string& autosave : {autosave_path_for(file.scene), autosave_later_path_for(file.scene)}) {
        if (fs::disk().remove(autosave.c_str())) {
            get_log("level editor: autosave deleted - %s", autosave.c_str());
        }
    }
    layout_save().snapshot_ready_ = false;
    layout_save().snapshot_written_ = true;
    layout_save().offer_pending_ = false;
    return true;
}

bool read_in(std::string* message)
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene) {
        *message = "Not in a level";
        return false;
    }
    // (round EDMAKE4: the copy's own rule, as the load that asked for it - copy_refused: offline as before, in a LAN
    // session the session's own copy too. get_refused, the editor's, turned every LAN session's copy away here, after
    // the load had agreed to it: host and players played the level as shipped)
    if (const char* why = copy_play_refused()) {
        *message = std::string("Layout not applied: ") + why;
        get_log("level editor: %s", message->c_str());
        return false;
    }
    const std::string path = path_for(scenery::world_scene_key(scene));
    layout_save().live_key_ = key_of(scenery::world_scene_key(scene)); // (the copy in place now, read or not)
    FileLoad file;
    if (!read_for(path, scenery::world_scene_key(scene), &file, message, "No saved layout for this level")) {
        return false;
    }
    *message = "Layout loaded: " + get_apply(file);
    get_log("level editor: %s - %s", message->c_str(), path.c_str());
    return true;
}

bool get_snapshot()
{
    FileLoad file;
    if (!get_capture(&file)) {
        return false;
    }
    std::string text = emit_out(file);
    const std::string path = autosave_path_for(file.scene);
    if (layout_save().snapshot_ready_ && text == layout_save().snapshot_ &&
        path == layout_save().snapshot_path_.data()) {
        return true;
    }
    layout_save().snapshot_ready_ = false; // (the crash hook leaves it alone while it changes)
    layout_save().snapshot_.swap(text);
    strncpy_s(layout_save().snapshot_path_.data(), layout_save().snapshot_path_.size(), path.c_str(), _TRUNCATE);
    strncpy_s(layout_save().snapshot_folder_.data(), layout_save().snapshot_folder_.size(), get_folder().c_str(), _TRUNCATE);
    layout_save().snapshot_written_ = false;
    layout_save().snapshot_ready_ = true;
    return true;
}

bool write_autosave()
{
    if (!layout_save().snapshot_ready_ || layout_save().snapshot_written_ || layout_save().offer_pending_) {
        return false;
    }
    if (!write_whole({.folder = layout_save().snapshot_folder_.data(), .path = layout_save().snapshot_path_.data()}, layout_save().snapshot_.data(), layout_save().snapshot_.size())) {
        get_log("level editor: couldn't write the autosave %s", layout_save().snapshot_path_.data());
        return false;
    }
    layout_save().snapshot_written_ = true;
    layout_save().autosave_ours_ = true;
    get_log("level editor: autosaved - %s", layout_save().snapshot_path_.data());
    return true;
}

void write_autosave_from_crash()
{
    static volatile LONG busy = 0;
    if (!layout_save().snapshot_ready_ || layout_save().snapshot_written_ || layout_save().offer_pending_ ||
        InterlockedExchange(&busy, 1)) {
        return;
    }
    run_guarded(write_snapshot);
    if (layout_save().snapshot_written_) {
        get_log("level editor: the unsaved changes were autosaved - %s (Ctrl+R restores them)", layout_save().snapshot_path_.data());
    } else {
        get_log("level editor: the unsaved changes couldn't be autosaved - %s", layout_save().snapshot_path_.data());
    }
    busy = 0;
}

bool autosave_offered()
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene || layout_save().autosave_ours_ || get_refused()) {
        return false;
    }
    const uint32_t name = scenery::world_scene_key(scene);
    uint64_t saved_time = 0;
    const bool have_saved = write_time(path_for(name), &saved_time);
    // (the autosave, else one put off by Later in an earlier visit - the newer of the two when both are there)
    layout_save().offer_pending_ = false;
    uint64_t offered_time = 0;
    for (const std::string& path : {autosave_path_for(name), autosave_later_path_for(name)}) {
        uint64_t autosave_time = 0;
        const bool have_autosave = write_time(path, &autosave_time);
        if (autosave_newer(have_autosave, autosave_time, have_saved, saved_time) &&
            (!layout_save().offer_pending_ || autosave_time > offered_time)) {
            layout_save().offer_pending_ = true;
            layout_save().offered_path_ = path;
            offered_time = autosave_time;
        }
    }
    if (layout_save().offer_pending_) {
        get_log("level editor: an autosave newer than the saved layout - %s (Ctrl+R restores, Ctrl+Shift+R discards)",
                layout_save().offered_path_.c_str());
    }
    return layout_save().offer_pending_;
}

namespace {

// The autosave Restore reads and Discard removes: the one offered (the autosave itself, or the one Later put off), else
// the autosave.
std::string offered_now(uint32_t scene)
{
    const std::string& offered = layout_save().offered_path_;
    return !offered.empty() && fs::disk().kind(offered.c_str()) == fs::PathKind::kFile ? offered : autosave_path_for(scene);
}

} // namespace

bool postpone_autosave()
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene || !layout_save().offer_pending_) {
        return false;
    }
    const uint32_t name = scenery::world_scene_key(scene);
    const std::string later = autosave_later_path_for(name);
    if (layout_save().offered_path_ != later &&
        !fs::disk().replace(layout_save().offered_path_.c_str(), later.c_str(), true)) {
        get_log("ERROR - level editor: the autosave couldn't be put off - %s (autosaving stays off until it's restored "
                "or discarded)",
                layout_save().offered_path_.c_str());
        return false;
    }
    layout_save().offered_path_ = later;
    layout_save().offer_pending_ = false; // (autosaving goes on: the offered file is beside it now)
    get_log("level editor: the autosave put off (Later) - %s; autosaving goes on", later.c_str());
    return true;
}

bool restore_autosave(std::string* message)
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene) {
        *message = "Not in a level";
        return false;
    }
    const uint32_t name = scenery::world_scene_key(scene);
    const std::string path = offered_now(name);
    FileLoad file;
    if (!read_for(path, name, &file, message, "No autosave for this level")) {
        return false;
    }
    reset_to_level(file);
    *message = "Autosave restored: " + get_apply(file);
    get_log("level editor: %s - %s", message->c_str(), path.c_str());
    layout_save().offer_pending_ = false;
    if (path != autosave_path_for(name)) {
        fs::disk().remove(path.c_str()); // (a put-off one: restored, it's this run's changes now - autosaved as they go)
    }
    layout_save().offered_path_.clear();
    layout_save().autosave_ours_ = true; // (it's this run's now: the next autosave goes over it)
    return true;
}

bool discard_autosave(std::string* message)
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene) {
        *message = "Not in a level";
        return false;
    }
    const std::string path = offered_now(scenery::world_scene_key(scene));
    layout_save().offer_pending_ = false;
    layout_save().offered_path_.clear();
    if (!fs::disk().remove(path.c_str())) {
        *message = "No autosave to discard";
        return false;
    }
    layout_save().autosave_ours_ = false;
    *message = "Autosave discarded";
    get_log("level editor: autosave discarded - %s", path.c_str());
    return true;
}

int level_loads() { return level_editor_layout_state().level_loads_; }

namespace {

// A level of its own from now on (an in-place switch between shipped and edited): the editor's unsaved changes and
// the autosave state start again, as for a new level.
void forget_session()
{
    ++level_editor_layout_state().level_loads_;
    layout_save().snapshot_ready_ = false;
    layout_save().snapshot_written_ = true;
    layout_save().autosave_ours_ = false;
    layout_save().offer_pending_ = false;
}

// The level picked is the one loaded (the level select doesn't load it again): switched to its edited copy (the layout
// put in place) or back to the level as shipped (everything put back as the level has it).
void switch_in_place(int to)
{
    if (get_refused()) {
        return;
    }
    std::string message;
    if (to > 0 && !layout_save().edited_copy_) {
        layout_save().edited_copy_ = true;
        career::get_edited_copy(true); // (the career's gap list kept as it is first - game/skate/edited_copy_career.h)
        read_in(&message);
        get_log("level editor: switched to the edited copy in place (%s)", message.c_str());
    } else if (to > 0 && layout_save().live_key_ != key_of(scenery::world_scene_key(scenery::main_scene()))) {
        // (round EDMAKE: another copy of the level loaded picked - the one in place put back, the picked one read)
        reset_to_level(FileLoad{});
        read_in(&message);
        get_log("level editor: switched to another edited copy in place (%s)", message.c_str());
    } else if (to < 0 && layout_save().edited_copy_) {
        reset_to_level(FileLoad{});
        layout_save().edited_copy_ = false;
        layout_save().live_key_ = 0;
        layout_save().copy_key_ = 0;
        career::get_edited_copy(false); // (the career's gap list put back as before)
        get_log("level editor: switched back to the level as shipped in place");
    } else {
        return;
    }
    forget_session();
}

// The level structures (levels.qb's Level_<x> - load_script=Load_<x>, level="<scene>", name="<title>" - and the
// ported levels', which make_menu_level adds the same way): by load script, the scene and the title.
struct LevelInfo {
    uint32_t scene;
    std::string title;
    script::Struct* structure = nullptr; // (phase 6: its level properties go in here - level_editor_level_props.h)
    uint32_t node_array_ = 0;            // (its qb='s node array: level_nodes::node_array_checksum)
};
std::unordered_map<uint32_t, LevelInfo> levels_by_load()
{
    static const uint32_t kLoadScript = checksums::hash_from_text("load_script");
    static const uint32_t kLevel = checksums::hash_from_text("level");
    static const uint32_t kName = checksums::hash_from_text("name");
    static const uint32_t kQb = checksums::hash_from_text("qb");
    std::unordered_map<uint32_t, LevelInfo> levels;
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry;
         entry = script::get_next_symbol(entry)) {
        if (entry->type() != script::QbValueKind::kStruct || !entry->value().structure()) {
            continue;
        }
        uint32_t load = 0;
        const char* level = nullptr;
        if (!entry->value().structure()->read_hash_value(kLoadScript, &load, 0) ||
            !entry->value().structure()->fetch_text(kLevel, &level, 0)) {
            continue;
        }
        const char* title = nullptr;
        entry->value().structure()->fetch_text(kName, &title, 0);
        const char* qb = nullptr;
        entry->value().structure()->fetch_text(kQb, &qb, 0);
        levels.emplace(load, LevelInfo{.scene = scene_of_level_text(level),
                                       .title = title ? title : "",
                                       .structure = entry->value().structure(),
                                       .node_array_ = qb && (*qb != '\0') ? level_nodes::node_array_checksum(qb) : 0});
    }
    return levels;
}

// The copies saved (the folder's "<8 hex digits>.txt" that read as layouts), ordered by level then key - the level's
// first copy (key == scene) first.
std::vector<SavedCopy> read_saved_copies()
{
    std::vector<SavedCopy> copies;
    fs::list((get_folder() + "\\*.txt").c_str(), [&](const fs::Found& found) {
        uint32_t key = 0;
        std::string text;
        FileLoad file;
        int line = 0;
        if (!found.folder && saved_layout_scene(found.name, &key) && fs::read_text(get_folder() + "\\" + found.name, &text) &&
            get_take_in(text, &file, &line) && file.scene != 0U) {
            copies.push_back({.key = key, .scene = file.scene, .name = file.level.name, .card = file.level});
        }
        return true;
    });
    std::ranges::sort(copies, [](const SavedCopy& a, const SavedCopy& b) {
        const bool a_first = a.key == a.scene;
        const bool b_first = b.key == b.scene;
        if (a.scene != b.scene) {
            return a.scene < b.scene;
        }
        if (a_first != b_first) {
            return a_first;
        }
        return rules::compare_names(a.name, b.name) < 0;
    });
    return copies;
}

} // namespace

void on_scene_loaded(const char* name, bool is_net)
{
    // (a prop pack loaded into the level being edited isn't a new level - level_editor_props.h)
    if (props::is_pack_scene(name)) {
        return;
    }
    props::forget_level();
    // (a new level: the copies and moved objects of the last are gone with it - and its autosave was written when the
    // editor was left)
    scenery::get_clones().clear();
    object_edit::forget_level();
    node_edit::forget_level();
    fields::forget_level();
    level_props::forget_level();
    faces::forget_level(); // (map3: nothing written - the level's collision and trick objects went with it)
    clusters::forget_level();
    cameras::forget_level();
    goal_edit::forget_level(); // (a goal of ours still in the goal manager taken out: its nodes went with the level)
    links::forget_level();     // (UX7)
    notes::forget_level();     // (UX5)
    checks::forget_level();    // (UX5: the issues, the ignored list, the unresolved records)
    chains::forget_level(); // (before the overlay goes: the level's links put back while its array is the one loaded)
    node_create::forget_level();
    entities::forget_level();
    picking::clear_locks();
    reset_extensions();
    level_editor_layout_state().pending_ = true; // (Tick decides: the edited copy if it was picked, never in a network session)
    level_editor_layout_state().wait_ = 0;
    ++level_editor_layout_state().level_loads_;
    layout_save().snapshot_ready_ = false;
    layout_save().snapshot_written_ = true;
    layout_save().autosave_ours_ = false;
    layout_save().offer_pending_ = false;
    layout_save().edited_copy_ = false;
    layout_save().live_key_ = 0;
    career::get_edited_copy(false); // (the career's gap list put back as before the edited copy)
    layout_save().net_scene_ = is_net;
    layout_save().switch_ = 0;
}

void tick()
{
    const bool up = render::current_level() != 0 && (objects::find_object(kSkater) != nullptr) &&
                    (scenery::main_scene() != nullptr);
    if ((layout_save().switch_ != 0) && up && ++layout_save().switch_wait_ >= kSettleFrames) {
        const int to = layout_save().switch_;
        layout_save().switch_ = 0;
        switch_in_place(to);
    }
    // The mode became a career-type one with the edited copy loaded (the level not loaded again): back to the level as
    // shipped at once - nothing done from now on is done in the edited copy. (Not while the editor runs: the mode
    // can't change then; it's put back once the editor is left.)
    if (layout_save().edited_copy_ && up && !live_now()) {
        // (round EDMAKE3: a LAN session's own copy plays in the session's network modes - copy_refused)
        if (const char* mode = copy_play_refused()) {
            reset_to_level(FileLoad{});
            layout_save().edited_copy_ = false;
            layout_save().request_ = 0;
            layout_save().copy_key_ = 0;
            layout_save().live_key_ = 0;
            level_editor_layout_state().pending_ = false;
            layout_save().switch_ = 0;
            career::get_edited_copy(false); // (the career's gap list put back as before)
            forget_session();
            get_log("level editor: the game mode is now %s - the edited copy put back as the level as shipped (edited "
                    "levels are free skate / single session only)",
                    mode);
            return;
        }
    }
    if (!level_editor_layout_state().pending_ || !up) {
        return;
    }
    if (++level_editor_layout_state().wait_ < kSettleFrames) {
        return;
    }
    level_editor_layout_state().pending_ = false;
    // The level as shipped, unless it was picked as its edited copy (and never in a network session or a career-type
    // mode).
    const uint32_t load = current_load();
    // (round EDMAKE3: in a LAN session, the session's own copy - copy_refused)
    const char* refusal = copy_refused(load);
    const bool refused = refusal != nullptr;
    const std::string why = refused ? refusal : "";
    const bool apply = apply_edited_copy(layout_save().request_, load, refused);
    layout_save().request_ = request_after_load(layout_save().request_, load, refused);
    // (map4: the level structure's own ambient light / fog - a bake's ed_ keys, or the edited copy's written there for
    // this load - taken before it's put back; never in a network session)
    level_props::on_level_up(network_active());
    // (the level's structure as the level has it again: load_level has read the edited copy's properties by now)
    level_props::restore_structure();
    if (!apply) {
        layout_save().copy_key_ = 0; // (as shipped: a copy made from here is its first, unless one is picked)
        if (has_saved_layout()) {
            get_log("level editor: %s loaded as shipped%s - its edited copy is the level select's (EDITED) entry",
                    level_title().c_str(), refused ? (" (" + why + ")").c_str() : "");
        }
        return;
    }
    layout_save().edited_copy_ = true;
    career::get_edited_copy(true); // (the career's gap list kept as it is first - game/skate/edited_copy_career.h)
    std::string message;
    read_in(&message);
    level_props::on_edited_copy_up(level_props::at_hand()); // (its start, if it names one)
}

void on_node_array_added(uint32_t array)
{
    // (round EDCONTENT2: new things' animations and textures for any node array with ed_made nodes - a baked level's
    // own as much as an edited copy's; a baked level loads with no edited copy asked for - level_editor_library.h)
    library::load_assets_of_array(array);
    if ((layout_save().request_ == 0U) || copy_refused(layout_save().request_) != nullptr) {
        return;
    }
    // (the level picked as its edited copy - its level structure names its node array (qb=) and its scene (level=))
    std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
    auto level = levels.find(layout_save().request_);
    if (level == levels.end() || (level->second.node_array_ == 0U) || level->second.node_array_ != array) {
        return;
    }
    FileLoad file;
    std::string message;
    if (!read_for(path_for(level->second.scene), level->second.scene, &file, &message, "No saved layout")) {
        return;
    }
    std::vector<fields::NodeEdits> edits;
    for (const SetRecord& record : file.nodes) {
        if (!record.fields.empty()) {
            edits.push_back({.name = record.name, .edits = record.fields});
        }
    }
    if (edits.empty()) {
        return;
    }
    const int applied = fields::apply_early(array, edits);
    get_log(
        "level editor: the edited copy's node array %s loaded - %d field edits written into its nodes before they're "
        "made",
        object_edit::caption(array).c_str(), applied);
}

bool saved_props(uint32_t scene, level_props::Props* props)
{
    FileLoad file;
    std::string text;
    if (!fs::read_text(path_for(scene), &text)) {
        return false;
    }
    int line = 0;
    if (!get_take_in(text, &file, &line) || file.scene != scene) {
        return false;
    }
    *props = file.level;
    return !level_props::vacant(file.level);
}

bool network_active()
{
    const net::Hub* net = net::Hub::sole();
    return network_session((net != nullptr) && net->is_online(), in_net_game(), layout_save().net_scene_);
}

bool lan_session()
{
    const net::Hub* net = net::Hub::sole();
    return network_active() && !((net != nullptr) && net->is_online());
}

const char* copy_refused(uint32_t load)
{
    const ModeFlags mode = current_mode();
    const LayoutSave::SessionCopy& session = layout_save().session_;
    return make_rules::copy_refusal({.network = network_active(),
                                     .lan = lan_session(),
                                     .agreed = load != 0U && session.load == load,
                                     .mode_refused = mode_refusal(mode),
                                     .net_mode = mode.net});
}

const char* copy_play_refused() { return copy_refused(current_load()); }

bool session_copy(uint32_t load, ext::SessionCopy* out)
{
    const LayoutSave::SessionCopy& session = layout_save().session_;
    if (!lan_session() || !session.host || session.load == 0U || session.load != load) {
        return false;
    }
    *out = {.key = session.key, .hash = session.hash, .name = session.name};
    return true;
}

bool copy_offered(uint32_t load, const ext::SessionCopy* copy, std::string* why)
{
    LayoutSave& save = layout_save();
    if (copy == nullptr) {
        // (the level as shipped: no copy kept for it - a level the host loads plain is plain here)
        if (!save.session_.host) {
            if (save.session_.load != 0U) {
                get_log("level editor: the host loads %s as shipped", object_edit::caption(load).c_str());
            }
            save.session_ = {};
            if (save.request_ == load && network_active()) {
                save.request_ = 0;
                save.copy_key_ = 0;
            }
        }
        return true;
    }
    // (the host's own client: its own pick)
    if (save.session_.host && save.session_.load == load && save.session_.hash == copy->hash) {
        return true;
    }
    const std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
    const auto level = levels.find(load);
    const uint32_t scene = level != levels.end() ? level->second.scene : 0U;
    std::vector<uint32_t> keys;
    std::vector<uint32_t> hashes;
    for (const SavedCopy& saved : read_saved_copies()) {
        uint32_t hash = 0;
        if (scene != 0U && saved.scene == scene && file_play_hash(saved.key, &hash)) {
            keys.push_back(saved.key);
            hashes.push_back(hash);
        }
    }
    const make_rules::CopyAnswer answer = make_rules::match_copy(copy->hash, hashes);
    const std::string name = copy->name.empty() ? std::string("the host's edited level") : copy->name;
    if (answer.match != make_rules::CopyMatch::kHave) {
        *why = answer.match == make_rules::CopyMatch::kMissing ? "You don't have " + name
                                                                : "Your " + name + " isn't the host's";
        get_log("level editor: the host's edited level %s (play hash %08X) - %s", name.c_str(), copy->hash,
                answer.match == make_rules::CopyMatch::kMissing ? "no copy of that level here"
                                                                : "this game's copies of it are other versions");
        save.session_ = {};
        return false;
    }
    const uint32_t key = core::at(keys, static_cast<std::size_t>(answer.index));
    save.session_ = {.load = load, .key = key, .hash = copy->hash, .name = name, .host = false};
    save.request_ = load;
    save.copy_scene_ = scene;
    save.copy_key_ = key != scene ? key : 0U;
    level_nodes::set_node_array_added_hook(&on_node_array_added);
    get_log("level editor: the host's edited level %s - this game's copy %08X loads with it", name.c_str(), key);
    return true;
}

ModeFlags current_mode()
{
    // (gamemode.qb's property names; is_career and is_classic as IsCareerMode 0x005AEFC0 / the goal win 0x005576D0 ask)
    static const uint32_t kIsFreeskate = 0x337E7779;
    static const uint32_t kIsSingleSession = checksums::hash_from_text("is_singlesession");
    static const uint32_t kIsCareer = 0x1DED1EA4;
    static const uint32_t kIsClassic = 0x5A2C589A;
    static const uint32_t kIsCreateGoals = checksums::hash_from_text("is_creategoals");
    static const uint32_t kIsParkEditor = checksums::hash_from_text("is_parkeditor");
    static const uint32_t kIsNet = checksums::hash_from_text("is_net");
    ModeFlags flags;
    goals::MatchRules* mode = goals::game_mode();
    if (!mode) {
        return flags;
    }
    // (0x00553220: the mode's structure's integer `property`, non-zero)
    auto is = [mode](uint32_t property) { return mode->is_true(property); };
    flags.known = true;
    flags.freeskate = is(kIsFreeskate);
    flags.single_session_ = is(kIsSingleSession);
    flags.career = is(kIsCareer);
    flags.classic = is(kIsClassic);
    flags.create_goals_ = is(kIsCreateGoals);
    flags.park_editor_ = is(kIsParkEditor);
    flags.net = is(kIsNet);
    flags.players = mode->get_starting_rider_count();
    return flags;
}

const char* career_mode_active() { return mode_refusal(current_mode()); }

bool get_refused(std::string* why)
{
    std::string reason;
    if (network_active()) {
        reason = "a network session: layouts are offline only";
    } else if (const char* mode = career_mode_active()) {
        reason = std::string(mode) + ": edited levels are free skate / single session only";
    }
    if (why) {
        *why = reason;
    }
    return !reason.empty();
}

void panel_message(const char* text)
{
    static const uint32_t kScript = checksums::hash_from_text("create_panel_message");
    if (!text || (*text == '\0') || render::current_level() == 0 || !script::script_exists(kScript)) {
        return;
    }
    gsl::owner<script::Struct*> params = script::new_struct();
    params->append_word(checksums::hash_from_text("text"), text);
    params->put_name_key(checksums::Name{checksums::hash_from_text("id")}, checksums::hash_from_text("level_editor_refused_message"));
    params->insert_pair(checksums::Name{checksums::hash_from_text("pos")}, {.x = render::kLayoutCentreX, .y = kRefusalPositionY});
    params->put_int(checksums::Name{checksums::hash_from_text("time")}, kRefusalMilliseconds);
    script::spawn_script(kScript, params);
    params->get_clear();
    script::delete_struct(params);
}

bool editing_copy() { return layout_save().edited_copy_; }

bool has_saved_layout()
{
    render::WorldScene* scene = scenery::main_scene();
    uint64_t time = 0;
    return render::current_level() != 0 && (scene != nullptr) &&
           write_time(path_for(scenery::world_scene_key(scene)), &time);
}

std::string level_title()
{
    // (phase 6: the edited copy's own name, as its level properties give it)
    if (layout_save().edited_copy_ && !level_props::at_hand().name.empty()) {
        return level_props::at_hand().name;
    }
    // (the symbols walked once a level: the toolbar asks every frame)
    static uint32_t g_cached_load = 0;
    static uint32_t g_cached_scene = 0;
    static std::string cached;
    const uint32_t load = current_load();
    const uint32_t scene = scenery::world_scene_key(scenery::main_scene());
    if (load != g_cached_load || scene != g_cached_scene || cached.empty()) {
        g_cached_load = load;
        g_cached_scene = scene;
        std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
        auto it = levels.find(load);
        if (it != levels.end() && !it->second.title.empty()) {
            cached = it->second.title;
        } else if (scene != 0U) {
            cached = object_edit::caption(scene);
        } else {
            cached = "";
        }
    }
    return cached;
}

bool enter_edited_copy(std::string* message)
{
    if (render::current_level() == 0 || !scenery::main_scene()) {
        *message = "Not in a level";
        return false;
    }
    if (network_active()) {
        *message = "Level editor is not available online";
        return false;
    }
    if (const char* mode = career_mode_active()) {
        *message = std::string("No level editor in ") + mode; // (free skate and single session only)
        return false;
    }
    // (round EDMAKE3: two players on one screen play the level - Play > Two Players; the editor opens once it's one
    // player again - level_editor_shell.h)
    if (const char* players = make_rules::editor_players_refusal(current_mode().players)) {
        *message = players;
        return false;
    }
    layout_save().switch_ = 0;
    layout_save().request_ = current_load(); // (loaded again, it stays the edited copy)
    if (layout_save().edited_copy_) {
        message->clear();
        return true;
    }
    layout_save().edited_copy_ = true;
    layout_save().live_key_ = key_of(scenery::world_scene_key(scenery::main_scene()));
    career::get_edited_copy(true); // (the career's gap list kept as it is first - game/skate/edited_copy_career.h)
    level_editor_layout_state().pending_ = false;             // (put in place here, not again by Tick)
    std::string loaded;
    if (has_saved_layout() && read_in(&loaded)) {
        *message = "Editing " + level_title() + " (Edited)";
    } else {
        // (EDSAFE: a file that couldn't be read says so - it is kept, never saved over: keep_unreadable)
        *message = has_saved_layout() ? loaded + " - the file is kept" : "Editing " + level_title() + " (New)";
        if (has_saved_layout()) {
            // (round EDUI: in a dialog too - the toast goes in seconds)
            log_panel::error("Couldn't read the saved layout",
                             loaded + ". The file is kept: saving puts it aside first (.unreadable.txt).");
        }
    }
    get_log("level editor: %s (%s)", message->c_str(), loaded.c_str());
    return true;
}

bool reset_level(ResetText reset_text)
{
    auto* const before = reset_text.before;
    auto* const message = reset_text.message;
    FileLoad file;
    if (!get_capture(&file)) {
        *message = "Not in a level";
        return false;
    }
    *before = emit_out(file);
    reset_to_level(FileLoad{});
    // (the edited copy's files: the saved layout - its level select entry - kept as its previous generation,
    // <scene>.txt.bak, never deleted; the autosaves deleted)
    const std::string saved = path_for(file.scene);
    const std::string kept = fs::previous_of(saved);
    bool had_layout = fs::disk().kind(saved.c_str()) == fs::PathKind::kFile;
    if (had_layout && !fs::disk().replace(saved.c_str(), kept.c_str(), true)) {
        get_log("ERROR - level editor: reset - %s couldn't be kept as %s: left as it is", saved.c_str(), kept.c_str());
        had_layout = false; // (nothing was moved: the message says only the reset)
    } else if (had_layout) {
        get_log("level editor: reset - the saved layout kept as %s", kept.c_str());
    }
    for (const std::string& path : {autosave_path_for(file.scene), autosave_later_path_for(file.scene)}) {
        if (fs::disk().remove(path.c_str())) {
            get_log("level editor: reset - deleted %s", path.c_str());
        }
    }
    layout_save().offered_path_.clear();
    layout_save().snapshot_ready_ = false;
    layout_save().snapshot_written_ = true;
    layout_save().autosave_ours_ = false;
    layout_save().offer_pending_ = false;
    *message = had_layout ? "Level reset; the saved layout kept as " + file_part(kept) : std::string("Level reset");
    get_log("level editor: %s", message->c_str());
    return true;
}

bool capture_text(std::string* text)
{
    FileLoad file;
    if (!get_capture(&file)) {
        return false;
    }
    *text = emit_out(file);
    return true;
}

bool put_back(const std::string& before, std::string* message)
{
    FileLoad file;
    int line = 0;
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || !scene || !get_take_in(before, &file, &line) ||
        file.scene != scenery::world_scene_key(scene)) {
        *message = "Couldn't restore the changes";
        return false;
    }
    reset_to_level(file);
    const std::string summary = get_apply(file);
    *message = "Layout put back (unsaved)";
    get_log("level editor: %s - %s", message->c_str(), summary.c_str());
    return true;
}

void on_level_load_asked(uint32_t load)
{
    // (round EDCONTENT2: every load - a baked level's new things need their assets as much as an edited copy's)
    level_nodes::set_node_array_added_hook(&on_node_array_added);
    level_props::restore_structure();
    // (a load comes: Tick puts the copy in place once the level is up - never also a switch in place)
    layout_save().switch_ = 0;
    const char* refusal = copy_refused(load); // (round EDMAKE3: a LAN session's own copy too)
    const bool refused = refusal != nullptr;
    const std::string why = refused ? refusal : "";
    if (!make_rules::props_for_load(layout_save().request_, load, refused)) {
        if (layout_save().request_ != 0U && refused) {
            get_log("level editor: a load of the edited copy asked - its level properties left out (%s)", why.c_str());
        }
        return;
    }
    std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
    auto level = levels.find(load);
    level_props::Props props;
    const bool found = level != levels.end() && saved_props(level->second.scene, &props);
    get_log("level editor: a load of the edited copy asked - %s", found ? "its level properties go into the level's structure"
                                                                        : "it has no level properties saved");
    if (found) {
        level_props::export_to_struct(level->second.structure, props);
    }
}

bool cfunc_pick_level(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kLevel = checksums::hash_from_text("level");
    static const uint32_t kEditedLayout = checksums::hash_from_text("edited_layout");
    uint32_t load = 0;
    if (params) {
        params->read_hash_value(kLevel, &load, 0);
    }
    // (round EDMAKE: edited_layout=<copy key> picks one copy; the bare flag the level's first)
    uint32_t key = 0;
    const bool edited = (params != nullptr) && (params->has_bare_flag(kEditedLayout) || params->read_hash_value(kEditedLayout, &key, 0));
    // (never in a network session or a career-type mode: the level as shipped - except a LAN session's host, whose pick
    // is the session's edited level: round EDMAKE3)
    std::string why;
    const bool lan_pick = lan_session() && edited;
    const bool network = !lan_pick && get_refused(&why);
    if (edited && network) {
        get_log("level editor: an edited copy picked - refused, the level as shipped (%s)", why.c_str());
    }
    layout_save().request_ = request_from_pick(load, edited, network);
    {
        const std::unordered_map<uint32_t, LevelInfo> picked = levels_by_load();
        const auto level = picked.find(load);
        layout_save().copy_scene_ = level != picked.end() ? level->second.scene : 0U;
        layout_save().copy_key_ = layout_save().request_ != 0U && key != layout_save().copy_scene_ ? key : 0U;
    }
    // (round EDMAKE3) the LAN session's edited level: this host's pick, told to our clients with its play hash
    if (lan_session()) {
        LayoutSave::SessionCopy session;
        const uint32_t picked = layout_save().copy_key_ != 0U ? layout_save().copy_key_ : layout_save().copy_scene_;
        uint32_t hash = 0;
        if (layout_save().request_ != 0U && file_play_hash(picked, &hash)) {
            std::string name;
            for (const SavedCopy& saved : read_saved_copies()) {
                name = saved.key == picked ? saved.name : name;
            }
            if (name.empty()) {
                const std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
                const auto level = levels.find(load);
                name = edited_title(level != levels.end() ? level->second.title.c_str() : "", "");
            }
            session = {.load = load, .key = picked, .hash = hash, .name = name, .host = true};
            get_log("level editor: the LAN session's level is the edited copy %08X (play hash %08X)", picked, hash);
        } else if (layout_save().request_ != 0U) {
            layout_save().request_ = 0; // (no saved layout: as shipped)
        }
        layout_save().session_ = session;
    }
    // (phase 6) the edited copy's field edits go into its node array as it loads; its level properties into its level
    // structure now, before load_level reads it (put back once the level is up - Tick - or another level is picked)
    level_nodes::set_node_array_added_hook(&on_node_array_added);
    // (round EDMAKE2: its level properties go into its level structure when its load is asked for -
    // on_level_load_asked -, not here: whether this pick loads the level again isn't known yet)
    level_props::restore_structure();
    const bool loaded_already = (load != 0U) && load == current_load() && render::current_level() != 0;
    // (the level already loaded: the level select may not load it again - then switched in place once its menus are
    // gone; a load asked for meanwhile cancels the switch - on_level_load_asked)
    const bool other_copy = layout_save().edited_copy_ && layout_save().request_ != 0U &&
                            layout_save().live_key_ != key_of(layout_save().copy_scene_);
    if (loaded_already && !network && ((layout_save().request_ != 0) != layout_save().edited_copy_ || other_copy)) {
        layout_save().switch_ = (layout_save().request_ != 0U) ? 1 : -1;
        layout_save().switch_wait_ = 0;
    }
    get_log("level editor: level picked - %s%s", object_edit::caption(load).c_str(),
            (layout_save().request_ != 0U) ? " (its edited copy)" : " (as shipped)");
    return true;
}

bool cfunc_edited_levels(script::Struct* /*params*/, script::Context context)
{
    // (round EDMAKE3: a LAN session's host picks one too - copy_refusal)
    if (!context || !context.args() || (get_refused() && !lan_session())) {
        return false;
    }
    const std::vector<SavedCopy> saved = read_saved_copies();
    if (saved.empty()) {
        return false;
    }
    static const uint32_t kLevel = checksums::hash_from_text("level");
    static const uint32_t kText = checksums::hash_from_text("text");
    static const uint32_t kEditedLayout = checksums::hash_from_text("edited_layout");
    static const uint32_t kSignLabel = checksums::hash_from_text("sign_label");
    static const auto kLists = std::to_array<const char*>({"level_select_menu_level_info",       "level_select_menu_thug1_level_info",
                                         "level_select_menu_thps4_level_info", "level_select_menu_thps3_level_info",
                                         "level_select_menu_thaw_level_info",  "level_select_menu_misc_level_info"});
    static const auto kDropped = std::to_array<const char*>({"new_vmenu", "hold_vmenu"}); // (columns of the level's own section)
    std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
    std::vector<script::Struct*> entries;
    std::vector<uint32_t> done;
    for (const char* list : kLists) {
        script::Array* array = script::fetch_list(list);
        if (!array || array->kind_tag() != script::QbValueKind::kStruct) {
            continue;
        }
        for (uint32_t i = 0; i < array->extent(); ++i) {
            auto* entry = array->struct_at(i);
            uint32_t load = 0;
            if (!entry || !entry->read_hash_value(kLevel, &load, 0)) {
                continue;
            }
            auto level = levels.find(load);
            if (level == levels.end() || std::ranges::find(done, level->second.scene) != done.end()) {
                continue;
            }
            done.push_back(level->second.scene);
            const char* text = nullptr;
            entry->fetch_text(kText, &text, 0);
            // (round EDMAKE: an entry for each of the level's copies - edited_layout=<its key>)
            for (const SavedCopy& saved_copy : saved) {
                if (saved_copy.scene != level->second.scene) {
                    continue;
                }
                // (phase 6 / map4: the edited copy's own name, when its level properties give it one - its title, and
                // the label the overlay's level select draws on its sign: sign_label -
                // tools/pipeline/menu_level/level_select.ts)
                gsl::owner<script::Struct*> copy = script::new_struct();
                copy->merge_structure(entry);
                for (const char* flag : kDropped) {
                    copy->remove_flag(checksums::hash_from_text(flag));
                }
                copy->append_word(kText, edited_title(text, saved_copy.name).c_str());
                copy->append_word(kSignLabel, sign_label(saved_copy.name).c_str());
                copy->put_name_key(checksums::Name{kEditedLayout}, saved_copy.key);
                entries.push_back(copy);
            }
        }
    }
    if (entries.empty()) {
        return false;
    }
    gsl::owner<script::Array*> array = script::new_array();
    array->configure_size_kind(static_cast<uint32_t>(entries.size()), script::QbValueKind::kStruct);
    for (size_t i = 0; i < entries.size(); ++i) {
        array->set_cell(static_cast<uint32_t>(i), script::Cell::of(core::at(entries, i)));
    }
    context.args()->append_array_ref("edited_list", array);
    context.args()->put_int("edited_count", static_cast<int>(entries.size()));
    return true;
}

namespace {

// The level select's lists (as LevelEditor_EditedLevels reads them) and their names.
constexpr auto kCatalogLists = std::to_array<const char*>(
    {"level_select_menu_level_info", "level_select_menu_thug1_level_info", "level_select_menu_thps4_level_info",
     "level_select_menu_thps3_level_info", "level_select_menu_thps2_level_info", "level_select_menu_thaw_level_info",
     "level_select_menu_thp8_level_info", "level_select_menu_thpg_level_info", "level_select_menu_misc_level_info"});
constexpr auto kCatalogSections =
    std::to_array<const char*>({"THUG2", "THUG", "THPS4", "THPS3", "THPS2", "THAW", "Project 8", "Proving Ground", "More"});

} // namespace

const char* catalog_section(int section)
{
    return section >= 0 && std::cmp_less(section, kCatalogSections.size()) ? core::at(kCatalogSections, section) : "";
}

std::vector<CatalogLevel> level_catalog()
{
    static const uint32_t kLevel = checksums::hash_from_text("level");
    static const uint32_t kText = checksums::hash_from_text("text");
    static const uint32_t kDevkitOnly = checksums::hash_from_text("DEVKIT_ONLY");
    static const uint32_t kLoadingScreen = checksums::hash_from_text("loading_screen");
    static const uint32_t kCreatedPark = checksums::hash_from_text("load_sk5ed_gameplay");
    constexpr std::string_view kSelectPicture = "loadscrn_sel_";
    const std::unordered_map<uint32_t, LevelInfo> levels = levels_by_load();
    const std::vector<SavedCopy> saved = read_saved_copies();
    std::vector<CatalogLevel> catalog;
    for (size_t list = 0; list < kCatalogLists.size(); ++list) {
        script::Array* array = script::fetch_list(core::at(kCatalogLists, list));
        if (!array || array->kind_tag() != script::QbValueKind::kStruct) {
            continue;
        }
        for (uint32_t i = 0; i < array->extent(); ++i) {
            auto* entry = array->struct_at(i);
            uint32_t load = 0;
            if (!entry || !entry->read_hash_value(kLevel, &load, 0) || load == kCreatedPark ||
                entry->has_bare_flag(kDevkitOnly)) {
                continue;
            }
            const auto level = levels.find(load);
            if (level == levels.end() ||
                std::ranges::any_of(catalog, [load](const CatalogLevel& known) { return known.load == load; })) {
                continue;
            }
            const char* text = nullptr;
            entry->fetch_text(kText, &text, 0);
            CatalogLevel item;
            item.load = load;
            item.scene = level->second.scene;
            item.title = text != nullptr && *text != '\0' ? text : level->second.title;
            item.section = static_cast<int>(list);
            const char* picture = nullptr;
            if (level->second.structure != nullptr && level->second.structure->fetch_text(kLoadingScreen, &picture, 0) &&
                picture != nullptr && std::string_view(picture).starts_with(kSelectPicture)) {
                item.picture = picture;
            }
            // (round EDMAKE: each of its copies, its first - the scene's own key - first)
            for (const SavedCopy& saved_copy : saved) {
                if (saved_copy.scene == item.scene) {
                    item.copies.push_back({.key = saved_copy.key,
                                           .title = edited_title(item.title.c_str(), saved_copy.name),
                                           .author = saved_copy.card.author,
                                           .description = saved_copy.card.description,
                                           .picture = has_card_picture(saved_copy.key) ? card_picture_path(saved_copy.key)
                                                                                       : saved_copy.card.loading});
                }
            }
            item.edited = !item.copies.empty();
            if (item.edited) {
                item.edited_title = item.copies.front().title;
            }
            catalog.push_back(std::move(item));
        }
    }
    return catalog;
}

uint32_t loaded_level() { return render::current_level() != 0 ? current_load() : 0U; }

// --- edited copies (round EDMAKE) ---------------------------------------------------------------------------------

uint32_t file_key(uint32_t scene) { return key_of(scene); }

uint32_t copy_key()
{
    render::WorldScene* scene = scenery::main_scene();
    return render::current_level() != 0 && scene != nullptr ? key_of(scenery::world_scene_key(scene)) : 0U;
}

std::vector<SavedCopy> saved_copies() { return read_saved_copies(); }

std::string layouts_folder() { return get_folder(); }

std::string card_picture_path(uint32_t key) { return get_folder() + "\\" + make_rules::key_text(key) + ".card.png"; }

bool has_card_picture(uint32_t key) { return fs::disk().kind(card_picture_path(key).c_str()) == fs::PathKind::kFile; }

bool adopt_copy_key(uint32_t key)
{
    render::WorldScene* scene = scenery::main_scene();
    if (render::current_level() == 0 || scene == nullptr || get_refused() || key == 0U) {
        return false;
    }
    const uint32_t level_scene = scenery::world_scene_key(scene);
    layout_save().copy_scene_ = level_scene;
    layout_save().copy_key_ = key == level_scene ? 0U : key;
    layout_save().live_key_ = key;
    layout_save().request_ = current_load(); // (loaded again, it stays this copy)
    if (!layout_save().edited_copy_) {
        layout_save().edited_copy_ = true;
        career::get_edited_copy(true); // (the career's gap list kept as it is first - game/skate/edited_copy_career.h)
    }
    // (the autosave state is this copy's from now on: the old copy's offer and snapshot don't follow it)
    layout_save().offer_pending_ = false;
    layout_save().offered_path_.clear();
    layout_save().snapshot_ready_ = false;
    layout_save().snapshot_written_ = true;
    layout_save().autosave_ours_ = false;
    get_log("level editor: the edited copy is %08X from now on", key);
    return true;
}

uint32_t load_of_scene(uint32_t scene)
{
    for (const auto& [load, info] : levels_by_load()) {
        if (info.scene == scene) {
            return load;
        }
    }
    return 0U;
}

} // namespace frontend::level_editor::layout
