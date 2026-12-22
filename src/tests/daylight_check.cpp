// NOT ORIGINAL - thug2_daylight_check.exe: the time of day's maths (engine/gfx/rt_daylight.h) without the game - the
// sun's path against an independent rotation of the celestial sphere and known places (noon, the equinox's sunrise and
// sunset), its inverse (the time at an elevation), each level's own day (the path's sun at the level's time is the
// level's sun), the moon, the light at the times of a day (the level's own at its time, night dark but lit by the moon,
// the lamps and stars only at night), the original's states blended without a jump, and the settings' text. Exit code 0
// when every check passes.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_clouds.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_sun.h"
#include "tests/no_error_dialogs.h"

namespace {

namespace rt = render::rt;

constexpr double kPi = std::numbers::pi;
constexpr double kRadians = kPi / 180.0;
constexpr double kDegrees = 180.0 / kPi;
constexpr double kAngleTolerance = 1e-6;   // degrees: the path against the rotation
constexpr double kDirectionTolerance = 1e-4; // a direction's components (floats)

int& failures()
{
    static int count = 0;
    return count;
}

void expect(bool ok, const std::string& what)
{
    if (!ok) {
        ++failures();
        std::printf("FAIL: %s\n", what.c_str());
    } else {
        std::printf("ok: %s\n", what.c_str());
    }
}

std::string number(double value)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.4f", value);
    return text.data();
}

bool same_direction(const rt::DayVec& a, const rt::DayVec& b, double tolerance = kDirectionTolerance)
{
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::abs(static_cast<double>(core::at(a, i)) - static_cast<double>(core::at(b, i))) > tolerance) {
            return false;
        }
    }
    return true;
}

double angle_between(double a, double b)
{
    const double d = std::fmod(std::abs(a - b), 360.0);
    return std::min(d, 360.0 - d);
}

// The sun's place by rotating the celestial sphere: the sun at hour angle h and declination d as a vector in the
// equatorial frame (x toward the meridian's south point at the equator, y west, z the pole), turned about the west axis
// by 90 - latitude into the horizon frame (x south, y west, z up). Independent of rt_daylight's formulae.
rt::SkyPlace rotated_place(double latitude, double declination, double hours)
{
    const double h = (hours - 12.0) * 15.0 * kRadians;
    const double d = declination * kRadians;
    const double colatitude = (90.0 - latitude) * kRadians;
    const std::array<double, 3> equatorial{std::cos(d) * std::cos(h), std::cos(d) * std::sin(h), std::sin(d)};
    // (about y: z toward x by the colatitude)
    const double south = (std::get<0>(equatorial) * std::cos(colatitude)) - (std::get<2>(equatorial) * std::sin(colatitude));
    const double west = std::get<1>(equatorial);
    const double up = (std::get<0>(equatorial) * std::sin(colatitude)) + (std::get<2>(equatorial) * std::cos(colatitude));
    const double elevation = std::asin(std::clamp(up, -1.0, 1.0)) * kDegrees;
    // (from north through east: north is -south, east is -west)
    double azimuth = std::atan2(-west, -south) * kDegrees;
    azimuth = azimuth < 0.0 ? azimuth + 360.0 : azimuth;
    return {.elevation = elevation, .azimuth = azimuth};
}

void check_path()
{
    // the path against the rotation, every quarter hour, several latitudes and dates
    double worst = 0.0;
    for (const double latitude : {0.0, 20.0, 34.0, 51.5, -33.9}) {
        for (const double declination : {-23.44, 0.0, 15.0, 23.44}) {
            const rt::SunPath path{.latitude = latitude, .declination = declination};
            for (int quarter = 0; quarter < 96; ++quarter) {
                const double hours = quarter * 0.25;
                const rt::SkyPlace got = rt::sun_place(path, hours);
                const rt::SkyPlace want = rotated_place(latitude, declination, hours);
                worst = std::max(worst, std::abs(got.elevation - want.elevation));
                if (std::abs(want.elevation) < 89.9) {
                    worst = std::max(worst, angle_between(got.azimuth, want.azimuth));
                }
            }
        }
    }
    expect(worst < kAngleTolerance, "the sun's path against a rotation of the celestial sphere (worst " + number(worst) +
                                        " degrees, 1920 places)");
    // known places
    const rt::SunPath here{.latitude = 34.0, .declination = 15.0};
    const rt::SkyPlace noon = rt::sun_place(here, 12.0);
    expect(std::abs(noon.elevation - 71.0) < 1e-9 && std::abs(noon.azimuth - 180.0) < 1e-9,
           "noon at 34 N, declination 15: 71 degrees up, due south (" + number(noon.elevation) + ", " +
               number(noon.azimuth) + ")");
    const rt::SunPath equinox{.latitude = 0.0, .declination = 0.0};
    const rt::SkyPlace rising = rt::sun_place(equinox, 6.0);
    const rt::SkyPlace setting = rt::sun_place(equinox, 18.0);
    expect(std::abs(rising.elevation) < 1e-9 && std::abs(rising.azimuth - 90.0) < 1e-9 &&
               std::abs(setting.elevation) < 1e-9 && std::abs(setting.azimuth - 270.0) < 1e-9,
           "the equator at the equinox: the sun rises due east at 6:00, sets due west at 18:00");
    const rt::SkyPlace afternoon = rt::sun_place({.latitude = 34.0, .declination = 0.0}, 15.0);
    expect(std::abs(afternoon.elevation - 35.889) < 1e-3 && std::abs(afternoon.azimuth - 240.79) < 0.02,
           "34 N at the equinox, 15:00: 35.889 degrees up, azimuth 240.79 (" + number(afternoon.elevation) + ", " +
               number(afternoon.azimuth) + ")");
    // the inverse
    double inverse = 0.0;
    for (const double elevation : {-6.0, 0.0, 3.0, 20.0, 52.0, 70.0}) {
        for (const bool after : {false, true}) {
            const double hours = rt::hours_at_elevation(here, elevation, after);
            inverse = std::max(inverse, std::abs(rt::sun_place(here, hours).elevation - elevation));
            expect(after ? hours > 12.0 : hours < 12.0,
                   "the time at " + number(elevation) + " degrees on its side of noon (" + number(hours) + ")");
        }
    }
    expect(inverse < 1e-9, "the time at an elevation gives that elevation (worst " + number(inverse) + ")");
    expect(rt::hours_at_elevation(here, 80.0, true) < 0.0, "never 80 degrees up there: none");
    // the moon: full, opposite - highest at midnight, as high as the sun's noon with the declination turned round
    const rt::SkyPlace moon = rt::moon_place(here, 0.0);
    expect(std::abs(moon.elevation - (90.0 - 34.0 - 15.0)) < 1e-9 && std::abs(moon.azimuth - 180.0) < 1e-9,
           "the full moon at midnight: due south, " + number(moon.elevation) + " degrees up");
    expect(rt::moon_place(here, 12.0).elevation < 0.0, "the full moon down at noon");
}

