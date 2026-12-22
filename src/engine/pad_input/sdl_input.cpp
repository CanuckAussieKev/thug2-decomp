// Input on PC: SDL game controllers and the keyboard.
// Contains code from PartyMod (MIT, (c) 2024 PARTYMANX) - see THIRD_PARTY_NOTICES.md

#include "engine/pad_input/sdl_input.h"
#include "engine/pad_input/input_source.h"
#include "engine/pad_input/input_event.h"
#include "platform/keyboard.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

#include <SDL3/SDL.h>
#include <array>

#include "base/core/format.h"
#include "engine/ext/extension.h"
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "engine/pad_input/device.h"
#include "engine/pad_input/game_hooks.h"
#include "engine/pad_input/input_hub.h"
#include "platform/platform_config.h"
#include "platform/debug_log.h"
#include "engine/sys/debug_mode.h"
#include "engine/pad_input/pad_cfuncs.h"
#include "platform/sdl_events.h"
#include "platform/sdl_keys.h"
#include "platform/sdl_window.h"
#include "engine/pad_input/port_controls.h"
#include "engine/ui/ui_probe.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"

namespace sio {

namespace {

constexpr int kRumbleFull = 0x7FFF;            // SDL's rumble strength range
constexpr int kRumbleMilliseconds = 250;
constexpr int kStickUpperHalf = 127;           // a stick (0-255) above this is past the centre
constexpr int kStickMagnitudeMask = 0x7F;
constexpr int kTriggerShift = 7;               // a trigger axis (0-32767) down to 0-255
constexpr int kTriggerHeldThreshold = 0x80;
constexpr int kAxisShift = 8;                  // a stick axis (-32768..32767) down to -128..127
constexpr int kAxisCentre = 128;
constexpr int kStickRest = 0x80;
constexpr int kStickFull = 255;

constexpr int kTypedEnter = 0x19;
constexpr int kSpecialF1 = 0x1F;                // the special keys F1-F4 give outside the on-screen keyboard
constexpr int kSpecialF2 = 0x1C;
constexpr int kSpecialF3 = 0x1D;
constexpr int kSpecialF4 = 0x1E;
constexpr int kEscapeChar = 0x1B;
constexpr int kDirectInputKeyCount = 256;
constexpr size_t kMappingsBytes = 1024;
constexpr int kInGameMenuElement = 0x5999551E; // (text unknown)
constexpr const char* kFeatures = "features";   // (thug2-decomp.ini's section of our additions)

} // namespace

namespace {

// NOT ORIGINAL grouping - whether the on-screen keyboard is up, whether a menu is on screen and whether text entry is
// on. Made on first use, never destroyed (screen_flags()).
struct ScreenFlags {
    bool keyboard_on_screen_{};
    bool in_menu_flag_{};
    bool text_entry_{};
};

ScreenFlags& screen_flags()
{
    static core::NoDestroy<ScreenFlags> state;
    return state.get();
}

} // namespace

bool& keyboard_on_screen_flag() { return screen_flags().keyboard_on_screen_; }
bool& menu_flag() { return screen_flags().in_menu_flag_; }
bool& text_entry_flag() { return screen_flags().text_entry_; }

namespace {

using debug_log::StageMap;

// --- settings -----------------------------------------------------------------------------------------------

struct KeyBinds {
    SDL_Scancode menu;
    SDL_Scancode camera_toggle_;
    SDL_Scancode camera_swivel_lock_;
    SDL_Scancode focus;
    SDL_Scancode caveman;

    SDL_Scancode grind;
    SDL_Scancode grab;
    SDL_Scancode ollie;
    SDL_Scancode kick;

    SDL_Scancode left_spin_;
    SDL_Scancode right_spin_;
    SDL_Scancode nollie;
    SDL_Scancode switch_revert_;

    SDL_Scancode right;
    SDL_Scancode left;
    SDL_Scancode up;
    SDL_Scancode down;
    SDL_Scancode feeble;

    SDL_Scancode camera_right_;
    SDL_Scancode camera_left_;
    SDL_Scancode camera_up_;
    SDL_Scancode camera_down_;

    SDL_Scancode item_right_;
    SDL_Scancode item_left_;
    SDL_Scancode item_up_;
    SDL_Scancode item_down_;
};

// SDL_GamepadButton, plus the two triggers - SDL 2's game controller numbering, which SDL 3's gamepad buttons keep up to
// the touchpad (20); 21 and 22, SDL 3's MISC2 and MISC3, are the triggers here as they were. NOT ORIGINAL: SDL 3's
// buttons past SDL 2's take the numbers after the triggers, 23-27 for MISC2-MISC6 (SDL 3's 21-25; PartyMod's
// partymod-common numbers MISC2-MISC5 the same way).
// (an int: holds the ini's number as read, any value kept as given)
using PadButton = int;
constexpr int kUnbound = -1;
constexpr int kSdl2ButtonCount = 21; // (SDL 2's SDL_CONTROLLER_BUTTON_MAX: a button past it was never down)
constexpr int kFirstExtraButton = 23; // MISC2 (SDL 3's 21)
constexpr int kExtraButtonShift = kFirstExtraButton - kSdl2ButtonCount;
static_assert(SDL_GAMEPAD_BUTTON_MISC2 == kSdl2ButtonCount && SDL_GAMEPAD_BUTTON_MISC6 == SDL_GAMEPAD_BUTTON_COUNT - 1,
              "SDL 3's buttons past SDL 2's are MISC2-MISC6");
constexpr int kButtonA = SDL_GAMEPAD_BUTTON_SOUTH;
constexpr int kButtonB = SDL_GAMEPAD_BUTTON_EAST;
constexpr int kButtonX = SDL_GAMEPAD_BUTTON_WEST;
constexpr int kButtonY = SDL_GAMEPAD_BUTTON_NORTH;
constexpr int kButtonBack = SDL_GAMEPAD_BUTTON_BACK;
constexpr int kButtonStart = SDL_GAMEPAD_BUTTON_START;
constexpr int kButtonLeftStick = SDL_GAMEPAD_BUTTON_LEFT_STICK;
constexpr int kButtonRightStick = SDL_GAMEPAD_BUTTON_RIGHT_STICK;
constexpr int kButtonLeftShoulder = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
constexpr int kButtonRightShoulder = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
constexpr int kDpadUp = SDL_GAMEPAD_BUTTON_DPAD_UP;
constexpr int kDpadDown = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
constexpr int kDpadLeft = SDL_GAMEPAD_BUTTON_DPAD_LEFT;
constexpr int kDpadRight = SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
constexpr int kRightTrigger = 21;
constexpr int kLeftTrigger = 22;

// (an int: holds the ini's number as read, any value kept as given)
using PadStick = int;
constexpr int kStickUnbound = -1;
constexpr int kStickLeft = 0;
constexpr int kStickRight = 1;

struct PadBinds {
    PadButton menu;
    PadButton camera_toggle_;
    PadButton camera_swivel_lock_;
    PadButton focus;
    PadButton caveman;

    PadButton grind;
    PadButton grab;
    PadButton ollie;
    PadButton kick;

    PadButton left_spin_;
    PadButton right_spin_;
    PadButton nollie;
    PadButton switch_revert_;

    PadButton right;
    PadButton left;
    PadButton up;
    PadButton down;

    PadStick movement;
    PadStick camera;
};

struct PlayerSlot {
    SDL_Gamepad* controller;
    uint8_t locked_out_; // after joining: locked out until all of its buttons are up (counts buttons down)
};
constexpr int kMaxPlayers = 2;
// The menu keys (see update_menu_keys).
struct MenuKeys {
    uint8_t affirmative; // A / X
    uint8_t negative;    // B / circle
    uint8_t menu;        // X / square
    uint8_t extra;       // Y / triangle
    uint8_t up;
    uint8_t down;
    uint8_t left;
    uint8_t right;
    uint8_t rotate_left_;  // LB / L1
    uint8_t rotate_right_; // RB / R1
    uint8_t zoom;          // black (R2 too, rerouted to black)
};

// NOT ORIGINAL grouping - the SDL input's settings and bindings, the open controllers and the players' seats, the menu
// keys. Made on first use, never destroyed (sdl_input_state()).
struct SdlInputState {
    InputSettings settings_{};
    KeyBinds keys_{};
    PadBinds pad_{};
    bool using_keyboard_ = true;
    // The open controllers (removed ones shift the rest down).
    std::vector<SDL_Gamepad*> controllers_;
    uint8_t seats_in_use_ = 0;
    std::array<PlayerSlot, kMaxPlayers> players_ = {{{.controller = nullptr, .locked_out_ = 0}, {.controller = nullptr, .locked_out_ = 0}}};
    uint8_t in_menu_ = 0;
    uint8_t editing_park_ = 0;
    MenuKeys menu_keys_{};
    uint8_t was_in_menu_ = 0;
    uint8_t was_keyboard_on_screen_ = 0;

