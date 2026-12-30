// NOT ORIGINAL - photo mode (photo_mode.h).

#include "devtools/photo_mode.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "devtools/automation.h"
#include "devtools/demo_viewer.h"
#include "devtools/free_camera.h"
#include "engine/ext/extension.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/lights_mode.h"
#include "engine/gfx/look_panel.h"
#include "engine/gfx/view_cam.h"
#include "engine/gfx/view_veil.h"
#include "engine/gfx/viewport.h"
#include "engine/objects/entity.h"
#include "engine/objects/model_component.h"
#include "engine/pad_input/input_event.h"
#include "engine/pad_input/input_source.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "engine/sys/tool_gate.h"
#include "game/skate/skate_module.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"

namespace devtools::photo_mode {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kLoadMainMenu = 0xE92ECAFE; // load_mainmenu (the skate module's level in the front end)
constexpr double kLongestStep = 0.1;           // a step's time at most (a hitch doesn't throw the camera)
constexpr float kSmoothing = 0.12F;            // seconds: how the moves and the stick's turns glide
constexpr float kPadMost = 32767.0F;
constexpr std::size_t kKeySettingSize = 64;

struct State {
    free_camera::Flight flight{.pose = {}, .velocity = {}, .speed = free_camera::kStartSpeed, .smoothing = kSmoothing};
    Clock::time_point last_step;
    // the game's camera put elsewhere this frame (null: none), as it was
    gfx::ViewCam* camera = nullptr;
    maths::Mat4 saved_matrix{};
    maths::Vec4 saved_position{};
    free_camera::Inputs inputs; // the mouse's motion, the wheel and the pad since the last step
    int key = SDL_SCANCODE_F2;
    int cursor_before = -1;
    int exit_buttons = 0; // a pad's B / Start held (the game doesn't get them until they're let go)
    bool on = false;
    bool placed = false;  // the flight started from the game's camera
    bool releasing = false; // off, the keys or buttons that left it still held: the game doesn't read them yet
    bool pointer = false; // (the Lights mode or the Look panel open at the last loop: the cursor out)
    bool looking = false; // (the Lights mode on: the right button held - the camera looks)
};

State& state()
{
    static core::NoDestroy<State> value;
    return value.get();
}

modules::Skate* skate() { return modules::Skate::sole(); }

bool in_level()
{
    modules::Skate* module = skate();
    return module != nullptr && module->level() != 0 && module->level() != kLoadMainMenu &&
           module->get_home_rider() != nullptr;
}

// Why photo mode can't come on now ("" : it can).
std::string why_not()
{
    if (!in_level()) {
        return "not in a level";
    }
    if (static_cast<uint8_t>(render::engine_parts().loading_screen_up()) != 0) {
        return "the level is loading";
    }
    if (!frontend::automation::online_refusal().empty()) {
        return "not in a network game";
    }
    if (ext::game_owner() != nullptr) {
        return "the level editor has the game";
    }
    if (demo_viewer::active()) {
        return "the demo viewer is up";
    }
    if (modules::viewport_count() != 1) {
        return "not in split screen";
    }
    return "";
}

// The local skaters' models veiled for the frames drawn now (view_veil.h) - every loop while on: a model made again (the
// skater's look changed) is the one veiled.
void veil_skaters()
{
    render::view_veil::clear();
    modules::Skate* module = skate();
    if (module == nullptr) {
        return;
    }
    const int count = module->count_riders();
    for (int i = 0; i < count; ++i) {
        objects::GameEntity* rider = module->get_rider_at(i);
        if (rider == nullptr) {
            continue;
        }
        if (auto* model = core::down_cast<objects::MeshInstanceModule>(rider->fetch_module(objects::MeshInstanceModule::kType))) {
            render::view_veil::add_model(model->mesh_instance().get());
        }
    }
}

// The game's camera put back as it was before this frame's drawing.
void put_camera_back()
{
    State& photo = state();
    if (photo.camera != nullptr) {
        photo.camera->set_at_point(photo.saved_position);
        photo.camera->set_basis_frame(photo.saved_matrix);
        photo.camera = nullptr;
    }
}

void turn_on()
{
    State& photo = state();
    photo.on = true;
    photo.placed = false;
    photo.flight.velocity = {};
    photo.flight.yaw_rate = 0.0F;
    photo.flight.pitch_rate = 0.0F;
    photo.inputs.look_x = 0.0F;
    photo.inputs.look_y = 0.0F;
    photo.inputs.wheel = 0.0F;
    photo.last_step = Clock::now();
    if (render::look_panel::Panel* look = render::look_panel::panel(); look != nullptr) {
        look->photo_mode(true); // (one open over the game closes: photo mode's opens with the same key)
    }
    photo.cursor_before = input::show_cursor(-1);
    input::set_relative_mouse(true);
    veil_skaters();
    get_log("photo mode: on - the game held, the free camera from the game's (%s or Esc leaves)",
            SDL_GetScancodeName(static_cast<SDL_Scancode>(photo.key)));
}

void set_lights(bool on);
void set_look(bool on);

void turn_off()
{
    State& photo = state();
    set_lights(false);
    set_look(false);
    if (render::look_panel::Panel* look = render::look_panel::panel(); look != nullptr) {
        look->photo_mode(false);
    }
    put_camera_back();
    photo.on = false;
    photo.releasing = true;
    render::view_veil::clear();
    input::set_relative_mouse(false);
    if (photo.cursor_before == 0) {
        input::show_cursor(0);
    }
    const camera_path::Pose& pose = photo.flight.pose;
    get_log("photo mode: off - the free camera was at (%.1f, %.1f, %.1f), yaw %.1f, pitch %.1f; the game carries on",
            static_cast<double>(pose.position.x), static_cast<double>(pose.position.y),
            static_cast<double>(pose.position.z), static_cast<double>(pose.yaw), static_cast<double>(pose.pitch));
}

// (round LD3) The Lights mode (engine/gfx/lights_mode.h) opened from photo mode: L. While it is on the cursor is shown and
// points (the mode's panel, what it is on in the world); the camera looks while the right button is held.
render::lights_mode::Mode* lights_here()
{
    render::lights_mode::Mode* lights = render::lights_mode::mode();
    return lights != nullptr && lights->on() && lights->host() == render::lights_mode::Host::kPhoto ? lights : nullptr;
}

// (round LOOK) The Look panel (engine/gfx/look_panel.h) opened from photo mode: its key (F5). The cursor and the camera as
// with the Lights mode; one of the two at a time.
render::look_panel::Panel* look_here()
{
    render::look_panel::Panel* look = render::look_panel::panel();
    return look != nullptr && look->on() && look->host() == render::look_panel::Host::kPhoto ? look : nullptr;
}

// Either is open: the mouse is its pointer.
bool pointer_out() { return lights_here() != nullptr || look_here() != nullptr; }

bool panel_has_mouse()
{
    return (lights_here() != nullptr && lights_here()->panel_has_mouse()) || (look_here() != nullptr && look_here()->has_mouse());
}

// The mouse given to the panel now open, or back to the camera.
void hand_mouse_over()
{
    State& photo = state();
    const bool out = pointer_out();
    photo.looking = false;
    input::set_relative_mouse(!out);
    input::show_cursor(out ? 1 : 0);
    photo.inputs.look_x = 0.0F;
    photo.inputs.look_y = 0.0F;
}

void set_look(bool on)
{
    render::look_panel::Panel* look = render::look_panel::panel();
    if (look == nullptr || (look_here() != nullptr) == on) {
        return;
    }
    if (on && lights_here() != nullptr) {
        lights_here()->set_on(false, render::lights_mode::Host::kPhoto);
    }
    look->set_on(on, render::look_panel::Host::kPhoto);
    hand_mouse_over();
}

void set_lights(bool on)
{
    render::lights_mode::Mode* lights = render::lights_mode::mode();
    if (lights == nullptr || (lights_here() != nullptr) == on) {
        return;
    }
    if (on && look_here() != nullptr) {
        look_here()->set_on(false, render::look_panel::Host::kPhoto);
    }
    lights->set_on(on, render::lights_mode::Host::kPhoto);
    hand_mouse_over();
}

// The Look panel's LAMPS button: the Lights mode in its place - in photo mode, come on for it if need be.
void take_lamps_request()
{
    render::look_panel::Panel* look = render::look_panel::panel();
    if (look == nullptr || look->host() == render::look_panel::Host::kEditor || !look->take_lamps_request()) {
        return;
    }
    if (!state().on) {
        if (const std::string why = set_on(true); !why.empty()) {
            get_log("photo mode: not now - %s", why.c_str());
            return;
        }
    }
    set_lights(true);
}

// A jump the Lights mode asked for (a light picked in its list): the free camera there, looking at it.
void take_lights_jump()
{
    render::lights_mode::Mode* lights = lights_here();
    std::array<float, 3> eye{};
    std::array<float, 3> target{};
    if (lights == nullptr || !lights->take_jump(&eye, &target)) {
        return;
    }
    State& photo = state();
    constexpr double kDegrees = 180.0 / 3.14159265358979323846;
    const double dx = static_cast<double>(target[0] - eye[0]);
    const double dy = static_cast<double>(target[1] - eye[1]);
    const double dz = static_cast<double>(target[2] - eye[2]);
    camera_path::Pose& pose = photo.flight.pose;
    pose.position.x = eye[0];
    pose.position.y = eye[1];
    pose.position.z = eye[2];
    pose.yaw = static_cast<float>(std::atan2(dx, dz) * kDegrees);
    pose.pitch = std::clamp(static_cast<float>(std::atan2(dy, std::sqrt((dx * dx) + (dz * dz))) * kDegrees),
                            -camera_path::kMostPitch, camera_path::kMostPitch);
    photo.flight.velocity = {};
    photo.placed = true;
}

bool key_held(input::KeyState keys, int key)
{
    return key > 0 && static_cast<std::size_t>(key) < keys.size() && core::at(keys, static_cast<std::size_t>(key)) != 0U;
}

void handle_event(const input::Event& event)
{
    State& photo = state();
    switch (event.type) {
    case input::EventType::kKeyDown:
        if (event.repeat || (look_here() != nullptr && look_here()->has_keyboard())) {
            return; // (a text being typed in the Look panel)
        }
        if (event.key == photo.key) {
            if (!photo.on && !sys::tool_gate::key_allowed("photo mode (F2)")) {
                return; // (never in a career mode)
            }
            const std::string result = set_on(!photo.on);
            if (!result.empty()) {
                get_log("photo mode: not now - %s", result.c_str());
            }
        } else if (photo.on && event.key == SDL_SCANCODE_ESCAPE) {
            set_on(false);
        } else if (photo.on && event.key == SDL_SCANCODE_L && (event.modifiers & SDL_KMOD_CTRL) == 0) {
            set_lights(lights_here() == nullptr);
        } else if (photo.on && render::look_panel::panel() != nullptr && event.key == render::look_panel::panel()->key()) {
            set_look(look_here() == nullptr);
        }
        return;
    case input::EventType::kMouseButtonDown:
    case input::EventType::kMouseButtonUp:
        if (photo.on && event.button == SDL_BUTTON_RIGHT) {
            const bool down = event.type == input::EventType::kMouseButtonDown;
            photo.looking = down && pointer_out() && !panel_has_mouse();
            if (pointer_out()) {
                input::set_relative_mouse(photo.looking); // (the cursor stays where it was while looking)
            }
        }
        return;
    case input::EventType::kMouseMotion:
        if (photo.on && (!pointer_out() || photo.looking)) {
            photo.inputs.look_x += static_cast<float>(event.dx);
            photo.inputs.look_y += static_cast<float>(event.dy);
        }
        return;
    case input::EventType::kMouseWheel:
        if (photo.on && !panel_has_mouse()) {
            photo.inputs.wheel += static_cast<float>(event.wheel_flipped ? -event.wheel : event.wheel);
        }
        return;
    case input::EventType::kPadAxis:
        if (event.pad_axis < free_camera::kPadAxes) {
            core::at(photo.inputs.pad, event.pad_axis) = static_cast<float>(event.pad_value) / kPadMost;
        }
        return;
    case input::EventType::kPadButtonDown:
        if (!photo.on) {
            return;
        }
        if (event.pad_button == SDL_GAMEPAD_BUTTON_EAST || event.pad_button == SDL_GAMEPAD_BUTTON_START) {
            ++photo.exit_buttons;
            set_on(false);
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
            photo.inputs.pad_fast = true;
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
            photo.inputs.pad_slow = true;
        }
        return;
    case input::EventType::kPadButtonUp:
        if (event.pad_button == SDL_GAMEPAD_BUTTON_EAST || event.pad_button == SDL_GAMEPAD_BUTTON_START) {
            photo.exit_buttons = std::max(0, photo.exit_buttons - 1);
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
            photo.inputs.pad_fast = false;
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
            photo.inputs.pad_slow = false;
        }
        return;
    default:
        return;
    }
}

// One step of the free camera (real time).
void step()
{
    State& photo = state();
    const Clock::time_point now = Clock::now();
    const auto dt = static_cast<float>(std::min(kLongestStep, std::chrono::duration<double>(now - photo.last_step).count()));
    photo.last_step = now;
    const bool typing = look_here() != nullptr && look_here()->has_keyboard();
    const free_camera::Steer steer = free_camera::steer_from(&photo.inputs, typing ? input::KeyState{} : input::keys());
    if (photo.placed) {
        free_camera::fly(&photo.flight, steer, dt);
    }
}

std::string fixed(double value) { return text::format("%.1f", value); }

// --- the pause menu's commands ---

// PhotoMode_Item: whether the pause menu makes PHOTO MODE (in a level, not a network game).
bool cfunc_item(script::Struct* /*params*/, script::Context /*context*/)
{
    return frontend::automation::online_refusal().empty() && in_level();
}

// PhotoMode_Start: photo mode on (the pause menu stays under it, hidden, until it is left).
bool cfunc_start(script::Struct* /*params*/, script::Context /*context*/)
{
    const std::string result = set_on(true);
    get_log("photo mode: the pause menu's PHOTO MODE - %s", result.empty() ? "on" : result.c_str());
    return result.empty();
}

class PhotoModeExtension final : public ext::Extension {
public:
    void register_script_commands() override
    {
        static const auto kFunctions = std::to_array<script::NativeCommand>({
            {.name = "PhotoMode_Item", .function = &cfunc_item},
            {.name = "PhotoMode_Start", .function = &cfunc_start},
        });
        script::install_script_functions(kFunctions);
    }
    void prepare_input() override
    {
        std::array<char, kKeySettingSize> setting = {""};
        build_info::fetch_text(build_info::kKeybinds, "PhotoMode", "", setting.data(), setting.size());
        state().key = sys::screenshot::parse_key(setting.data(), SDL_SCANCODE_F2, platform::scancode_from_name,
                                                 platform::scancode_from_sdl2);
        get_log("photo mode key: %s", SDL_GetScancodeName(static_cast<SDL_Scancode>(state().key)));
        input::add_event_handler(handle_event);
    }
    // (the game held: no logic frame, render-only frames - LoopPace)
    bool loop_pace(ext::LoopPace* pace) override
    {
        State& photo = state();
        take_lamps_request();
        if (photo.on && !pointer_out() && photo.pointer) {
            hand_mouse_over(); // (the panel closed by its own button)
        }
        photo.pointer = photo.on && pointer_out();
        if (!photo.on) {
            return false;
        }
        if (!in_level()) {
            set_on(false); // (the level went away under it)
            return false;
        }
        take_lights_jump();
        step();
        veil_skaters();
        pace->hold = true;
        pace->render_only = true;
        return true;
    }
    bool blocks_game_input() override
    {
        State& photo = state();
        if (photo.on) {
            return true;
        }
        if (photo.releasing) {
            const input::KeyState keys = input::keys();
            photo.releasing = key_held(keys, photo.key) || key_held(keys, SDL_SCANCODE_ESCAPE) || photo.exit_buttons > 0;
        }
        return photo.releasing;
    }
    void place_camera(gfx::ViewCam* camera, int viewport) override
    {
        State& photo = state();
        if (!photo.on || viewport != 0 || camera == nullptr) {
            return;
        }
        if (photo.camera == nullptr) {
            photo.camera = camera;
            photo.saved_position = camera->at_point();
            photo.saved_matrix = camera->basis_frame();
        }
        if (!photo.placed) {
            photo.flight.pose = free_camera::pose_of(camera, 0.0F);
            photo.placed = true;
        }
        free_camera::put_on(camera, photo.flight.pose);
    }
    void before_present(bool /*rendering*/) override { put_camera_back(); }
    bool hides_overlays() override { return state().on; }
    bool describe(ext::Description* out) override
    {
        const State& photo = state();
        out->title = "photo mode";
        if (!photo.on) {
            out->fields = {{"on", "no"}};
            return true;
        }
        const camera_path::Pose& pose = photo.flight.pose;
        out->fields = {
            {"on", "yes - the game held, the skater and the HUD hidden"},
            {"position", fixed(pose.position.x) + ", " + fixed(pose.position.y) + ", " + fixed(pose.position.z)},
            {"yaw", fixed(pose.yaw) + " (degrees; 0 looks along +z, 90 along +x)"},
            {"pitch", fixed(pose.pitch) + " (degrees, up positive)"},
            {"speed", fixed(photo.flight.speed) + " units a second"},
        };
        return true;
    }
};

} // namespace

