// NOT ORIGINAL - the screenshot key (devtools/screenshot.h).

#include "devtools/screenshot.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <array>

#include "build_info.h"
#include "base/core/checksums.h"
#include "devtools/automation.h"
#include "game/front_end/front_end.h"
#include "engine/ext/extension.h"
#include "engine/gfx/engine_scene.h"
#include "engine/memory/arena_alloc.h"
#include "engine/gfx/render_device.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module.h"
#include "game/rider/rider.h"
#include "platform/platform_config.h"
#include "engine/sys/mlp.h"
#include "engine/sys/stopwatch.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"
#include "platform/utf8_text.h"
#include "engine/pad_input/input_event.h"
#include "platform/sdl_window.h"
#include "platform/run_log.h"
#include "engine/gfx/loading_bar_cfuncs.h"
#include "base/maths/fwd.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "platform/code_address.h"
#include "platform/sdl_time.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/rt_dev.h"
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "base/maths/vec4.h"

namespace sys::screenshot {

constexpr std::size_t kHashTextSize = 16;
constexpr std::size_t kVectorTextSize = 96;
constexpr std::size_t kFileInfoTextSize = 64;
constexpr std::size_t kFieldTextSize = 256;
constexpr std::size_t kTakenTextSize = 64;
constexpr std::size_t kMouseNoteSize = 96;
constexpr std::size_t kSeriesLineSize = 96;
constexpr std::size_t kKeySettingSize = 64;
constexpr int kNoteFrames = 10; // the sidecar's note holds for this many frames
constexpr double kMillisecondsPerSecond = 1000.0;
constexpr float kMessageX = 320.0F; // the on-screen note's place
constexpr float kMessageY = 40.0F;
constexpr int kMessageStaleMs = 10000; // a note nobody took down goes after this long
constexpr int kMinCrossSize = 12;      // the mouse cross: at least this many pixels, a 60th of the height
constexpr int kCrossDivisor = 60;
constexpr int kTmYearBase = 1900;

namespace {

constexpr uint32_t kLoadMainMenu = 0xE92ECAFE; // load_mainmenu (the skate module's level in the front end)
constexpr int kLogLines = 20;
constexpr uint32_t kMessageMs = 2000;
constexpr int kMaxSceneNodes = 256; // a scene list longer than this is taken as broken

// The first world scene that isn't a sky's (the level's main scene; none while no level is up) - its checksum.
uint32_t main_scene_key()
{
    const memory::ListNode* node = render::engine_parts().scene_list().next();
    for (int guard = 0; node && !node->is_head() && guard < kMaxSceneNodes; ++guard) {
        const auto* scene = static_cast<const render::WorldScene*>(node->data());
        if (scene && !scene->is_sky()) {
            return scene->checksum();
        }
        node = node->next();
    }
    return 0;
}

// NOT ORIGINAL grouping - screenshot.cpp's state (were globals). Made on first use, never destroyed
// (screenshot_state()).
struct ScreenshotState {
    int key_{};
    std::atomic<bool> requested_{false};
    std::string event_note_; // (request_event_shot's: the next picture is an event's)
    std::string event_path_; // (... and where it goes: "" the folder's next free name)
};

ScreenshotState& screenshot_state()
{
    static core::NoDestroy<ScreenshotState> state;
    return state.get();
}

// The camera of viewport 0 as last drawn.
struct View {
    std::array<float, 3> pos;
    std::array<float, 3> forward;
    uint32_t frame;
    bool noted;
};

View& view()
{
    static core::NoDestroy<View> state;
    return state.get();
}

// (round STORE) The camera of the last kPathViews views drawn (10 s at 60 a second), a ring: what flickers while the camera
// moves is over before a key is pressed - the sidecar's path lets the same movement be drawn again.
constexpr std::size_t kPathViews = 600;
struct ViewPath {
    std::array<View, kPathViews> views{};
    std::size_t noted = 0; // (views ever noted: the newest at (noted - 1) % kPathViews)
};

ViewPath& view_path()
{
    static core::NoDestroy<ViewPath> state;
    return state.get();
}

// The writer: one picture at a time, on its own thread (made RGB, PNG-encoded, written with its sidecar). The main
// thread reads `done` and then the rest.
struct Job {
    TickCycle frame;
    std::string folder, png, txt, sidecar;
    std::atomic<bool> done{false};
    bool ok = false;
    std::string error;
    double milliseconds = 0.0;
    int mouse_x_ = -1, mouse_y_ = -1; // (in the image's pixels; -1: not over the window)
    std::string note;                 // (an event's picture: request_event_shot)
    std::string fixed_path;           // (... written there, without a sidecar: request_event_shot's path)
    // What the worker needs to make the folder, pick the name and write the sidecar - all the disk's work (stats, the
    // folder, the ini's folder setting) is the worker's: the drawing thread never waits on it. The sections were read
    // from the game on the main thread; the worker adds the file's name and folder and the exe's and DLL's file times.
    std::vector<Section> sections;
    std::vector<std::string> log_tail;
    std::string heading_stem; // (the picture's file stem: names are picked from it)
    uint32_t capture_ms = 0;  // (the main thread's part: the back buffer read)
    std::string exe_path, dll_path;
};
// NOT ORIGINAL grouping - the picture being written and the message shown about it (were globals). Made on first use,
// never destroyed (screenshot_job()).
struct ScreenshotJob {
    std::shared_ptr<Job> job_;
    // The message for the player, held while a loading screen is up (for up to 10 s).
    std::string message_;
    uint32_t message_since_{};
    float message_y_ = 40.0F; // (show_notice's lower, clear of the score: 100)
    // (clean pictures) The notice on screen now: until when (platform ticks; 0: none), whether it is the extension's
    // message line or the panel message (made by a script the loop after it was spawned: spawned_loop), and the frames
    // a picture has waited for one to go.
    uint32_t notice_until_{};
    uint32_t notice_spawned_loop_{};
    int notice_waits_{};
    bool notice_in_extension_{false};
};

ScreenshotJob& screenshot_job()
{
    static core::NoDestroy<ScreenshotJob> state;
    return state.get();
}

// --- the game's state ---

// The level loaded: its load script's checksum (the skate module's +0x378; load_mainmenu in the front end).
uint32_t current_load_state() { return modules::Skate::sole() ? modules::Skate::sole()->level() : 0; }
bool loading_screen_up()
{
    return render::loading_screen_shown() != 0 || render::renderer().loading_bar_timer() != 0 ||
           static_cast<uint8_t>(render::engine_parts().loading_screen_up()) != 0;
}
modules::FrontEnd* the_front_end() { return modules::front_end_instance().get(); }
std::string get_name_of(uint32_t checksum)
{
    if (const char* name = script::look_up_hash_name(checksum)) {
        return name;
    }
    std::array<char, kHashTextSize> text{};
    text::format_to(text, "0x%08X", checksum);
    return text.data();
}
std::string active_ruleset_label()
{
    goals::MatchRules* mode = goals::game_mode();
    return mode ? get_name_of(mode->get_name_key()) : "";
}
// The local skater (the skate module's 0x00566520; null with none).
objects::GameEntity* local_skater()
{
    return modules::Skate::sole() ? modules::Skate::sole()->get_home_rider() : nullptr;
}

std::string vec(std::span<const float, 3> v, int places = 1)
{
    std::array<char, kVectorTextSize> text{};
    text::format_to(text, "(%.*f, %.*f, %.*f)", places, core::at(v, 0), places, core::at(v, 1), places, core::at(v, 2));
    return text.data();
}

// The file name at the end of a path.
std::string_view file_name_of(const char* path)
{
    const std::string_view full(path);
    const size_t slash = full.rfind('\\');
    return slash == std::string_view::npos ? full : full.substr(slash + 1);
}

std::string file_time(const char* path)
{
    fs::FileStat data;
    if (!fs::disk().stat(path, &data)) {
        return {};
    }
    fs::LocalTime time;
    if (!fs::disk().local_time(data.write_time, &time)) {
        return {};
    }
    std::array<char, kFileInfoTextSize> text{};
    text::format_to(text, "%04u-%02u-%02u %02u:%02u:%02u, %llu bytes", unsigned{time.year}, unsigned{time.month},
                    unsigned{time.day}, unsigned{time.hour}, unsigned{time.minute}, unsigned{time.second},
                    static_cast<unsigned long long>(data.size));
    return text.data();
}

// A screenshot's picture, its folder and when it was taken.
struct ShotFiles {
    std::string_view png;
    std::string_view folder;
    std::string_view taken;
};

// The exe's and the DLL's paths, left for the caller to stat (gather_sections `paths`).
struct BuildPaths {
    std::string exe, dll;
};

// Everything the sidecar says, read on the main thread (every field safe when it isn't there). With `paths` the exe's
// and the DLL's file times are left empty (a stat is the disk's: the caller's worker makes them from the paths).
std::vector<Section> gather_sections(const TickCycle& frame, ShotFiles files, BuildPaths* paths = nullptr)
{
    const std::string png(files.png);
    const std::string folder(files.folder);
    const std::string taken(files.taken);
    std::vector<Section> sections;
    std::array<char, kFieldTextSize> text{};

    Section shot{.title = "screenshot", .fields = {}};
    shot.fields.push_back({.key = "file", .value = png});
    shot.fields.push_back({.key = "folder", .value = folder});
    shot.fields.push_back({.key = "taken", .value = taken});
    text::format_to(text, "%d x %d (%s)", frame.width, frame.height, format_name(frame.format));
    shot.fields.push_back({.key = "image", .value = text.data()});
    int w = 0;
    int height = 0;
    if (SDL_Window* window = sys::sdl_window()) {
        SDL_GetWindowSize(window, &w, &height);
    }
    if (w > 0 && height > 0) {
        text::format_to(text, "%d x %d", w, height);
        shot.fields.push_back({.key = "window", .value = text.data()});
    } else {
        shot.fields.push_back({.key = "window", .value = ""});
    }
    sections.push_back(shot);

    Section build{.title = "build", .fields = {}};
    const std::string exe = platform::module_file(nullptr); // (UTF-8: platform/utf8_text.h)
    build.fields.push_back({.key = "exe", .value = std::string(file_name_of(exe.c_str()))});
    build.fields.push_back({.key = "exe file", .value = paths ? std::string() : file_time(exe.c_str())});
    if (paths) {
        paths->exe = exe;
    }
    HMODULE dll = nullptr;
    std::string dll_path;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(code_address(&gather_sections)), &dll) != FALSE) {
        dll_path = platform::module_file(dll);
    }
    build.fields.push_back(
        {.key = "dll", .value = !dll_path.empty() ? std::string(file_name_of(dll_path.c_str())) : ""});
    build.fields.push_back(
        {.key = "dll file", .value = (!dll_path.empty() && !paths) ? file_time(dll_path.c_str()) : ""});
    if (paths) {
        paths->dll = dll_path.data();
    }
    build.fields.push_back({.key = "dll commit", .value = THUG2_BUILD_COMMIT});
    sections.push_back(build);