    // NOT ORIGINAL - the device used last (note_pad_used / note_keyboard_mouse_used): [features] cursor_by_device and
    // single_player_any_pad (both on by default), the controller a button was pressed on last (null: none yet, or it
    // was unplugged), whether a controller was used after the keyboard / mouse (the cursor hidden) and whether the
    // keyboard / mouse was used after a controller (its rumble off).
    bool cursor_by_device_ = true;
    bool any_pad_single_player_ = true;
    SDL_Gamepad* active_ = nullptr;
    bool pad_used_last_ = false;
    bool rumble_muted_ = false;
    // The cursor the game and our menus asked for (input::show_cursor; create_sdl_window starts it hidden), and
    // whether it follows the device (not while the level editor is open: its cursor stays as it sets it).
    bool cursor_wanted_ = false;
    bool cursor_follows_device_ = true;
};

SdlInputState& sdl_input_state()
{
    static core::NoDestroy<SdlInputState> state;
    return state.get();
}

// --- the game's state ---------------------------------------------------------------------------------------

// The on-screen keyboard (text entry) is up.
bool get_keyboard_on_screen() { return screen_flags().keyboard_on_screen_; }
uint8_t in_menu_flag() { return static_cast<uint8_t>(screen_flags().in_menu_flag_); }

// --- controllers and players ----------------------------------------------------------------------------------

void attach_controller(SDL_JoystickID id)
{
    debug_log::printf(StageMap::kInfo, "Detected controller \"%s\"\n", SDL_GetGamepadNameForID(id));
    SDL_Gamepad* controller = SDL_OpenGamepad(id);
    SDL_SetGamepadPlayerIndex(controller, -1);
    if (!controller) {
        return;
    }
    sdl_input_state().controllers_.push_back(controller);
}

// --- the device used last (NOT ORIGINAL; approach from PartyMod's partymod-common and partymod-thps3) -----------

// Whether the game is a local two-player game (split screen: the game's InSplitScreenGame) - there the players keep
// their seats; outside one the controller pressed last plays as player 1.
bool split_screen_game()
{
    bool (*const asked)() = game_hooks().split_screen_game;
    return asked != nullptr && asked();
}

bool any_pad_drives_player_one()
{
    return sdl_input_state().any_pad_single_player_ && !split_screen_game();
}

// The port player 1 plays on: the controller the game bound its first skater to (BindControllerToSkater; port 0
// unless the scripts chose another).
int player_one_port()
{
    pad_input::Hub* hub = pad_input::get_input_manager();
    const int port = hub ? hub->get_player_controller(0) : 0;
    return port >= 0 && port < kMaxPlayers ? port : 0;
}

// The controller whose motors `port`'s rumble drives (null: none): its seat's (as SDL 2's player index had it);
// outside a split-screen game, player 1's port's is the active one and the other port's none.
SDL_Gamepad* rumble_controller(int port)
{
    if (port < 0 || port >= kMaxPlayers) {
        return nullptr;
    }
    if (any_pad_drives_player_one()) {
        return port == player_one_port() ? sdl_input_state().active_ : nullptr;
    }
    return core::at(sdl_input_state().players_, port).controller;
}

// Whether the keyboard / mouse being used last keeps `port`'s motors still: the one player's outside split screen,
// port 0's (the keyboard's) in it.
bool rumble_muted(int port)
{
    return sdl_input_state().rumble_muted_ && (port == 0 || any_pad_drives_player_one());
}

void stop_motors(SDL_Gamepad* controller)
{
    if (controller && SDL_GamepadConnected(controller)) {
        SDL_RumbleGamepad(controller, 0, 0, 0);
    }
}

// The cursor shown as asked, unless a controller was used last (and the cursor follows the device).
void apply_cursor()
{
    const SdlInputState& state = sdl_input_state();
    const bool shown =
        state.cursor_wanted_ && !(state.cursor_by_device_ && state.cursor_follows_device_ && state.pad_used_last_);
    if (shown != SDL_CursorVisible()) {
        if (shown) {
            SDL_ShowCursor();
        } else {
            SDL_HideCursor();
        }
    }
}

// A button pressed on `controller`: the cursor hidden and rumble back on (cursor_by_device); it becomes the active
// controller - outside split screen the one playing as player 1 (single_player_any_pad), what the one before it was
// rumbling stopped (PartyMod's GamepadManager::set_active).
void note_pad_used(SDL_Gamepad* controller)
{
    if (!controller) {
        return;
    }
    SdlInputState& state = sdl_input_state();
    if (state.cursor_by_device_) {
        state.pad_used_last_ = true;
        state.rumble_muted_ = false;
        apply_cursor();
    }
    if (controller == state.active_) {
        return;
    }
    SDL_Gamepad* const before = state.active_;
    state.active_ = controller;
    if (any_pad_drives_player_one() && before) {
        stop_motors(before);
        debug_log::printf(StageMap::kInfo, "Controller \"%s\" now plays as player 1\n", SDL_GetGamepadName(controller));
    }
}

// A key, a mouse movement, click or wheel: the cursor shown again where it's wanted, and the motors of the controller
// the keyboard stands in for stopped until a controller button is pressed again (cursor_by_device).
void note_keyboard_mouse_used()
{
    SdlInputState& state = sdl_input_state();
    if (!state.cursor_by_device_) {
        return;
    }
    state.pad_used_last_ = false;
    apply_cursor();
    if (!state.rumble_muted_) {
        state.rumble_muted_ = true;
        stop_motors(rumble_controller(any_pad_drives_player_one() ? player_one_port() : 0));
    }
}

void enroll_player(SDL_Gamepad* controller)
{
    if (sdl_input_state().seats_in_use_ >= 2) {
        debug_log::printf(StageMap::kInfo, "Already two players, not adding\n");
        return;
    }
    int slot = 0;
    while (slot < kMaxPlayers && core::at(sdl_input_state().players_, slot).controller) {
        ++slot;
    }
    if (slot == kMaxPlayers) {
        return;
    }
    SDL_SetGamepadPlayerIndex(controller, slot);
    core::at(sdl_input_state().players_, slot).controller = controller;
    if (sdl_input_state().seats_in_use_ > 0) {
        core::at(sdl_input_state().players_, slot).locked_out_ = 1;
        SDL_RumbleJoystick(SDL_GetGamepadJoystick(controller), kRumbleFull, kRumbleFull, kRumbleMilliseconds);
    }
    ++sdl_input_state().seats_in_use_;
    debug_log::printf(StageMap::kInfo, "Added player %d: %s\n", slot + 1, SDL_GetGamepadName(controller));
}

void prune_players()
{
    for (int i = 0; i < kMaxPlayers; ++i) {
        if (core::at(sdl_input_state().players_, i).controller &&
            !SDL_GamepadConnected(core::at(sdl_input_state().players_, i).controller)) {
            debug_log::printf(StageMap::kInfo, "Pruned player %d\n", i + 1);
            core::at(sdl_input_state().players_, i).controller = nullptr;
            --sdl_input_state().seats_in_use_;
            debug_log::printf(StageMap::kInfo, "Remaining players: %d\n", sdl_input_state().seats_in_use_);
        }
    }
}

void detach_anim_driver(SDL_Gamepad* controller)
{
    debug_log::printf(StageMap::kInfo, "Controller \"%s\" disconnected\n", SDL_GetGamepadName(controller));
    auto found = std::ranges::find(sdl_input_state().controllers_, controller);
    // (PartyMod looked one past the last entry when it wasn't found - past the end of its array when that was full)
    if (found == sdl_input_state().controllers_.end()) {
        debug_log::printf(StageMap::kWarn, "Did not find disconnected controller in list\n");
        return;
    }
    // (the player index read before the close - PartyMod read it from the closed, freed controller)
    const int player = SDL_GetGamepadPlayerIndex(controller);
    if (sdl_input_state().active_ == controller) {
        sdl_input_state().active_ = nullptr;
    }
    SDL_CloseGamepad(controller);
    if (player != -1) {
        debug_log::printf(StageMap::kInfo, "Removed player %d\n", player + 1);
        core::at(sdl_input_state().players_, player).controller = nullptr;
        --sdl_input_state().seats_in_use_;
    }
    prune_players();
    sdl_input_state().controllers_.erase(found);
}

void init_controllers()
{
    debug_log::printf(StageMap::kInfo, "Initializing Controller Input\n");
    sdl_input_state().controllers_.clear();
    int count = 0;
    SDL_JoystickID* gamepads = SDL_GetGamepads(&count);
    if (gamepads) {
        for (const SDL_JoystickID id : std::span<const SDL_JoystickID>(gamepads, static_cast<size_t>(count))) {
            attach_controller(id);
        }
    }
    SDL_free(gamepads);
}

// --- reading a controller -------------------------------------------------------------------------------------

// How far a stick axis (0-255, 128 the centre) is from the centre.
uint8_t stick_deflection(uint8_t value)
{
    if (value > kStickUpperHalf) {
        return value & kStickMagnitudeMask;
    }
    return ~value & kStickMagnitudeMask;
}

// The SDL 3 button an ini number stands for: 0-20 the same, 23-27 MISC2-MISC6; -1 for any other (the triggers, 21 and
// 22, are axes - is_controller_button_held).
int sdl_button(PadButton button)
{
    if (button >= 0 && button < kSdl2ButtonCount) {
        return button;
    }
    if (button >= kFirstExtraButton && button - kExtraButtonShift < SDL_GAMEPAD_BUTTON_COUNT) {
        return button - kExtraButtonShift;
    }
    return -1;
}

// A button (the ini's numbering) down.
bool pad_button_down(SDL_Gamepad* controller, PadButton button)
{
    const int sdl = sdl_button(button);
    return sdl >= 0 && SDL_GetGamepadButton(controller, static_cast<SDL_GamepadButton>(sdl));
}

uint8_t is_controller_button_held(SDL_Gamepad* controller, PadButton button)
{
    if (button == kLeftTrigger) {
        auto pressure =
            static_cast<uint8_t>(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) >> kTriggerShift);
        return static_cast<uint8_t>(pressure > kTriggerHeldThreshold);
    }
    if (button == kRightTrigger) {
        auto pressure =
            static_cast<uint8_t>(SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >> kTriggerShift);
        return static_cast<uint8_t>(pressure > kTriggerHeldThreshold);
    }
    return pad_button_down(controller, button) ? 1 : 0;
}

// Where a stick's axes go.
struct StickOut {
    uint8_t* x{};
    uint8_t* y{};
};

// A stick into (x, y), where it's further from the centre than what's there (the keyboard's).
void read_stick(SDL_Gamepad* controller, PadStick stick, StickOut stick_out)
{
    auto* const x = stick_out.x;
    auto* const y = stick_out.y;
    uint8_t pad_axis_x = 0;
    uint8_t stick_y = 0;
    if (stick == kStickLeft) {
        pad_axis_x =
            static_cast<uint8_t>((SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_LEFTX) >> kAxisShift) + kAxisCentre);
        stick_y = static_cast<uint8_t>((SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_LEFTY) >> kAxisShift) + kAxisCentre);
    } else if (stick == kStickRight) {
        pad_axis_x =
            static_cast<uint8_t>((SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_RIGHTX) >> kAxisShift) + kAxisCentre);
        stick_y = static_cast<uint8_t>((SDL_GetGamepadAxis(controller, SDL_GAMEPAD_AXIS_RIGHTY) >> kAxisShift) + kAxisCentre);
    } else {
        pad_axis_x = kStickRest;
        stick_y = kStickRest;
    }
    if (stick_deflection(pad_axis_x) > stick_deflection(*x)) {
        *x = pad_axis_x;
    }
    if (stick_deflection(stick_y) > stick_deflection(*y)) {
        *y = stick_y;
    }
}

