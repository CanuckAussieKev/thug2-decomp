// NOT ORIGINAL - making and sharing levels in the level editor (ours; see level_editor_levels.h).

#include "editor/level_editor_levels.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_camera.h"
#include "editor/level_editor_content.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_import.h"
#include "editor/level_editor_internal.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_prefabs.h"
#include "editor/level_editor_props.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_ui.h"
#include "engine/file/disk.h"
#include "engine/ext/extension.h"
#include "engine/file/disk_files.h"
#include "engine/script/names.h"
#include "platform/run_log.h"

namespace frontend::level_editor::levels {
namespace {

namespace mr = make_rules;

constexpr std::string_view kDeletedFolder = "deleted";

std::string layout_path(uint32_t key) { return layout::layouts_folder() + "\\" + layout::saved_file_name(key); }

// The files of copy `key` that go with it (every "<key>.<rest>" but the layout's own - make_rules::sidecar_for).
std::vector<std::string> sidecars_of(uint32_t key)
{
    std::vector<std::string> names;
    fs::list((layout::layouts_folder() + "\\" + mr::key_text(key) + ".*").c_str(), [&](const fs::Found& found) {
        if (!found.folder && mr::sidecar_for(found.name, key, key).has_value()) {
            names.emplace_back(found.name);
        }
        return true;
    });
    std::ranges::sort(names);
    return names;
}

// Whether a key is taken: a file of it in the layouts folder, or a level's scene.
bool key_taken(uint32_t key)
{
    bool any = false;
    fs::list((layout::layouts_folder() + "\\" + mr::key_text(key) + ".*").c_str(), [&](const fs::Found& /*found*/) {
        any = true;
        return false;
    });
    return any || layout::load_of_scene(key) != 0U;
}

uint32_t fresh_key(uint32_t scene) { return mr::fresh_copy_key(scene, key_taken); }

// The names of the copies of the level with scene `scene` (but `except`).
std::vector<std::string> copy_names(uint32_t scene, uint32_t except)
{
    std::vector<std::string> names;
    for (const layout::SavedCopy& copy : layout::saved_copies()) {
        if (copy.scene == scene && copy.key != except && !copy.name.empty()) {
            names.push_back(copy.name);
        }
    }
    return names;
}

bool find_copy(uint32_t key, layout::SavedCopy* found)
{
    for (const layout::SavedCopy& copy : layout::saved_copies()) {
        if (copy.key == key) {
            *found = copy;
            return true;
        }
    }
    return false;
}

// A layout's text with its level properties' name set (read back as the layout reads: false, `why`, when it wouldn't).
bool renamed_text(const std::string& text, const std::string& name, std::string* out, std::string* why)
{
    layout::FileLoad file;
    int line = 0;
    if (!layout::get_take_in(text, &file, &line)) {
        *why = "the layout can't be read (line " + std::to_string(line) + ")";
        return false;
    }
    file.level.name = name;
    *out = layout::emit_out(file);
    layout::FileLoad again;
    if (!layout::get_take_in(*out, &again, &line) || again.scene != file.scene || again.level.name != name) {
        *why = "the renamed layout wouldn't read back";
        return false;
    }
    return true;
}

// The files of copy `from` that go with it copied to copy `to` (each whole). False at the first that failed.
bool copy_sidecars(uint32_t from, uint32_t to, std::string* why)
{
    for (const std::string& name : sidecars_of(from)) {
        const std::optional<std::string> renamed = mr::sidecar_for(name, from, to);
        std::string bytes;
        if (!renamed || !fs::read_text(layout::layouts_folder() + "\\" + name, &bytes) ||
            !fs::write_whole(layout::layouts_folder() + "\\" + *renamed, bytes, {}, why)) {
            if (why->empty()) {
                *why = name + " couldn't be read";
            }
            return false;
        }
    }
    return true;
}

bool refused(std::string* message)
{
    std::string why;
    if (layout::get_refused(&why)) {
        *message = "Not now: " + why;
        return true;
    }
    return false;
}

// The prefabs made in the level with scene `scene` (their ids and text).
struct PrefabFile {
    std::string id;
    std::string text;
};
std::vector<PrefabFile> prefabs_of(uint32_t scene)
{
    const std::string folder = import::output_folder() + "\\" + prefabs::kFolder;
    std::vector<PrefabFile> found_files;
    fs::list((folder + "\\*.txt").c_str(), [&](const fs::Found& found) {
        std::string text;
        prefabs::Prefab prefab;
        const std::string name = found.name;
        if (!found.folder && fs::read_text(folder + "\\" + name, &text) && prefabs::read_prefab(text, &prefab) &&
            prefab.scene == scene) {
            found_files.push_back({.id = name.substr(0, name.size() - 4), .text = text});
        }
        return true;
    });
    std::ranges::sort(found_files, {}, &PrefabFile::id);
    return found_files;
}

std::vector<std::string> lines_of(const std::string& text)
{
    std::vector<std::string> lines;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        at = end + 1;
    }
    return lines;
}

std::string text_of(const std::vector<std::string>& lines)
{
    std::string text;
    for (const std::string& line : lines) {
        text += line + "\n";
    }
    return text;
}

// A file of the copy kept as lines when it is text (no NUL, no stray control bytes), else as base64.
bool is_text(const std::string& bytes)
{
    return std::ranges::all_of(bytes, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x20U || byte == '\n' || byte == '\r' || byte == '\t';
    });
}