    Section game{.title = "game", .fields = {}};
    const uint32_t load = current_load_state();
    const bool in_level = (load != 0U) && load != kLoadMainMenu;
    const bool loading = loading_screen_up();
    const char* started_where = in_level ? "level" : "front end";
    game.fields.push_back({.key = "where", .value = (load == 0U) ? "starting up" : started_where});
    game.fields.push_back({.key = "level load script", .value = (load != 0U) ? get_name_of(load) : ""});
    const uint32_t scene = main_scene_key();
    game.fields.push_back({.key = "scene", .value = (scene != 0U) ? get_name_of(scene) : ""});
    game.fields.push_back({.key = "game mode", .value = active_ruleset_label()});
    const modules::FrontEnd* front_end = the_front_end();
    const char* paused = "";
    if (front_end) {
        paused = front_end->is_halted() ? "yes" : "no";
        if (front_end->is_live_paused()) {
            paused = "live"; // (the pause menu up, the world running - game/front_end/live_pause.h)
        }
    }
    game.fields.push_back({.key = "paused", .value = paused});
    game.fields.push_back({.key = "loading screen", .value = loading ? "yes" : "no"});
    // (the extension that owns the game: the level editor)
    game.fields.push_back({.key = "level editor", .value = (ext::game_owner() != nullptr) ? "open" : "closed"});
    game.fields.push_back({.key = "frames run", .value = std::to_string(frame_loop::frames_run())});
    sections.push_back(game);