// Whether the park editor is up: the screen element 0x5999551E exists (the screen element manager 0x00701440's
// fetch_part 0x004AAE20 - it returns a smart pointer, released by its destructor).
uint8_t in_park_editor()
{
    const frontend::UiTree* manager = frontend::UiTree::sole();
    if (!manager) {
        return 0;
    }
    frontend::ElementPtr element;
    return frontend::UiTree::fetch_part(&element, kInGameMenuElement, 0)->get_pull() ? 1 : 0;
}

// Not original (PartyMod reads a Caveman binding and never uses it) - the Caveman key / button steps off the board
// and back on, pressing what the game's SwitchControl_Trigger (game\skater\switch_control.qb) waits for in the
// trigger set it reads (Skater::Component::platform_structure): with UsePS2Controls the PS2 one, L1 and R1 together
// (PressTwoAnyOrder, 400 ms); without, the Xbox one, black (the original PC game's Key Pad 1 / spin left key). Not in a
// menu or while editing a park, where those mean something else.
// Original behaviour (PartyMod v1.0.4): the binding is read, nothing presses it.
void press_caveman(std::span<uint8_t> data)
{
    if ((sdl_input_state().in_menu_ != 0U) || (sdl_input_state().editing_park_ != 0U)) {
        return;
    }
    if (sdl_input_state().settings_.ps2_controls_ == 0U) {
        core::at(data, kControlExtraButtons) |= 1 << 0; // black
        return;
    }
    core::at(data, kControlButtonsLow) |= (1 << 2) | (1 << 3); // L1, R1
    core::at(data, kPressureL1) = kFullPressure;
    core::at(data, kPressureR1) = kFullPressure;
}

// A controller's shoulder buttons: PS2 style, the park editor's (the right trigger is L1), or the PC game's.
void read_pad_shoulders(std::span<uint8_t> data, SDL_Gamepad* controller)
{
    if (sdl_input_state().settings_.ps2_controls_ != 0U) {
        if (is_controller_button_held(controller, sdl_input_state().pad_.left_spin_) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.right_spin_) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 3;
            core::at(data, kPressureR1) = kFullPressure;
            if (sdl_input_state().editing_park_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 0; // black, editing a park
            }
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.nollie) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
            if (sdl_input_state().in_menu_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 1; // white, in a menu
            }
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.switch_revert_) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 1;
            core::at(data, kPressureR2) = kFullPressure;
            if (sdl_input_state().in_menu_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 0; // black, in a menu
            } else if (sdl_input_state().editing_park_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 1; // white, editing a park
            }
        }
    } else if ((sdl_input_state().editing_park_ != 0U) && !get_keyboard_on_screen()) {
        // editing a park: the right trigger is L1
        if (is_controller_button_held(controller, sdl_input_state().pad_.switch_revert_) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.nollie) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.left_spin_) != 0U) {
            core::at(data, kControlExtraButtons) |= 1 << 1;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.right_spin_) != 0U) {
            core::at(data, kControlExtraButtons) |= 1 << 0;
        }
    } else {
        if (is_controller_button_held(controller, sdl_input_state().pad_.nollie) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.switch_revert_) != 0U) {
            core::at(data, kControlButtonsLow) |= 1 << 3;
            core::at(data, kPressureR1) = kFullPressure;
            core::at(data, kControlButtonsLow) |= 1 << 1;
            core::at(data, kPressureR2) = kFullPressure;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.left_spin_) != 0U) {
            core::at(data, kControlExtraButtons) |= 1 << 1;
        }
        if (is_controller_button_held(controller, sdl_input_state().pad_.right_spin_) != 0U) {
            core::at(data, kControlExtraButtons) |= 1 << 0;
        }
    }
}

// The control data's bytes: 2 and 3 the button bits (set while down here; inverted at the end - the game's
// format has a bit set while a button is up), 4-7 the sticks, 8-19 the pressures, 20 the Xbox's black (bit 0)
// and white (bit 1).
// (the port's device is usable and connected while the controller is attached: input::PortPoll's `connected`)
void poll_controller(input::PortPoll& poll, SDL_Gamepad* controller)
{
    if (!SDL_GamepadConnected(controller)) {
        return;
    }
    const std::span<uint8_t> data = poll.data;
    poll.connected = true;

    if (is_controller_button_held(controller, sdl_input_state().pad_.menu) != 0U) {
        core::at(data, kControlButtonsHigh) |= 1 << 3;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.camera_toggle_) != 0U) {
        core::at(data, kControlButtonsHigh) |= 1 << 0;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.camera_swivel_lock_) != 0U) {
        core::at(data, kControlButtonsHigh) |= 1 << 2;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.focus) != 0U) {
        core::at(data, kControlButtonsHigh) |= 1 << 1;
    }

    if (is_controller_button_held(controller, sdl_input_state().pad_.grind) != 0U) {
        core::at(data, kControlButtonsLow) |= 1 << 4;
        core::at(data, kPressureTriangle) = kFullPressure;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.grab) != 0U) {
        core::at(data, kControlButtonsLow) |= 1 << kCircleBit;
        core::at(data, kPressureCircle) = kFullPressure;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.ollie) != 0U) {
        core::at(data, kControlButtonsLow) |= 1 << kCrossBit;
        core::at(data, kPressureCross) = kFullPressure;
    }
    if (is_controller_button_held(controller, sdl_input_state().pad_.kick) != 0U) {
        core::at(data, kControlButtonsLow) |= 1 << kSquareBit;
        core::at(data, kPressureSquare) = kFullPressure;
    }

    // the shoulders
    read_pad_shoulders(data, controller);
    if (is_controller_button_held(controller, sdl_input_state().pad_.caveman) != 0U) {
        press_caveman(data);
    }

    // the d-pad (plain buttons: not the triggers)
    if (pad_button_down(controller, sdl_input_state().pad_.up)) {
        core::at(data, kControlButtonsHigh) |= 1 << 4;
        core::at(data, kPressureUp) = kFullPressure;
    }
    if (pad_button_down(controller, sdl_input_state().pad_.right)) {
        core::at(data, kControlButtonsHigh) |= 1 << kRightBit;
        core::at(data, kPressureRight) = kFullPressure;
    }
    if (pad_button_down(controller, sdl_input_state().pad_.down)) {
        core::at(data, kControlButtonsHigh) |= 1 << kDownBit;
        core::at(data, kPressureDown) = kFullPressure;
    }
    if (pad_button_down(controller, sdl_input_state().pad_.left)) {
        core::at(data, kControlButtonsHigh) |= 1 << kLeftBit;
        core::at(data, kPressureLeft) = kFullPressure;
    }

    read_stick(controller, sdl_input_state().pad_.camera, {.x = &core::at(data, kControlRightStickX), .y = &core::at(data, kControlRightStickY)});
    read_stick(controller, sdl_input_state().pad_.movement, {.x = &core::at(data, kControlLeftStickX), .y = &core::at(data, kControlLeftStickY)});
}

// --- the keyboard -----------------------------------------------------------------------------------------------

// The menu keys are fixed (Enter, Escape, E, R, the arrows, 1, 2, -); in a menu they stand for the buttons, and
// outside one their bindings work as keys. A menu key still down when the menu (or the on-screen keyboard) comes
// or goes is locked out until it's released, unless it's also bound to the same thing.
constexpr uint8_t kLockedOut = 2;