// The prop packs a layout uses (its `prop <pack>` records).
std::vector<std::string> packs_in(const std::vector<std::string>& lines)
{
    std::vector<std::string> packs;
    for (const std::string& line : lines) {
        if (line.starts_with("prop ")) {
            std::string id = line.substr(5);
            id = id.substr(0, id.find(' '));
            if (!id.empty() && std::ranges::find(packs, id) == packs.end()) {
                packs.push_back(id);
            }
        }
    }
    return packs;
}

// The level card picture's shot (take_card_picture).
struct CardShooting {
    mr::CardShot shot;
    view_cam::Pose pose;  // (the bookmark's)
    view_cam::Pose saved; // (the camera before)
    uint32_t key = 0;     // (the copy)
    int busy_frames = 0;  // (frames the screenshot was busy)
    uint32_t generation = 0;
};

CardShooting& card_shooting()
{
    static core::NoDestroy<CardShooting> state;
    return state.get();
}

// The shot is written here first, then moved over the card picture once the screenshot's worker has closed it (a
// file it still writes can't be moved): the card never half written. Not a "<key>.*" file: never one of a copy's.
std::string card_shot_path() { return layout::layouts_folder() + "\\card-shot.png"; }

} // namespace

bool take_card_picture(int bookmark, std::string* message)
{
    CardShooting& shooting = card_shooting();
    if (shooting.shot.stage != mr::CardStage::kIdle) {
        *message = "A picture is being taken";
        return false;
    }
    if (!live_now() || !layout::editing_copy() || layout::copy_key() == 0U) {
        *message = "Open an edited level in the editor";
        return false;
    }
    if (!view_cam::bookmark_pose(bookmark - 1, &shooting.pose)) {
        *message = "No camera bookmark " + std::to_string(bookmark) + " - Ctrl+" + std::to_string(bookmark) + " stores one";
        return false;
    }
    shooting.key = layout::copy_key();
    shooting.busy_frames = 0;
    fs::disk().make_folder(layout::layouts_folder().c_str());
    fs::disk().remove(card_shot_path().c_str());
    shooting.shot = {.stage = mr::CardStage::kJump, .frames = 0};
    get_log("level editor: level card picture from camera bookmark %d asked", bookmark);
    return true;
}

