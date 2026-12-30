// NOT ORIGINAL - the developer console (console.h).

#include "devtools/console.h"
#include "devtools/restart_tester.h"
#include "devtools/rt_check.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <deque>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/format.h"
#include "base/maths/random.h"
#include "devtools/compare_split.h"
#include "devtools/demo.h"
#include "devtools/demo_viewer.h"
#include "devtools/menu_camera_flight.h"
#include "devtools/photo_mode.h"
#include "engine/ext/extension.h"
#include "engine/config/settings_live.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/lights_mode.h"
#include "engine/gfx/look_panel.h"
#include "engine/gfx/paint_trails.h"
#include "engine/gfx/rt_apart.h"
#include "engine/gfx/rt_path.h"
#include "engine/objects/entity.h"
#include "engine/pad_input/input_event.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/qb.h"
#include "engine/script/tokens.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/mlp.h"
#include "engine/sys/stopwatch.h"
#include "engine/sys/tool_gate.h"
#include "engine/ui/ui_backend.h"
#include "engine/ui/ui_fonts.h"
#include "game/front_end/front_end.h"
#include "game/rider/test_view.h"
#include "platform/crt.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"
#include "platform/sdl_window.h"
#include "engine/ui/ui_probe.h"

namespace devtools::console {
namespace {

constexpr int kGraveScancode = 53; // SDL_SCANCODE_GRAVE: the key left of 1
constexpr size_t kMaxLines = 4000;
constexpr float kFontPixels = 15.0F; // (at 720 lines)
constexpr float kBaseHeight = 720.0F;

struct State {
    bool open = false;
    bool focus_input = false; // (the input line takes the keyboard at the next frame)
    bool scroll_to_end = false;
    bool context_failed = false;
    int key = kGraveScancode;
    ImGuiContext* context = nullptr;
    std::deque<std::string> lines;
    std::vector<std::string> history;
    int history_at = -1;
    std::array<char, 512> input{};
};

State& state()
{
    static State s;
    return s;
}

void print(const std::string& text)
{
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        state().lines.push_back(line);
    }
    while (state().lines.size() > kMaxLines) {
        state().lines.pop_front();
    }
    state().scroll_to_end = true;
}

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// --- scripts ---------------------------------------------------------------------------------------------------------

// A level's interpreter by the code it is at: a TypeScript level's is its script's one kTsBody token (the interpreter
// leaves it there while the level runs in QuickJS, and a script it calls returns there).
const char* interpreter_at(const uint8_t* pc)
{
    if (!pc) {
        return "--";
    }
    // (a level not yet begun is at its code's start - a TypeScript script's is a line's end, then its kTsBody)
    return script::as_token(*script::skip_newline_tokens(script::tokens_at(pc))) == script::QbToken::kTsBody ? "TS"
                                                                                                             : "QB";
}

const char* waiting_for(script::BlockReason reason)
{
    switch (reason) {
    case script::BlockReason::kNothing:
        return "";
    case script::BlockReason::kCount:
        return "waiting frames";
    case script::BlockReason::kTimer:
    case script::BlockReason::kRealTimer:
        return "waiting time";
    case script::BlockReason::kBlock:
        return "blocked";
    default:
        return "waiting on its object";
    }
}

// (the names the .qb files carry, kept while they load - script::keep_qb_names, turned on at start-up -, else the
// game's own table's)
std::string name_of(uint32_t checksum)
{
    const char* kept = script::kept_qb_name(checksum);
    return kept ? kept : script::find_checksum_name_or_unknown(checksum);
}

std::string list_scripts(const std::string& filter)
{
    const std::string wanted = lower(filter);
    std::ostringstream out;
    int shown = 0;
    int total = 0;
    int ts_levels = 0;
    int qb_levels = 0;
    for (script::Script* s = script::newest_script(); s; s = s->following()) {
        ++total;
        // The call stack, outermost first: the callers' frames, then the level running now.
        struct Level {
            uint32_t name;
            const char* interpreter;
        };
        std::vector<Level> levels;
        // (call_stack is the frames' room - 2 in the record, 16 on the heap -: the first call_depth are in use)
        const std::span<const script::CallFrame> frames = std::as_const(*s).call_stack();
        const size_t depth = std::min(frames.size(), static_cast<size_t>(std::max(0, s->call_depth())));
        for (const script::CallFrame& frame : frames.first(depth)) {
            levels.push_back({frame.script_id_, interpreter_at(frame.caller_frame_)});
        }
        levels.push_back({s->script_title(), interpreter_at(s->pc())});
        if (!wanted.empty() && std::ranges::none_of(levels, [&](const Level& level) {
                return lower(name_of(level.name)).find(wanted) != std::string::npos;
            })) {
            continue;
        }
        ++shown;
        for (const Level& level : levels) {
            (std::strcmp(level.interpreter, "TS") == 0 ? ts_levels : qb_levels) +=
                std::strcmp(level.interpreter, "--") != 0 ? 1 : 0;
        }
        out << "#" << s->unique_id();
        if (const objects::Entity* object = s->entity().get_pull(); object && object->ident() != 0) {
            out << " on " << name_of(object->ident());
        }
        out << ": ";
        // (the level running now first, then who called it)
        for (auto level = levels.rbegin(); level != levels.rend(); ++level) {
            out << (level == levels.rbegin() ? "" : " <- ") << name_of(level->name) << " [" << level->interpreter
                << "]";
        }
        if (const char* waiting = waiting_for(s->suspend_reason()); *waiting) {
            out << "  (" << waiting << ")";
        }
        out << "\n";
    }
    out << shown << " of " << total << " scripts shown; levels: " << ts_levels << " TS, " << qb_levels << " QB";
    return out.str();
}

constexpr const char* kHelp = "scripts [text]  the scripts running (names holding text): each level QB or TS\n"
                              "demo record [name]  the level again, recorded (F6); demo stop: saved\n"
                              "demo play <name>    a demo played back; demo status\n"
                              "demo view <name>    a demo in the viewer; viewer help: its commands\n"
                              "compare on | off | set <key> <value> | divider <x> | status  the split\n"
                              "photo on | off | at <x y z yaw pitch> | status  photo mode (F2): the game held, a free camera\n"
                              "menucam on | save | cancel | at <x y z yaw pitch> | clear | status  the main menu's camera (Insert)\n"
                              "clear           clear the console\n"
                              "rt summary      ray tracing's contract check: its counts and violations\n"
                              "rt dump [file]  the last frame's ray-tracing record as JSON (game folder)\n"
                              "rt sun <x y z> | off  the ray-traced shadows' sun set by hand (toward it)\n"
                              "rt census       what lights the world's meshes, objects and particles (logged)\n"
                              "rt set <key> <value>  a [Graphics] setting: as set Graphics/<key>\n"
                              "pt ref <samples> [EV100] [even] [only disc,sky,emit,lamps]  the path-traced reference (paused,\n"
                              "                camera still): EXR + PNG; only: those kinds of light counted;\n"
                              "                direct: the direct light alone (one bounce); bounces <n>: n at most\n"
                              "                (0: what the camera sees emit or shine itself);\n"
                              "                nee / bsdf: the lights' samples / the BSDF's rays alone\n"
                              "pt ref ... as <name>  saved as Screenshots\\<name>_reference / _realtime\n"
                              "pt frames <count> <folder> [every]  (round MV) the next frames' linear light after the upscaler as\n"
                              "                EXR (Screenshots\\<folder>: frame_NNNN.exr, frames.txt - each frame's camera)\n"
                              "pt off | status  the reference stopped / its progress\n"
                              "rt dev [<key> <value> ... | reset]  (round RETHINK0) the lighting's experiment switches (none set:\n"
                              "                the frame as it is); no word: the keys\n"
                              "measure on | off  (round MV) the world frozen as the original's pause (no menu), every frame drawn once\n"
                              "state           (round MIST) the loop, the game clock, the random sequence, the particles' hash\n"
                              "seed <n>        (round MIST) the game's random sequences started again from n, its clocks from 1 s (a\n"
                              "                measuring plan's spot: the same frozen world on every run)\n"
                              "restart        the skater at the level's next restart (F8)\n"
                              "paint [clear]   the paint trails' strokes and drops so far; clear: the paint wiped\n"
                              "lights [reload] (round LD1) the level's light file: what matched; reload: read it again\n"
                              "set <key> <value>  a setting changed: section/key, [section]key or key;\n"
                              "                checked, written to the ini, put to use - at once, by loading\n"
                              "                the level again (offline), or at the next start (says why)\n"
                              "get <key>       its value, default, whether it is in effect and why\n"
                              "toggle <key>    an on / off setting turned over\n"
                              "reset <key>     back to its default (its ini line removed)\n"
                              "settings [text] the settings (keys holding text) and their values\n"
                              "restarts        the settings that wait for the next start, and why\n"
                              "set rt_debug_view <view>  one term of the light alone (exposure held):\n"
                              "                lamps | lamps_specular | gi | gi_specular | sky | sun |\n"
                              "                reflections | fog | front | emission; flicker: each pixel's temporal deviation\n"
                              "                as a heat map (60 frames); sky_seen: the sky samples taken away,\n"
                              "                painted; sky_drawn: none taken; off: the whole frame\n"
                              "hud on | off    off: a clean picture (no HUD, panels or counters; the skater drawn)\n"
                              "help            this list";

// --- the window ------------------------------------------------------------------------------------------------------

bool begin_context(ImGuiContext** previous)
{
    *previous = ImGui::GetCurrentContext();
    if (!state().context) {
        if (state().context_failed) {
            return false;
        }
        state().context = ImGui::CreateContext();
        ImGui::SetCurrentContext(state().context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        // (a context has no font of its own - NewFrame needs a built one: JetBrains Mono, compressed into the exe (the
        // build has no ImGui default font), scaled to the window as 720 lines, built before the backends start)
        int height = 0;
        if (SDL_Window* window = sys::sdl_window()) {
            SDL_GetWindowSize(window, nullptr, &height);
        }
        const frontend::ui_fonts::CompressedFont mono = frontend::ui_fonts::get_mono();
        io.Fonts->AddFontFromMemoryCompressedTTF(
            mono.data, mono.size, kFontPixels * std::max(1.0F, static_cast<float>(height) / kBaseHeight));
        io.Fonts->Build();
        if (!frontend::ui_backend::prepare_all()) {
            ImGui::DestroyContext(state().context);
            state().context = nullptr;
            state().context_failed = true;
            ImGui::SetCurrentContext(*previous);
            get_log("console: ImGui couldn't start on the game's window / device - off");
            return false;
        }
    }
    ImGui::SetCurrentContext(state().context);
    return true;
}

void handle_event(const input::Event& event);

void set_open(bool open)
{
    State& s = state();
    s.open = open;
    s.focus_input = open;
    // (while open, every event is the console's alone - the other handlers (the menus' shortcuts, the editor's keys)
    // see none of what is typed; the game's own reading of the keys and pads stands aside: blocks_game_input)
    input::capture_events(open ? handle_event : nullptr);
    if (SDL_Window* window = sys::sdl_window()) {
        if (open) {
            SDL_StartTextInput(window);
        } else {
            SDL_StopTextInput(window);
        }
    }
}

int on_input_line(ImGuiInputTextCallbackData* data)
{
    State& s = state();
    if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || s.history.empty()) {
        return 0;
    }
    const int count = static_cast<int>(s.history.size());
    if (data->EventKey == ImGuiKey_UpArrow) {
        s.history_at = s.history_at < 0 ? count - 1 : std::max(0, s.history_at - 1);
    } else if (data->EventKey == ImGuiKey_DownArrow && s.history_at >= 0) {
        s.history_at = s.history_at + 1 < count ? s.history_at + 1 : -1;
    }
    data->DeleteChars(0, data->BufTextLen);
    if (s.history_at >= 0) {
        data->InsertChars(0, s.history[static_cast<size_t>(s.history_at)].c_str());
    }
    return 0;
}

void draw()
{
    State& s = state();
    if (!s.open) {
        return;
    }
    ImGuiContext* previous = nullptr;
    if (!begin_context(&previous)) {
        s.open = false;
        return;
    }
    frontend::ui_backend::new_frame();
    ImGui::NewFrame();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F));
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, io.DisplaySize.y * 0.5F));
    ImGui::SetNextWindowBgAlpha(0.88F);
    ImGui::Begin("Console", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    const float input_height = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("lines", ImVec2(0.0F, -input_height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (const std::string& line : s.lines) {
        ImGui::TextUnformatted(line.c_str());
    }
    if (s.scroll_to_end) {
        ImGui::SetScrollHereY(1.0F);
        s.scroll_to_end = false;
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(-1.0F);
    if (s.focus_input) {
        ImGui::SetKeyboardFocusHere();
        s.focus_input = false;
    }
    if (ImGui::InputText("##line", s.input.data(), s.input.size(),
                         ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, on_input_line)) {
        const std::string line = s.input.data();
        s.input.fill('\0');
        if (!line.empty()) {
            s.history.push_back(line);
        }
        s.history_at = -1;
        (void)submit(line);
        s.focus_input = true;
    }
    ImGui::End();
    ImGui::Render();
    frontend::ui_backend::render();
    ImGui::SetCurrentContext(previous);
}

void handle_event(const input::Event& event)
{
    State& s = state();
    if (event.type == input::EventType::kKeyDown && !event.repeat && event.key == s.key) {
        if (s.open || sys::tool_gate::key_allowed("the console (`)")) { // (never opened in a career mode)
            set_open(!s.open);
        }
        return;
    }
    if (!s.open) {
        return;
    }
    if (event.type == input::EventType::kKeyDown && event.key == SDL_SCANCODE_ESCAPE) {
        set_open(false);
        return;
    }
    // (the console's key typed as text: not into the line)
    if (event.type == input::EventType::kTextInput && event.native && std::strchr(event.native->text.text, '`')) {
        return;
    }
    if (event.native && s.context) {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(s.context);
        frontend::ui_backend::process_event(event.native);
        ImGui::SetCurrentContext(previous);
    }
}

void prepare_input()
{
    if (!is_switched_on()) {
        get_log("console: off ([features] console=0)");
        return;
    }
    std::array<char, 64> setting = {""};
    build_info::fetch_text(build_info::kKeybinds, "Console", "", setting.data(), setting.size());
    state().key = sys::screenshot::parse_key(setting.data(), kGraveScancode, platform::scancode_from_name,
                                             platform::scancode_from_sdl2);
    get_log("console: %s opens it (scan code %d)", SDL_GetScancodeName(static_cast<SDL_Scancode>(state().key)),
            state().key);
    input::add_event_handler(handle_event);
    script::keep_qb_names(true); // (names for `scripts` - as the level editor keeps them)
}

void device_lost()
{
    if (!state().context) {
        return;
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(state().context);
    frontend::ui_backend::invalidate_context_objects();
    ImGui::SetCurrentContext(previous);
}

// [features] console (default 1)
bool& switched()
{
    static bool on = config_int("features", "console", 1) != 0;
    return on;
}

class ConsoleExtension final : public ext::Extension {
public:
    void prepare_input() override { console::prepare_input(); }
    bool blocks_game_input() override { return state().open; }
    void draw_over_frame() override { draw(); }
    void device_lost() override { console::device_lost(); }
    bool* feature_switch(const char* key) override { return std::strcmp(key, "console") == 0 ? &switched() : nullptr; }
};

ConsoleExtension& the_extension()
{
    static ConsoleExtension console;
    return console;
}

// (round CS) The settings: every one of the settings model's, changed the one way the Options screen and the automation
// change them (engine/config/settings_live.h: checked, written, put to use - at once, by loading the level again, or at
// the next start).
std::string settings_command(const std::string& command, const std::string& rest)
{
    std::istringstream words(rest);
    std::string key;
    words >> key;
    std::string value;
    std::getline(words >> std::ws, value);
    if (command == "settings") {
        return config::live::list(rest);
    }
    if (command == "restarts") {
        return config::live::restart_list();
    }
    if (key.empty()) {
        return command + " <key>" + (command == "set" ? " <value>" : "") + "  (settings lists the keys)";
    }
    if (command == "get") {
        return config::live::get(key);
    }
    config::live::Result result;
    if (command == "set") {
        if (value.empty()) {
            return "set <key> <value>  (get <key> shows its values)";
        }
        result = config::live::set(key, value);
    } else if (command == "toggle") {
        result = config::live::toggle(key);
    } else {
        result = config::live::reset(key);
    }
    return result.ok ? result.text : "refused: " + result.text;
}
// (round MIST) The world's state as a measurement freezes it: the loop's frames, the game clock, the game's random
// sequence and the particles / billboards the last frame drew (rt_apart.h - hashed from the first `state` / `measure`
// on). Two runs of a measuring plan froze the same world when these are the same.
std::string world_state()
{
    render::rt::keep_apart_frames();
    const render::rt::ApartFrame apart = render::rt::last_apart_frame();
    const std::string hash =
        apart.kept ? text::format("%016llX", static_cast<unsigned long long>(apart.hash)) : std::string("not kept yet");
    return text::format("loop %u, game clock %d ms, rand %08X; drawn apart %llu triangles in %llu batches, hash %s",
                        frame_loop::frames_run(), frame_clock::game_clock_time(), crt::game_rand_state(),
                        static_cast<unsigned long long>(apart.triangles), static_cast<unsigned long long>(apart.batches),
                        hash.c_str());
}

} // namespace

bool is_switched_on() { return switched(); }

std::string run_command(const std::string& line)
{
    std::istringstream in(line);
    std::string command;
    in >> command;
    command = lower(command);
    std::string rest;
    std::getline(in >> std::ws, rest);
    if (command.empty()) {
        return "";
    }
    if (command == "help") {
        return kHelp;
    }
    if (command == "ui") { // (the automation channel's UI probe - engine/ui/ui_probe.h)
        return frontend::ui_probe::command(rest);
    }
    if (command == "scripts") {
        return list_scripts(rest);
    }
    if (command == "demo") {
        std::istringstream words(rest);
        std::string action;
        std::string name;
        words >> action >> name;
        action = lower(action);
        if (action == "record") {
            return demo::record_now(name);
        }
        if (action == "stop") {
            return demo::stop_now();
        }
        if (action == "play") {
            return name.empty() ? "demo play <name>" : demo::play_now(name);
        }
        if (action == "view") {
            return name.empty() ? "demo view <name>" : demo::view_now(name);
        }
        return demo::status_text();
    }
    if (command == "viewer") {
        return demo_viewer::console_command(rest);
    }
    if (command == "photo") {
        return photo_mode::console_command(rest);
    }
    if (command == "menucam") {
        return menu_camera_flight::console_command(rest);
    }
    if (command == "compare") {
        return compare_split::console_command(rest);
    }
    if (command == "clear") {
        state().lines.clear();
        return "";
    }
    if (command == "rt") {
        return rt_check::console_command(rest);
    }
    if (command == "pt") {
        // (path tracing, stage 3) A reference is of a world that stands still: a live pause (the world running behind
        // the pause menu - game/front_end/live_pause.h) becomes the original's freeze, as the level editor makes it -
        // else the cars drive and the peds walk through the sums
        std::istringstream words(rest);
        std::string verb;
        words >> verb;
        if (lower(verb) == "ref") {
            if (modules::FrontEnd* front_end = modules::front_end_instance().get();
                front_end != nullptr && front_end->is_live_paused()) {
                front_end->get_pause_game(true);
                get_log("pt: the live pause turned into the full freeze for the reference");
            }
        }
        return render::rt::path::path_console_command(rest); // (the path tracer's reference - engine/gfx/rt_path.h)
    }
    if (command == "measure") {
        // (round MV) the world stood still while the renderer keeps drawing - a camera move measured in a world that
        // doesn't change under it (the cars, the peds, the clock), and the references at its poses of the same world
        modules::FrontEnd* front_end = modules::front_end_instance().get();
        const std::string word = lower(rest);
        if (front_end == nullptr || (word != "on" && word != "off")) {
            return "measure on | off";
        }
        front_end->get_pause_game(word == "on");
        frontend::test_view::set_measuring(word == "on");
        get_log("console: measuring %s - %s", word == "on" ? "on - the world frozen, every frame drawn" : "off",
                world_state().c_str());
        return word == "on" ? "frozen" : "running";
    }
    if (command == "hud") {
        // (round TWINSPOT) the clean picture: no HUD, panels or counters, the skater and the world drawn (photo mode
        // veils the skater too) - a picture to set beside an original game's with its HUD off
        const std::string word = lower(rest);
        if (word != "on" && word != "off") {
            return "hud on | off";
        }
        frontend::test_view::set_clean_picture(word == "off");
        return word == "off" ? "hud off (a clean picture)" : "hud on";
    }
    if (command == "seed") {
        // (round MIST) The game seeds the C runtime's random sequence from the clock at start-up (app/winmain.cpp - the
        // original's), and the particles' bursts, the pedestrians' choices... draw from it: two runs of a measuring plan
        // froze different sprays, different haze (Barcelona's fountain: its night ratio 0.73 - 0.95 between rounds). And
        // the clocks count every step since the game started, so a spot measured after other levels froze its water's
        // waves at another time (the harbour 0.05 apart between plans). A plan seeds the sequences (and the game's two
        // streams) and starts the clocks again at the same time before each spot's level, as a demo puts back the ones
        // it was recorded with - the simulation then runs the same steps from the same state: the same world at every
        // measurement, whatever the plan measured before it.
        std::istringstream words(rest);
        unsigned long long seed = 0;
        if (!(words >> seed)) {
            return "seed <n>";
        }
        crt::game_srand(static_cast<unsigned>(seed));
        maths::seed_random(static_cast<uint32_t>(seed));
        constexpr uint64_t kSeededVblanks = 60; // (a second in: the clocks' start for every seeded spot)
        frame_clock::set_vblanks_since_reset(kSeededVblanks);
        frame_clock::GameClockSnapshot clock = frame_clock::game_clock_snapshot();
        clock.last_change = frame_clock::get_time();
        clock.offset = 0;
        frame_clock::set_game_clock_snapshot(clock);
        get_log("console: the game's random sequences seeded with %llu, its clocks started again - %s", seed,
                world_state().c_str());
        return text::format("seeded with %llu", seed);
    }
    if (command == "state") {
        const std::string state = world_state();
        get_log("console: state - %s", state.c_str());
        return state;
    }
    if (command == "restart") {
        return frontend::restart_tester::next_restart(); // (the light energy audit's level walk: F8's next restart)
    }
    if (command == "lights") { // (round LD1 - engine/gfx/light_file.h: the level's light file)
        if (lower(rest) == "reload") {
            render::rt::request_light_file_reload();
            get_log("console: lights reload - the level's light file read again");
            return "lights: read again (the next frame) - `lights` says what matched";
        }
        // (round LD3 - the Lights mode, engine/gfx/lights_mode.h: `lights mode on | off` in photo mode, its operations by
        // name - the automation channel's way to it)
        std::istringstream words(rest);
        std::string verb;
        words >> verb;
        if (lower(verb) == "mode") {
            std::string on;
            words >> on;
            const std::string why = photo_mode::set_lights_mode(lower(on) != "off");
            return why.empty() ? "lights mode " + std::string(lower(on) != "off" ? "on" : "off") : "lights mode: " + why;
        }
        if (!verb.empty()) {
            render::lights_mode::Mode* mode = render::lights_mode::mode();
            return mode != nullptr ? mode->command(rest) : "lights: no Lights mode";
        }
        return render::rt::light_file_report();
    }
    if (command == "look") { // (round LOOK - engine/gfx/look_panel.h: the Look panel's operations by name)
        render::look_panel::Panel* panel = render::look_panel::panel();
        if (panel == nullptr) {
            return "look: no Look panel";
        }
        std::istringstream words(rest);
        std::string verb;
        std::string on;
        words >> verb >> on;
        if (lower(verb) == "panel") {
            const bool open = lower(on) != "off";
            if (photo_mode::is_on()) {
                const std::string why = photo_mode::set_look_panel(open);
                return why.empty() ? std::string("look panel ") + (open ? "on" : "off") : "look panel: " + why;
            }
            // (the level editor owns the game while it is open: the panel is drawn in its window)
            panel->set_on(open, ext::game_owner() != nullptr ? render::look_panel::Host::kEditor : render::look_panel::Host::kGame);
            return std::string("look panel ") + (open ? "on" : "off");
        }
        return panel->command(rest);
    }
    if (command == "paint") { // (the paint trails, engine/gfx/paint_trails.h: the same as the script command PaintTrailsClear)
        if (lower(rest) == "clear") {
            render::paint::clear();
            return "paint: wiped";
        }
        const render::paint::Counts counts = render::paint::counts();
        return text::format("paint: %s - %llu strokes, %llu drops over %llu steps this session", render::paint::settings().on ? "on" : "off",
                            static_cast<unsigned long long>(counts.strokes), static_cast<unsigned long long>(counts.drops),
                            static_cast<unsigned long long>(counts.steps));
    }
    if (command == "set" || command == "get" || command == "toggle" || command == "reset" || command == "settings" ||
        command == "restarts") {
        return settings_command(command, rest);
    }
    return "unknown command: " + command + " (help lists them)";
}

std::string submit(const std::string& line)
{
    print("> " + line);
    std::string output = run_command(line);
    if (!output.empty()) {
        print(output);
    }
    return output;
}

ext::Extension& extension() { return the_extension(); }

} // namespace devtools::console
