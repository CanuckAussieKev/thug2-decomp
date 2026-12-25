// NOT ORIGINAL (round RESIDENTFE) - the front-end levels' scenes kept loaded: see resident_front_end.h.

#include "game/skate/resident_front_end.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "engine/file/archive.h"
#include "engine/file/file_load.h"
#include "engine/file/packs.h"
#include "engine/gfx/boned_anim_frame_data.h"
#include "engine/gfx/engine_glue.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/loading_bar_cfuncs.h"
#include "engine/gfx/loading_console.h"
#include "engine/gfx/resident_scenes.h"
#include "engine/gfx/view_cam.h"
#include "engine/gfx/viewport.h"
#include "engine/objects/anim_movies.h"
#include "engine/sys/editor_mode.h"
#include "engine/sys/mlp.h"
#include "formats/anim_format.h"
#include "game/commands/game_cfuncs.h"
#include "game/front_end/menu_camera.h"
#include "game/front_end/start_level.h"
#include "engine/memory/mem.h"
#include "engine/memory/memory_report.h"
#include "engine/script/clips_ahead.h"
#include "engine/script/context.h"
#include "engine/script/node_manager.h"
#include "engine/script/param_struct.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"
#include "platform/boot_splash.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"

namespace ported_career::resident_front_end {

namespace {

const uint32_t kLoadScript = checksums::hash_from_text("load_script");
const uint32_t kFrontEndLevel = checksums::hash_from_text("frontend_level");
const uint32_t kCareers = checksums::hash_from_text("ported_careers");
const uint32_t kFrontEnd = checksums::hash_from_text("front_end");
const uint32_t kUsePreFiles = checksums::hash_from_text("UsePreFilesForLevelLoading");
const uint32_t kNodeNames = checksums::hash_from_text("node_names");
const uint32_t kFrontEndBackdrop = checksums::hash_from_text("front_end_backdrop");
const uint32_t kFirstView = checksums::hash_from_text("first_view");

// (round FEHOME3) the start-up's first view: the load script of the level it was drawn for (0: none, or its level
// change has come) and the camera it was drawn from (kept until that frame is let go)
struct FirstView {
    uint32_t level = 0;
    std::unique_ptr<gfx::ViewCam> camera;
};

FirstView& first_view()
{
    static FirstView view;
    return view;
}

// The longest the first view's frames are drawn waiting for a ready one (the cover's own limit is 10 s).
constexpr double kFirstViewMostSeconds = 12.0;

// (round FEHOME) the load script of the level loaded whose front end's screens show it (0: none)
uint32_t& backdrop_level()
{
    static uint32_t level = 0;
    return level;
}


// Every front-end level's load script: the level structures marked frontend_level, then the careers' front ends.
std::vector<uint32_t> front_end_levels()
{
    std::vector<uint32_t> loads;
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        script::Struct* level = entry->type() == script::QbValueKind::kStruct ? entry->value().structure() : nullptr;
        int front_end = 0;
        uint32_t load = 0;
        if (level != nullptr && level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0 &&
            level->read_hash_value(kLoadScript, &load, 0) && load != 0U && std::ranges::find(loads, load) == loads.end()) {
            loads.push_back(load);
        }
    }
    script::Array* careers = script::fetch_list(kCareers);
    for (uint32_t i = 0; careers != nullptr && i < careers->extent(); ++i) {
        script::Struct* career = careers->struct_at(i);
        uint32_t load = 0;
        if (career != nullptr && career->read_hash_value(kFrontEnd, &load, 0) && load != 0U &&
            std::ranges::find(loads, load) == loads.end()) {
            loads.push_back(load);
        }
    }
    return loads;
}

bool shared_game() { return modules::Skate::is_multiplayer() != 0; }

// A .pre file loaded / unloaded as the level load's LoadPreFile / UnloadPreFile.
void pre_file(const char* name, bool load)
{
    const script::StructPtr params = script::make_struct();
    params->append_word(0U, name);
    if (load) {
        pre::cfunc_load_pre_file(params.get(), script::Context());
    } else {
        params->put_name_key(checksums::Name{0U}, checksums::hash_from_text("dont_assert"));
        pre::cfunc_unload_pre_file(params.get(), script::Context());
    }
}

// The level's scenes as its load_level loads them - the sky, the scene (from its scnpre), the collision (from its
// colpre, in the bottom-up heap as LoadPipPre heap = bottomup) - each loaded and parked. Whether any was loaded.
bool preload_level(script::Struct* level)
{
    const char* scene = nullptr;
    if (level == nullptr || !level->fetch_text("level", &scene, 0) || scene == nullptr || level->has_entry_named("park_editor")) {
        return false;
    }
    const bool pre_files = script::fetch_int_value(kUsePreFiles) != 0;
    bool loaded = false;
    const char* sky = nullptr;
    const char* scnpre = nullptr;
    const char* colpre = nullptr;
    if (pre_files && level->fetch_text("scnpre", &scnpre, 0) && scnpre != nullptr) {
        pre_file(scnpre, true);
    }
    if (level->fetch_text("sky", &sky, 0) && sky != nullptr) {
        loaded = render::resident_scenes::preload(sky, false) || loaded;
    }
    if (pre_files && level->fetch_text("colpre", &colpre, 0) && colpre != nullptr) {
        memory::enter_heap_scope(memory::bottom_up_heap());
        packs::load_pre(colpre);
        memory::leave_heap_scope();
    }
    loaded = render::resident_scenes::preload(scene, true) || loaded;
    if (scnpre != nullptr) {
        pre_file(scnpre, false);
    }
    return loaded;
}

} // namespace