void check_native()
{
    struct Baked {
        const char* name;
        double heading;
        double elevation;
    };
    // (the baked suns of BO, z_dt, sch and the highest the fit allows)
    constexpr std::array<Baked, 4> kBaked{{{"BO", -75.0, 52.0}, {"z_dt", 44.0, 53.0}, {"sch", -45.0, 36.0},
                                           {"overhead", 10.0, 84.0}}};
    for (const Baked& baked : kBaked) {
        const double h = baked.heading * kRadians;
        const double e = baked.elevation * kRadians;
        const rt::DayVec sun{static_cast<float>(std::sin(h) * std::cos(e)), static_cast<float>(std::sin(e)),
                             static_cast<float>(std::cos(h) * std::cos(e))};
        const rt::NativeDay day =
            rt::fit_native_day({.sun = sun, .have_sun = true, .from_bake = true, .state = rt::TodState::kAfternoon});
        const rt::DayVec at = rt::toward_place(day.path, rt::sun_place(day.path, day.hours));
        expect(same_direction(at, sun) && same_direction(day.toward, sun) && day.hours > 12.0 && day.from_bake,
               std::string(baked.name) + ": the path's sun at the level's time (" + number(day.hours) +
                   ") is its baked sun, after noon (latitude " + number(day.path.latitude) + ")");
        // the level's light at its own time is the level's
        const rt::DayLight light = rt::day_light_at(day, day.hours);
        expect(std::abs(light.direct - 1.0F) < 1e-3F && std::abs(std::get<1>(light.sky) - 1.0F) < 1e-3F &&
                   std::abs(light.shadow - 1.0F) < 1e-3F && light.lamps == 0.0F && !light.moonlit &&
                   same_direction(light.light, sun) &&
                   light.blend == rt::TodBlend{},
               std::string(baked.name) + ": at its own time the light is the level's (direct " + number(light.direct) +
                   ", sky " + number(std::get<1>(light.sky)) + ", the afternoon state)");
        // the sun goes west after it: its heading turns the way the path's azimuth does
        const rt::SkyPlace now = rt::heading_of(at);
        const rt::SkyPlace later = rt::heading_of(rt::toward_place(day.path, rt::sun_place(day.path, day.hours + 0.5)));
        const double turned = std::fmod(later.azimuth - now.azimuth + 360.0, 360.0);
        expect(turned > 0.0 && turned < 90.0 && later.elevation < now.elevation,
               std::string(baked.name) + ": half an hour later lower and turned on (" + number(turned) + " degrees)");
    }
    expect(rt::fit_native_day({.state = rt::TodState::kAfternoon}).path.latitude == rt::kTodLatitude,
           "no sun: 45 degrees up at the default latitude");
    const rt::NativeDay night = rt::fit_native_day({.state = rt::TodState::kNight});
    expect(night.hours == rt::kNightHours, "a level whose own state is night: its time midnight");
    // (added by the level's compass) a level whose data gives its north: the path turned there - its own time the same
    // (its sun as high), its sun's heading north + the path's azimuth; every time of day turned with it
    const rt::DayVec college_sun{-0.5788F, 0.5691F, 0.5840F};
    const rt::NativeDay fitted =
        rt::fit_native_day({.sun = college_sun, .have_sun = true, .from_bake = true, .state = rt::TodState::kAfternoon});
    constexpr double kCollegeNorth = 105.6;
    const rt::NativeDay oriented = rt::fit_native_day({.sun = college_sun,
                                                       .have_sun = true,
                                                       .from_bake = true,
                                                       .state = rt::TodState::kAfternoon,
                                                       .north_set = true,
                                                       .north_heading = kCollegeNorth});
    const rt::SkyPlace own_place = rt::heading_of(oriented.toward);
    const rt::SkyPlace path_place = rt::sun_place(oriented.path, oriented.hours);
    const double own_turn = std::remainder(own_place.azimuth - (kCollegeNorth + path_place.azimuth), 360.0);
    expect(std::abs(oriented.path.north_heading - kCollegeNorth) < 1e-9 && std::abs(oriented.hours - fitted.hours) < 1e-9 &&
               std::abs(own_place.elevation - rt::heading_of(college_sun).elevation) < 0.05 && std::abs(own_turn) < 0.05,
           "a level's north from its data: the path turned there (own time " + number(oriented.hours) +
               " as without it, its sun as high, heading " + number(own_place.azimuth) + ")");
    constexpr double kMorning = 6.0 + (10.0 / 60.0);
    const rt::SkyPlace morning = rt::heading_of(rt::day_light_at(oriented, kMorning).sun);
    expect(std::abs(std::remainder(morning.azimuth - (-175.6), 360.0)) < 0.5 && std::abs(morning.elevation - 10.3) < 0.3,
           "College at 06:10 with its north at 105.6: the sun behind the clock tower seen from the plaza (heading " +
               number(morning.azimuth) + ", " + number(morning.elevation) + " degrees up)");
}

