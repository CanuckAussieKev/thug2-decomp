// NOT ORIGINAL - the free camera our tools fly (free_camera.h).

#include "devtools/free_camera.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/gfx/view_cam.h"

namespace devtools::free_camera {

namespace {

constexpr float kHalfTurn = 180.0F;
constexpr float kTurn = 360.0F;
constexpr float kLookDegreesPerPixel = 0.12F; // the mouse
constexpr float kPadLookDegrees = 110.0F;     // a second, the stick pushed fully
constexpr float kPadDeadZone = 0.15F;
constexpr std::size_t kPadLeftX = 0;
constexpr std::size_t kPadLeftY = 1;
constexpr std::size_t kPadRightX = 2;
constexpr std::size_t kPadRightY = 3;
constexpr std::size_t kPadLeftTrigger = 4;
constexpr std::size_t kPadRightTrigger = 5;

float pad_axis(const Inputs& inputs, std::size_t axis)
{
    const float value = core::at(inputs.pad, axis);
    return std::abs(value) < kPadDeadZone ? 0.0F : value;
}

bool held(input::KeyState keys, SDL_Scancode key)
{
    return static_cast<std::size_t>(key) < keys.size() && core::at(keys, static_cast<std::size_t>(key)) != 0U;
}

// How far toward its target a smoothed value goes in `dt` (1: all the way - no smoothing).
float follow(float smoothing, float dt) { return smoothing > 0.0F ? 1.0F - std::exp(-dt / smoothing) : 1.0F; }

} // namespace

Steer steer_from(Inputs* inputs, input::KeyState keys)
{
    float factor = 1.0F;
    if (inputs->pad_fast) {
        factor = kFastFactor;
    } else if (inputs->pad_slow) {
        factor = kSlowFactor;
    }
    Steer steer{
        .right = pad_axis(*inputs, kPadLeftX) * factor,
        .ahead = -pad_axis(*inputs, kPadLeftY) * factor,
        .rise = (core::at(inputs->pad, kPadRightTrigger) - core::at(inputs->pad, kPadLeftTrigger)) * factor,
        .look_yaw = inputs->look_x * kLookDegreesPerPixel,
        .look_pitch = -inputs->look_y * kLookDegreesPerPixel,
        .turn_yaw_rate = pad_axis(*inputs, kPadRightX) * kPadLookDegrees,
        .turn_pitch_rate = -pad_axis(*inputs, kPadRightY) * kPadLookDegrees,
        .wheel = inputs->wheel,
    };
    inputs->look_x = 0.0F;
    inputs->look_y = 0.0F;
    inputs->wheel = 0.0F;
    add_keys(&steer, keys);
    return steer;
}

void add_keys(Steer* steer, input::KeyState keys)
{
    float right = (held(keys, SDL_SCANCODE_D) ? 1.0F : 0.0F) - (held(keys, SDL_SCANCODE_A) ? 1.0F : 0.0F);
    float ahead = (held(keys, SDL_SCANCODE_W) ? 1.0F : 0.0F) - (held(keys, SDL_SCANCODE_S) ? 1.0F : 0.0F);
    float rise = (held(keys, SDL_SCANCODE_E) ? 1.0F : 0.0F) - (held(keys, SDL_SCANCODE_Q) ? 1.0F : 0.0F);
    float factor = 1.0F;
    if (held(keys, SDL_SCANCODE_LSHIFT) || held(keys, SDL_SCANCODE_RSHIFT)) {
        factor = kFastFactor;
    } else if (held(keys, SDL_SCANCODE_LCTRL) || held(keys, SDL_SCANCODE_RCTRL)) {
        factor = kSlowFactor;
    }
    steer->right += right * factor;
    steer->ahead += ahead * factor;
    steer->rise += rise * factor;
}

void fly(Flight* flight, const Steer& steer, float dt)
{
    camera_path::Pose& pose = flight->pose;
    const float glide = follow(flight->smoothing, dt);
    flight->yaw_rate += (steer.turn_yaw_rate - flight->yaw_rate) * glide;
    flight->pitch_rate += (steer.turn_pitch_rate - flight->pitch_rate) * glide;
    // (a pose's yaw turns +z towards +x, which is to the LEFT of a view along +z - camera_path::rows_of: a turn to the
    // right lowers it, as the level editor's get_look does)
    pose.yaw -= steer.look_yaw + (flight->yaw_rate * dt);
    pose.pitch = std::clamp(pose.pitch + steer.look_pitch + (flight->pitch_rate * dt), -camera_path::kMostPitch,
                            camera_path::kMostPitch);
    if (pose.yaw > kHalfTurn) {
        pose.yaw -= kTurn;
    } else if (pose.yaw < -kHalfTurn) {
        pose.yaw += kTurn;
    }
    if (steer.wheel != 0.0F) {
        flight->speed = std::clamp(flight->speed * std::pow(kWheelStep, steer.wheel), kLeastSpeed, kMostSpeed);
    }
    // (the moves along the pose's own axes - up and down along the world's -, at the speed)
    const camera_path::Rows rows = camera_path::rows_of(pose);
    const float speed = flight->speed;
    const camera_path::Vec3 wanted = {
        .x = ((rows.right.x * steer.right) - (rows.back.x * steer.ahead)) * speed,
        .y = (((rows.right.y * steer.right) - (rows.back.y * steer.ahead)) + steer.rise) * speed,
        .z = ((rows.right.z * steer.right) - (rows.back.z * steer.ahead)) * speed,
    };
    camera_path::Vec3& velocity = flight->velocity;
    velocity.x += (wanted.x - velocity.x) * glide;
    velocity.y += (wanted.y - velocity.y) * glide;
    velocity.z += (wanted.z - velocity.z) * glide;
    pose.position.x += velocity.x * dt;
    pose.position.y += velocity.y * dt;
    pose.position.z += velocity.z * dt;
}

camera_path::Pose pose_of(const gfx::ViewCam* camera, float fov)
{
    camera_path::Pose pose;
    const maths::Vec4& at = camera->at_point();
    const maths::Vec4& back = core::at(camera->basis_frame().row, 2);
    pose.position = {.x = at.x, .y = at.y, .z = at.z};
    const camera_path::Angles angles = camera_path::angles_toward({.x = -back.x, .y = -back.y, .z = -back.z});
    pose.yaw = angles.yaw;
    pose.pitch = std::clamp(angles.pitch, -camera_path::kMostPitch, camera_path::kMostPitch);
    pose.fov = fov;
    return pose;
}

void put_on(gfx::ViewCam* camera, const camera_path::Pose& pose)
{
    const camera_path::Rows rows = camera_path::rows_of(pose);
    camera->set_at_point({.x = pose.position.x, .y = pose.position.y, .z = pose.position.z, .w = 1.0F});
    const auto row = [](const camera_path::Vec3& axis) { return maths::Vec4{.x = axis.x, .y = axis.y, .z = axis.z, .w = 0.0F}; };
    core::at(camera->basis_frame().row, 0) = row(rows.right);
    core::at(camera->basis_frame().row, 1) = row(rows.up);
    core::at(camera->basis_frame().row, 2) = row(rows.back);
}

} // namespace devtools::free_camera