script::Struct* level_structure(uint32_t load)
{
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        uint32_t its_load = 0;
        if (entry->type() == script::QbValueKind::kStruct && entry->value().structure() != nullptr &&
            entry->value().structure()->read_hash_value(kLoadScript, &its_load, 0) && its_load == load) {
            return entry->value().structure();
        }
    }
    return nullptr;
}

bool same_scenes(uint32_t one, uint32_t other)
{
    script::Struct* first = level_structure(one);
    script::Struct* second = level_structure(other);
    if (first == nullptr || second == nullptr) {
        return false;
    }
    return one == other || std::ranges::all_of(std::array{"level", "sky", "qb"}, [&](const char* field) {
               const char* was = nullptr;
               const char* is = nullptr;
               return first->fetch_text(field, &was, 0) && second->fetch_text(field, &is, 0) && was != nullptr &&
                      is != nullptr && checksums::hash_from_text(was) == checksums::hash_from_text(is);
           });
}

namespace {

// (round RESUMELIVE) Whether the level structures of `from` and `to` are of one place: each names the same scene, sky
// and node array (same_scenes), with no node of the active career's in the array or to be added to it.
bool same_place(uint32_t from, uint32_t to)
{
    if (from == to || !commands::node_array_as_loaded() || adds_nodes(to)) {
        return false;
    }
    return same_scenes(from, to);
}

} // namespace

bool keeps_scenes(uint32_t load)
{
    if (load == 0U || shared_game()) {
        return false;
    }
    if (is_front_end_level(load)) {
        return true;
    }
    script::Struct* level = level_structure(load);
    int front_end = 0;
    return level != nullptr && level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0;
}

bool shows_level_behind_screens(uint32_t load) { return load != 0U && load == backdrop_level(); }

namespace {
// The change under way between two front-end levels: when it was asked for, and whether the new level has been launched.
struct AskedChange {
    std::chrono::steady_clock::time_point at;
    bool launched = false;
};
std::optional<AskedChange>& asked_change()
{
    static std::optional<AskedChange> change;
    return change;
}
} // namespace

void screen_change_asked(uint32_t level)
{
    asked_change().reset();
    if (keeps_scenes(level) && keeps_scenes(modules::Skate::sole()->level())) {
        asked_change() = AskedChange{.at = std::chrono::steady_clock::now()};
        get_log("front end: %08X asked for", level);
    }
}

void next_screen_up()
{
    if (asked_change() && asked_change()->launched) {
        get_log("front end: the next screen up %.0f ms after its level was asked for",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked_change()->at).count());
        asked_change().reset();
    }
}