// The menu or the on-screen keyboard came or went: a menu key still down is locked out until it's released, unless
// it's also bound to the same thing.
void lock_out_menu_keys(uint8_t keyboard_on_screen)
{
    if (sdl_input_state().keys_.ollie != SDL_SCANCODE_RETURN && sdl_input_state().menu_keys_.affirmative == 1) {
        sdl_input_state().menu_keys_.affirmative = kLockedOut;
    }
    if (sdl_input_state().keys_.grab != SDL_SCANCODE_ESCAPE && sdl_input_state().menu_keys_.negative == 1) {
        sdl_input_state().menu_keys_.negative = kLockedOut;
    }
    if (sdl_input_state().keys_.kick != SDL_SCANCODE_E && sdl_input_state().menu_keys_.menu == 1) {
        sdl_input_state().menu_keys_.menu = kLockedOut;
    }
    if (sdl_input_state().keys_.grind != SDL_SCANCODE_R && sdl_input_state().menu_keys_.extra == 1) {
        sdl_input_state().menu_keys_.extra = kLockedOut;
    }
    if (sdl_input_state().keys_.up != SDL_SCANCODE_UP && sdl_input_state().menu_keys_.up == 1) {
        sdl_input_state().menu_keys_.up = kLockedOut;
    }
    if (sdl_input_state().keys_.down != SDL_SCANCODE_DOWN && sdl_input_state().menu_keys_.down == 1) {
        sdl_input_state().menu_keys_.down = kLockedOut;
    }
    if (sdl_input_state().keys_.left != SDL_SCANCODE_LEFT && sdl_input_state().menu_keys_.left == 1) {
        sdl_input_state().menu_keys_.left = kLockedOut;
    }
    if (sdl_input_state().keys_.right != SDL_SCANCODE_RIGHT && sdl_input_state().menu_keys_.right == 1) {
        sdl_input_state().menu_keys_.right = kLockedOut;
    }
    if (sdl_input_state().settings_.ps2_controls_ != 0U) {
        if (sdl_input_state().keys_.left_spin_ != SDL_SCANCODE_1 && sdl_input_state().menu_keys_.rotate_left_ == 1) {
            sdl_input_state().menu_keys_.rotate_left_ = kLockedOut;
        }
        if (sdl_input_state().keys_.right_spin_ != SDL_SCANCODE_2 && sdl_input_state().menu_keys_.rotate_right_ == 1) {
            sdl_input_state().menu_keys_.rotate_right_ = kLockedOut;
        }
        if (sdl_input_state().keys_.switch_revert_ != SDL_SCANCODE_MINUS && sdl_input_state().menu_keys_.zoom == 1) {
            sdl_input_state().menu_keys_.zoom = kLockedOut;
        }
    } else {
        if (sdl_input_state().keys_.nollie != SDL_SCANCODE_1 && sdl_input_state().menu_keys_.rotate_left_ == 1) {
            sdl_input_state().menu_keys_.rotate_left_ = kLockedOut;
        }
        if (sdl_input_state().keys_.switch_revert_ != SDL_SCANCODE_2 &&
            sdl_input_state().menu_keys_.rotate_right_ == 1) {
            sdl_input_state().menu_keys_.rotate_right_ = kLockedOut;
        }
        if (sdl_input_state().keys_.right_spin_ != SDL_SCANCODE_MINUS && sdl_input_state().menu_keys_.zoom == 1) {
            sdl_input_state().menu_keys_.zoom = kLockedOut;
        }
    }
    sdl_input_state().was_in_menu_ = sdl_input_state().in_menu_;
    sdl_input_state().was_keyboard_on_screen_ = keyboard_on_screen;
}

void update_menu_keys(platform::KeyState keys)
{
    const auto keyboard_on_screen = static_cast<uint8_t>(screen_flags().keyboard_on_screen_);
    if (sdl_input_state().in_menu_ != sdl_input_state().was_in_menu_ ||
        keyboard_on_screen != sdl_input_state().was_keyboard_on_screen_) {
        lock_out_menu_keys(keyboard_on_screen);
    }

    // a key's state, except while it's locked out and still down
    auto update = [keys](uint8_t& state, SDL_Scancode key) {
        if (!(state == kLockedOut && core::at(keys, key))) {
            state = core::at(keys, key);
        }
    };
    update(sdl_input_state().menu_keys_.affirmative, SDL_SCANCODE_RETURN);
    update(sdl_input_state().menu_keys_.negative, SDL_SCANCODE_ESCAPE);
    update(sdl_input_state().menu_keys_.menu, SDL_SCANCODE_E);
    update(sdl_input_state().menu_keys_.extra, SDL_SCANCODE_R);
    update(sdl_input_state().menu_keys_.up, SDL_SCANCODE_UP);
    update(sdl_input_state().menu_keys_.down, SDL_SCANCODE_DOWN);
    update(sdl_input_state().menu_keys_.left, SDL_SCANCODE_LEFT);
    update(sdl_input_state().menu_keys_.right, SDL_SCANCODE_RIGHT);
    update(sdl_input_state().menu_keys_.rotate_left_, SDL_SCANCODE_1);
    update(sdl_input_state().menu_keys_.rotate_right_, SDL_SCANCODE_2);
    update(sdl_input_state().menu_keys_.zoom, SDL_SCANCODE_MINUS);
}

// A bound key (its scan code's low byte, as the bindings are passed): a menu key doesn't count as a binding in a
// menu or while locked out.
uint8_t get_key_down(platform::KeyState keys, uint8_t key)
{
    auto menu_key = [keys, key](uint8_t state) -> uint8_t { return state != kLockedOut && (!sdl_input_state().in_menu_ && core::at(keys, key)); };
    switch (key) {
    case SDL_SCANCODE_RETURN:
        return menu_key(sdl_input_state().menu_keys_.affirmative);
    case SDL_SCANCODE_ESCAPE:
        return menu_key(sdl_input_state().menu_keys_.negative);
    case SDL_SCANCODE_E:
        return menu_key(sdl_input_state().menu_keys_.menu);
    case SDL_SCANCODE_R:
        return menu_key(sdl_input_state().menu_keys_.extra);
    case SDL_SCANCODE_UP:
        return menu_key(sdl_input_state().menu_keys_.up);
    case SDL_SCANCODE_DOWN:
        return menu_key(sdl_input_state().menu_keys_.down);
    case SDL_SCANCODE_LEFT:
        return menu_key(sdl_input_state().menu_keys_.left);
    case SDL_SCANCODE_RIGHT:
        return menu_key(sdl_input_state().menu_keys_.right);
    case SDL_SCANCODE_1:
        return menu_key(sdl_input_state().menu_keys_.rotate_left_);
    case SDL_SCANCODE_2:
        return menu_key(sdl_input_state().menu_keys_.rotate_right_);
    case SDL_SCANCODE_MINUS:
        return menu_key(sdl_input_state().menu_keys_.zoom);
    default:
        return core::at(keys, key);
    }
}

// The keyboard's shoulder keys: PS2 style, the park editor's (the right trigger is L1), or the PC game's.
void read_key_shoulders(std::span<uint8_t> data, platform::KeyState keys)
{
    // (a binding's scan code is passed as its low byte)
    auto down = [keys](SDL_Scancode key) { return get_key_down(keys, static_cast<uint8_t>(key)) != 0; };
    auto menu_down = [](uint8_t state) { return sdl_input_state().in_menu_ && state == 1; };
    if (sdl_input_state().settings_.ps2_controls_ != 0U) {
        if (down(sdl_input_state().keys_.left_spin_) || menu_down(sdl_input_state().menu_keys_.rotate_left_)) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
        }
        if (down(sdl_input_state().keys_.right_spin_) || menu_down(sdl_input_state().menu_keys_.rotate_right_)) {
            core::at(data, kControlButtonsLow) |= 1 << 3;
            core::at(data, kPressureR1) = kFullPressure;
            if (sdl_input_state().editing_park_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 0; // black, editing a park
            }
        }
        if (down(sdl_input_state().keys_.nollie)) {
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
            if (sdl_input_state().in_menu_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 1; // white, in a menu
            }
        }
        if (down(sdl_input_state().keys_.switch_revert_) || menu_down(sdl_input_state().menu_keys_.zoom)) {
            core::at(data, kControlButtonsLow) |= 1 << 1;
            core::at(data, kPressureR2) = kFullPressure;
            if (sdl_input_state().in_menu_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 0; // black, in a menu
            } else if (sdl_input_state().editing_park_ != 0U) {
                core::at(data, kControlExtraButtons) |= 1 << 1; // white, editing a park
            }
        }
    } else if ((sdl_input_state().editing_park_ != 0U) && !get_keyboard_on_screen()) {
        // editing a park: the right trigger is L1
        if (down(sdl_input_state().keys_.switch_revert_)) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
        }
        if (down(sdl_input_state().keys_.nollie)) {
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
        }
        if (down(sdl_input_state().keys_.left_spin_)) {
            core::at(data, kControlExtraButtons) |= 1 << 1;
        }
        if (down(sdl_input_state().keys_.right_spin_)) {
            core::at(data, kControlExtraButtons) |= 1 << 0;
        }
    } else {
        if (down(sdl_input_state().keys_.nollie) || menu_down(sdl_input_state().menu_keys_.rotate_left_)) {
            core::at(data, kControlButtonsLow) |= 1 << 2;
            core::at(data, kPressureL1) = kFullPressure;
            core::at(data, kControlButtonsLow) |= 1 << 0;
            core::at(data, kPressureL2) = kFullPressure;
        }
        if (down(sdl_input_state().keys_.switch_revert_) || menu_down(sdl_input_state().menu_keys_.rotate_right_)) {
            core::at(data, kControlButtonsLow) |= 1 << 3;
            core::at(data, kPressureR1) = kFullPressure;
            core::at(data, kControlButtonsLow) |= 1 << 1;
            core::at(data, kPressureR2) = kFullPressure;
        }
        // Not PartyMod's - without UsePS2Controls, the spin keys the original PC game's way round (its keyboard,
        // 0x005F5BC0: the key table's spin left -> the Xbox pad's black, spin right -> white). The game reads the Xbox
        // triggers then (Component::platform_structure), where black steps off the board (SwitchControl_Trigger's
        // Xbox_Trigger): spin left alone does it, as in the original game.
        // Original behaviour (PartyMod v1.0.4): the other way round - spin left white, spin right black:
        //     if (down(sdl_input_state().keys_.left_spin_)) core::at(data, kControlExtraButtons) |= 1 << 1;
        //     if (down(sdl_input_state().keys_.right_spin_) || menu_down(sdl_input_state().menu_keys_.zoom)) core::at(data, kControlExtraButtons) |= 1 << 0;
        if (down(sdl_input_state().keys_.left_spin_)) {
            core::at(data, kControlExtraButtons) |= 1 << 0; // black
        }
        if (down(sdl_input_state().keys_.right_spin_)) {
            core::at(data, kControlExtraButtons) |= 1 << 1; // white
        }
        if (menu_down(sdl_input_state().menu_keys_.zoom)) {
            core::at(data, kControlExtraButtons) |= 1 << 0;
        }
    }
}