void tick_card_picture(const view_cam::Rig& rig)
{
    CardShooting& shooting = card_shooting();
    if (shooting.shot.stage == mr::CardStage::kIdle) {
        return;
    }
    const mr::CardStep step = mr::card_step(shooting.shot);
    if (step.jump) {
        shooting.saved = view_cam::pose_now(rig);
        view_cam::jump_to(rig, shooting.pose);
    }
    if (step.shoot && !ext::request_event_shot("level card", card_shot_path())) {
        // (the screenshot busy with another picture: asked again next frame - for a while)
        if (++shooting.busy_frames < mr::kCardWaitFrames) {
            return;
        }
        view_cam::jump_to(rig, shooting.saved);
        shooting.shot = {};
        log_panel::error("Couldn't take the picture", "The screenshot stayed busy");
        return;
    }
    if (step.restore) {
        view_cam::jump_to(rig, shooting.saved);
    }
    if (step.poll) {
        const std::string shot = card_shot_path();
        if (fs::disk().kind(shot.c_str()) == fs::PathKind::kFile &&
            fs::disk().replace(shot.c_str(), layout::card_picture_path(shooting.key).c_str(), true)) {
            shooting.shot = {};
            ++shooting.generation;
            shell::levels_changed(); // (the Start page's card reads it)
            get_log("level editor: level card picture written: %s", layout::card_picture_path(shooting.key).c_str());
            hud::get_message("Level card picture taken", hud::kShortMessageSeconds);
            return;
        }
    }
    if (step.give_up) {
        get_log("level editor: level card picture not written (%s never came)", card_shot_path().c_str());
        log_panel::error("Couldn't take the picture", "The screenshot wasn't written - see the log");
    }
    shooting.shot = step.next;
}

bool card_picture_frame() { return mr::card_step(card_shooting().shot).clean; }

bool card_picture_busy() { return card_shooting().shot.stage != mr::CardStage::kIdle; }

uint32_t card_picture_generation() { return card_shooting().generation; }

std::string shared_folder() { return game_folder_path("thug2-decomp-shared"); }

std::vector<std::string> shared_files()
{
    std::vector<std::string> names;
    fs::list((shared_folder() + "\\*" + mr::kShareExtension).c_str(), [&](const fs::Found& found) {
        if (!found.folder) {
            names.emplace_back(found.name);
        }
        return true;
    });
    std::ranges::sort(names);
    return names;
}

bool save_as(const std::string& name, std::string* message)
{
    const std::string tidy = mr::tidy_name(name);
    const uint32_t from = layout::copy_key();
    if (from == 0U) {
        *message = "Not in a level";
        return false;
    }
    if (tidy.empty()) {
        *message = "Type a name";
        return false;
    }
    if (refused(message)) {
        return false;
    }
    layout::SavedCopy base{};
    const uint32_t scene = find_copy(from, &base) ? base.scene : from;
    const uint32_t key = fresh_key(scene);
    if (key == 0U) {
        *message = "No room for another copy of this level";
        return false;
    }
    std::string why;
    if (!copy_sidecars(from, key, &why)) {
        *message = "Not saved: " + why;
        get_log("ERROR - level editor: save as - %s", message->c_str());
        return false;
    }
    if (!layout::adopt_copy_key(key)) {
        *message = "Not saved: not in a level";
        return false;
    }
    level_props::Props props = level_props::at_hand();
    props.name = mr::free_name(tidy, copy_names(scene, key));
    level_props::assign_value(props);
    std::string saved;
    if (!internal::save_layout(&saved)) {
        *message = saved;
        return false;
    }
    *message = "Saved as " + props.name;
    get_log("level editor: saved as %s - copy %s of the level %08X", props.name.c_str(), mr::key_text(key).c_str(), scene);
    return true;
}

bool rename_copy(uint32_t key, const std::string& name, std::string* message)
{
    const std::string tidy = mr::tidy_name(name);
    if (refused(message)) {
        return false;
    }
    if (key == layout::copy_key() && layout::editing_copy()) {
        // (the copy being edited: an edit like the Level panel's - one undo step, saved with the level)
        level_props::Props props = level_props::at_hand();
        props.name = tidy;
        ui::Request request{.kind = ui::Request::Kind::kLevelProps};
        request.props = props;
        ui::push_request(request);
        ui::push_request(ui::Request{.kind = ui::Request::Kind::kLevelPropsDone});
        *message = tidy.empty() ? "Name cleared" : "Renamed " + tidy;
        return true;
    }
    std::string text;
    std::string renamed;
    std::string why;
    const std::string path = layout_path(key);
    if (!fs::read_text(path, &text)) {
        *message = "No such level";
        return false;
    }
    if (!renamed_text(text, tidy, &renamed, &why) || !fs::write_whole(path, renamed, {.keep_previous = true}, &why)) {
        *message = "Not renamed: " + why;
        get_log("ERROR - level editor: rename - %s (%s)", message->c_str(), path.c_str());
        return false;
    }
    *message = tidy.empty() ? "Name cleared" : "Renamed " + tidy;
    get_log("level editor: copy %s renamed \"%s\"", mr::key_text(key).c_str(), tidy.c_str());
    return true;
}