    Section skater{.title = "skater", .fields = {}};
    if (in_level && !loading) {
        if (const objects::GameEntity* entity = local_skater()) {
            std::array<float, 3> pos = {{entity->at_point().x, entity->at_point().y, entity->at_point().z}};
            skater.fields.push_back({.key = "position", .value = vec(pos)});
            const maths::Vec4& at = core::at(entity->basis_frame().row, 2);
            const double heading =
                std::atan2(static_cast<double>(at.x), static_cast<double>(at.z)) * 180.0 / 3.14159265358979;
            text::format_to(text, "%.1f degrees (0 = +z, 90 = +x)", heading);
            skater.fields.push_back({.key = "heading", .value = text.data()});
        }
    }
    sections.push_back(skater);

    Section camera{.title = "camera", .fields = {}};
    if (view().noted && frame_loop::frames_run() - view().frame < kNoteFrames) {
        camera.fields.push_back({.key = "position", .value = vec(view().pos)});
        camera.fields.push_back({.key = "looking along", .value = vec(view().forward, 3)});
    }
    sections.push_back(camera);

    // (its way here, a line a view: the game's frame, then the position and the direction)
    Section path{.title = "camera path", .fields = {}};
    const ViewPath& way = view_path();
    for (std::size_t i = way.noted > kPathViews ? way.noted - kPathViews : 0; i < way.noted; ++i) {
        const View& at = core::at(way.views, i % kPathViews);
        path.fields.push_back({.key = std::to_string(at.frame), .value = vec(at.pos, 3) + "  " + vec(at.forward, 5)});
    }
    sections.push_back(path);

    // (the lighting's experiment keys as they stand, a line each: the picture's own settings - rt_dev.h)
    Section keys{.title = "rt dev", .fields = {}};
    std::istringstream listed(render::rt::dev::command(""));
    for (std::string line; std::getline(listed, line);) {
        const std::size_t space = line.find(' ');
        const std::size_t said = line.find(" - ");
        if (space != std::string::npos && said != std::string::npos && space < said) {
            keys.fields.push_back({.key = line.substr(0, space), .value = line.substr(space + 1, said - space - 1)});
        }
    }
    sections.push_back(keys);

    // (the extensions' own sections: the level editor's while it runs)
    for (const ext::Description& added : ext::describe()) {
        Section section{.title = added.title, .fields = {}};
        for (const auto& [key, value] : added.fields) {
            section.fields.push_back({.key = key, .value = value});
        }
        sections.push_back(section);
    }
    return sections;
}

// --- the message ---