void check_objects_and_clouds(const rt::NativeDay& day, const rt::DayLight& midnight);
double luma_of(const rt::DayRgb& c)
{
    return (0.2126 * static_cast<double>(std::get<0>(c))) + (0.7152 * static_cast<double>(std::get<1>(c))) +
           (0.0722 * static_cast<double>(std::get<2>(c)));
}

void check_light()
{
    const rt::NativeDay day = rt::fit_native_day(
        {.sun = {0.3214F, 0.7660F, 0.5567F}, .have_sun = true, .from_bake = true, .state = rt::TodState::kAfternoon});
    // from noon to midnight: the direct light and the sky darken; the lamps and the stars only come with the night
    double last_sky = 2.0;
    double last_direct = 2.0;
    bool darkening = true;
    bool sky_darkening = true;
    for (double hours = 12.0; hours <= 23.99; hours += 0.05) {
        const rt::DayLight light = rt::day_light_at(day, hours);
        // (the sky's light never brightens into the night: the night's floor comes in while the twilight is still
        // brighter than it)
        // (round S: once the twilight is gone the rising moon's sky lights the night - the check ends there)
        const double sky = std::get<1>(light.sky);
        if (rt::heading_of(light.sun).elevation < -10.0) {
            break;
        }
        sky_darkening = sky_darkening && sky <= last_sky + 1e-6;
        if (sky > last_sky + 1e-6) {
            std::printf("  (the sky's light rises at %.2f h: %.5f -> %.5f, the sun %.2f up)\n", hours, last_sky, sky,
                        rt::heading_of(light.sun).elevation);
        }
        last_sky = sky;
        if (!light.moonlit) {
            darkening = darkening && light.direct <= last_direct + 1e-6;
            last_direct = light.direct;
        }
    }
    expect(darkening, "noon to dusk: the sun's light never brightens");
    expect(sky_darkening, "noon to the twilight's end: the sky's light never brightens");
    const rt::DayLight noon = rt::day_light_at(day, rt::preset_hours({.preset = rt::TodPreset::kNoon}, day));
    const rt::DayLight dusk = rt::day_light_at(day, rt::preset_hours({.preset = rt::TodPreset::kDusk}, day));
    const rt::DayLight dawn = rt::day_light_at(day, rt::preset_hours({.preset = rt::TodPreset::kDawn}, day));
    const rt::DayLight midnight = rt::day_light_at(day, rt::preset_hours({.preset = rt::TodPreset::kNight}, day));
    expect(noon.lamps == 0.0F && noon.direct > 0.9F && !noon.moonlit,
           "noon: sunlit, no lamps (direct " + number(noon.direct) + ")");
    expect(std::abs(rt::heading_of(dusk.sun).elevation - rt::kDuskElevation) < 1e-3 &&
               std::abs(rt::heading_of(dawn.sun).elevation - rt::kDuskElevation) < 1e-3 && dusk.hours > 12.0 &&
               dawn.hours < 12.0,
           "dusk and dawn: the sun 3 degrees up, setting and rising (" + number(dusk.hours) + ", " + number(dawn.hours) + ")");
    expect(dusk.direct < noon.direct && std::get<0>(dusk.direct_tint) > std::get<2>(dusk.direct_tint) &&
               dusk.illuminance_lux > static_cast<float>(rt::kLampsOnLux) && dusk.lamps == 0.0F,
           "dusk: the sun weaker and warm, " + number(dusk.illuminance_lux) + " lux - the lamps' photocells still off");
    // (round S) the physical moon: the full moon's light on the ground, its colour the sun's reflected (not blue)
    const double unit = rt::unit_illuminance();
    const double moon_sine = std::max(0.0F, std::get<1>(midnight.light));
    const double moon_lux = luma_of(midnight.sun_light) * moon_sine * unit;
    expect(midnight.moonlit && midnight.lamps == 1.0F && midnight.stars == 1.0F && midnight.moon_disc == 1.0F &&
               moon_lux > 0.1 && moon_lux < 0.3 &&
               (std::get<0>(midnight.light) * std::get<0>(midnight.moon)) + (std::get<1>(midnight.light) * std::get<1>(midnight.moon)) + (std::get<2>(midnight.light) * std::get<2>(midnight.moon)) > 0.9999F,
           "midnight: moonlit - the full moon " + number(moon_lux) + " lux on the ground (0.1 - 0.3), lamps on");
    expect(std::get<0>(midnight.direct_tint) >= std::get<2>(midnight.direct_tint) &&
               std::get<0>(rt::moon_irradiance(rt::kMoonFullAge)) > std::get<2>(rt::moon_irradiance(rt::kMoonFullAge)),
           "midnight: the moonlight not blue - the sun's light reflected, a little redder (tint " +
               number(std::get<0>(midnight.direct_tint)) + " / " + number(std::get<2>(midnight.direct_tint)) + ")");
    const double ratio = 1.0 / luma_of(rt::moon_irradiance(rt::kMoonFullAge));
    expect(ratio > 3.0e5 && ratio < 6.0e5, "the sun : the full moon at the top " + number(ratio) + " (about 4 x 10^5)");
    const double quarter = rt::moon_phase_law(90.0);
    expect(rt::moon_phase_law(0.0) == 1.0 && quarter > 0.06 && quarter < 0.12 && rt::moon_phase_law(180.0) < 1e-3,
           "the moon's phase law: 1 full, " + number(quarter) + " at a quarter, nothing new");
    const rt::DayLight new_moon = rt::day_light_at(day, rt::kNightHours, {.moon_age = 0.0});
    expect(!new_moon.moonlit && new_moon.illuminance_lux > 0.001F && new_moon.illuminance_lux < 0.004F,
           "a new moon's midnight: the night sky's own light alone, " + number(new_moon.illuminance_lux) + " lux");
    expect(midnight.illuminance_lux > 10.0F * new_moon.illuminance_lux,
           "the full moon's night " + number(midnight.illuminance_lux) + " lux, far brighter than a new moon's");
    // (round L) a cover's meaning: "a quarter of the sky covered" (2 oktas) blocks the sun about as often as the sky is
    // covered - the share of the columns with cloud (overhead transmittance under 0.9: the drawn sky check's "covered")
    // near the cover, and the mean beam of a 39-degree sun near 1 - cover (a little lower: a slant path meets more)
    for (const float cover : {0.25F, 0.5F}) {
        const std::vector<double> depths = rt::cloud_column_depths(cover);
        std::size_t clouded = 0;
        for (const double tau : depths) {
            clouded += std::exp(-tau) < 0.9 ? 1 : 0;
        }
        const double share = static_cast<double>(clouded) / static_cast<double>(std::max<std::size_t>(depths.size(), 1));
        const double beam = rt::cloud_layer_light(cover, std::sin(39.0 * std::numbers::pi / 180.0)).beam;
        expect(std::abs(share - static_cast<double>(cover)) < 0.1 && beam > 0.85 - static_cast<double>(cover) &&
                   beam < 1.05 - static_cast<double>(cover),
               "a cover of " + number(cover) + ": " + number(share) + " of the columns clouded, a 39-degree sun's beam " +
                   number(beam) + " (1 - cover " + number(1.0 - static_cast<double>(cover)) + ")");
    }
    // (round S) the clouds dim the light: the direct light by the deck's beam, the rest its diffuse light
    for (const float cover : {0.5F, 1.0F}) {
        const rt::DayLight cloudy = rt::day_light_at(day, noon.hours, {.cloud_cover = cover});
        const rt::CloudLayerLight layer =
            rt::cloud_layer_light(cover, std::sin(rt::heading_of(noon.sun).elevation * std::numbers::pi / 180.0));
        const double kept = luma_of(cloudy.sun_light) / luma_of(noon.sun_light);
        expect(std::abs(kept - layer.beam) < 1e-3 && std::abs(cloudy.cloud_beam - layer.beam) < 1e-4 &&
                   cloudy.illuminance_lux < noon.illuminance_lux && cloudy.illuminance_lux > 0.05F * noon.illuminance_lux &&
                   luma_of(cloudy.sky_light) > 0.0,
               "clouds " + number(cover) + ": the direct light x " + number(kept) + " (the deck's beam " +
                   number(layer.beam) + ", optical depth " + number(layer.mean_depth) + "), the ground " +
                   number(cloudy.illuminance_lux / noon.illuminance_lux) + " of the clear day's");
        if (cover == 1.0F) {
            expect(layer.beam < 0.01 && cloudy.illuminance_lux < 0.5F * noon.illuminance_lux,
                   "overcast: no sun through the deck (" + number(layer.beam) + "), the light " +
                       number(cloudy.illuminance_lux) + " lux, under half the clear day's");
        }
    }
    // (round S) the pre-exposure: night held near the day's values, divided out by the meter
    rt::DayLight exposed = midnight;
    rt::pre_expose(&exposed);
    rt::DayLight day_exposed = noon;
    rt::pre_expose(&day_exposed);
    expect(day_exposed.pre_exposure == 1.0F && exposed.pre_exposure > 1000.0F &&
               exposed.pre_exposure <= static_cast<float>(rt::kMostPreExposure) &&
               std::abs(luma_of(exposed.sun_light) / luma_of(midnight.sun_light) - exposed.pre_exposure) <
                   1e-3 * exposed.pre_exposure,
           "the pre-exposure: 1 by day, " + number(exposed.pre_exposure) + " at midnight (the light x it)");
    expect(midnight.blend == rt::TodBlend{.from = rt::TodState::kNight, .to = rt::TodState::kNight},
           "midnight: the original's night state");
    // the original's states blended without a jump: their weights along the elevation, both sides of noon
    for (const bool after : {false, true}) {
        double worst = 0.0;
        std::array<double, rt::kTodStates> last{};
        bool first = true;
        for (double elevation = 40.0; elevation >= -20.0; elevation -= 0.05) {
            const rt::TodBlend blend = rt::tod_blend(elevation, after);
            std::array<double, rt::kTodStates> weights{};
            core::at(weights, static_cast<std::size_t>(blend.from)) += 1.0 - blend.fraction;
            core::at(weights, static_cast<std::size_t>(blend.to)) += blend.fraction;
            if (!first) {
                for (std::size_t i = 0; i < weights.size(); ++i) {
                    worst = std::max(worst, std::abs(core::at(weights, i) - core::at(last, i)));
                }
            }
            last = weights;
            first = false;
        }
        expect(worst < 0.02, std::string(after ? "evening" : "morning") +
                                 ": the original's states' weights change smoothly (worst step " + number(worst) + ")");
    }
    // the sky's light: brighter the higher the sun, none deep in the night
    bool rising = true;
    for (double elevation = -20.0; elevation < 90.0; elevation += 1.0) {
        rising = rising && rt::sky_light_at(elevation + 1.0) >= rt::sky_light_at(elevation);
    }
    expect(rising && std::abs(rt::sky_light_at(90.0) - 1.0) < 1e-12 && rt::sky_light_at(-20.0) < 1e-3,
           "the sky's light rises with the sun (overhead 1, " + number(rt::sky_light_at(-20.0)) + " at -20)");
    expect(rt::sun_light_at(-5.0) < 1e-6 && rt::sun_light_at(10.0) < rt::sun_light_at(50.0),
           "the sun's light: none below the horizon, more the higher it is");
    check_objects_and_clouds(day, midnight);
}

