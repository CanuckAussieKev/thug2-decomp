#pragma once

#include <array>
#include <cstddef>

#include "devtools/demo_camera_path.h"
#include "engine/pad_input/input_source.h"

namespace gfx {
class ViewCam;
}

// NOT ORIGINAL - the free camera our tools fly (the demo viewer's free camera - devtools/demo_viewer.h - and photo
// mode - devtools/photo_mode.h): a pose (devtools/demo_camera_path.h) moved along its own axes and turned by yaw and
// pitch, put on the game's camera for the frame's drawing only (the tool puts the game's back once the frame is drawn:
// nothing of the game's own camera changes). One flight model for both: what steers it is the tool's (its keys, its
// mouse, its pad).
namespace devtools::free_camera {

inline constexpr float kStartSpeed = 600.0F; // game units a second
inline constexpr float kLeastSpeed = 25.0F;
inline constexpr float kMostSpeed = 20000.0F;
inline constexpr float kWheelStep = 1.2F;    // the speed times this a wheel notch
inline constexpr float kFastFactor = 4.0F;   // Shift (a pad's right shoulder)
inline constexpr float kSlowFactor = 0.25F;  // Ctrl (a pad's left shoulder)

// What steers it this step: the moves along its own axes (-1..1 each, times a fast / slow factor), the turns - `look`
// in degrees now (the mouse) and `turn_rate` in degrees a second (a stick) -, the wheel's notches (the speed).
struct Steer {
    float right = 0.0F;
    float ahead = 0.0F;
    float rise = 0.0F;
    float look_yaw = 0.0F;   // degrees, right positive
    float look_pitch = 0.0F; // degrees, up positive
    float turn_yaw_rate = 0.0F;
    float turn_pitch_rate = 0.0F;
    float wheel = 0.0F;
};

// The camera in flight. `smoothing`: the seconds the moves and the stick's turns take to follow what steers them (an
// exponential approach - starting and stopping glide; 0: at once).
struct Flight {
    camera_path::Pose pose;
    camera_path::Vec3 velocity;  // game units a second (smoothed)
    float yaw_rate = 0.0F;       // degrees a second (smoothed)
    float pitch_rate = 0.0F;
    float speed = kStartSpeed;
    float smoothing = 0.0F;
};

// (round MENUCAM: shared by photo mode and the menu camera's flight - devtools/menu_camera_flight.h) What a tool's events
// gave since its last step: the mouse's motion (pixels) and the wheel's notches, a pad's axes (-1..1: the sticks' x and
// y, the triggers - SDL's gamepad axes) and its shoulders (fast / slow).
inline constexpr std::size_t kPadAxes = 6;
struct Inputs {
    std::array<float, kPadAxes> pad{};
    float look_x = 0.0F;
    float look_y = 0.0F;
    float wheel = 0.0F;
    bool pad_fast = false;
    bool pad_slow = false;
};
// The steer of a step from them and the keys held (add_keys): the left stick moves, the right stick looks, the triggers
// go up (right) and down (left), the shoulders fast (right) and slow (left), the mouse looks; the mouse's motion and the
// wheel taken (zeroed).
Steer steer_from(Inputs* inputs, input::KeyState keys);

// The keyboard's part of the steer added: W / S ahead / back, A / D left / right, E / Q up / down; Shift fast, Ctrl slow.
void add_keys(Steer* steer, input::KeyState keys);
// One step of `dt` seconds.
void fly(Flight* flight, const Steer& steer, float dt);
// The pose the game's camera has now (`fov`: the field of view to give it).
camera_path::Pose pose_of(const gfx::ViewCam* camera, float fov);
// `pose` put on the game's camera (its position and rows).
void put_on(gfx::ViewCam* camera, const camera_path::Pose& pose);

} // namespace devtools::free_camera