void show_message(const std::string& text)
{
    // (nothing over a clean picture - photo mode: the log has it)
    if (ext::overlays_hidden()) {
        return;
    }
    ScreenshotJob& shot = screenshot_job();
    // (the extension that has the screen shows it itself: the level editor's message line)
    if (ext::show_message(text, kMessageMs / kMillisecondsPerSecond)) {
        shot.notice_until_ = platform::ticks_ms() + kMessageMs;
        shot.notice_in_extension_ = true;
        return;
    }
    // A panel message (as the restart tester's), once the game's scripts are up.
    static const uint32_t kScript = checksums::hash_from_text("create_panel_message");
    if ((current_load_state() == 0U) || !script::script_exists(kScript)) {
        return;
    }
    auto crc = [](const char* name) { return checksums::hash_from_text(name); };
    gsl::owner<script::Struct*> params = script::new_struct();
    params->append_word(crc("text"), text.c_str());
    params->put_name_key(checksums::Name{crc("id")}, crc("thug2_decomp_screenshot_message"));
    params->insert_pair(checksums::Name{crc("pos")}, {.x = kMessageX, .y = screenshot_job().message_y_});
    params->put_int(checksums::Name{crc("time")}, static_cast<int>(kMessageMs));
    script::spawn_script(kScript, params);
    params->get_clear();
    script::delete_struct(params);
    shot.notice_until_ = platform::ticks_ms() + kMessageMs;
    shot.notice_in_extension_ = false;
    shot.notice_spawned_loop_ = frame_loop::frames_run();
}

// (clean pictures) Our notice ("Screenshot saved: ..." and the debugging aids') is never in a later picture: while one
// may be on screen it is taken down and the picture waits for a frame drawn without it (at most kMostNoticeWaits). The
// player still sees it until then. False: none is up - the picture can be taken now.
constexpr int kMostNoticeWaits = 4;
bool notice_in_the_way()
{
    ScreenshotJob& shot = screenshot_job();
    if (shot.notice_until_ == 0 || static_cast<int32_t>(platform::ticks_ms() - shot.notice_until_) >= 0 ||
        ext::overlays_hidden() || shot.notice_waits_ >= kMostNoticeWaits) {
        shot.notice_until_ = 0;
        shot.notice_waits_ = 0;
        return false;
    }
    if (shot.notice_waits_++ == 0) {
        get_log("screenshot: the notice on screen taken down first - the picture waits for a frame without it");
    }
    if (shot.notice_in_extension_) {
        ext::show_message("", 0.0); // (the message line emptied)
        shot.notice_until_ = 0;     // (gone from the next frame)
        return true;
    }
    // The panel message: its element destroyed (as DestroyScreenElement does; its wait-and-die script goes with it).
    // Spawned this loop or the last, its script may not have made it yet: the picture waits for that loop too.
    static const uint32_t kId = checksums::hash_from_text("thug2_decomp_screenshot_message");
    frontend::ElementPtr element;
    frontend::UiTree::fetch_part(&element, kId, 0);
    if (element && frontend::UiTree::sole() != nullptr) {
        frontend::UiTree::sole()->dismantle_part(kId, true, false, nullptr);
        return true;
    }
    return frame_loop::frames_run() - shot.notice_spawned_loop_ <= 1;
}

void tick_message()
{
    if (screenshot_job().message_.empty()) {
        return;
    }
    if (platform::ticks_ms() - screenshot_job().message_since_ > kMessageStaleMs) {
        screenshot_job().message_.clear();
        return;
    }
    if (loading_screen_up()) {
        return;
    }
    show_message(screenshot_job().message_);
    screenshot_job().message_.clear();
    screenshot_job().message_y_ = kMessageY;
}

// --- taking and writing ---

std::string get_folder(const char* setting_key = "screenshot_dir", const char* default_name = "Screenshots");

// The disk's part of a picture, on the worker: the folder made, the name picked (a free one of the stem), the sidecar's
// fields that name files or stat them filled in and its text made. False (job.error says why) when there is no folder
// or no free name.
bool name_the_files(Job& job)
{
    if (!job.fixed_path.empty()) {
        const size_t slash = job.fixed_path.find_last_of("\\/");
        job.folder = slash == std::string::npos ? std::string() : job.fixed_path.substr(0, slash + 1);
        job.png = job.fixed_path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (!job.folder.empty()) {
            fs::disk().make_folders(job.folder.c_str());
        }
        return true;
    }
    job.folder = get_folder();
    if (job.folder.empty()) {
        job.error = "no folder (see the log)";
        return false;
    }
    job.png = pick_name(job.heading_stem, [&job](const std::string& name) {
        return fs::disk().kind((job.folder + name).c_str()) != fs::PathKind::kNone;
    });
    if (job.png.empty()) {
        job.error = "no free name in " + job.folder;
        return false;
    }
    job.txt = sidecar_name(job.png);
    for (Section& section : job.sections) {
        for (Prop& field : section.fields) {
            if (section.title == "screenshot" && field.key == "file") {
                field.value = job.png;
            } else if (section.title == "screenshot" && field.key == "folder") {
                field.value = job.folder;
            } else if (section.title == "build" && field.key == "exe file") {
                field.value = file_time(job.exe_path.c_str());
            } else if (section.title == "build" && field.key == "dll file" && !job.dll_path.empty()) {
                field.value = file_time(job.dll_path.c_str());
            }
        }
    }
    job.sidecar = format_sidecar("THUG2 decomp screenshot " + job.png, job.sections, job.log_tail);
    return true;
}

