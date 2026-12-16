// NOT ORIGINAL (round MENUCAM) - fly round the main menu's scene and keep the camera there (menu_camera_flight.h).

#include "devtools/menu_camera_flight.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "devtools/automation.h"
#include "devtools/free_camera.h"
#include "devtools/photo_mode.h"
#include "engine/ext/extension.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/view_cam.h"
#include "engine/pad_input/input_event.h"
#include "engine/pad_input/input_source.h"
#include "game/front_end/menu_camera.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"

namespace devtools::menu_camera_flight {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kLongestStep = 0.1;  // a step's time at most (a hitch doesn't throw the camera)
constexpr float kSmoothing = 0.12F;   // seconds: how the moves and the stick's turns glide (photo mode's)
constexpr float kPadMost = 32767.0F;
constexpr std::size_t kKeySettingSize = 64;

struct State {
    free_camera::Flight flight{.pose = {}, .velocity = {}, .speed = free_camera::kStartSpeed, .smoothing = kSmoothing};
    free_camera::Inputs inputs;
    Clock::time_point last_step;
    // the game's camera put elsewhere this frame (null: none), as it was
    gfx::ViewCam* camera = nullptr;
    maths::Mat4 saved_matrix{};
    maths::Vec4 saved_position{};
    float fov = 0.0F; // the menu camera's field of view as drawn when the flight began
    int key = SDL_SCANCODE_INSERT;
    int cursor_before = -1;
    int buttons_held = 0; // a pad's buttons that ended the flight, still down
    bool on = false;
    bool placed = false;    // the flight started from the game's camera
    bool releasing = false; // off, the keys or buttons that ended it still held: the game doesn't read them yet
};

State& state()
{
    static core::NoDestroy<State> value;
    return value.get();
}

// Why the flight can't start now ("": it can).
std::string why_not()
{
    if (!frontend::menu_camera::level_here()) {
        return "not in the main menu's scene";
    }
    if (static_cast<uint8_t>(render::engine_parts().loading_screen_up()) != 0) {
        return "loading";
    }
    if (!frontend::automation::main_menu_up()) {
        return "the main menu isn't up";
    }
    if (!frontend::automation::online_refusal().empty()) {
        return "not in a network game";
    }
    if (ext::game_owner() != nullptr) {
        return "the level editor has the game";
    }
    if (photo_mode::is_on()) {
        return "photo mode is on";
    }
    if (input::events_captured()) {
        return "the console is open"; // (it has every event: the flight would take them from it)
    }
    return "";
}

void handle_event(const input::Event& event);

void put_camera_back()
{
    State& menu = state();
    if (menu.camera != nullptr) {
        menu.camera->set_at_point(menu.saved_position);
        menu.camera->set_basis_frame(menu.saved_matrix);
        menu.camera = nullptr;
    }
}

void turn_on()
{
    State& menu = state();
    menu.on = true;
    menu.placed = false;
    menu.flight.velocity = {};
    menu.flight.yaw_rate = 0.0F;
    menu.flight.pitch_rate = 0.0F;
    menu.flight.speed = free_camera::kStartSpeed;
    menu.inputs = {};
    menu.fov = 0.0F;
    menu.last_step = Clock::now();
    menu.cursor_before = input::show_cursor(-1);
    input::set_relative_mouse(true);
    input::capture_events(handle_event); // (every event the flight's: the menus see none)
    get_log("menu camera: flying - %s saves, Esc cancels", SDL_GetScancodeName(static_cast<SDL_Scancode>(menu.key)));
}

void turn_off()
{
    State& menu = state();
    put_camera_back();
    menu.on = false;
    menu.releasing = true;
    input::capture_events(nullptr);
    input::set_relative_mouse(false);
    if (menu.cursor_before == 0) {
        input::show_cursor(0);
    }
}

bool key_held(input::KeyState keys, int key)
{
    return key > 0 && static_cast<std::size_t>(key) < keys.size() && core::at(keys, static_cast<std::size_t>(key)) != 0U;
}

frontend::menu_camera::Camera camera_of(const camera_path::Pose& pose, float fov)
{
    return {.x = pose.position.x, .y = pose.position.y, .z = pose.position.z, .yaw = pose.yaw, .pitch = pose.pitch, .fov = fov};
}

void handle_event(const input::Event& event)
{
    State& menu = state();
    switch (event.type) {
    case input::EventType::kKeyDown:
        if (event.repeat) {
            return;
        }
        if (event.key == menu.key) {
            const std::string result = menu.on ? finish(true) : start();
            if (!result.empty()) {
                get_log("menu camera: not now - %s", result.c_str());
            }
        } else if (menu.on && event.key == SDL_SCANCODE_ESCAPE) {
            static_cast<void>(finish(false));
        }
        return;
    case input::EventType::kMouseMotion:
        if (menu.on) {
            menu.inputs.look_x += static_cast<float>(event.dx);
            menu.inputs.look_y += static_cast<float>(event.dy);
        }
        return;
    case input::EventType::kMouseWheel:
        if (menu.on) {
            menu.inputs.wheel += static_cast<float>(event.wheel_flipped ? -event.wheel : event.wheel);
        }
        return;
    case input::EventType::kPadAxis:
        if (event.pad_axis < free_camera::kPadAxes) {
            core::at(menu.inputs.pad, event.pad_axis) = static_cast<float>(event.pad_value) / kPadMost;
        }
        return;
    case input::EventType::kPadButtonDown:
        if (!menu.on) {
            return;
        }
        if (event.pad_button == SDL_GAMEPAD_BUTTON_START || event.pad_button == SDL_GAMEPAD_BUTTON_SOUTH) {
            ++menu.buttons_held;
            static_cast<void>(finish(true));
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_EAST) {
            ++menu.buttons_held;
            static_cast<void>(finish(false));
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
            menu.inputs.pad_fast = true;
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
            menu.inputs.pad_slow = true;
        }
        return;
    case input::EventType::kPadButtonUp:
        if (event.pad_button == SDL_GAMEPAD_BUTTON_START || event.pad_button == SDL_GAMEPAD_BUTTON_SOUTH ||
            event.pad_button == SDL_GAMEPAD_BUTTON_EAST) {
            menu.buttons_held = std::max(0, menu.buttons_held - 1);
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
            menu.inputs.pad_fast = false;
        } else if (event.pad_button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
            menu.inputs.pad_slow = false;
        }
        return;
    default:
        return;
    }
}

// One step of the free camera (real time).
void step()
{
    State& menu = state();
    const Clock::time_point now = Clock::now();
    const auto dt = static_cast<float>(std::min(kLongestStep, std::chrono::duration<double>(now - menu.last_step).count()));
    menu.last_step = now;
    const free_camera::Steer steer = free_camera::steer_from(&menu.inputs, input::keys());
    if (menu.placed) {
        free_camera::fly(&menu.flight, steer, dt);
    }
}

std::string pose_text(const camera_path::Pose& pose, float fov)
{
    return frontend::menu_camera::to_text(camera_of(pose, fov));
}

class MenuCameraExtension final : public ext::Extension {
public:
    void prepare_input() override
    {
        std::array<char, kKeySettingSize> setting = {""};
        build_info::fetch_text(build_info::kKeybinds, "MenuCamera", "", setting.data(), setting.size());
        state().key = sys::screenshot::parse_key(setting.data(), SDL_SCANCODE_INSERT, platform::scancode_from_name,
                                                 platform::scancode_from_sdl2);
        get_log("menu camera key: %s", SDL_GetScancodeName(static_cast<SDL_Scancode>(state().key)));
        input::add_event_handler(handle_event);
    }
    void menu_frame(modules::FrontEnd* /*front_end*/, bool /*game_owned*/) override
    {
        State& menu = state();
        if (menu.on && (!frontend::menu_camera::level_here() ||
                        static_cast<uint8_t>(render::engine_parts().loading_screen_up()) != 0)) {
            static_cast<void>(finish(false)); // (the scene went away under it)
        }
    }
    bool blocks_game_input() override
    {
        State& menu = state();
        if (menu.on) {
            return true;
        }
        if (menu.releasing) {
            const input::KeyState keys = input::keys();
            menu.releasing = key_held(keys, menu.key) || key_held(keys, SDL_SCANCODE_ESCAPE) || menu.buttons_held > 0;
        }
        return menu.releasing;
    }
    void place_camera(gfx::ViewCam* camera, int viewport) override
    {
        State& menu = state();
        if (!menu.on || viewport != 0 || camera == nullptr) {
            return;
        }
        if (menu.camera == nullptr) {
            menu.camera = camera;
            menu.saved_position = camera->at_point();
            menu.saved_matrix = camera->basis_frame();
        }
        if (menu.fov <= 0.0F) {
            menu.fov = camera->h_fov();
        }
        if (!menu.placed) {
            menu.flight.pose = free_camera::pose_of(camera, menu.fov);
            menu.placed = true;
            menu.last_step = Clock::now();
        }
        step();
        free_camera::put_on(camera, menu.flight.pose);
    }
    void before_present(bool /*rendering*/) override { put_camera_back(); }
    bool hides_overlays() override { return state().on; }
    bool describe(ext::Description* out) override
    {
        const State& menu = state();
        frontend::menu_camera::Camera saved;
        const bool has = frontend::menu_camera::saved(&saved);
        out->title = "menu camera";
        out->fields = {{"saved", has ? frontend::menu_camera::to_text(saved) : "none - the clip's own"}};
        if (menu.on) {
            out->fields.emplace_back("flying", pose_text(menu.flight.pose, menu.fov));
        }
        return true;
    }
};

} // namespace