// The keyboard's sticks: opposite keys together cancel out.
void read_key_sticks(std::span<uint8_t> data, platform::KeyState keys)
{
    // (a binding's scan code is passed as its low byte)
    auto down = [keys](SDL_Scancode key) { return get_key_down(keys, static_cast<uint8_t>(key)) != 0; };
    // the sticks: opposite keys together cancel out
    if (down(sdl_input_state().keys_.camera_left_) && !down(sdl_input_state().keys_.camera_right_)) {
        core::at(data, kControlRightStickX) = 0;
    }
    if (down(sdl_input_state().keys_.camera_right_) && !down(sdl_input_state().keys_.camera_left_)) {
        core::at(data, kControlRightStickX) = kStickFull;
    }
    if (down(sdl_input_state().keys_.camera_up_) && !down(sdl_input_state().keys_.camera_down_)) {
        core::at(data, kControlRightStickY) = 0;
    }
    if (down(sdl_input_state().keys_.camera_down_) && !down(sdl_input_state().keys_.camera_up_)) {
        core::at(data, kControlRightStickY) = kStickFull;
    }
    // Not original - THAW's half-stick key (PartyMod's THAW build: Feeble, 64 / 192 instead of 0 / 255) while THAW's
    // BMX is ridden (game/rider/thaw_bmx.h half_stick_key, through engine/pad_input/game_hooks.h): its grind pick reads
    // how far the stick is pushed.
    // Original behaviour: the Feeble binding is read but unused - the movement keys always give 0 / 255.
    const bool half = down(sdl_input_state().keys_.feeble) && game_hooks().half_stick_key();
    const uint8_t low = half ? 64 : 0;
    const uint8_t high = half ? 192 : 255;
    if (down(sdl_input_state().keys_.left) && !down(sdl_input_state().keys_.right)) {
        core::at(data, kControlLeftStickX) = low;
    }
    if (down(sdl_input_state().keys_.right) && !down(sdl_input_state().keys_.left)) {
        core::at(data, kControlLeftStickX) = high;
    }
    if (down(sdl_input_state().keys_.up) && !down(sdl_input_state().keys_.down)) {
        core::at(data, kControlLeftStickY) = low;
    }
    if (down(sdl_input_state().keys_.down) && !down(sdl_input_state().keys_.up)) {
        core::at(data, kControlLeftStickY) = high;
    }
}

// Not original - a window other than the game's: one of the UI's own (a level editor panel dragged out of the game's
// window - engine/ui/ui_viewports.h). Its keys and mouse are the UI's, never the game's.
bool in_other_window(SDL_Window* window) { return window != nullptr && window != sys::sdl_window(); }

// The keyboard as the game reads it: SDL's state, or - while a window of the UI's own has the keyboard - no key down.
platform::KeyState game_keys()
{
    const platform::KeyState keys = platform::keyboard_keys();
    if (!in_other_window(SDL_GetKeyboardFocus())) {
        return keys;
    }
    static const std::array<uint8_t, SDL_SCANCODE_COUNT> kNone{};
    return {kNone.data(), std::min(keys.size(), kNone.size())};
}

// (port 0's: its device was set usable and connected by the poll, sio::poll_sources)
void poll_keyboard(std::span<uint8_t> data)
{

    const platform::KeyState keys = game_keys();
    update_menu_keys(keys);
    if (get_keyboard_on_screen()) {
        return;
    }
    // (a binding's scan code is passed as its low byte)
    auto down = [keys](SDL_Scancode key) { return get_key_down(keys, static_cast<uint8_t>(key)) != 0; };
    auto menu_down = [](uint8_t state) { return sdl_input_state().in_menu_ && state == 1; };

    // Not original - an extension that owns the game (engine/ext/extension.h; the level editor flies on
    // W/A/S/D/Q/E/Shift/Ctrl/Space): while it does, the keyboard gives the game only the Pause key (Start: leaves the
    // editor), once it has been up since the editor started; nothing else.
    // Original behaviour: every binding is read.
    if (ext::Extension* owner = ext::game_owner()) {
        if (owner->pass_pause_key(core::at(keys, sdl_input_state().keys_.menu) != 0)) {
            core::at(data, kControlButtonsHigh) |= 1 << 3;
        }
        return;
    }

    // (not original: an extension may keep the Pause key for itself - ext::takes_pause_key)
    if (down(sdl_input_state().keys_.menu) && !ext::takes_pause_key(sdl_input_state().keys_.menu)) {
        core::at(data, kControlButtonsHigh) |= 1 << 3;
    }
    if (down(sdl_input_state().keys_.camera_toggle_)) {
        core::at(data, kControlButtonsHigh) |= 1 << 0;
    }
    if (down(sdl_input_state().keys_.focus)) {
        core::at(data, kControlButtonsHigh) |= 1 << 1;
    }
    if (down(sdl_input_state().keys_.camera_swivel_lock_)) {
        core::at(data, kControlButtonsHigh) |= 1 << 2;
    }

    if (down(sdl_input_state().keys_.grind) || menu_down(sdl_input_state().menu_keys_.extra)) {
        core::at(data, kControlButtonsLow) |= 1 << 4;
        core::at(data, kPressureTriangle) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.grab) || menu_down(sdl_input_state().menu_keys_.negative)) {
        core::at(data, kControlButtonsLow) |= 1 << kCircleBit;
        core::at(data, kPressureCircle) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.ollie) || menu_down(sdl_input_state().menu_keys_.affirmative)) {
        core::at(data, kControlButtonsLow) |= 1 << kCrossBit;
        core::at(data, kPressureCross) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.kick) || menu_down(sdl_input_state().menu_keys_.menu)) {
        core::at(data, kControlButtonsLow) |= 1 << kSquareBit;
        core::at(data, kPressureSquare) = kFullPressure;
    }

    // the shoulders
    read_key_shoulders(data, keys);
    if (down(sdl_input_state().keys_.caveman)) {
        press_caveman(data);
    }

    // the d-pad: the item keys
    if (down(sdl_input_state().keys_.item_up_) || menu_down(sdl_input_state().menu_keys_.up)) {
        core::at(data, kControlButtonsHigh) |= 1 << 4;
        core::at(data, kPressureUp) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.item_right_) || menu_down(sdl_input_state().menu_keys_.right)) {
        core::at(data, kControlButtonsHigh) |= 1 << kRightBit;
        core::at(data, kPressureRight) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.item_down_) || menu_down(sdl_input_state().menu_keys_.down)) {
        core::at(data, kControlButtonsHigh) |= 1 << kDownBit;
        core::at(data, kPressureDown) = kFullPressure;
    }
    if (down(sdl_input_state().keys_.item_left_) || menu_down(sdl_input_state().menu_keys_.left)) {
        core::at(data, kControlButtonsHigh) |= 1 << kLeftBit;
        core::at(data, kPressureLeft) = kFullPressure;
    }

    read_key_sticks(data, keys);
}

// --- typed keys -----------------------------------------------------------------------------------------------

