#pragma once

// NOT ORIGINAL - the camera's lens (round DOF; [Graphics] rt_dof, rt_dof_strength - the f-number): a thin lens on a
// 35 mm full-frame sensor, the one lens the depth of field (gpu_vulkan/vulkan_camera_fx.h) and the rain's and snow's
// defocus (vulkan_rain.cpp, vulkan_snow.cpp) are drawn through. API-neutral and pure.
//
//   - the sensor is 36 mm wide; the focal length f is the one that gives the view's horizontal field of view on it:
//     f = 18 mm / tan(half the angle) = 18 mm x the projection's x scale (|P00|) - the skater camera across a 16:9
//     screen (~88 degrees) is an 18.6 mm wide-angle lens;
//   - the aperture's diameter A = f / N (N: the f-number, rt_dof_strength);
//   - focused at s (what the camera follows - rt_scene.h focus_point), a point d away is drawn as a circle of
//     confusion of diameter c = A f |d - s| / (d (s - f)) on the sensor;
//   - on the screen: the sensor's width is the output's width, so c x (output width / 36 mm) pixels across.
// The signed radius in output pixels (positive behind the focus, negative before it) is then
//     r(d) = K (1 - s / d),   K = (f^2 / (N (s - f))) / 2 x (output width / 36 mm)
// - K is the radius of a point at infinity. Behind the focus the circle grows to K; before it, without bound (a thing
// at the lens): the passes cap it (circle_cap_pixels). Distances in metres; the game's units are inches.
#include <cstdint>

namespace render::lens {

inline constexpr double kUnitsPerMetre = 39.37; // (the game's units are inches)
inline constexpr double kSensorWidth = 0.036;   // metres: 35 mm full frame
inline constexpr double kLeastFocus = 0.1;      // metres: a focus nearer than this is taken as this (and never inside 2 f)

// The f-numbers rt_dof_strength offers (the Options screen's steps) and the range it takes from the ini. The skater
// camera's wide angle (~19 mm across a 16:9 screen) focused a few metres out gives little blur even wide open: at
// 1920 pixels across, focused at 3.7 m, a point at infinity is ~0.9 pixels' radius at f/2.8 (Low: barely there),
// ~1.8 at f/1.4 (Medium: a soft distance), ~2.5 at f/1 (High), ~3.6 at f/0.7 (Max: the widest lens made - the f/0.7
// still-camera lens famously filmed by candlelight).
inline constexpr float kFNumberLow = 2.8F;
inline constexpr float kFNumberMedium = 1.4F;
inline constexpr float kFNumberHigh = 1.0F;
inline constexpr float kFNumberMax = 0.7F;
inline constexpr float kLeastFNumber = 0.7F;
inline constexpr float kMostFNumber = 32.0F;

// The circle's cap (radius): a share of the output's height, at least kLeastCap pixels. A lens's own circle is unbounded
// before the focus; the passes gather at most this far.
inline constexpr float kMostCircleShare = 0.011F;
inline constexpr float kLeastCap = 16.0F;

struct ThinLens {
    double focal = 0.0;            // f, metres
    double f_number = kFNumberMedium;
    double focus = 1.0;            // s, metres
    double pixels_per_metre = 0.0; // the sensor's metres -> output pixels (output width / kSensorWidth)
};

// The lens of a view: `x_scale` the projection's horizontal scale (|P00| = 1 / tan of half the horizontal angle),
// `focus_units` the focus distance (game units), `output_width` the output's width in pixels. The f-number is held to
// kLeastFNumber - kMostFNumber (not a number: kFNumberMedium).
[[nodiscard]] ThinLens thin_lens(float x_scale, float f_number, float focus_units, float output_width);

// The focal length (metres) a horizontal field of view of `degrees` gives on the sensor.
[[nodiscard]] double focal_of_angle(double degrees);

// The circle of confusion's diameter on the sensor (metres) of a point `distance` metres from the lens.
[[nodiscard]] double coc_diameter(const ThinLens& lens, double distance);

// K: the radius (output pixels) of a point at infinity.
[[nodiscard]] float far_radius_pixels(const ThinLens& lens);

// The signed radius (output pixels) of a point `distance_units` (game units) along the view: K (1 - s / d), uncapped.
[[nodiscard]] float coc_radius_pixels(const ThinLens& lens, float distance_units);

// The cap the passes hold the radius to (output pixels) for an output `output_height` pixels high.
[[nodiscard]] float circle_cap_pixels(float output_height);

// The aperture (game units) the rain's and snow's defocus takes: their blur radius is a x focal_px x |1/z - 1/s| (z, s
// in units, focal_px the focal length in their pixels) - the same circle as coc_radius_pixels in those pixels:
// a = A s / (2 (s - f)).
[[nodiscard]] float defocus_aperture_units(const ThinLens& lens);

} // namespace render::lens