bool is_on() { return state().on; }

std::string set_on(bool on)
{
    State& photo = state();
    if (on == photo.on) {
        return "";
    }
    if (on) {
        std::string why = why_not();
        if (!why.empty()) {
            return why;
        }
        turn_on();
    } else {
        turn_off();
    }
    return "";
}

std::string set_look_panel(bool on)
{
    if (!state().on) {
        return "photo mode is off";
    }
    if (render::look_panel::panel() == nullptr) {
        return "no Look panel";
    }
    set_look(on);
    return "";
}

std::string set_lights_mode(bool on)
{
    if (!state().on) {
        return "photo mode is off";
    }
    if (render::lights_mode::mode() == nullptr) {
        return "no Lights mode";
    }
    set_lights(on);
    return "";
}

std::string console_command(const std::string& args)
{
    std::istringstream in(args);
    std::string action;
    in >> action;
    if (action == "on" || action == "off") {
        const std::string result = set_on(action == "on");
        return result.empty() ? "photo mode " + action : "photo mode: " + result;
    }
    State& photo = state();
    if (action == "at") {
        camera_path::Pose pose = photo.flight.pose;
        if (!(in >> pose.position.x >> pose.position.y >> pose.position.z >> pose.yaw >> pose.pitch)) {
            return "photo at <x> <y> <z> <yaw> <pitch>";
        }
        if (!photo.on) {
            return "photo mode is off";
        }
        pose.pitch = std::clamp(pose.pitch, -camera_path::kMostPitch, camera_path::kMostPitch);
        photo.flight.pose = pose;
        photo.flight.velocity = {};
        photo.placed = true;
        return "the free camera placed";
    }
    if (!photo.on) {
        return "photo mode: off (photo on | off | at <x> <y> <z> <yaw> <pitch>)";
    }
    if (!photo.placed) {
        return "photo mode: on - the free camera starts at the game's camera with the next frame";
    }
    const camera_path::Pose& pose = photo.flight.pose;
    return "photo mode: on - at " + fixed(pose.position.x) + ", " + fixed(pose.position.y) + ", " +
           fixed(pose.position.z) + ", yaw " + fixed(pose.yaw) + ", pitch " + fixed(pose.pitch);
}

ext::Extension& extension()
{
    static PhotoModeExtension photo_mode;
    return photo_mode;
}

} // namespace devtools::photo_mode