// (added for the night's objects and clouds) What isn't relit darkens as the level does; the clouds at night are lit by
// the night sky alone, and nothing jumps over the dusk.
void check_objects_and_clouds(const rt::NativeDay& day, const rt::DayLight& midnight)
{
    const rt::DayLight own = rt::day_light_at(day, day.hours);
    const rt::DayRgb own_surface = own.bounce;
    const rt::DayRgb night_surface = midnight.bounce;
    const rt::DayRgb off = rt::DayLight{}.bounce;
    expect(off == rt::DayRgb{1.0F, 1.0F, 1.0F}, "the lighting state's bounce without the clock: 1");
    expect(std::abs(std::get<1>(own_surface) - 1.0F) < 1e-3F, "the bounce at the level's own time: 1 (" +
                                                                    number(std::get<1>(own_surface)) + ")");
    expect(std::get<1>(night_surface) > 0.0F && std::get<1>(night_surface) < 0.05F,
           "the bounce at midnight: the moon's - physical, far darker than the original's night (" +
               number(std::get<1>(night_surface)) + ")");

    // (the one lighting state) the direct light's colour is its strength x tint; the sun sharp, the moon soft
    for (const rt::DayLight* light : {&own, &midnight}) {
        bool product = true;
        for (std::size_t ch = 0; ch < 3; ++ch) {
            product = product && std::abs(core::at(light->light_colour, ch) -
                                          (light->direct * core::at(light->direct_tint, ch))) < 1e-6F;
        }
        expect(product, "the lighting state: light_colour = direct x direct_tint");
    }
    // (round S - one sun and one moon) their real sizes, from the one place
    expect(own.light_radius == rt::kSunRadiusDegrees && !own.moonlit && std::abs(rt::kSunRadiusDegrees - 0.2667F) < 1e-3F,
           "the lighting state: the sun's real radius by day (" + number(rt::kSunRadiusDegrees) + " degrees)");
    expect(midnight.moonlit && midnight.light_radius == rt::kMoonRadiusDegrees &&
               std::abs(rt::kMoonRadiusDegrees - 0.259F) < 2e-3F,
           "the lighting state: the moon's real radius at night (" + number(rt::kMoonRadiusDegrees) + " degrees)");
    expect(std::get<1>(midnight.light_colour) < 0.3F, "the lighting state: the moon weak (" +
                                                          number(std::get<1>(midnight.light_colour)) + ")");
    const rt::CloudLight none = rt::cloud_light(rt::DayLight{});
    expect(!none.clock && none.light == rt::DayRgb{1.0F, 1.0F, 1.0F}, "cloud_light without the clock: the sky pass's sun");
    const rt::CloudLight at_own = rt::cloud_light(own);
    expect(at_own.clock && at_own.light == rt::DayRgb{1.0F, 1.0F, 1.0F} && same_direction(at_own.toward, own.sun),
           "cloud_light at the level's own time: the sun whole");
    const rt::CloudLight night = rt::cloud_light(midnight);
    expect(same_direction(night.toward, midnight.moon) && std::get<1>(night.light) > 0.0F &&
               std::get<1>(night.light) < 1e-5F,
           "cloud_light at midnight: the moon's light (" + number(std::get<1>(night.light)) + " of the sun's)");
}