void level_changing(uint32_t from, uint32_t to)
{
    script::clips_ahead::drop_list(); // (listed again once a front-end level is up: tick_frame)
    startup_timeline::mark("a level change (Cleanup next)"); // (round FEHOME3)
    first_view().level = 0U; // (round FEHOME3: a change - the start-up's launch is over)
    const bool keep = keeps_scenes(from) && keeps_scenes(to);
    render::resident_scenes::keep_through_change(keep);
    const bool stay = keep && same_place(from, to);
    render::resident_scenes::stay_in_place(stay);
    if (stay) {
        get_log("resident scenes: %08X -> %08X, two levels of one place - the place stays as it is, its objects live on",
                from, to);
    } else if (keep) {
        get_log("resident scenes: %08X -> %08X, both front-end levels - a soft switch (no scene load, no loading screen)",
                from, to);
    }
}

void cleaned_up()
{
    if (render::resident_scenes::soft_switch()) {
        get_log("resident scenes: the level's Cleanup done %.0f ms after the level change", render::resident_scenes::switch_ms());
    }
}

void level_launching(uint32_t level)
{
    startup_timeline::mark("the level's load script starts"); // (round FEHOME3)
    // (round FEHOME3) the start-up's launch of the level of its first view (default_system_startup's autolaunch: no
    // level change before it - the load script's own Cleanup unloads the scenes): the scenes in the list are that
    // level's (show_first_view) - kept as a change between two front-end levels keeps them, a soft switch
    if (first_view().level != 0U) {
        const bool keep = first_view().level == level && keeps_scenes(level);
        first_view().level = 0U;
        if (keep) {
            render::resident_scenes::keep_through_change(true);
            get_log("resident scenes: %08X launched over the start-up's first view - a soft switch (no scene load, no "
                    "loading screen)",
                    level);
        }
    }
    // (round FEHOME) the level's names for another level's nodes and whether the front end's screens show it
    script::Struct* structure = level_structure(level);
    script::Struct* names = nullptr;
    int backdrop = 0;
    if (structure != nullptr) {
        structure->read_sub_struct(kNodeNames, &names, 0);
        structure->fetch_int_value(kFrontEndBackdrop, &backdrop, 0);
    }
    level_nodes::set_node_name_aliases(names);
    backdrop_level() = backdrop != 0 ? level : 0U;
    frontend::menu_camera::level_launching(structure); // (round MENUCAM: its first view's clip the main menu's camera)
    if (names != nullptr || backdrop != 0) {
        get_log("front end: %08X - %s%s", level, names != nullptr ? "its node_names answer for another level's nodes" : "",
                backdrop != 0 ? (names != nullptr ? "; its front end's screens show it" : "its front end's screens show it") : "");
    }
    if (render::resident_scenes::soft_switch()) {
        get_log("resident scenes: %08X's load script starts %.0f ms after the level change", level,
                render::resident_scenes::switch_ms());
    }
}