void emit_out(const std::shared_ptr<Job>& job)
{
    LARGE_INTEGER start;
    LARGE_INTEGER end;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&start);
    // (the PNG's compression is a core's work for a while: the game's threads come first - the frame rate shows no dip)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (!name_the_files(*job)) {
        job->frame.bytes.clear();
        job->frame.bytes.shrink_to_fit();
        job->done = true;
        return;
    }
    std::vector<uint8_t> rgb;
    std::vector<uint8_t> png;
    const bool read = to_rgb(job->frame, &rgb);
    if (read && job->fixed_path.empty()) { // (a twin shot: no cursor mark)
        mark_cursor(&rgb, job->frame.width, job->frame.height, job->mouse_x_, job->mouse_y_,
                    std::max(kMinCrossSize, job->frame.height / kCrossDivisor));
    }
    if (!read) {
        job->error = "the pixels couldn't be read";
    } else if (!encode_png(rgb.data(), job->frame.width, job->frame.height, &png)) {
        job->error = "the PNG couldn't be made";
    } else {
        auto write_new = [](const std::string& path, const void* data, size_t size) {
            const fs::OwnedFile file(fs::disk().open(path.c_str(), {.access = fs::Access::kWrite,
                                                                    .sharing = fs::Sharing::kNone,
                                                                    .disposition = fs::Disposition::kCreateNew,
                                                                    .hint = fs::Hint::kNormal}));
            if (!file) {
                return false;
            }
            uint32_t written = 0;
            return fs::disk().write(file.get(), data, static_cast<uint32_t>(size), &written) && written == size;
        };
        const std::string png_path = job->folder + job->png;
        const std::string txt_path = job->folder + job->txt;
        if (!write_new(png_path, png.data(), png.size())) {
            job->error = "couldn't write " + png_path + " (error " + std::to_string(GetLastError()) + ")";
        } else if (job->fixed_path.empty() && !write_new(txt_path, job->sidecar.data(), job->sidecar.size())) {
            job->error = "couldn't write " + txt_path + " (error " + std::to_string(GetLastError()) + ")";
        } else {
            job->ok = true;
        }
    }
    job->frame.bytes.clear();
    job->frame.bytes.shrink_to_fit();
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&frequency);
    job->milliseconds =
        static_cast<double>(end.QuadPart - start.QuadPart) * kMillisecondsPerSecond / static_cast<double>(frequency.QuadPart);
    job->done = true;
}

// The folder (ending in a backslash): [features] screenshot_dir or Screenshots, in the game folder unless absolute.
std::string folder_path(const char* setting_key = "screenshot_dir", const char* default_name = "Screenshots")
{
    std::array<char, MAX_PATH> setting = {""};
    build_info::fetch_text("features", setting_key, "", setting.data(), sizeof(setting));
    std::string folder = setting.data();
    while (!folder.empty() && (folder.back() == ' ' || folder.back() == '\t')) {
        folder.pop_back();
    }
    if (folder.empty()) {
        folder = default_name;
    }
    const bool absolute = folder.size() >= 2 && (core::at(folder, 1) == ':' || (core::at(folder, 0) == '\\' && core::at(folder, 1) == '\\'));
    if (!absolute) {
        folder = game_folder_path(folder.c_str());
    }
    for (char& character : folder) {
        if (character == '/') {
            character = '\\';
        }
    }
    if (folder.back() != '\\') {
        folder += '\\';
    }
    return folder;
}

// The folder, made if it isn't there; "" if it can't be.
std::string get_folder(const char* setting_key, const char* default_name)
{
    std::string folder = folder_path(setting_key, default_name);
    fs::disk().make_folders(folder.c_str());
    if (fs::disk().kind(folder.c_str()) != fs::PathKind::kFolder) {
        get_log("screenshot: can't make the folder %s", folder.c_str());
        return {};
    }
    return folder;
}