void check_settings()
{
    rt::TodChoice choice;
    expect(rt::parse_tod("level", &choice) && choice.preset == rt::TodPreset::kLevel, "tod=level");
    expect(rt::parse_tod(" Dusk ", &choice) && choice.preset == rt::TodPreset::kDusk, "tod=Dusk (any case)");
    expect(rt::parse_tod("07:30", &choice) && choice.preset == rt::TodPreset::kClock && choice.hours == 7.5F &&
               rt::tod_text(choice) == "07:30",
           "tod=07:30, written back the same");
    expect(rt::parse_tod("7:05", &choice) && choice.hours > 7.08F && choice.hours < 7.09F, "tod=7:05");
    const rt::TodChoice kept = choice;
    expect(!rt::parse_tod("24:00", &choice) && !rt::parse_tod("12:60", &choice) && !rt::parse_tod("12:5", &choice) &&
               !rt::parse_tod("midday", &choice) && !rt::parse_tod("", &choice) && choice == kept,
           "tod: anything else refused, the choice kept");
    std::vector<rt::TodLevel> levels;
    expect(rt::parse_tod_levels("NO:night, AU:dusk,", &levels) && levels.size() == 2 && levels.front().level == "NO" &&
               levels.front().choice.preset == rt::TodPreset::kNight && levels.back().choice.preset == rt::TodPreset::kDusk,
           "tod_levels=NO:night, AU:dusk");
    levels.clear();
    expect(!rt::parse_tod_levels("NO:night,AU", &levels) && levels.size() == 1, "tod_levels: a bad entry stops it");
    rt::TodSettings settings;
    expect(!rt::tod_may_run(settings), "the defaults: the clock never runs");
    settings.levels = {{.level = "NO", .choice = {.preset = rt::TodPreset::kNight}}};
    expect(rt::tod_may_run(settings), "a level's own time: it may");
    const auto hash = [](const char* name) { return std::string(name) == "NO" ? 7U : 9U; };
    expect(rt::tod_choice_for(settings, 7U, hash).preset == rt::TodPreset::kNight &&
               rt::tod_choice_for(settings, 8U, hash).preset == rt::TodPreset::kLevel,
           "a level listed gets its own, another the setting's");
    settings.cycle_minutes = 0.0F;
    rt::set_tod_settings(settings);
    expect(rt::tod_settings().cycle_minutes == rt::kLeastCycleMinutes, "a day at least a minute long");
    // the published light: numbered on change only
    rt::set_day_light({.on = true, .lamps = 1.0F});
    const uint64_t serial = rt::day_light().serial;
    rt::set_day_light({.on = true, .lamps = 1.0F});
    const uint64_t same = rt::day_light().serial;
    rt::set_day_light({});
    expect(same == serial && rt::day_light().serial == serial + 1 && !rt::day_light().on,
           "the published light numbered when it changes, not otherwise");
    // (round LD4b) a sealed interior: the sun, the moon, the sky and the stars light nothing while the level's file says
    // so - whenever the clock publishes, and the moment it is said - the lamps' switch and the clock's time untouched
    rt::DayLight bright{.on = true, .hours = 12.0, .lamps = 0.5F};
    bright.sun_light = {2.0F, 2.0F, 2.0F};
    bright.sky_light = {0.5F, 0.5F, 0.5F};
    bright.night_sky = {0.1F, 0.1F, 0.1F};
    bright.stars = 1.0F;
    bright.moon_disc = 1.0F;
    rt::set_day_light(bright);
    expect(rt::day_light().sun_light[0] == 2.0F && !rt::outside_none() && rt::sky_pre_exposure() == rt::frame_pre_exposure(),
           "outside lights the level by default");
    rt::set_outside_none(true);
    rt::DayLight sealed = rt::day_light();
    expect(rt::outside_none() && sealed.sun_light[0] == 0.0F && sealed.sky_light[1] == 0.0F && sealed.night_sky[2] == 0.0F &&
               sealed.stars == 0.0F && sealed.moon_disc == 0.0F && sealed.lamps == 0.5F && sealed.hours == 12.0 &&
               rt::sky_pre_exposure() == 0.0F,
           "outside none: no sun, sky, night sky, stars or moon; the lamps' switch and the time kept; the sky's exposure 0");
    rt::set_day_light(bright);
    expect(rt::day_light().sun_light[0] == 0.0F, "outside none: the clock's next publication stays stripped");
    rt::set_outside_none(false);
    expect(rt::day_light().sun_light[0] == 2.0F && rt::day_light().sky_light[0] == 0.5F,
           "outside lights the level again: the clock's light as it was published");
    rt::set_day_light({});
}