void level_launched(uint32_t level)
{
    render::resident_scenes::stay_in_place(false);
    startup_timeline::mark("the level's load script ran"); // (round FEHOME3)
    render::level_cover::note_last_stage();                // (round BOARDWIPE)
    const bool soft = render::resident_scenes::soft_switch();
    if (asked_change()) {
        asked_change()->launched = true;
    }
    if (soft) {
        frame_loop::go_on_from_now(); // (round RESUMELIVE)
        get_log("resident scenes: %08X's load script ran %.0f ms after the level change", level,
                render::resident_scenes::switch_ms());
    }
    if (!keeps_scenes(level)) {
        return;
    }
    // (round FEHOME3) after a soft switch too: the other front-end levels not resident yet (the start-up's first view
    // made the first load of the front end a soft switch) - preload skips those parked already
    if (!soft) {
        memory::log_memory_use("before the front-end levels' preload");
    }
    const auto began = std::chrono::steady_clock::now();
    int levels = 0;
    for (const uint32_t other : front_end_levels()) {
        if (other == level) {
            continue;
        }
        if (preload_level(level_structure(other))) {
            ++levels;
        }
    }
    if (levels == 0) {
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    get_log("resident scenes: %d other front-end levels preloaded behind %08X's loading screen in %.0f ms (%zu scenes "
            "parked)",
            levels, level, ms, render::resident_scenes::parked_count());
    memory::log_memory_use("after the front-end levels' preload");
}

namespace {

// Whether the next level's do_load_unloadable (skutils.qb) has the clips of load_unloadable_anims to load and nothing
// else: they aren't loaded, nor is a network game's set, which it takes out first and puts the permanent clips back for.
const uint32_t kHaveLoadedUnloadable = checksums::hash_from_text("have_loaded_unloadable");
const uint32_t kHaveLoadedNet = checksums::hash_from_text("have_loaded_net");
bool wants_unloadable_clips()
{
    return script::fetch_int_value(kHaveLoadedUnloadable) == 0 && script::fetch_int_value(kHaveLoadedNet) == 0;
}

// The clips the front end brings in ahead, put on the list: the careers' with saved progress, THUG2's own, the others'.
void list_clips_ahead()
{
    const auto careers_clips = [](bool saved) {
        script::Array* careers = script::fetch_list(kCareers);
        for (uint32_t i = 0; careers != nullptr && i < careers->extent(); ++i) {
            script::Struct* career = careers->struct_at(i);
            uint32_t name = 0;
            if (career == nullptr || !career->read_hash_value(checksums::hash_from_text("career"), &name, 0) ||
                has_save(name) != saved) {
                continue;
            }
            uint32_t clips = 0;
            if (career->read_hash_value(checksums::hash_from_text("trick_anims"), &clips, 0)) {
                script::clips_ahead::bring(clips, false, {});
            }
            uint32_t set_name = 0;
            career->read_hash_value(checksums::hash_from_text("cas_set"), &set_name, 0);
            script::Struct* set = set_name != 0U ? script::read_sub_struct(set_name) : nullptr;
            script::Struct* assets = nullptr;
            if (set != nullptr && set->read_sub_struct(checksums::hash_from_text("skater_asset_info"), &assets, 0) &&
                assets != nullptr && assets->read_hash_value(checksums::hash_from_text("skater_assets"), &clips, 0)) {
                script::clips_ahead::bring(clips, false, {});
            }
        }
    };
    careers_clips(true);
    if (wants_unloadable_clips()) {
        script::clips_ahead::bring(checksums::hash_from_text("load_unloadable_anims"), true, [] {
            script::SymbolTableEntry* loaded = script::find_symbol(kHaveLoadedUnloadable);
            if (loaded != nullptr && wants_unloadable_clips()) {
                loaded->value() = script::Cell::of_integer(1);
            }
        });
    }
    careers_clips(false);
}

// The frames a front-end level is up before anything is brought in: its menu made and drawn first.
constexpr int kFramesUpFirst = 60;

} // namespace

void tick_frame(uint32_t level)
{
    static int frames_up = 0;
    if (!keeps_scenes(level) || render::loading_screen_shown() != 0U || render::resident_scenes::soft_switch() ||
        sys::editor_mode::on()) {
        frames_up = 0;
        return;
    }
    ++frames_up;
    if (frames_up == kFramesUpFirst) {
        list_clips_ahead();
    }
    if (frames_up >= kFramesUpFirst) {
        script::clips_ahead::tick();
    }
}

namespace {

// The level structure that names a first view, and its load script (null: none).
script::Struct* first_view_level(uint32_t* load)
{
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        script::Struct* level = entry->type() == script::QbValueKind::kStruct ? entry->value().structure() : nullptr;
        int front_end = 0;
        const char* clip = nullptr;
        if (level != nullptr && level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0 &&
            level->fetch_text(kFirstView, &clip, 0) && clip != nullptr && level->read_hash_value(kLoadScript, load, 0) &&
            *load != 0U) {
            return level;
        }
    }
    return nullptr;
}

// The camera clip `clip`'s first frame on `camera` (its pose, then its first frame's keys - the field of view - as its
// camera animation tells them: objects::CameraAnimMovie::read_in). Whether the clip was read.
bool place_from_clip(const char* clip, gfx::ViewCam* camera)
{
    const std::string name = std::string(clip) + "." + render::platform_suffix();
    file::Hdl file = file::unseal(name.c_str(), "rb");
    if (file == nullptr) {
        get_log("first view: the camera clip %s not found", name.c_str());
        return false;
    }
    std::vector<uint8_t> data(file::get_file_size(file));
    const int read = file::get_take_in(data.data(), 1, static_cast<int>(data.size()), file);
    file::shut(file);
    constexpr std::size_t kFlagsAt = 4;
    uint32_t flags = 0;
    if (read != static_cast<int>(data.size()) || data.size() < anim_format::kHeaderSize) {
        get_log("first view: the camera clip %s not read", name.c_str());
        return false;
    }
    std::memcpy(&flags, &data.at(kFlagsAt), sizeof(flags));
    // (a camera clip's keys are float keys: nothing to decompress into the animation cache, which the start-up hasn't
    // made yet)
    if ((flags & anim_format::kFloatKeys) == 0U) {
        get_log("first view: %s isn't a camera clip (float keys) - not used", name.c_str());
        return false;
    }
    gfx::JointClipFrames frames;
    if (!frames.read_in(data.data(), static_cast<uint32_t>(data.size()), true) || frames.bone_count() < 1) {
        get_log("first view: the camera clip %s not loaded", name.c_str());
        return false;
    }
    static_cast<void>(frames.arm_events());
    objects::camera_pose_from_clip(&frames, 0.0F, camera->fetch_location(), camera->fetch_mat());
    camera->remember_prev_pos();
    frames.fire_events(0.0F, 0.0F, camera, 1);
    return true;
}

} // namespace