void get_take()
{
    TickCycle frame;
    std::string error;
    const uint32_t began = platform::ticks_ms();
    if (!render::device().capture_back_buffer(&frame, &error)) {
        get_log("screenshot: not taken - %s", error.c_str());
        screenshot_job().message_ = "Screenshot failed: " + error;
        screenshot_job().message_since_ = platform::ticks_ms();
        return;
    }
    std::time_t now = std::time(nullptr);
    std::tm local = {};
    localtime_s(&local, &now);
    const Stamp stamp{.year = local.tm_year + 1900, .month = local.tm_mon + 1, .day = local.tm_mday, .hour = local.tm_hour, .minute = local.tm_min, .second = local.tm_sec};
    std::array<char, kTakenTextSize> taken{};
    text::format_to(taken, "%04d-%02d-%02d %02d:%02d:%02d", stamp.year, stamp.month, stamp.day, stamp.hour,
                    stamp.minute, stamp.second);
    auto job = std::make_shared<Job>();
    // The mouse, in the image's pixels (the window may be scaled to the back buffer): marked on the picture and noted.
    std::string mouse;
    int mx = 0;
    int my = 0;
    int w = 0;
    int height = 0;
    SDL_Window* window = sys::sdl_window();
    if (window && (SDL_GetMouseFocus() == window)) {
        float mouse_x = 0.0F;
        float mouse_y = 0.0F;
        SDL_GetMouseState(&mouse_x, &mouse_y);
        mx = static_cast<int>(mouse_x); // (whole pixels, as SDL 2 gave them)
        my = static_cast<int>(mouse_y);
        SDL_GetWindowSize(window, &w, &height);
    }
    if (w > 0 && height > 0) {
        job->mouse_x_ = static_cast<int>(static_cast<long long>(mx) * frame.width / w);
        job->mouse_y_ = static_cast<int>(static_cast<long long>(my) * frame.height / height);
        std::array<char, kMouseNoteSize> at{};
        text::format_to(at, "(%d, %d) in the image (marked with a cross)", job->mouse_x_, job->mouse_y_);
        mouse = at.data();
    } else {
        mouse = "not over the window";
    }
    job->capture_ms = platform::ticks_ms() - began;
    job->heading_stem = file_stem(stamp);
    BuildPaths paths;
    std::vector<Section> sections = gather_sections(frame, {.png = "", .folder = "", .taken = taken.data()}, &paths);
    sections.front().fields.push_back({.key = "mouse", .value = mouse});
    job->fixed_path = screenshot_state().event_path_;
    if (!screenshot_state().event_note_.empty()) {
        job->note = screenshot_state().event_note_;
        sections.front().fields.push_back({.key = "for", .value = screenshot_state().event_note_});
    }
    job->sections = std::move(sections);
    job->log_tail = get_log_tail(kLogLines);
    job->exe_path = std::move(paths.exe);
    job->dll_path = std::move(paths.dll);
    job->frame = std::move(frame);
    screenshot_job().job_ = job;
    std::thread(emit_out, job).detach();
}

// --- a frame series ---

struct Series {
    std::string folder; // (ending in a backslash)
    int total = 0, taken = 0;
    int every = 1, wait = 0; // a picture every `every` rendered frames: `wait` more to go before the next
    bool after_load = false;   // (added by the first frame) waiting for a loading screen to come and go first
    bool loading_seen = false; // ... it came
    std::string sidecar; // (made at the first frame, written at the end with the frames' times)
    std::string times;   // a line a frame: its number, the game's frame and vblank count, the game clock (ms)
    std::atomic<int> in_flight_{0}, written{0};
    std::mutex mutex;
    std::string error; // the first failure (under `mutex`)
};
std::shared_ptr<Series>& stored_series()
{
    static core::NoDestroy<std::shared_ptr<Series>> series;
    return series.get();
}
std::string& series_result_state()
{
    static std::string value = "none";
    return value;
}

bool write_new_file(const std::string& path, const void* data, size_t size)
{
    const fs::OwnedFile file(fs::disk().open(path.c_str(), {.access = fs::Access::kWrite, .sharing = fs::Sharing::kNone,
                                                            .disposition = fs::Disposition::kCreateAlways,
                                                            .hint = fs::Hint::kNormal}));
    if (!file) {
        return false;
    }
    uint32_t written = 0;
    return fs::disk().write(file.get(), data, static_cast<uint32_t>(size), &written) && written == size;
}

void write_series_frame(const std::shared_ptr<Series>& series, const TickCycle& frame, int number)
{
    std::vector<uint8_t> rgb;
    std::vector<uint8_t> png;
    std::string error;
    const std::string path = series->folder + series_frame_name(number);
    if (!to_rgb(frame, &rgb)) {
        error = "frame " + std::to_string(number) + ": the pixels couldn't be read";
    } else if (!encode_png(rgb.data(), frame.width, frame.height, &png)) {
        error = "frame " + std::to_string(number) + ": the PNG couldn't be made";
    } else if (!write_new_file(path, png.data(), png.size())) {
        error = "couldn't write " + path + " (error " + std::to_string(GetLastError()) + ")";
    }
    if (error.empty()) {
        ++series->written;
    } else {
        const std::scoped_lock lock(series->mutex);
        if (series->error.empty()) {
            series->error = error;
        }
    }
    --series->in_flight_;
}

// The series' frame (from before_present, rendering).
void take_series_frame()
{
    const std::shared_ptr<Series> series = stored_series();
    TickCycle frame;
    std::string error;
    if (!render::device().capture_back_buffer(&frame, &error)) {
        const std::scoped_lock lock(series->mutex);
        if (series->error.empty()) {
            series->error = "frame " + std::to_string(series->taken + 1) + " not taken - " + error;
        }
        series->taken = series->total; // (no more)
        return;
    }
    if (series->sidecar.empty()) {
        std::time_t now = std::time(nullptr);
        std::tm local = {};
        localtime_s(&local, &now);
        std::array<char, kTakenTextSize> taken{};
        text::format_to(taken, "%04d-%02d-%02d %02d:%02d:%02d", local.tm_year + kTmYearBase, local.tm_mon + 1, local.tm_mday,
                        local.tm_hour, local.tm_min, local.tm_sec);
        std::vector<Section> sections = gather_sections(frame, {.png = series_frame_name(1), .folder = series->folder, .taken = taken.data()});
        sections.front().title = "series";
        sections.front().fields.push_back(
            {.key = "frames", .value = std::to_string(series->total) + " (frame_0001.png on, one a rendered frame)"});
        series->sidecar = format_sidecar("THUG2 decomp frame series", sections, get_log_tail(kLogLines));
    }
    // (at most kSeriesInFlight waiting: the frame waits for one)
    while (series->in_flight_ >= kSeriesInFlight) {
        Sleep(1);
    }
    ++series->in_flight_;
    const int number = ++series->taken;
    std::array<char, kSeriesLineSize> line{};
    text::format_to(line, "%5d  %10u  %10llu  %10u\n", number, frame_loop::frames_run(),
                    static_cast<unsigned long long>(frame_clock::fetch_retrace_count()), frame_clock::get_time());
    series->times += line.data();
    std::thread(write_series_frame, series, std::move(frame), number).detach();
}