// A key press: with the on-screen keyboard up, Enter / Backspace / Escape / keypad Enter as typed characters;
// otherwise Enter and F1-F4 as the game's special keys (0x19, 0x1F, 0x1C-0x1E: the chat's F1...).
void key_pressed(SDL_Keycode key)
{
    if (!get_keyboard_on_screen()) {
        if (key == SDLK_RETURN) {
            key_input({.key = kTypedEnter, .flags = 0});
        } else if (key == SDLK_F1) {
            key_input({.key = kSpecialF1, .flags = 0});
        } else if (key == SDLK_F2) {
            key_input({.key = kSpecialF2, .flags = 0});
        } else if (key == SDLK_F3) {
            key_input({.key = kSpecialF3, .flags = 0});
        } else if (key == SDLK_F4) {
            key_input({.key = kSpecialF4, .flags = 0});
        }
        return;
    }
    int typed = 0;
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
        typed = '\r';
    } else if (key == SDLK_BACKSPACE) {
        typed = '\b';
    } else if (key == SDLK_ESCAPE) {
        typed = kEscapeChar;
    } else {
        typed = -1;
    }
    if (typed != -1) {
        key_input({.key = typed, .flags = 0});
    }
}

// Typed text, one character at a time, while the on-screen keyboard is up.
void text_typed(const char* text)
{
    if (!get_keyboard_on_screen()) {
        return;
    }
    if (std::strlen(text) == 1) {
        key_input({.key = *text, .flags = 0});
    } else {
        debug_log::printf(StageMap::kDebug, "Input text '%s' > 1 byte!!\n", text);
    }
}

void handle_own_event(SDL_Event* event)
{
    switch (event->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (SDL_IsGamepad(event->gdevice.which)) {
            attach_controller(event->gdevice.which);
        } else {
            debug_log::printf(StageMap::kInfo, "Not a game controller: %s\n",
                              SDL_GetJoystickNameForID(event->gdevice.which));
        }
        return;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (SDL_Gamepad* controller = SDL_GetGamepadFromID(event->gdevice.which)) {
            detach_anim_driver(controller);
        }
        return;
    case SDL_EVENT_JOYSTICK_ADDED:
        debug_log::printf(StageMap::kInfo, "Joystick added: %s\n", SDL_GetJoystickNameForID(event->jdevice.which));
        return;
    case SDL_EVENT_KEY_DOWN:
        sdl_input_state().using_keyboard_ = true;
        note_keyboard_mouse_used();
        // (not original: Enter / F1-F4 aren't the game's special keys while an extension has the keyboard -
        // engine/ext/extension.h; the new front end - or when typed in a window of the UI's own)
        if (!ext::game_input_blocked() && !in_other_window(SDL_GetWindowFromEvent(event))) {
            key_pressed(event->key.key);
        }
        return;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        SDL_Gamepad* controller = SDL_GetGamepadFromID(event->gbutton.which);
        const int player = SDL_GetGamepadPlayerIndex(controller);
        if (player == -1) {
            enroll_player(controller);
        } else if (core::at(sdl_input_state().players_, player).locked_out_ != 0U) {
            ++core::at(sdl_input_state().players_, player).locked_out_;
        }
        sdl_input_state().using_keyboard_ = false;
        note_pad_used(controller);
        return;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        SDL_Gamepad* controller = SDL_GetGamepadFromID(event->gbutton.which);
        const int player = SDL_GetGamepadPlayerIndex(controller);
        if (player != -1 && (core::at(sdl_input_state().players_, player).locked_out_ != 0U)) {
            --core::at(sdl_input_state().players_, player).locked_out_;
        }
        return;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        sdl_input_state().using_keyboard_ = false;
        // (a trigger pulled past where it counts as held is a press)
        if ((event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || event->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) &&
            (event->gaxis.value >> kTriggerShift) > kTriggerHeldThreshold) {
            note_pad_used(SDL_GetGamepadFromID(event->gaxis.which));
        }
        return;
    case SDL_EVENT_MOUSE_MOTION:
        // (a real movement: not one SDL reports with no distance)
        if (event->motion.xrel != 0.0F || event->motion.yrel != 0.0F) {
            note_keyboard_mouse_used();
        }
        return;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        note_keyboard_mouse_used();
        return;
    case SDL_EVENT_TEXT_INPUT:
        text_typed(event->text.text);
        return;
    default:
        return;
    }
}

// The event as the handlers we added see it (engine/pad_input/input_event.h), SDL's own with it.
input::Event event_for_handlers(const SDL_Event& event)
{
    input::Event out;
    out.native = &event;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        out.type = event.type == SDL_EVENT_KEY_DOWN ? input::EventType::kKeyDown : input::EventType::kKeyUp;
        out.key = static_cast<int>(event.key.scancode);
        out.repeat = event.key.repeat;
        out.modifiers = event.key.mod;
        break;
    case SDL_EVENT_TEXT_INPUT:
        out.type = input::EventType::kTextInput;
        break;
    case SDL_EVENT_TEXT_EDITING:
        out.type = input::EventType::kTextEditing;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        out.type = input::EventType::kMouseMotion;
        // (SDL 3's positions and movements are floats: whole pixels here, as SDL 2 gave them)
        out.x = static_cast<int>(event.motion.x);
        out.y = static_cast<int>(event.motion.y);
        out.dx = static_cast<int>(event.motion.xrel);
        out.dy = static_cast<int>(event.motion.yrel);
        out.window = event.motion.windowID;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        out.type = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? input::EventType::kMouseButtonDown : input::EventType::kMouseButtonUp;
        out.x = static_cast<int>(event.button.x);
        out.y = static_cast<int>(event.button.y);
        out.button = event.button.button;
        out.window = event.button.windowID;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        out.type = input::EventType::kMouseWheel;
        out.wheel = event.wheel.integer_y; // (whole notches, as SDL 2's y)
        out.wheel_flipped = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED;
        out.window = event.wheel.windowID;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        out.type = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? input::EventType::kPadButtonDown : input::EventType::kPadButtonUp;
        out.pad_button = event.gbutton.button;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        out.type = input::EventType::kPadAxis;
        out.pad_axis = event.gaxis.axis;
        out.pad_value = event.gaxis.value;
        break;
    default:
        break;
    }
    // (not original: a window of the UI's own - a level editor panel dragged out of the game's window)
    out.other_window = in_other_window(SDL_GetWindowFromEvent(&event));
    return out;
}

// SDL's event: the game's input's own handling (controllers joining and leaving, typed keys), then every handler we
// added (input::add_event_handler: they stood after this one in the window's handlers, in this order).
void handle_input_event(SDL_Event* event)
{
    handle_own_event(event);
    input::deliver(event_for_handlers(*event));
}

static_assert(input::ControllerState::kAxes == SDL_GAMEPAD_AXIS_COUNT && SDL_GAMEPAD_BUTTON_COUNT <= std::numeric_limits<uint32_t>::digits,
              "input::ControllerState holds SDL's axes and buttons");
static_assert(input::kMouseLeftMask == SDL_BUTTON_LMASK && input::kMouseMiddleMask == SDL_BUTTON_MMASK &&
                  input::kMouseRightMask == SDL_BUTTON_RMASK,
              "input::MouseState's buttons are SDL's");
static_assert(input::kMouseLeft == SDL_BUTTON_LEFT && input::kMouseMiddle == SDL_BUTTON_MIDDLE &&
                  input::kMouseRight == SDL_BUTTON_RIGHT,
              "input::Event's mouse buttons are SDL's");
static_assert(input::kModifierShift == SDL_KMOD_SHIFT && input::kModifierCtrl == SDL_KMOD_CTRL && input::kModifierAlt == SDL_KMOD_ALT,
              "input::Event's modifiers are SDL's");

// --- the game's key bindings ------------------------------------------------------------------------------------

// SDL scan codes -> DirectInput key codes (-1: none).
const std::array<uint32_t, 256> kDirectInputKeys = {{
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x1E,       0x30,       0x2E,       0x20,       // 0..7
    0x12,       0x21,       0x22,       0x23,       0x17,       0x24,       0x25,       0x26,       // 8..15
    0x32,       0x31,       0x18,       0x19,       0x10,       0x13,       0x1F,       0x14,       // 16..23
    0x16,       0x2F,       0x11,       0x2D,       0x15,       0x2C,       0x02,       0x03,       // 24..31
    0x04,       0x05,       0x06,       0x07,       0x08,       0x09,       0x0A,       0x0B,       // 32..39
    0x1C,       0x01,       0x0E,       0x0F,       0x39,       0x0C,       0x0D,       0x1A,       // 40..47
    0x1B,       0x2B,       0x2B,       0x27,       0x28,       0x29,       0x33,       0x34,       // 48..55
    0x35,       0x3A,       0x3B,       0x3C,       0x3D,       0x3E,       0x3F,       0x40,       // 56..63
    0x41,       0x42,       0x43,       0x44,       0x57,       0x58,       0xFFFFFFFF, 0x46,       // 64..71
    0xC5,       0xD2,       0xC7,       0xC9,       0xD3,       0xCF,       0xD1,       0xCD,       // 72..79
    0xCB,       0xD0,       0xC8,       0x45,       0xB5,       0x37,       0x4A,       0x4E,       // 80..87
    0x9C,       0x4F,       0x50,       0x51,       0x4B,       0x4C,       0x4D,       0x47,       // 88..95
    0x48,       0x49,       0x52,       0x53,       0x2B,       0xDD,       0xDE,       0x8D,       // 96..103
    0x64,       0x65,       0x66,       0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 104..111
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 112..119
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 120..127
    0xB0,       0xAE,       0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xB3,       0xFFFFFFFF, 0xFFFFFFFF, // 128..135
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 136..143
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 144..151
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 152..159
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 160..167
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 168..175
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 176..183
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 184..191
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 192..199
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 200..207
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 208..215
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 216..223
    0x1D,       0x2A,       0x38,       0xDB,       0x9D,       0x36,       0xB8,       0xDC,       // 224..231
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 232..239
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 240..247
    0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, // 248..255
}};