// (round ONESUN) One lighting state a frame, in every time-of-day mode: who makes it (light_source), the level's own
// sun's one rule (native_inputs), and what the consumers read of it - the scene's sun (rt_sun.h resolve_scene_sun: the
// shadows', the world surfaces', the air's), the sun's and the sky's light (the lit world's, the objects' key light, the
// clutter's: rt_cel.h CelWorld is this, the pre-exposure divided out) and the frame's pre-exposure - for the clock off
// and on x a level with no light file / a file with a sun / a file without one / a file that says outside none.
void check_one_state()
{
    using rt::LightSource;
    expect(rt::light_source({.level = true, .model_lights = true}) == LightSource::kLevelOwn &&
               rt::light_source({.level = true, .model_lights = true, .clock_wanted = true, .original_holds = true}) ==
                   LightSource::kLevelOwn,
           "the lighting state: the level's own time's wherever the light model lights the level and the clock doesn't");
    expect(rt::light_source({.level = true, .model_lights = true, .clock_wanted = true}) == LightSource::kClock &&
               rt::light_source({.level = true, .clock_wanted = true}) == LightSource::kClock,
           "the lighting state: the clock's where it drives");
    expect(rt::light_source({.level = true}) == LightSource::kNone &&
               rt::light_source({.level = true, .clock_wanted = true, .original_holds = true}) == LightSource::kNone &&
               rt::light_source({.model_lights = true, .clock_wanted = true}) == LightSource::kNone,
           "the lighting state: none without the light model at tod=level (the original's lighting as it is), none "
           "without a level");

    const rt::DayVec file_sun{-0.752F, 0.656F, -0.065F};
    const rt::DayVec game_sun{0.5F, 0.5F, 0.70711F};
    struct Level {
        const char* name;
        bool file_sun;
        bool game_sun;
        bool outside_none;
    };
    constexpr std::array<Level, 5> kLevels{{{"no light file, the game shows a sun", false, true, false},
                                            {"no light file, the game shows none", false, false, false},
                                            {"a file with a sun", true, true, false},
                                            {"a file without a sun", false, true, false},
                                            {"a file that says outside none", true, true, true}}};
    constexpr float kCamera = 604.0F; // (the shop's camera factor the report measured)
    for (const bool clock : {false, true}) {
        for (const Level& level : kLevels) {
            const rt::LightSource source =
                rt::light_source({.level = true, .model_lights = true, .clock_wanted = clock});
            const rt::NativeInputs in = rt::native_inputs({.file_sun = level.file_sun,
                                                           .file_toward = file_sun,
                                                           .game_sun = level.game_sun,
                                                           .game_toward = game_sun},
                                                          rt::TodState::kAfternoon);
            const rt::NativeDay native = rt::fit_native_day(in);
            // (the clock at noon; without it the level's own time)
            rt::DayLight light = rt::day_light_at(native, clock ? rt::kNoonHours : native.hours);
            rt::set_camera_exposure(kCamera);
            light.pre_exposure = rt::pre_exposure_for(light);
            rt::set_outside_none(level.outside_none);
            rt::set_day_light(light);
            const rt::DayLight state = rt::day_light();
            const rt::SceneSun sun = rt::resolve_scene_sun({.baked_scene = 1,
                                                            .baked_found = level.file_sun,
                                                            .baked_toward = file_sun,
                                                            .relight = {.relights = true},
                                                            .clock_set = state.on,
                                                            .clock_toward = state.light,
                                                            .outside_none = rt::outside_none()});
            const std::string what = std::string(clock ? "the clock on" : "tod=level") + ", " + level.name;
            const float pre = rt::frame_pre_exposure();
            const double sun_luma = luma_of(state.sun_light) / pre;
            const double sky_luma = luma_of(state.sky_light) / pre;
            expect(source == (clock ? LightSource::kClock : LightSource::kLevelOwn) && state.on && pre == kCamera &&
                       state.pre_exposure == kCamera,
                   what + ": a lighting state, pre-exposed by the camera (" + number(pre) + ")");
            if (level.outside_none) {
                expect(!sun.found() && sun_luma == 0.0 && sky_luma == 0.0,
                       what + ": no sun for anyone - none traced, no direct light, no sky light");
                continue;
            }
            expect(sun.found() && sun.origin == rt::SunOrigin::kClock && same_direction(sun.toward, state.light) &&
                       sun_luma > 0.1 && sky_luma > 0.0,
                   what + ": one sun - the traced direction is the state's light, its light " + number(sun_luma) +
                       " for the world and the objects alike");
            if (!clock) {
                const rt::DayVec expected = level.file_sun ? file_sun : game_sun;
                const double elevation = std::asin(static_cast<double>(core::at(state.light, 1))) * kDegrees;
                expect(level.file_sun || level.game_sun ? same_direction(state.light, expected, 2e-3)
                                                        : std::abs(elevation - rt::kDefaultSunElevation) < 0.01,
                       what + ": the level's own sun - " +
                           (level.file_sun ? "its file's" : level.game_sun ? "the one the game shows" : "the default day's"));
            }
        }
    }
    rt::set_outside_none(false);
    rt::set_camera_exposure(0.0F);
    rt::set_day_light({});
    expect(rt::frame_pre_exposure() == 1.0F && !rt::day_light().on,
           "no lighting state (the original's lighting as it is): no pre-exposure");
}

} // namespace

