// NOT ORIGINAL - the Look panel's settings (settings_look.h).

#include "engine/config/settings_look.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_model.h"

namespace config::look {

namespace {

constexpr const char* kSectionKey = "Graphics";

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Settings the renderer changes while it runs that the panel leaves out, and why.
struct LeftOut {
    const char* key;
    const char* why;
};
constexpr std::array kLeftOut = std::to_array<LeftOut>({
    {.key = "ray_tracing", .why = "the look itself (Options: Classic or Enhanced), not a part of it"},
    {.key = "rt_lights_strength", .why = "the path-traced lamps take their light from the light file (the Lights mode)"},
    {.key = "rt_lights_emissive", .why = "as rt_lights_strength"},
    {.key = "rt_lights_shadowed", .why = "every path-traced lamp is shadowed"},
    {.key = "rt_lights_max", .why = "ReSTIR samples every lamp"},
    {.key = "rt_shadow_rays", .why = "nothing to see in it with the denoiser"},
    {.key = "tod_levels", .why = "a level's own time is its look's tod"},
    {.key = "rt_grade_levels", .why = "a level's own grade is its look's rt_grade"},
    {.key = "rt_grade_lut", .why = "a file's path"},
    {.key = "rt_fog_steps", .why = "rt_fog_quality's, by hand"},
    {.key = "rt_ao", .why = "only where a view isn't lit per surface"},
    {.key = "rt_ao_rays", .why = "rt_ao's"},
    {.key = "rt_ao_denoise", .why = "rt_ao's"},
    {.key = "rt_gi", .why = "only where a view isn't lit per surface"},
    {.key = "rt_gi_rays", .why = "rt_gi's"},
    {.key = "rt_gi_distance", .why = "rt_gi's"},
    {.key = "rt_gi_denoise", .why = "rt_gi's"},
    {.key = "paint_trails", .why = "a game mode"},
    {.key = "paint_trail_scale", .why = "paint_trails'"},
    {.key = "paint_trail_colour", .why = "paint_trails'"},
});

const Setting* setting_of(const std::string& key)
{
    const int index = find(kSectionKey, key.c_str());
    return index < 0 ? nullptr : &core::at(settings(), static_cast<std::size_t>(index));
}

bool is_slider(Shape shape) { return shape == Shape::kSlider || shape == Shape::kSteps || shape == Shape::kAutoSlider; }

} // namespace

const char* section_name(Section section)
{
    switch (section) {
    case Section::kTime:
        return "TIME OF DAY";
    case Section::kSky:
        return "SKY AND AIR";
    case Section::kColour:
        return "EXPOSURE AND COLOUR";
    case Section::kCamera:
        return "CAMERA";
    case Section::kWater:
        return "WATER";
    case Section::kWeather:
        return "WEATHER";
    case Section::kStreet:
        return "PLANTS AND STREET";
    case Section::kSurfaces:
        return "SURFACES";
    case Section::kStyle:
        return "ART STYLE";
    case Section::kLight:
        return "LIGHT";
    }
    return "";
}

const std::vector<Knob>& knobs()
{
    using S = Section;
    using P = Shape;
    // key, section, a level can have its own, control, range
    static const std::vector<Knob> table = {
        {"tod", S::kTime, true, P::kTime},
        {"tod_moon", S::kTime, true},
        {"tod_cycle", S::kTime, false},
        {"tod_cycle_minutes", S::kTime, false, P::kSteps, 1.0F, 240.0F},
        {"rt_sun", S::kTime, false},

        {"rt_sky", S::kSky, false},
        {"rt_sky_model", S::kSky, false},
        {"rt_clouds", S::kSky, false},
        {"rt_cloud_coverage", S::kSky, true, P::kAutoSlider, 0.0F, 1.0F},
        {"rt_cloud_shadows", S::kSky, false},
        {"rt_cloud_quality", S::kSky, false},
        {"rt_fog", S::kSky, false},
        {"rt_fog_air", S::kSky, true},
        {"rt_fog_haze", S::kSky, true},
        {"rt_fog_density", S::kSky, true, P::kSlider, 0.0F, 8.0F},
        {"rt_fog_height", S::kSky, true, P::kSteps, 0.0F, 3000.0F},
        {"rt_fog_mode", S::kSky, false},
        {"rt_fog_god_rays", S::kSky, false},
        {"rt_fog_quality", S::kSky, false},

        {"rt_exposure", S::kColour, true, P::kSlider, -4.0F, 4.0F},
        {"rt_exposure_adapt", S::kColour, false},
        {"rt_local_exposure", S::kColour, true},
        {"rt_white_balance", S::kColour, true},
        {"rt_tonemap", S::kColour, true},
        {"rt_white_point", S::kColour, true, P::kSlider, 1.0F, 8.0F},
        {"rt_contrast", S::kColour, true, P::kSlider, 0.5F, 2.0F},
        {"rt_saturation", S::kColour, true, P::kSlider, 0.0F, 2.0F},
        {"rt_grade", S::kColour, true},
        {"rt_grade_strength", S::kColour, true, P::kSlider, 0.0F, 1.0F},
        {"rt_grade_vignette", S::kColour, true, P::kSlider, 0.0F, 1.0F},
        {"rt_grade_grain", S::kColour, true, P::kSlider, 0.0F, 1.0F},

        {"rt_bloom", S::kCamera, false},
        {"rt_lens_dirt", S::kCamera, false},
        {"rt_motion_blur", S::kCamera, false},
        {"rt_motion_blur_strength", S::kCamera, false, P::kSlider, 0.0F, 1.0F},
        {"rt_dof", S::kCamera, false},
        {"rt_dof_strength", S::kCamera, false, P::kSlider, 0.7F, 8.0F},

        {"rt_water", S::kWater, false},
        {"rt_water_clarity", S::kWater, true, P::kSlider, 0.25F, 4.0F},
        {"rt_water_foam", S::kWater, true, P::kSlider, 0.0F, 2.0F},
        {"rt_water_tint", S::kWater, true, P::kAutoColour},
        {"rt_water_geometry", S::kWater, false, P::kPlain, 0.0F, 0.0F, "Moving surface"},

        {"rt_wind", S::kWeather, true, P::kAutoSlider, 0.0F, 20.0F},
        {"rain", S::kWeather, true, P::kSlider, 0.0F, 150.0F},
        {"snow", S::kWeather, true},
        {"snow_depth", S::kWeather, true, P::kSlider, 1.0F, 24.0F},
        {"snowfall", S::kWeather, true},
        {"snow_trail_quality", S::kWeather, false},

        {"grass", S::kStreet, false},
        {"grass_density", S::kStreet, true, P::kSlider, 0.25F, 4.0F},
        {"grass_height", S::kStreet, true, P::kSlider, 0.25F, 3.0F},
        {"rt_decals", S::kStreet, false},
        {"rt_decals_density", S::kStreet, true, P::kSlider, 0.25F, 4.0F},
        {"clutter", S::kStreet, false},
        {"clutter_density", S::kStreet, true, P::kSlider, 0.25F, 4.0F},

        {"rt_pbr", S::kSurfaces, false},
        {"rt_pbr_objects", S::kSurfaces, false},
        {"rt_detail", S::kSurfaces, false},
        {"rt_relief", S::kSurfaces, false},
        {"rt_characters", S::kSurfaces, false, P::kPlain, 0.0F, 0.0F, "Skin, cloth and hair"},
        {"rt_reflections", S::kSurfaces, false},
        {"building_relief", S::kSurfaces, false},
        {"building_relief_strength", S::kSurfaces, false, P::kSlider, 0.25F, 2.0F},
        {"rt_tessellation", S::kSurfaces, false},
        {"rt_tess_smooth", S::kSurfaces, false},
        {"rt_tess_smooth_strength", S::kSurfaces, false, P::kSlider, 0.0F, 1.0F},

        {"rt_style", S::kStyle, true},
        {"rt_style_strength", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_smooth", S::kStyle, true, P::kSlider, 0.0F, 8.0F},
        {"rt_style_bands", S::kStyle, true, P::kSteps, 0.0F, 12.0F},
        {"rt_style_outlines", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_outline_width", S::kStyle, true, P::kSlider, 0.0F, 4.0F},
        {"rt_style_saturation", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_cel_bands", S::kStyle, true, P::kSteps, 2.0F, 4.0F},
        {"rt_cel_shadow_colour", S::kStyle, true, P::kColour, 0.0F, 0.0F, "Shadow colour"},
        {"rt_cel_rim", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_cel_outline_width", S::kStyle, true, P::kSlider, 0.0F, 4.0F},
        {"rt_cel_flatten", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_comic_halftone", S::kStyle, true, P::kSlider, 0.0F, 16.0F},
        {"rt_style_sketch_hatch", S::kStyle, true, P::kSlider, 2.0F, 16.0F},
        {"rt_style_sketch_wash", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_paper", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_grain", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_vignette", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_noir_contrast", S::kStyle, true, P::kSlider, 0.5F, 4.0F},
        {"rt_style_noir_dark", S::kStyle, true, P::kColour, 0.0F, 0.0F, "Noir shadows"},
        {"rt_style_noir_light", S::kStyle, true, P::kColour, 0.0F, 0.0F, "Noir lights"},
        {"rt_style_thermal_focus", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_watercolour_bleed", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_watercolour_flow", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_watercolour_granulation", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_watercolour_edges", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_watercolour_paper", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_watercolour_outlines", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_vhs_fisheye", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_vhs_bleed", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_vhs_wobble", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_vhs_noise", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_vhs_scanlines", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_vhs_saturation", S::kStyle, true, P::kSlider, 0.0F, 2.0F},
        {"rt_style_vhs_overlay", S::kStyle, true},
        {"rt_fisheye_strength", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_fisheye_vignette", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_fisheye_circle", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_retro_lines", S::kStyle, true, P::kSteps, 60.0F, 720.0F},
        {"rt_style_retro_bits", S::kStyle, true, P::kSteps, 2.0F, 8.0F},
        {"rt_style_retro_dither", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_retro_snap", S::kStyle, true, P::kSlider, 0.0F, 1.0F},
        {"rt_style_retro_affine", S::kStyle, true, P::kSlider, 0.0F, 1.0F},

        {"rt_lights", S::kLight, false},
        {"rt_shadows", S::kLight, false},
        {"rt_shadow_objects", S::kLight, false, P::kPlain, 0.0F, 0.0F, "Skater and object shadows"},
    };
    return table;
}

const Knob* knob_of(const std::string& key)
{
    const std::string wanted = lower(key);
    const auto found = std::ranges::find_if(knobs(), [&wanted](const Knob& knob) { return lower(knob.key) == wanted; });
    return found == knobs().end() ? nullptr : &*found;
}

Look checked(const Look& asked, std::string* dropped)
{
    Look kept;
    const auto drop = [dropped](const std::string& line) {
        if (dropped != nullptr) {
            *dropped += (dropped->empty() ? "" : "\n") + line;
        }
    };
    for (const auto& [key, value] : asked) {
        const Knob* knob = knob_of(key);
        if (knob == nullptr || !knob->per_level) {
            drop(key + ": not a setting a level can have for itself");
        }
    }
    for (const Knob& knob : knobs()) {
        const auto found = std::ranges::find_if(asked, [&knob](const auto& each) { return lower(each.first) == lower(knob.key); });
        const Setting* setting = setting_of(knob.key);
        if (!knob.per_level || setting == nullptr || found == asked.end()) {
            continue;
        }
        std::string normal;
        std::string why;
        if (live::check_value(*setting, found->second, &normal, &why)) {
            kept.emplace_back(knob.key, normal);
        } else {
            drop(why);
        }
    }
    return kept;
}

IniValues slots(const Look& look)
{
    IniValues values;
    for (const auto& [key, value] : look) {
        values[ini_slot(kSectionKey, key.c_str())] = value;
    }
    return values;
}

IniValues with_level_look(const IniValues& ini, const IniValues& level_look)
{
    if (level_look.empty()) {
        return ini;
    }
    const auto wanted = ini.find(ini_slot(kSectionKey, "level_looks"));
    if ((wanted != ini.end() && !truthy(wanted->second)) || levels::look_of(ini) == 0) {
        return ini;
    }
    IniValues over = ini;
    for (const auto& [slot, value] : level_look) {
        over[slot] = value;
    }
    return over;
}

std::string check_table()
{
    std::string problems;
    const auto add = [&problems](const std::string& line) { problems += line + "\n"; };
    std::set<std::string> seen;
    for (const Knob& knob : knobs()) {
        const std::string name = std::string("look panel: ") + knob.key;
        const Setting* setting = setting_of(knob.key);
        if (setting == nullptr || setting->retired != nullptr) {
            add(name + " isn't a setting in use");
            continue;
        }
        if (!seen.insert(lower(knob.key)).second) {
            add(name + " is there twice");
        }
        if (knob.label == nullptr && setting->label == nullptr) {
            add(name + " has no name");
        }
        if (setting->apply != Apply::kLive && setting->apply != Apply::kReload) {
            add(name + " doesn't change while the game runs");
        }
        if (knob.per_level && (setting->apply != Apply::kLive || setting->effect == Effect::kNone)) {
            add(name + " can't be a level's own: the renderer doesn't change it at once");
        }
        if (is_slider(knob.shape)) {
            char* end = nullptr;
            const double fallback = std::strtod(setting->fallback, &end);
            const bool number = end != setting->fallback;
            if (!(knob.most > knob.least)) {
                add(name + " is a slider with no range");
            } else if (number && (fallback < static_cast<double>(knob.least) || fallback > static_cast<double>(knob.most))) {
                add(name + "'s default is off its slider");
            }
        }
        if ((knob.shape == Shape::kAutoSlider || knob.shape == Shape::kAutoColour) &&
            std::string(setting->fallback) != "auto") {
            add(name + " has no auto");
        }
        if (knob.shape == Shape::kPlain && setting->choices.empty()) {
            add(name + " has neither choices nor a range");
        }
    }
    for (const LeftOut& each : kLeftOut) {
        if (setting_of(each.key) == nullptr) {
            add(std::string("look panel: left out ") + each.key + " isn't a setting");
        }
        if (!seen.insert(lower(each.key)).second) {
            add(std::string("look panel: ") + each.key + " is offered and left out");
        }
    }
    for (const Setting& setting : settings()) {
        if (setting.retired == nullptr && lower(setting.section) == lower(kSectionKey) && setting.apply == Apply::kLive &&
            setting.effect != Effect::kNone && !seen.contains(lower(setting.key))) {
            add(std::string("look panel: ") + setting.key + " is neither offered nor left out");
        }
    }
    return problems;
}

} // namespace config::look