bool flying() { return state().on; }

std::string start()
{
    if (state().on) {
        return "";
    }
    std::string why = why_not();
    if (!why.empty()) {
        return why;
    }
    turn_on();
    return "";
}

std::string finish(bool keep)
{
    State& menu = state();
    if (!menu.on) {
        return "not flying";
    }
    const bool placed = menu.placed;
    const frontend::menu_camera::Camera camera = camera_of(menu.flight.pose, menu.fov);
    turn_off();
    if (!keep) {
        get_log("menu camera: cancelled - the camera as it was");
        return "";
    }
    if (!placed) {
        return "the flight hadn't started";
    }
    if (!frontend::menu_camera::save(&camera)) {
        return "the ini couldn't be written";
    }
    ext::show_notice("MENU CAMERA SAVED");
    return "";
}

std::string console_command(const std::string& args)
{
    std::istringstream in(args);
    std::string action;
    in >> action;
    State& menu = state();
    if (action == "on") {
        const std::string result = start();
        return result.empty() ? "menu camera: flying" : "menu camera: " + result;
    }
    if (action == "save" || action == "cancel") {
        const std::string result = finish(action == "save");
        return result.empty() ? "menu camera: " + std::string(action == "save" ? "saved" : "cancelled") : "menu camera: " + result;
    }
    if (action == "clear") {
        if (menu.on) {
            static_cast<void>(finish(false));
        }
        return frontend::menu_camera::save(nullptr) ? "menu camera: cleared - the clip's own" : "menu camera: not cleared";
    }
    if (action == "at") {
        camera_path::Pose pose = menu.flight.pose;
        if (!(in >> pose.position.x >> pose.position.y >> pose.position.z >> pose.yaw >> pose.pitch)) {
            return "menucam at <x> <y> <z> <yaw> <pitch>";
        }
        if (!menu.on) {
            return "menu camera: not flying";
        }
        pose.pitch = std::clamp(pose.pitch, -camera_path::kMostPitch, camera_path::kMostPitch);
        menu.flight.pose = pose;
        menu.flight.velocity = {};
        menu.placed = true;
        return "menu camera: placed";
    }
    frontend::menu_camera::Camera saved;
    const bool has = frontend::menu_camera::saved(&saved);
    std::string text = "menu camera: saved " + (has ? frontend::menu_camera::to_text(saved) : std::string("none (the clip's own)"));
    if (menu.on) {
        text += "; flying at " + (menu.placed ? pose_text(menu.flight.pose, menu.fov) : std::string("(the next frame)"));
    }
    return text;
}

ext::Extension& extension()
{
    static MenuCameraExtension menu_camera;
    return menu_camera;
}

} // namespace devtools::menu_camera_flight