// (added by the physical air) The light's unit: a white diffuser under the reference day (the sun 45 degrees up in the
// clear weather's air) - its direct and sky light per unit of the sun's irradiance, the unit's factor, the zenith's
// radiance in it and the sky's horizon over its zenith a quarter turn from the sun (a clear sky's about 1.5 - 4).
void check_unit()
{
    const rt::Aerosol clear = rt::aerosol_for(rt::Weather::kClear);
    const rt::GroundLight day = rt::ground_light(rt::kReferenceElevation, clear);
    const double unit = rt::sky_exposure();
    const rt::MultipleTable table = rt::multiple_table({.steps = 10, .light = 8});
    const rt::Dir sun = rt::sun_direction_at(rt::kReferenceElevation);
    constexpr rt::SkySteps kSteps{.view = 64, .light = 32};
    const auto luma = [](const rt::Rgb& c) {
        return (0.2126 * std::get<0>(c)) + (0.7152 * std::get<1>(c)) + (0.0722 * std::get<2>(c));
    };
    const double zenith = luma(rt::sky_radiance_ms({0.0, 1.0, 0.0}, sun, kSteps, table)) * unit;
    const double horizon =
        luma(rt::sky_radiance_ms({0.0, std::sin(0.02), std::cos(0.02)}, sun, kSteps, table)) * unit;
    expect(day.direct > 0.4 && day.direct < 0.7 && day.sky > 0.05 && day.sky < 0.25 &&
               std::abs(unit - (std::numbers::pi / (day.direct + day.sky))) < 1e-9,
           "the unit's day: direct " + number(day.direct) + ", sky " + number(day.sky) + " of the sun's irradiance; x " +
               number(unit));
    expect(zenith > 0.03 && zenith < 0.3 && horizon / zenith > 1.0 && horizon / zenith < 6.0,
           "the reference day's zenith " + number(zenith) + " of white (a clear sky's 0.05 - 0.2), the horizon " +
               number(horizon / zenith) + " x it a quarter turn from the sun");
}

