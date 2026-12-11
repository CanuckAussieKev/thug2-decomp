// NOT ORIGINAL - the camera's lens: a thin lens on a 35 mm full-frame sensor (camera_lens.h).
#include "engine/gfx/camera_lens.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace render::lens {

namespace {

constexpr double kHalf = 0.5;
constexpr double kHalfSensor = kSensorWidth * kHalf;
constexpr double kDegreesInHalfTurn = 180.0;
constexpr double kFocusOverFocal = 2.0; // the focus held at least this many focal lengths out (s > f)

} // namespace

ThinLens thin_lens(float x_scale, float f_number, float focus_units, float output_width)
{
    ThinLens lens;
    const double scale = std::isfinite(x_scale) && std::abs(x_scale) > 0.0F ? std::abs(static_cast<double>(x_scale)) : 1.0;
    lens.focal = kHalfSensor * scale;
    lens.f_number = std::isfinite(f_number) ? std::clamp(static_cast<double>(f_number), static_cast<double>(kLeastFNumber),
                                                         static_cast<double>(kMostFNumber))
                                            : static_cast<double>(kFNumberMedium);
    const double focus = std::isfinite(focus_units) ? static_cast<double>(focus_units) / kUnitsPerMetre : 0.0;
    lens.focus = std::max({focus, kLeastFocus, lens.focal * kFocusOverFocal});
    lens.pixels_per_metre = std::isfinite(output_width) && output_width > 0.0F ? static_cast<double>(output_width) / kSensorWidth : 0.0;
    return lens;
}

double focal_of_angle(double degrees)
{
    return kHalfSensor / std::tan(degrees * kHalf * std::numbers::pi / kDegreesInHalfTurn);
}

double coc_diameter(const ThinLens& lens, double distance)
{
    const double aperture = lens.focal / lens.f_number;
    const double d = std::max(distance, 1.0e-6);
    return aperture * lens.focal * std::abs(d - lens.focus) / (d * (lens.focus - lens.focal));
}

float far_radius_pixels(const ThinLens& lens)
{
    return static_cast<float>(lens.focal * lens.focal / (lens.f_number * (lens.focus - lens.focal)) * kHalf *
                              lens.pixels_per_metre);
}

float coc_radius_pixels(const ThinLens& lens, float distance_units)
{
    const double d = std::max(static_cast<double>(distance_units) / kUnitsPerMetre, 1.0e-6);
    return static_cast<float>(static_cast<double>(far_radius_pixels(lens)) * (1.0 - (lens.focus / d)));
}

float circle_cap_pixels(float output_height) { return std::max(output_height * kMostCircleShare, kLeastCap); }

float defocus_aperture_units(const ThinLens& lens)
{
    const double aperture = lens.focal / lens.f_number;
    return static_cast<float>(aperture * lens.focus / (2.0 * (lens.focus - lens.focal)) * kUnitsPerMetre);
}

} // namespace render::lens