int32_t direct_input_key(SDL_Scancode scan_code)
{
    if (static_cast<int>(scan_code) < kDirectInputKeyCount) {
        return static_cast<int32_t>(core::at(kDirectInputKeys, scan_code));
    }
    return -1;
}

// The bindings in the game's table (0x007D6770, port 0's actions), for the menus' key hints.
void write_game_key_bindings()
{
    std::array<int32_t, os_layer::kBindings>& binds = os_layer::get_controls().front().keys;
    core::at(binds, os_layer::kBindUp) = direct_input_key(sdl_input_state().keys_.up);
    core::at(binds, os_layer::kBindDown) = direct_input_key(sdl_input_state().keys_.down);
    core::at(binds, os_layer::kBindLeft) = direct_input_key(sdl_input_state().keys_.left);
    core::at(binds, os_layer::kBindRight) = direct_input_key(sdl_input_state().keys_.right);

    core::at(binds, os_layer::kBindCameraUp) = direct_input_key(sdl_input_state().keys_.camera_up_);
    core::at(binds, os_layer::kBindCameraDown) = direct_input_key(sdl_input_state().keys_.camera_down_);
    core::at(binds, os_layer::kBindCameraLeft) = direct_input_key(sdl_input_state().keys_.camera_left_);
    core::at(binds, os_layer::kBindCameraRight) = direct_input_key(sdl_input_state().keys_.camera_right_);

    core::at(binds, os_layer::kBindOllie) = direct_input_key(sdl_input_state().keys_.ollie);
    core::at(binds, os_layer::kBindGrab) = direct_input_key(sdl_input_state().keys_.grab);
    core::at(binds, os_layer::kBindKick) = direct_input_key(sdl_input_state().keys_.kick);
    core::at(binds, os_layer::kBindGrind) = direct_input_key(sdl_input_state().keys_.grind);

    core::at(binds, os_layer::kBindCameraToggle) = direct_input_key(sdl_input_state().keys_.camera_toggle_);
    core::at(binds, os_layer::kBindLeftSpin) = direct_input_key(sdl_input_state().keys_.left_spin_);
    core::at(binds, os_layer::kBindRightSpin) = direct_input_key(sdl_input_state().keys_.right_spin_);
    core::at(binds, os_layer::kBindNollie) = direct_input_key(sdl_input_state().keys_.nollie);
    core::at(binds, os_layer::kBindSwitchRevert) = direct_input_key(sdl_input_state().keys_.switch_revert_);
    core::at(binds, os_layer::kBindFocus) = direct_input_key(sdl_input_state().keys_.focus);

    core::at(binds, os_layer::kBindItemUp) = direct_input_key(sdl_input_state().keys_.item_up_);
    core::at(binds, os_layer::kBindItemDown) = direct_input_key(sdl_input_state().keys_.item_down_);
    core::at(binds, os_layer::kBindItemLeft) = direct_input_key(sdl_input_state().keys_.item_left_);
    core::at(binds, os_layer::kBindItemRight) = direct_input_key(sdl_input_state().keys_.item_right_);
}

// --- reading the settings -----------------------------------------------------------------------------------------

void load_input_settings()
{
    sdl_input_state().settings_.ps2_controls_ =
        static_cast<uint8_t>(build_info::fetch_flag(build_info::kMiscellaneous, "UsePS2Controls", true));
    sdl_input_state().settings_.ui_controls_ = static_cast<uint8_t>(build_info::get_int(build_info::kMiscellaneous, "UIControls", 1));
    // (NOT ORIGINAL - the device used last: note_pad_used)
    sdl_input_state().cursor_by_device_ = build_info::fetch_flag(kFeatures, "cursor_by_device", true);
    sdl_input_state().any_pad_single_player_ = build_info::fetch_flag(kFeatures, "single_player_any_pad", true);
}

// (the ini's numbers are SDL 2's scan codes: SDL 3's for the same key - platform/sdl_keys.h)
SDL_Scancode get_key(const char* name, SDL_Scancode fallback)
{
    return static_cast<SDL_Scancode>(
        platform::scancode_from_sdl2(build_info::get_int(build_info::kKeybinds, name, fallback)));
}

void load_key_binds()
{
    sdl_input_state().keys_.menu = get_key("Pause", SDL_SCANCODE_RETURN);
    sdl_input_state().keys_.camera_toggle_ = get_key("ViewToggle", SDL_SCANCODE_F);
    sdl_input_state().keys_.camera_swivel_lock_ = get_key("SwivelLock", SDL_SCANCODE_GRAVE);
    sdl_input_state().keys_.focus = get_key("Focus", SDL_SCANCODE_KP_ENTER);
    sdl_input_state().keys_.caveman = get_key("Caveman", SDL_SCANCODE_E);

    sdl_input_state().keys_.grind = get_key("Grind", SDL_SCANCODE_KP_8);
    sdl_input_state().keys_.grab = get_key("Grab", SDL_SCANCODE_KP_6);
    sdl_input_state().keys_.ollie = get_key("Ollie", SDL_SCANCODE_KP_2);
    sdl_input_state().keys_.kick = get_key("Flip", SDL_SCANCODE_KP_4);

    sdl_input_state().keys_.left_spin_ = get_key("SpinLeft", SDL_SCANCODE_KP_1);
    sdl_input_state().keys_.right_spin_ = get_key("SpinRight", SDL_SCANCODE_KP_3);
    sdl_input_state().keys_.nollie = get_key("Nollie", SDL_SCANCODE_KP_7);
    sdl_input_state().keys_.switch_revert_ = get_key("Switch", SDL_SCANCODE_KP_9);

    sdl_input_state().keys_.right = get_key("Right", SDL_SCANCODE_D);
    sdl_input_state().keys_.left = get_key("Left", SDL_SCANCODE_A);
    sdl_input_state().keys_.up = get_key("Forward", SDL_SCANCODE_W);
    sdl_input_state().keys_.down = get_key("Backward", SDL_SCANCODE_S);
    sdl_input_state().keys_.feeble = get_key("Feeble", SDL_SCANCODE_LSHIFT);

    sdl_input_state().keys_.camera_right_ = get_key("CameraRight", SDL_SCANCODE_KP_MULTIPLY);
    sdl_input_state().keys_.camera_left_ = get_key("CameraLeft", SDL_SCANCODE_KP_DIVIDE);
    sdl_input_state().keys_.camera_up_ = get_key("CameraUp", SDL_SCANCODE_KP_PLUS);
    sdl_input_state().keys_.camera_down_ = get_key("CameraDown", SDL_SCANCODE_KP_MINUS);

    sdl_input_state().keys_.item_right_ = get_key("ItemRight", SDL_SCANCODE_L);
    sdl_input_state().keys_.item_left_ = get_key("ItemLeft", SDL_SCANCODE_J);
    sdl_input_state().keys_.item_up_ = get_key("ItemUp", SDL_SCANCODE_I);
    sdl_input_state().keys_.item_down_ = get_key("ItemDown", SDL_SCANCODE_K);
}

PadButton get_button(const char* name, int fallback)
{
    return static_cast<PadButton>(build_info::get_int(build_info::kGamepad, name, fallback));
}

void load_pad_binds()
{
    sdl_input_state().pad_.menu = get_button("Pause", kButtonStart);
    sdl_input_state().pad_.camera_toggle_ = get_button("ViewToggle", kButtonBack);
    sdl_input_state().pad_.camera_swivel_lock_ = get_button("SwivelLock", kButtonRightStick);
    sdl_input_state().pad_.focus = get_button("Focus", kButtonLeftStick);
    // (unbound unless set: PartyMod's fallback 0 is the A button - Ollie - harmless only while nothing used it)
    sdl_input_state().pad_.caveman = get_button("Caveman", kUnbound);

    sdl_input_state().pad_.grind = get_button("Grind", kButtonY);
    sdl_input_state().pad_.grab = get_button("Grab", kButtonB);
    sdl_input_state().pad_.ollie = get_button("Ollie", kButtonA);
    sdl_input_state().pad_.kick = get_button("Flip", kButtonX);

    sdl_input_state().pad_.left_spin_ = get_button("SpinLeft", kButtonLeftShoulder);
    sdl_input_state().pad_.right_spin_ = get_button("SpinRight", kButtonRightShoulder);
    sdl_input_state().pad_.nollie = get_button("Nollie", kLeftTrigger);
    sdl_input_state().pad_.switch_revert_ = get_button("Switch", kRightTrigger);

    sdl_input_state().pad_.right = get_button("Right", kDpadRight);
    sdl_input_state().pad_.left = get_button("Left", kDpadLeft);
    sdl_input_state().pad_.up = get_button("Forward", kDpadUp);
    sdl_input_state().pad_.down = get_button("Backward", kDpadDown);

    sdl_input_state().pad_.movement = static_cast<PadStick>(build_info::get_int(build_info::kGamepad, "MovementStick", kStickLeft));
    sdl_input_state().pad_.camera = static_cast<PadStick>(build_info::get_int(build_info::kGamepad, "CameraStick", kStickRight));
}

} // namespace