// (lighting round A2 - one light unit for every level) The light in the global unit: under the reference day (the sun
// 45 degrees up, the clear weather's air) a level surface's light - the sun's per N.L x the sine plus the sky's - is 1
// (a white diffuser shows white); noon brighter, a low sun dimmer, the sun gone under the horizon; the clock's DayLight
// carries the same (sun_light / sky_light) at its time, the moon's and the night's at midnight; and the shadows' one
// direct share (direct_share_now) is the clock's own share now, or the model's at the level's own sun without it.
void check_absolute()
{
    rt::set_aerosol(rt::aerosol_for(rt::Weather::kClear));
    const auto luma = [](const rt::DayRgb& c) {
        return (0.2126 * static_cast<double>(std::get<0>(c))) + (0.7152 * static_cast<double>(std::get<1>(c))) +
               (0.0722 * static_cast<double>(std::get<2>(c)));
    };
    const auto level_light = [&](double elevation) {
        const rt::AbsoluteLight at = rt::absolute_light_at(elevation);
        return (luma(at.sun) * std::max(0.0, std::sin(elevation * std::numbers::pi / 180.0))) + luma(at.sky);
    };
    const double reference = level_light(rt::kDefaultSunElevation);
    const double noon = level_light(75.0);
    const double low = level_light(5.0);
    const double gone = luma(rt::absolute_light_at(-5.0).sun);
    expect(std::abs(reference - 1.0) < 0.02 && noon > reference && low < 0.3 * reference && gone == 0.0,
           "the global unit: a level surface's light under the reference day " + number(reference) + " (1: white), at 75 "
               "degrees " + number(noon) + ", at 5 degrees " + number(low) + ", the sun under the horizon " + number(gone));
    rt::NativeDay native = rt::fit_native_day({.sun = {0.0F, 0.7071F, 0.7071F}, .have_sun = true, .from_bake = true});
    const rt::DayLight own = rt::day_light_at(native, native.hours);
    const rt::AbsoluteLight own_at = rt::absolute_light_at(rt::kDefaultSunElevation);
    const rt::DayLight midnight = rt::day_light_at(native, 0.0);
    expect(std::abs(luma(own.sun_light) - luma(own_at.sun)) < 0.02 * luma(own_at.sun) && midnight.moonlit &&
               luma(midnight.sun_light) > 0.0 && luma(midnight.sun_light) < 1e-5 * luma(own_at.sun) &&
               luma(midnight.sky_light) > 0.0 && luma(midnight.sky_light) < 1e-5 * luma(own_at.sky),
           "the clock's light in the global unit: at the level's own time its sun " + number(luma(own.sun_light)) +
               " (the table's " + number(luma(own_at.sun)) + "); at midnight the moon's " +
               number(luma(midnight.sun_light)) + ", the night sky's " + number(luma(midnight.sky_light)));
    // the one direct share
    rt::DayLight off;
    const float without = rt::direct_share_now(off, true, rt::kDefaultSunElevation);
    const float sunless = rt::direct_share_now(off, false, rt::kDefaultSunElevation);
    const float with = rt::direct_share_now(own, true, rt::kDefaultSunElevation);
    expect(std::abs(without - rt::direct_share_at(rt::kDefaultSunElevation)) < 1e-6F && sunless == 0.0F &&
               std::abs(with - without) < 0.02F,
           "one direct share: without the clock the model's at the level's sun " + number(without) + " (none without one: " +
               number(sunless) + "), with it the clock's now at the same sun " + number(with) + "; at midnight (the moon's) " +
               number(rt::direct_share_now(midnight, true, 45.0)));
}

int main()
{
    tests::no_error_dialogs();
    check_unit();
    check_absolute(); // (lighting round A2)
    check_path();
    check_native();
    check_light();
    check_settings();
    check_one_state(); // (round ONESUN)
    if (failures() != 0) {
        std::printf("%d check(s) failed\n", failures());
        return 1;
    }
    std::printf("daylight_check: all checks passed\n");
    return 0;
}