// Once a frame: the next frame of a series taken; a finished series' result logged.
void tick_series(bool rendering)
{
    const std::shared_ptr<Series> series = stored_series();
    if (!series) {
        return;
    }
    if (series->after_load) {
        if (loading_screen_up()) {
            series->loading_seen = true;
            return;
        }
        if (!series->loading_seen || !rendering) {
            return;
        }
        const uint32_t level = current_load_state();
        if (level == 0 || level == kLoadMainMenu) {
            series->loading_seen = false; // (the front end's loading screen: a level's is waited for)
            return;
        }
        series->after_load = false;
        get_log("screenshot: series - the first frame after the loading screen");
    }
    if (series->taken < series->total) {
        if (rendering) {
            if (series->wait > 0) {
                --series->wait;
            } else {
                series->wait = series->every - 1;
                take_series_frame();
            }
        }
        return;
    }
    if (series->in_flight_ > 0) {
        return;
    }
    std::string text = series->sidecar + "\n[frames]\nframe  game frame     vblanks  clock (ms)\n" + series->times;
    write_new_file(series->folder + kSeriesSidecar, text.data(), text.size());
    {
        const std::scoped_lock lock(series->mutex);
        if (series->error.empty()) {
            series_result_state() = "ok: " + std::to_string(series->written.load()) + " frames in " + series->folder;
        } else {
            series_result_state() =
                "error: " + series->error + " (" + std::to_string(series->written.load()) + " written)";
        }
    }
    get_log("screenshot: series - %s", series_result_state().c_str());
    stored_series().reset();
}

void handle_event(const input::Event& event)
{
    if (event.type == input::EventType::kKeyDown && !event.repeat &&
        event.key == screenshot_state().key_) {
        screenshot_state().requested_ = true;
        ext::want_picture(true); // (the Lights mode's panel and marks left out of it)
    }
}

// Whether Windows' Snipping Tool takes the Print Screen key (its setting; Windows 11 turns it on by default).
bool get_snipping_takes_print_screen()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    return RegGetValueA(HKEY_CURRENT_USER, "Control Panel\\Keyboard", "PrintScreenKeyForSnippingEnabled",
                        RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
           value != 0;
}

} // namespace

bool is_switched_on()
{
    static build_info::LiveInt enabled{"features", "screenshots", 1}; // (round CS: read again after the game writes the settings file - build_info::LiveInt)
    return enabled.on();
}

int get_key() { return screenshot_state().key_; }

void prepare_all()
{
    if (!is_switched_on()) {
        get_log("screenshot key: off ([features] screenshots=0)");
        return;
    }
    const bool snipping = get_snipping_takes_print_screen();
    std::array<char, kKeySettingSize> setting = {""};
    build_info::fetch_text(build_info::kKeybinds, "Screenshot", "", setting.data(), sizeof(setting));
    const int fallback = default_key(snipping);
    auto by_name = [](const std::string& name) { return platform::scancode_from_name(name); };
    auto by_number = [](int code) { return platform::scancode_from_sdl2(code); };
    screenshot_state().key_ = parse_key(setting.data(), fallback, by_name, by_number);
    if ((core::at(setting, 0) != '\0') && parse_key(setting.data(), 0, by_name, by_number) == 0) {
        get_log("screenshot key: [Keybinds] Screenshot=%s isn't a key - using the default", setting.data());
    }
    const char* from = ""; // (where the key came from)
    if (core::at(setting, 0) != '\0') {
        from = ", [Keybinds] Screenshot";
    } else if (snipping) {
        from = ", F12: Windows' Snipping Tool takes Print Screen";
    }
    get_log("screenshot key: %s (scan code %d%s) - saves to %s",
            SDL_GetScancodeName(static_cast<SDL_Scancode>(screenshot_state().key_)), screenshot_state().key_, from,
            folder_path().c_str());
    if (snipping && screenshot_state().key_ == kPrintScreen) {
        get_log(
            "screenshot key: Windows' Snipping Tool takes Print Screen (Settings > Accessibility > Keyboard): the game "
            "won't see it - turn that off or set [Keybinds] Screenshot=69 (F12)");
    }
    input::add_event_handler(handle_event);
}