InputSettings& the_input_settings() { return sdl_input_state().settings_; }
bool& using_keyboard() { return sdl_input_state().using_keyboard_; }

namespace {

// The game controllers and the keyboard as an input source: started with the game's input, its events handled
// before the ports read, port 0's keyboard and each port's controller polled, the controllers' motors.
class SdlSource final : public input::Source {
public:
    void start() override { start_sdl_input(); }
    void begin_poll(int port) override;
    void poll_port(input::PortPoll& poll) override;
    bool rumble(int port, uint16_t high, uint16_t low) override;
    // (all of SDL's: the level editor's shortcuts work in its panels' own windows too - only the game's bindings stand
    // aside there, poll_keyboard)
    // (the automation channel's keys added - engine/ui/ui_probe.h)
    input::KeyState keys() override { return frontend::ui_probe::keys(platform::keyboard_keys()); }
    bool mouse(input::MouseState* out) override
    {
        float x = 0.0F;
        float y = 0.0F;
        if (frontend::ui_probe::mouse(out)) { // (the automation channel's mouse - engine/ui/ui_probe.h)
            return true;
        }
        out->buttons = SDL_GetMouseState(&x, &y);
        // (not original: over a window of the UI's own - a level editor panel's - the position in the game window's
        // pixels and no button held: that window's clicks are the UI's)
        if (in_other_window(SDL_GetMouseFocus())) {
            int left = 0;
            int top = 0;
            SDL_GetWindowPosition(sys::sdl_window(), &left, &top);
            SDL_GetGlobalMouseState(&x, &y);
            x -= static_cast<float>(left);
            y -= static_cast<float>(top);
            out->buttons = 0;
        }
        // (whole pixels, as SDL 2 gave them)
        out->x = static_cast<int>(x);
        out->y = static_cast<int>(y);
        return true;
    }
    bool controller(input::ControllerState* out) override;
    void set_cursor_follows_device(bool follows) override
    {
        sdl_input_state().cursor_follows_device_ = follows;
        apply_cursor();
    }
    bool set_relative_mouse(bool on) override
    {
        // (SDL 2's relative mode was the mouse's; SDL 3's is a window's - the game's)
        SDL_SetWindowRelativeMouseMode(sys::sdl_window(), on);
        return true;
    }
    // (SDL 2's SDL_ShowCursor(toggle): show, hide or only ask - input::kCursorShow / kCursorHide / kCursorQuery -,
    // then whether it is shown, 1 or 0. Not original: the cursor asked for, which is shown unless a controller was
    // used last - apply_cursor)
    bool show_cursor(int toggle, int* shown) override
    {
        if (toggle == input::kCursorShow) {
            sdl_input_state().cursor_wanted_ = true;
        } else if (toggle == input::kCursorHide) {
            sdl_input_state().cursor_wanted_ = false;
        }
        apply_cursor();
        *shown = sdl_input_state().cursor_wanted_ ? input::kCursorShow : input::kCursorHide;
        return true;
    }
    bool window_size(uint32_t window, int* width, int* height) override;

private:
    static void start_sdl_input();
};

void SdlSource::start_sdl_input()
{
    debug_log::printf(StageMap::kInfo, "Initializing Input Manager!\n");
    // (SDL 2 was told to number the buttons by position, not by their labels - SDL 3 always does)
    SDL_Init(SDL_INIT_GAMEPAD);

    std::array<char, kMappingsBytes> mappings{};
    const size_t length = text::format_to(mappings, "%s%s", build_info::executable_directory(), "gamecontrollerdb.txt");
    if (length != 0) {
        // (sprintf_s's -1, a failure, counted as loaded too; a path too long for the buffer is cut now)
        // (SDL's -1, a failure, counted as loaded too, as PartyMod did)
        if (SDL_AddGamepadMappingsFromFile(mappings.data()) != 0) {
            debug_log::printf(StageMap::kInfo, "Loaded mappings\n");
        } else {
            debug_log::printf(StageMap::kWarn, "Failed to load %s\n", mappings.data());
        }
    }

    load_input_settings();
    load_key_binds();
    load_pad_binds();
    init_controllers();
    if (sdl_input_state().settings_.ps2_controls_ != 0U) {
        sys::install_is_ps2();
    }
    // (not PartyMod's - [features] debug_mode: CD false, the developers' menus - engine/sys/debug_mode.h)
    sys::debug_mode::install();
    write_game_key_bindings();
    os_layer::register_event_handler(handle_input_event);
}

// Whether the keyboard drives the menus (its menu keys standing for the buttons; not while editing a park), then the
// pending events handled - once for each port, as PartyMod's poll did. The menus' test is the game's own
// (sio::read_menu_screens - the one the original's keyboard and the hints' key names use): the front end's menus up
// (the game paused, the skate shop, the on-screen keyboard) or a menu anchor up.
// Original behaviour (PartyMod v1.0.4): the menu anchors' flag alone - a paused screen with no menu anchor (classic
// mode's end-of-run goals and VIEW GOALS: their hint "Esc/Ent = Done") took only the ollie key (Space) as X:
//     sdl_input_state().in_menu_ = (in_menu_flag() != 0U) && (sdl_input_state().editing_park_ == 0U);
void SdlSource::begin_poll(int /*port*/)
{
    sdl_input_state().editing_park_ = in_park_editor();
    const bool menu_keys = frontend::UiTree::sole() ? menu_keys_on() : in_menu_flag() != 0U;
    sdl_input_state().in_menu_ = static_cast<uint8_t>(menu_keys && (sdl_input_state().editing_park_ == 0U));
    os_layer::pump_sdl_events();
}

// Port 0's keyboard (not while the on-screen keyboard is up), then the port's controller once it's a player's and
// not locked out; neither while an extension has the input.
void SdlSource::poll_port(input::PortPoll& poll)
{
    if (poll.port == 0 && !get_keyboard_on_screen() && !poll.blocked) {
        poll_keyboard(poll.data);
    }
    auto port = static_cast<uint32_t>(poll.port);
    if (port >= kMaxPlayers || poll.blocked) {
        return;
    }
    const PlayerSlot& seat = core::at(sdl_input_state().players_, port);
    if (!any_pad_drives_player_one()) {
        if (seat.controller && seat.locked_out_ == 0U) {
            poll_controller(poll, seat.controller);
        }
        return;
    }
    // Not original (single_player_any_pad): outside split screen player 1's port reads the controller pressed last;
    // the other port reads none, but its seat's controller still counts as connected (the main menu's 2 PLAYER item
    // waits for a second one).
    if (static_cast<int>(port) == player_one_port()) {
        if (sdl_input_state().active_) {
            poll_controller(poll, sdl_input_state().active_);
        }
    } else if (seat.controller && seat.locked_out_ == 0U && SDL_GamepadConnected(seat.controller)) {
        poll.connected = true;
    }
}

// The first attached game controller of those SDL lists (the ones the game's input opened) - outside split screen
// the one pressed last (single_player_any_pad): its axes, then its buttons.
bool SdlSource::controller(input::ControllerState* out)
{
    SDL_Gamepad* found = nullptr;
    int count = 0;
    SDL_JoystickID* gamepads = SDL_GetGamepads(&count);
    if (gamepads) {
        for (const SDL_JoystickID id : std::span<const SDL_JoystickID>(gamepads, static_cast<size_t>(count))) {
            SDL_Gamepad* game_controller = SDL_GetGamepadFromID(id);
            if (game_controller && SDL_GamepadConnected(game_controller)) {
                found = game_controller;
                break;
            }
        }
    }
    SDL_free(gamepads);
    // (not original - single_player_any_pad: the controller pressed last, where there is one)
    if (any_pad_drives_player_one() && sdl_input_state().active_ && SDL_GamepadConnected(sdl_input_state().active_)) {
        found = sdl_input_state().active_;
    }
    if (!found) {
        return false;
    }
    for (int axis = 0; axis < input::ControllerState::kAxes; ++axis) {
        core::at(out->axes, axis) = SDL_GetGamepadAxis(found, static_cast<SDL_GamepadAxis>(axis));
    }
    out->buttons = 0;
    for (int button = 0; button < kSdl2ButtonCount; ++button) {
        if (pad_button_down(found, button)) {
            out->buttons |= 1U << button;
        }
    }
    return true;
}

// The size of the window SDL knows by that id.
bool SdlSource::window_size(uint32_t window, int* width, int* height)
{
    SDL_Window* found = SDL_GetWindowFromID(window);
    if (!found) {
        return false;
    }
    SDL_GetWindowSize(found, width, height);
    return true;
}

// Rumble on the controller playing as `port` (rumble_controller) - not while the keyboard / mouse was used last in its
// place (cursor_by_device: rumble_muted).
bool SdlSource::rumble(int port, uint16_t high, uint16_t low)
{
    SDL_Gamepad* controller = rumble_controller(port);
    if (controller && SDL_GamepadConnected(controller) && !rumble_muted(port)) {
        SDL_RumbleJoystick(SDL_GetGamepadJoystick(controller), low, high, 0);
    }
    return true;
}

} // namespace

input::Source& sdl_source()
{
    static core::NoDestroy<SdlSource> source;
    return source.get();
}

void reread_input_settings() { load_input_settings(); }

} // namespace sio