bool duplicate_copy(uint32_t key, uint32_t* made, std::string* message)
{
    layout::SavedCopy copy{};
    if (!find_copy(key, &copy)) {
        *message = "No such level";
        return false;
    }
    const uint32_t fresh = fresh_key(copy.scene);
    if (fresh == 0U) {
        *message = "No room for another copy of this level";
        return false;
    }
    std::string text;
    std::string renamed;
    std::string why;
    const std::string name = mr::free_name(copy.name.empty() ? std::string("Copy") : copy.name, copy_names(copy.scene, 0U));
    if (!fs::read_text(layout_path(key), &text) || !renamed_text(text, name, &renamed, &why) ||
        !copy_sidecars(key, fresh, &why) || !fs::write_whole(layout_path(fresh), renamed, {}, &why)) {
        *message = "Not duplicated: " + (why.empty() ? std::string("the layout can't be read") : why);
        get_log("ERROR - level editor: duplicate - %s", message->c_str());
        return false;
    }
    *made = fresh;
    *message = "Duplicated as " + name;
    get_log("level editor: copy %s duplicated as %s \"%s\"", mr::key_text(key).c_str(), mr::key_text(fresh).c_str(),
            name.c_str());
    return true;
}

bool delete_copy(uint32_t key, std::string* message)
{
    if (key == layout::copy_key() && layout::editing_copy()) {
        *message = "That level is open";
        return false;
    }
    const std::string folder = layout::layouts_folder();
    const std::string deleted = folder + "\\" + std::string(kDeletedFolder);
    fs::disk().make_folder(deleted.c_str());
    std::vector<std::string> names;
    fs::list((folder + "\\" + mr::key_text(key) + ".*").c_str(), [&](const fs::Found& found) {
        if (!found.folder) {
            names.emplace_back(found.name);
        }
        return true;
    });
    if (names.empty()) {
        *message = "No such level";
        return false;
    }
    for (const std::string& name : names) {
        if (!fs::disk().replace((folder + "\\" + name).c_str(), (deleted + "\\" + name).c_str(), true)) {
            *message = "Couldn't move " + name;
            get_log("ERROR - level editor: delete - %s", message->c_str());
            return false;
        }
    }
    *message = "Deleted (kept in thug2-decomp-layouts\\deleted)";
    get_log("level editor: copy %s deleted - %d file(s) moved to %s", mr::key_text(key).c_str(), static_cast<int>(names.size()),
            deleted.c_str());
    return true;
}