void before_present(bool rendering)
{
    // (a picture waits for a frame without what pictures leave out - the Lights mode's panel: ext::picture_wanted)
    const bool drawn_over = ext::take_drawn_over_picture();
    // Not original either - a frame series (start_series), also with the key off.
    tick_series(rendering);
    if ((screenshot_state().key_ == 0) && !screenshot_state().requested_ && !screenshot_job().job_ &&
        screenshot_job().message_.empty()) { // (key off: only request_event_shot's and show_notice's)
        return;
    }
    if (screenshot_job().job_ && screenshot_job().job_->done) {
        const std::shared_ptr<Job> job = std::move(screenshot_job().job_);
        const std::string note = job->note.empty() ? "" : " for " + job->note;
        if (job->ok) {
            get_log("screenshot: saved %s%s (and %s) in %.0f ms (%u ms of it the drawing thread's: the back buffer read)%s",
                    job->folder.c_str(), job->png.c_str(), job->txt.c_str(), job->milliseconds, job->capture_ms,
                    note.c_str());
            if (job->note.empty()) {
                screenshot_job().message_ = "Screenshot saved: " + job->png;
            }
        } else {
            get_log("screenshot: failed - %s%s", job->error.c_str(), note.c_str());
            if (job->note.empty()) {
                screenshot_job().message_ = "Screenshot failed (see the log)";
            }
        }
        if (job->note.empty()) {
            screenshot_job().message_since_ = platform::ticks_ms();
        }
    }
    // (one at a time: a press while the last is still being written waits for it)
    if (rendering && screenshot_state().requested_ && !screenshot_job().job_ && !notice_in_the_way() && !drawn_over) {
        screenshot_job().notice_waits_ = 0;
        screenshot_state().requested_ = false;
        ext::want_picture(false);
        get_take();
        screenshot_state().event_note_.clear();
        screenshot_state().event_path_.clear();
    }
    tick_message();
}

std::string start_series(int frames, const std::string& folder, SeriesOptions options)
{
    if (stored_series()) {
        return "a series is running";
    }
    const int most = options.long_series ? kMaxLongSeriesFrames : kMaxSeriesFrames;
    if (frames < 1 || frames > most) {
        return "1 to " + std::to_string(most) + " frames";
    }
    const std::string base = get_folder();
    if (base.empty()) {
        return "no screenshot folder (see the log)";
    }
    std::string path = folder;
    for (char& character : path) {
        if (character == '/') {
            character = '\\';
        }
    }
    if (path.empty()) {
        std::time_t now = std::time(nullptr);
        std::tm local = {};
        localtime_s(&local, &now);
        path = series_folder_name(
            {.year = local.tm_year + kTmYearBase, .month = local.tm_mon + 1, .day = local.tm_mday, .hour = local.tm_hour, .minute = local.tm_min, .second = local.tm_sec});
    }
    const bool absolute = path.size() >= 2 && (core::at(path, 1) == ':' || (core::at(path, 0) == '\\' && core::at(path, 1) == '\\'));
    if (!absolute) {
        path = base + path;
    }
    if (path.back() != '\\') {
        path += '\\';
    }
    fs::disk().make_folders(path.c_str());
    if (fs::disk().kind(path.c_str()) != fs::PathKind::kFolder) {
        return "can't make the folder " + path;
    }
    auto series = std::make_shared<Series>();
    series->folder = path;
    series->total = frames;
    series->every = std::max(options.every, 1);
    series->after_load = options.after_load;
    stored_series() = series;
    series_result_state() = "running";
    get_log("screenshot: series of %d frames into %s", frames, path.c_str());
    return {};
}

void show_notice(const std::string& text)
{
    screenshot_job().message_ = text;
    screenshot_job().message_since_ = platform::ticks_ms();
    screenshot_job().message_y_ = 100.0F;
}

bool request_event_shot(const std::string& note, const std::string& path)
{
    if (screenshot_job().job_ || screenshot_state().requested_) {
        return false; // (one at a time)
    }
    screenshot_state().event_note_ = note;
    screenshot_state().event_path_ = path;
    screenshot_state().requested_ = true;
    ext::want_picture(true); // (the Lights mode's panel and marks left out of it)
    return true;
}

bool series_running() { return stored_series() != nullptr; }

std::string series_result() { return series_result_state(); }

bool last_view(std::span<float, 3> position, std::span<float, 3> forward)
{
    if (!view().noted || frame_loop::frames_run() - view().frame >= kNoteFrames) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        core::at(position, i) = core::at(view().pos, i);
        core::at(forward, i) = core::at(view().forward, i);
    }
    return true;
}

void note_view(int viewport, std::span<const float, 3> position, std::span<const float, 3> forward)
{
    if (viewport != 0) {
        return;
    }
    for (int i = 0; i < 3; ++i) {
        core::at(view().pos, i) = core::at(position, i);
        core::at(view().forward, i) = core::at(forward, i);
    }
    view().frame = frame_loop::frames_run();
    view().noted = true;
    ViewPath& way = view_path();
    core::at(way.views, way.noted % kPathViews) = view();
    ++way.noted;
}

std::vector<Section> state_sections(int width, int height, const std::string& taken)
{
    TickCycle frame;
    frame.width = width;
    frame.height = height;
    frame.format = PixelFormat::kX8r8g8b8;
    return gather_sections(frame, {.png = "", .folder = "", .taken = taken});
}

uint32_t level_key() { return current_load_state() ^ (main_scene_key() * 31U); }

std::string make_output_folder(const char* setting_key, const char* default_name)
{
    return get_folder(setting_key, default_name);
}

} // namespace sys::screenshot