bool show_first_view()
{
    uint32_t load = 0;
    script::Struct* level = first_view_level(&load);
    if (level == nullptr) {
        return false;
    }
    const char* asked = frontend::begin_level::get_requested();
    if ((asked != nullptr && asked[0] != '\0') || sys::editor_mode::on() || shared_game()) {
        get_log("first view: none - %s", sys::editor_mode::on() ? "the editor mode" : "a level asked for");
        return false;
    }
    const char* clip = nullptr;
    const char* scene = nullptr;
    const char* sky = nullptr;
    level->fetch_text(kFirstView, &clip, 0);
    level->fetch_text("level", &scene, 0);
    level->fetch_text("sky", &sky, 0);
    if (scene == nullptr) {
        return false;
    }
    startup_timeline::mark("the first view: its level's scenes load -", scene);
    const auto began = std::chrono::steady_clock::now();
    preload_level(level);
    if (sky != nullptr) {
        render::resident_scenes::reactivate(sky);
    }
    if (!render::resident_scenes::reactivate(scene)) {
        get_log("first view: the scene %s not loaded - none", scene);
        return false;
    }
    FirstView& view = first_view();
    view.camera = std::make_unique<gfx::ViewCam>();
    // (round MENUCAM) the user's saved main-menu camera, else the clip's first frame
    const bool saved_camera = frontend::menu_camera::place_first_view(clip, view.camera.get());
    if (!saved_camera && !place_from_clip(clip, view.camera.get())) {
        view.camera.reset();
        return false; // (its scenes stay in the list: the level's change keeps them as the first view's)
    }
    view.level = load;
    boot_splash::keep_until_menu(); // (round LIVEMENU: this picture is still - the animation stays over it)
    render::choose_camera(0, view.camera.get());
    const double loaded_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    startup_timeline::mark("the first view: its scenes loaded - its first frames drawn under the cover");
    // Its first frames under a black cover, as a level's first frames are covered after its hide until one is ready
    // (render_pc/load_cover.h) - with no console: the loading console told the screen up is a frame kept.
    gfx::loading_console::screen_shown(true, false);
    render::display_loading_screen(nullptr, false, true);
    render::remove_loading_screen();
    int frames = 0;
    while (render::level_cover::holds_simulation()) {
        frame_loop::draw_frame_outside_loop();
        ++frames;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() >= kFirstViewMostSeconds) {
            break;
        }
    }
    // Its first ready frame kept up while the start-up goes on (DisplayLoadingScreen freeze: nothing over it).
    render::display_loading_screen(nullptr, true, false);
    gfx::loading_console::screen_shown(true, false);
    render::choose_camera(0, nullptr);
    view.camera.reset();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    get_log("first view: %s from %s%s%s - its scenes loaded in %.0f ms, %d frames drawn, shown after %.0f ms in all; kept "
            "up while the start-up goes on",
            scene, saved_camera ? "the saved menu camera (in place of " : "", clip,
            saved_camera ? ")" : "'s first frame", loaded_ms, frames, ms);
    startup_timeline::mark("the first view shown and kept - the start-up goes on behind it");
    return true;
}

} // namespace ported_career::resident_front_end
