#include "engine/gfx/view_cam.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "engine/gfx/graphics_options.h"
#include "engine/gfx/screen.h"
#include "engine/script/param_struct.h"
#include "engine/objects/entity.h"
#include "base/core/checked_index.h"
#include "base/maths/x87.h"
#include "engine/gfx/view_setup.h"

namespace gfx {

using maths::X87;

constexpr double kCounterWrap = 4294967296.0; // 2^32: the clock counter's range
constexpr double kFarClipScale = 30.0;

namespace {

constexpr uint32_t kSetHfovRadians = 0x44EA2B6D; // the member function ChangeCameraFOV: the angle in radians

constexpr float float_from_bits(uint32_t bits) noexcept { return std::bit_cast<float>(bits); }
// The original's constants (0x00648800 pi / 360, 0x00648804 360 / pi, 0x006453BC 0.5, 0x00645464 pi / 180,
// 0x00645468 180 / pi).
constexpr float kDegreesToHalfRadians = float_from_bits(0x3C0EFA35);
constexpr float kHalfRadiansToDegrees = float_from_bits(0x42E52EE0);
const float kHalf = 0.5F;
constexpr float kRadiansPerDegree = float_from_bits(0x3C8EFA35);
constexpr float kDegreesPerRadian = float_from_bits(0x42652EE0);

} // namespace

namespace {

int& stored_draw_distance_setting()
{
    static int draw_distance_setting{};
    return draw_distance_setting;
}

} // namespace

int draw_distance_setting() { return stored_draw_distance_setting(); }
void set_draw_distance_setting(int value) { stored_draw_distance_setting() = value; }

// 0x00485BA0
ViewCam::ViewCam() : h_fov_(render::view_setup().base_fov_angle())
{
    refresh_effective_h_fov();
    core::at(basis_frame_.row, 0) = {.x = 1.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    core::at(basis_frame_.row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 0.0F};
    core::at(basis_frame_.row, 2) = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    core::at(basis_frame_.row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    if (render::view_setup().distance_clipping()) { // distance clipping (setting 0x007D6444)
        // (the setting as an unsigned number: FILD of a signed one, 2^32 added when negative)
        auto distance = X87(stored_draw_distance_setting());
        if (stored_draw_distance_setting() < 0) {
            distance += kCounterWrap;
        }
        far_clip_ = static_cast<float>(distance * kFarClipScale);
    }
    // NOT ORIGINAL - [Graphics] draw_distance_scale (engine/gfx/graphics_options.h).
    far_clip_ =
        render::graphics_options::get_scaled(far_clip_, render::graphics_options::get_pull().draw_distance_scale_);
    at_point_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    old_pos_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}

// 0x00485AA0: the angle as drawn is the 4:3 one widened by the screen's angle factor (and divided by unknownc0_);
// unknownb4_ is tan(half that) over tan(half the cameras' default angle). (Rounded to float where the original's
// x87 code stores.)
void ViewCam::refresh_effective_h_fov()
{
    const auto half_angle = static_cast<float>(X87(h_fov_) * kDegreesToHalfRadians);
    const X87 factor = render::fetch_fov_ratio();
    const X87 angle =
        maths::x87fn::atan(factor * (maths::x87fn::tan(X87(half_angle)) / unknownc0_)) * kHalfRadiansToDegrees;
    corrected_horiz_fov_ = static_cast<float>(angle);
    const auto tan_adjusted = static_cast<float>(maths::x87fn::tan(angle * kDegreesToHalfRadians));
    const X87 default_angle = render::view_setup().base_fov_angle();
    unknownb4_ = static_cast<float>(tan_adjusted / maths::x87fn::tan(default_angle * kHalf * kRadiansPerDegree));
}

// 0x00485B40
bool ViewCam::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script)
{
    if (name != kSetHfovRadians) {
        return objects::Entity::invoke_method_by_name(name, params, script);
    }
    // (the original reads the float into the stack slot of `params`: without one, the pointer's bits are the angle)
    float radians = 0.0F;
    std::memcpy(&radians, static_cast<const void*>(&params), 4);
    params->fetch_float(0U, &radians, 1);
    h_fov_ = radians * kDegreesPerRadian;
    refresh_effective_h_fov();
    return true;
}

// 0x00485A50
void ViewCam::remember_prev_pos()
{
    std::memcpy(&old_pos_, &at_point_, sizeof(at_point_)); // (copied as words)
}

// 0x00485A70
void ViewCam::change_location(const maths::Vec4& pos)
{
    std::memcpy(&at_point_, &pos, sizeof(at_point_)); // (copied as words)
}

// 0x00485A90
maths::Mat4& ViewCam::change_mat(const maths::Mat4& matrix)
{
    basis_frame_ = matrix;
    return basis_frame_;
}

// 0x00485B10
float ViewCam::fetch_effective_h_fov()
{
    refresh_effective_h_fov();
    return corrected_horiz_fov_;
}

// 0x00485B20
void ViewCam::change_h_fov(float degrees)
{
    h_fov_ = degrees;
    refresh_effective_h_fov();
}

} // namespace gfx