bool export_copy(uint32_t key, std::string* path, std::string* message)
{
    layout::SavedCopy copy{};
    std::string text;
    if (!find_copy(key, &copy) || !fs::read_text(layout_path(key), &text)) {
        *message = "Save the level first";
        return false;
    }
    const uint32_t load = layout::load_of_scene(copy.scene);
    if (load == 0U) {
        *message = "Its level isn't installed";
        return false;
    }
    // (the load script's name when the game knows it, else its checksum - only said in a message: import goes by the
    // scene)
    const char* load_name = script::look_up_hash_name(load);
    mr::Share share;
    share.base_load = load_name != nullptr ? std::string(load_name) : mr::key_text(load);
    share.base_scene = copy.scene;
    share.name = copy.name;
    // (EDSETS2: the layers and parents as parts of their own - make_rules split_layout)
    const mr::LayoutParts layout_parts = mr::split_layout(lines_of(text));
    share.parts.push_back({.kind = "layout", .name = "", .lines = layout_parts.layout});
    if (!layout_parts.layers.empty()) {
        share.parts.push_back({.kind = "layers", .name = "", .lines = layout_parts.layers});
    }
    if (!layout_parts.parents.empty()) {
        share.parts.push_back({.kind = "parents", .name = "", .lines = layout_parts.parents});
    }
    for (const std::string& name : sidecars_of(key)) {
        std::string bytes;
        if (!fs::read_text(layout::layouts_folder() + "\\" + name, &bytes)) {
            continue;
        }
        const std::string rest = name.substr(mr::key_text(key).size() + 1);
        if (is_text(bytes)) {
            share.parts.push_back({.kind = "file", .name = rest, .lines = lines_of(bytes)});
        } else {
            const std::span<const uint8_t> raw(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
            share.parts.push_back({.kind = "file64", .name = rest, .lines = {mr::to_base64(raw)}});
        }
    }
    for (const PrefabFile& prefab : prefabs_of(copy.scene)) {
        share.parts.push_back({.kind = "prefab", .name = prefab.id, .lines = lines_of(prefab.text)});
    }
    for (const std::string& id : packs_in(layout_parts.layout)) {
        props::Manifest manifest;
        if (props::find_manifest(id, &manifest)) {
            share.parts.push_back({.kind = "pack", .name = id + " " + manifest.source_level + " " + manifest.source_piece, .lines = {}});
        } else {
            share.parts.push_back({.kind = "pack", .name = id, .lines = {}});
        }
    }
    fs::disk().make_folder(shared_folder().c_str());
    *path = shared_folder() + "\\" + mr::share_file_name(copy.name.empty() ? std::string(load_name).substr(std::min<std::size_t>(5, std::string_view(load_name).size())) : copy.name);
    std::string why;
    if (!fs::write_whole(*path, mr::share_text(share), {.keep_previous = true}, &why)) {
        *message = "Not exported: " + why;
        get_log("ERROR - level editor: export - %s (%s)", message->c_str(), path->c_str());
        return false;
    }
    *message = "Exported to " + path->substr(path->find_last_of('\\') + 1);
    get_log("level editor: copy %s exported - %d part(s) - %s", mr::key_text(key).c_str(), static_cast<int>(share.parts.size()),
            path->c_str());
    return true;
}

bool import_file(const std::string& path, uint32_t* made, uint32_t* load, std::string* message)
{
    if (refused(message)) {
        return false;
    }
    std::string text;
    if (!fs::read_text(path, &text)) {
        *message = "Can't read the file";
        return false;
    }
    mr::Share share;
    int line = 0;
    std::string why;
    if (!mr::read_share(text, &share, &line, &why)) {
        *message = "Not imported: " + why + (line > 0 ? " (line " + std::to_string(line) + ")" : std::string());
        get_log("ERROR - level editor: import %s - %s", path.c_str(), message->c_str());
        return false;
    }
    *load = layout::load_of_scene(share.base_scene);
    if (*load == 0U) {
        *message = "Not imported: it needs " + share.base_load + " (import that level first)";
        get_log("level editor: import %s - %s", path.c_str(), message->c_str());
        return false;
    }
    const mr::SharePart* layout_part = nullptr;
    mr::LayoutParts layout_parts;
    for (const mr::SharePart& part : share.parts) {
        if (part.kind == "layout" && layout_part == nullptr) {
            layout_part = &part;
            layout_parts.layout = part.lines;
        } else if (part.kind == "layers") {
            layout_parts.layers.insert(layout_parts.layers.end(), part.lines.begin(), part.lines.end());
        } else if (part.kind == "parents") {
            layout_parts.parents.insert(layout_parts.parents.end(), part.lines.begin(), part.lines.end());
        }
    }
    const std::string name = mr::free_name(mr::tidy_name(share.name.empty() ? std::string("Shared") : share.name),
                                           copy_names(share.base_scene, 0U));
    std::string layout_text;
    layout::FileLoad check;
    if (layout_part == nullptr || !renamed_text(text_of(mr::join_layout(layout_parts)), name, &layout_text, &why) ||
        !layout::get_take_in(layout_text, &check, &line) || check.scene != share.base_scene) {
        *message = "Not imported: " + (why.empty() ? std::string("its layout isn't this level's") : why);
        get_log("ERROR - level editor: import %s - %s", path.c_str(), message->c_str());
        return false;
    }
    const uint32_t key = fresh_key(share.base_scene);
    if (key == 0U) {
        *message = "No room for another copy of this level";
        return false;
    }
    fs::disk().make_folder(layout::layouts_folder().c_str());
    int files = 0;
    int prefab_count = 0;
    int unknown = 0;
    std::vector<std::string> missing_packs;
    for (const mr::SharePart& part : share.parts) {
        if (part.kind == "layout" || part.kind == "layers" || part.kind == "parents") {
            continue; // (in the layout's text: put back above)
        }
        if (part.kind == "file" || part.kind == "file64") {
            // (a file's rest must stay a file of the copy: no folder, not one of the layout's own)
            if (part.name.empty() || part.name.find_first_of("\\/:") != std::string::npos || mr::layout_own_rest(part.name)) {
                ++unknown;
                continue;
            }
            std::string bytes;
            if (part.kind == "file") {
                bytes = text_of(part.lines);
            } else {
                std::vector<uint8_t> raw;
                if (part.lines.size() != 1 || !mr::from_base64(part.lines.front(), &raw)) {
                    ++unknown;
                    continue;
                }
                bytes.assign(raw.begin(), raw.end());
            }
            if (fs::write_whole(layout::layouts_folder() + "\\" + mr::key_text(key) + "." + part.name, bytes, {}, &why)) {
                ++files;
            }
        } else if (part.kind == "prefab") {
            const std::string id = part.name;
            const std::string folder = import::output_folder() + "\\" + prefabs::kFolder;
            const std::string file = folder + "\\" + id + ".txt";
            prefabs::Prefab prefab;
            if (id.empty() || id.find_first_of("\\/:.") != std::string::npos || !prefabs::read_prefab(text_of(part.lines), &prefab)) {
                ++unknown;
                continue;
            }
            if (fs::disk().kind(file.c_str()) == fs::PathKind::kNone) {
                fs::disk().make_folder(folder.c_str());
                if (fs::write_whole(file, text_of(part.lines), {}, &why)) {
                    ++prefab_count;
                }
            }
        } else if (part.kind == "pack") {
            const std::size_t space = part.name.find(' ');
            const std::string id = part.name.substr(0, space);
            props::Manifest manifest;
            if (!id.empty() && !props::find_manifest(id, &manifest)) {
                missing_packs.push_back(part.name);
            }
        } else {
            ++unknown; // (a newer editor's kind: kept out, said)
            get_log("level editor: import %s - a part of kind \"%s\" this build doesn't know, left out", path.c_str(),
                    part.kind.c_str());
        }
    }
    if (!fs::write_whole(layout_path(key), layout_text, {}, &why)) {
        *message = "Not imported: " + why;
        get_log("ERROR - level editor: import %s - %s", path.c_str(), message->c_str());
        return false;
    }
    // (its prop packs cut out of the player's own game - never in the file)
    int cut = 0;
    std::vector<std::string> not_cut;
    for (const std::string& pack : missing_packs) {
        const std::vector<std::string> words = [&] {
            std::vector<std::string> out;
            std::size_t at = 0;
            while (at <= pack.size()) {
                const std::size_t end = std::min(pack.find(' ', at), pack.size());
                out.push_back(pack.substr(at, end - at));
                at = end + 1;
            }
            return out;
        }();
        std::string cut_why;
        if (words.size() >= 3 && content::cut_again_now(words.at(1), words.at(2), &cut_why)) {
            ++cut;
        } else {
            not_cut.push_back(words.front());
            get_log("level editor: import %s - the prop pack %s couldn't be cut out (%s)", path.c_str(), words.front().c_str(),
                    words.size() >= 3 ? cut_why.c_str() : "the file doesn't say its piece");
        }
    }
    *made = key;
    *message = "Imported " + name;
    if (!not_cut.empty()) {
        *message += " (" + std::to_string(not_cut.size()) + " prop pack(s) missing)";
    }
    get_log("level editor: imported %s as copy %s \"%s\" of %s - %d file(s), %d prefab(s), %d pack(s) cut, %d missing, %d "
            "part(s) left out",
            path.c_str(), mr::key_text(key).c_str(), name.c_str(), share.base_load.c_str(), files, prefab_count, cut,
            static_cast<int>(not_cut.size()), unknown);
    return true;
}

std::string automation(const std::vector<std::string>& words)
{
    // (words: "level", the verb, its arguments)
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    auto rest_from = [&](std::size_t first) {
        std::string rest;
        for (std::size_t i = first; i < words.size(); ++i) {
            rest += (i > first ? " " : "") + words.at(i);
        }
        return rest;
    };
    auto key_at = [&](std::size_t at) {
        return words.size() > at ? static_cast<uint32_t>(std::strtoul(words.at(at).c_str(), nullptr, 16)) : 0U;
    };
    std::string message;
    if (verb == "copies") {
        std::string out = "ok";
        for (const layout::SavedCopy& copy : layout::saved_copies()) {
            out += " " + mr::key_text(copy.key) + ":" + mr::key_text(copy.scene) + ":" + (copy.name.empty() ? "-" : copy.name);
        }
        return out;
    }
    if (verb == "saveas" && words.size() > 2) {
        return save_as(rest_from(2), &message) ? "ok " + mr::key_text(layout::copy_key()) + " " + message : "error: " + message;
    }
    if (verb == "rename" && words.size() > 2) {
        return rename_copy(key_at(2), rest_from(3), &message) ? "ok " + message : "error: " + message;
    }
    if (verb == "duplicate" && words.size() > 2) {
        uint32_t made = 0;
        return duplicate_copy(key_at(2), &made, &message) ? "ok " + mr::key_text(made) + " " + message : "error: " + message;
    }
    if (verb == "delete" && words.size() > 2) {
        return delete_copy(key_at(2), &message) ? "ok " + message : "error: " + message;
    }
    if (verb == "export" && words.size() > 2) {
        std::string path;
        return export_copy(key_at(2), &path, &message) ? "ok " + path : "error: " + message;
    }
    if (verb == "import" && words.size() > 2) {
        std::string file = rest_from(2);
        if (file.find_first_of("\\/") == std::string::npos) {
            file = shared_folder() + "\\" + file;
        }
        uint32_t made = 0;
        uint32_t load = 0;
        return import_file(file, &made, &load, &message) ? "ok " + mr::key_text(made) + " " + message : "error: " + message;
    }
    // (the level card: card - shows it; card author|desc|loading|music <text> - sets one, "-" clears it)
    if (verb == "card") {
        if (!live_now() || !layout::editing_copy()) {
            return "error: no edited level open";
        }
        // (round EDMAKE2: card shot <bookmark> - the card picture taken from a camera bookmark, over a few frames)
        if (words.size() > 3 && words.at(2) == "shot") {
            const int bookmark = static_cast<int>(std::strtol(words.at(3).c_str(), nullptr, 10));
            return take_card_picture(bookmark, &message) ? "ok asked (written in a few frames: " +
                                                               layout::card_picture_path(layout::copy_key()) + ")"
                                                         : "error: " + message;
        }
        level_props::Props props = level_props::at_hand();
        if (words.size() > 2) {
            const std::string field = words.at(2);
            const std::string value = rest_from(3) == "-" ? std::string() : rest_from(3);
            if (field == "author") {
                props.author = mr::tidy_name(value).substr(0, level_props::kMaxAuthorLength);
            } else if (field == "desc") {
                props.description = value.substr(0, level_props::kMaxDescriptionLength);
            } else if ((field == "loading" || field == "music") && (value.empty() || level_props::valid_asset(value))) {
                (field == "loading" ? props.loading : props.music) = value;
            } else {
                return "error: card author|desc|loading|music <text>";
            }
            ui::Request request{.kind = ui::Request::Kind::kLevelProps};
            request.props = props;
            ui::push_request(request);
            ui::push_request(ui::Request{.kind = ui::Request::Kind::kLevelPropsDone});
            return "ok asked " + field + " (done next frame)";
        }
        return "ok author=" + props.author + " loading=" + props.loading + " music=" + props.music + " desc=" + props.description;
    }
    return "error: fe editor level copies | saveas <name> | rename <key> <name> | duplicate <key> | delete <key> | "
           "export <key> | import <file> | card [<field> <text>] | card shot <bookmark>";
}

} // namespace frontend::level_editor::levels
