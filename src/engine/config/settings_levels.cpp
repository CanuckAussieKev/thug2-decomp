// NOT ORIGINAL - the graphics levels' tables and what reads them (settings_levels.h).

#include "engine/config/settings_levels.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/config/settings_text.h"

namespace config::levels {

namespace {

namespace t = config::text;

constexpr const char* N = nullptr; // (no value at this level)

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool as_number(const std::string& text, double* out)
{
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

const Setting* setting_of(const char* key)
{
    const int index = find("Graphics", key);
    return index < 0 ? nullptr : &core::at(settings(), index);
}

// The graphics settings of the Style group: the art styles' and the colour grade's.
std::vector<const char*> style_members()
{
    std::vector<const char*> members;
    for (const Setting& setting : settings()) {
        if (setting.group == config::Group::kStyle) {
            members.push_back(setting.key);
        }
    }
    for (const char* key : {"rt_grade", "rt_grade_strength", "rt_grade_vignette", "rt_grade_grain"}) {
        members.push_back(key);
    }
    return members;
}

std::vector<Group> make_groups()
{
    // Each row: the key, then its value at Off (the original's look: the original renderer at the best its own launcher
    // offered - every effect of ours off, its high-quality shadow and anti-aliasing on), Low, Medium, High, Ultra. The tables are costed:
    // Low runs on any ray tracing GPU, Medium well on a mid one, Ultra is the best the game offers (today's Ultra preset
    // and defaults). A knob only an effect uses is blank below the level that has the effect on.
    return {
        {.id = "lighting",
         .name = t::kGfxLighting,
         .level_key = "level_lighting",
         .rows = {{"ray_tracing", {"0", "1", "1", "1", "1"}},
                  {"rt_lights", {"0", "auto", "auto", "auto", "auto"}},
                  {"rt_lights_shadowed", {N, "1", "2", "4", "4"}},
                  {"rt_ao", {"0", "0", "1", "1", "1"}},
                  {"rt_ao_rays", {N, N, "1", "2", "4"}},
                  {"rt_gi", {"0", "0", "0", "1", "1"}},
                  {"rt_gi_rays", {N, N, N, "2", "4"}}},
         .members = {"ray_tracing", "rt_lights", "rt_lights_strength", "rt_lights_shadowed", "rt_lights_max",
                     "rt_lights_emissive", "rt_ao", "rt_ao_rays", "rt_gi", "rt_gi_rays", "rt_gi_distance"}},
        {.id = "shadows",
         .name = t::kGfxShadows,
         .level_key = "level_shadows",
         .rows = {{"rt_shadows", {"0", "1", "1", "1", "1"}},
                  {"rt_shadow_objects", {N, "0", "1", "1", "1"}},
                  {"rt_shadow_rays", {N, "1", "1", "2", "4"}},
                  // (the original's best: its launcher's high-quality skater shadow - options & 2)
                  {"HQShadows", {"1", N, N, N, N}}},
         .members = {"rt_shadows", "rt_shadow_objects", "rt_shadow_rays", "HQShadows"}},
        {.id = "reflections",
         .name = t::kGfxReflections,
         .level_key = "level_reflections",
         .rows = {{"rt_water", {"0", "1", "1", "1", "1"}},
                  {"rt_water_geometry", {N, "0", "1", "1", "1"}},
                  {"rt_reflections", {"0", "0", "0", "1", "1"}},
                  // (the weather's wind: only what Classic turns off reads it - its default there)
                  {"rt_wind", {"auto", N, N, N, N}}},
         .members = {"rt_reflections", "rt_water", "rt_water_geometry", "rt_wind", "rt_water_clarity", "rt_water_foam",
                     "rt_water_tint"}},
        {.id = "sky",
         .name = t::kGfxSky,
         .level_key = "level_sky",
         .rows = {{"rt_sky", {"0", "1", "1", "1", "1"}},
                  {"rt_sun", {"0", "1", "1", "1", "1"}},
                  {"rt_sky_model", {"0", "0", "1", "1", "1"}},
                  {"rt_clouds", {"0", "0", "1", "1", "1"}},
                  {"rt_cloud_quality", {N, N, "0", "1", "2"}},
                  {"rt_cloud_shadows", {N, N, "0", "0", "1"}},
                  {"rt_fog", {"0", "0", "0", "1", "1"}},
                  {"rt_fog_quality", {N, N, N, "1", "2"}},
                  {"rt_fog_god_rays", {N, N, N, "1", "1"}}},
         .members = {"rt_sky", "rt_sun", "rt_sky_model", "rt_clouds", "rt_cloud_quality", "rt_cloud_coverage",
                     "rt_cloud_shadows", "rt_fog", "rt_fog_quality", "rt_fog_god_rays", "rt_fog_haze", "rt_fog_air",
                     "rt_fog_density", "rt_fog_height", "rt_fog_mode", "rt_fog_steps"}},
        {.id = "surfaces",
         .name = t::kGfxSurfaces,
         .level_key = "level_surfaces",
         .rows = {{"rt_pbr", {"0", "1", "1", "1", "1"}},
                  {"rt_characters", {N, "0", "1", "1", "1"}},
                  {"rt_detail", {N, "0", "0", "1", "1"}},
                  {"rt_relief", {N, "0", "0", "1", "1"}},
                  {"building_relief", {"0", "0", "1", "1", "1"}},
                  {"rt_tessellation", {"0", "0", "0", "1", "1"}},
                  {"rt_tess_max_deviation", {N, N, N, "2", "1"}},
                  {"rt_tess_smooth", {N, N, N, "0", "1"}}},
         .members = {"rt_pbr", "rt_pbr_objects", "rt_characters", "rt_detail", "rt_relief", "building_relief",
                     "building_relief_strength", "rt_tessellation", "rt_tess_max_deviation", "rt_tess_smooth",
                     "rt_tess_smooth_strength", "rt_tess_level"}},
        {.id = "scenery",
         .name = t::kGfxScenery,
         .level_key = "level_scenery",
         .rows = {{"grass", {"0", "1", "1", "1", "1"}},
                  {"grass_density", {N, "0.5", "1", "1", "1.5"}},
                  {"grass_distance", {N, "30", "50", "50", "80"}},
                  {"clutter", {"0", "0", "1", "1", "1"}},
                  {"clutter_density", {N, N, "0.5", "1", "2"}},
                  {"rt_decals", {"0", "0", "0", "1", "1"}},
                  {"rt_decals_density", {N, N, N, "1", "2"}},
                  {"draw_distance_scale", {"1", "1", "1", "1.5", "2"}},
                  {"lod_distance_scale", {"1", "1", "1", "1.5", "2"}},
                  {"DistanceClipping", {"0", N, N, N, N}},
                  {"Fog", {"0", N, N, N, N}},
                  {"OcclusionCulling", {"1", N, N, N, N}}},
         .members = {"grass", "grass_density", "grass_height", "grass_distance", "clutter", "clutter_density", "rt_decals",
                     "rt_decals_density", "draw_distance_scale", "lod_distance_scale", "DistanceClipping",
                     "ClippingDistance", "OcclusionCulling", "Fog"}},
        {.id = "image",
         .name = t::kGfxImage,
         .level_key = "level_image",
         .rows = {{"rt_tonemap", {"0", "2", "2", "2", "2"}},
                  {"rt_white_point", {"1", N, N, N, N}},
                  {"rt_exposure_adapt", {"0", "1", "1", "1", "1"}},
                  {"rt_local_exposure", {"0", "0", "1", "1", "1"}},
                  {"rt_white_balance", {"0", "1", "1", "1", "1"}},
                  {"rt_bloom", {"0", "0", "1", "1", "1"}},
                  {"rt_exposure", {"0", N, N, N, N}},
                  {"rt_saturation", {"1", N, N, N, N}},
                  {"rt_contrast", {"1", N, N, N, N}},
                  {"rt_motion_blur", {"0", N, N, N, N}},
                  {"rt_dof", {"0", N, N, N, N}},
                  // (the original's filtering: no anisotropy at today's sizes - engine/gfx/graphics_options.h)
                  {"anisotropy", {"0", "2", "4", "8", "16"}},
                  // (the original's best: its launcher's anti-aliasing - options & 0x20 - 2 samples)
                  {"msaa", {"2", N, N, N, N}},
                  {"DisableBlur", {"0", N, N, N, N}}},
         .members = {"rt_tonemap", "rt_white_point", "rt_exposure", "rt_exposure_adapt", "rt_local_exposure",
                     "rt_white_balance", "rt_saturation", "rt_contrast", "rt_bloom", "rt_lens_dirt", "rt_motion_blur",
                     "rt_motion_blur_strength", "rt_dof", "rt_dof_strength", "DisableBlur", "anisotropy", "msaa"}},
        // (the groups without levels: what a player picks to taste, not a quality - their Off column is what Classic sets)
        {.id = "weather",
         .name = t::kGfxWeather,
         .level_key = nullptr,
         .rows = {{"tod", {"level", N, N, N, N}},
                  {"tod_cycle", {"off", N, N, N, N}},
                  {"snow", {"0", N, N, N, N}},
                  {"rain", {"0", N, N, N, N}}},
         .members = {"tod", "tod_cycle", "tod_cycle_minutes", "tod_moon", "snow", "snow_depth", "snow_trail_quality",
                     "snowfall", "rain"}},
        {.id = "style",
         .name = t::kGfxStyle,
         .level_key = nullptr,
         .rows = {{"rt_style", {"off", N, N, N, N}}, {"rt_grade", {"off", N, N, N, N}}},
         .members = style_members()},
        {.id = "upscaling",
         .name = t::kGfxUpscaling,
         .level_key = nullptr,
         .rows = {{"upscaler", {"off", N, N, N, N}}},
         .members = {"upscaler", "upscale_quality", "ray_reconstruction", "denoiser", "upscale_sharpness", "fsr_version"}},
        {.id = "performance",
         .name = t::kGfxPerformance,
         .level_key = nullptr,
         .rows = {{"frame_generation", {"off", N, N, N, N}}},
         .members = {"renderer", "max_fps", "present_mode", "show_fps", "frame_generation", "frame_generation_provider",
                     "reflex", "Windowed", "Borderless"}},
    };
}

// (round CLASSICLOOK) The settings resolved at Classic's values alone (every other setting at its default) on a machine
// that has everything - what check_tables holds the Off columns against.
const Resolution& classic_resolution()
{
    constexpr int kEveryRtx = 50; // (an RTX 50: every capability the model knows)
    static const Resolution kClassic = [] {
        Inputs inputs;
        inputs.caps = {.vulkan = true,
                       .ray_queries = true,
                       .x64 = true,
                       .vendor = kVendorNvidia,
                       .rtx = kEveryRtx,
                       .surface_maps = true,
                       .material_library = true,
                       .height_maps = true,
                       .relief_maps = true};
        for (const Group& group : groups()) {
            for (const Row& row : group.rows) {
                if (row.at.front() != nullptr) {
                    inputs.ini[ini_slot("Graphics", row.key)] = row.at.front();
                }
            }
        }
        return resolve(inputs);
    }();
    return kClassic;
}

} // namespace

const char* level_id(int level)
{
    switch (level) {
    case kOff:
        return "off";
    case kLow:
        return "low";
    case kMedium:
        return "medium";
    case kHigh:
        return "high";
    case kUltra:
        return "ultra";
    default:
        return "custom";
    }
}

int level_from_id(const std::string& id)
{
    for (int level = 0; level < kLevelCount; ++level) {
        if (lower(id) == level_id(level)) {
            return level;
        }
    }
    return kCustom;
}

const std::vector<Group>& groups()
{
    static const std::vector<Group> kGroups = make_groups();
    return kGroups;
}

int group_of(const char* key)
{
    const std::vector<Group>& all = groups();
    for (size_t i = 0; i < all.size(); ++i) {
        for (const char* member : core::at(all, i).members) {
            if (lower(member) == lower(key)) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

bool same(const std::string& a, const std::string& b)
{
    double x = 0.0;
    double y = 0.0;
    if (as_number(a, &x) && as_number(b, &y)) {
        return x == y;
    }
    return lower(a) == lower(b);
}

Lookup lookup_of(const IniValues& ini)
{
    return [&ini](const char* key) {
        const Setting* setting = setting_of(key);
        if (setting == nullptr) {
            return std::string();
        }
        const auto found = ini.find(ini_slot(setting->section, setting->key));
        std::string value = found == ini.end() ? std::string(setting->fallback) : found->second;
        for (const Alias& alias : setting->aliases) {
            if (lower(value) == lower(alias.from)) {
                value = alias.to;
            }
        }
        return value;
    };
}

bool matches(const Group& group, const Lookup& value, int level)
{
    if (level < 0 || level >= kLevelCount) {
        return false;
    }
    return std::ranges::all_of(group.rows, [&](const Row& row) {
        const char* wanted = core::at(row.at, static_cast<size_t>(level));
        return wanted == nullptr || same(value(row.key), wanted);
    });
}

int detect(const Group& group, const Lookup& value, int stored)
{
    if (group.level_key == nullptr) {
        return kCustom;
    }
    if (stored >= 0 && matches(group, value, stored)) {
        return stored;
    }
    for (int level = 0; level < kLevelCount; ++level) {
        if (matches(group, value, level)) {
            return level;
        }
    }
    return kCustom;
}

std::vector<PresetValue> writes(const Group& group, int level)
{
    std::vector<PresetValue> made;
    for (const Row& row : group.rows) {
        if (level >= 0 && level < kLevelCount && core::at(row.at, static_cast<size_t>(level)) != nullptr) {
            made.push_back({.key = row.key, .value = core::at(row.at, static_cast<size_t>(level))});
        }
    }
    return made;
}

bool is_classic(const Lookup& value)
{
    return std::ranges::all_of(groups(), [&value](const Group& group) { return matches(group, value, kOff); });
}

int stored_level(const Group& group, const IniValues& ini)
{
    if (group.level_key == nullptr) {
        return kCustom;
    }
    const auto found = ini.find(ini_slot("Graphics", group.level_key));
    return found == ini.end() ? kCustom : level_from_id(found->second);
}

namespace {

void put(IniValues* ini, const char* key, const std::string& value) { (*ini)[ini_slot("Graphics", key)] = value; }

// The look the ini stores is Classic.
bool stored_classic(const IniValues& ini)
{
    const auto found = ini.find(ini_slot("Graphics", kLookKey));
    return found != ini.end() && lower(found->second) == "classic";
}

} // namespace

int named_level(const Group& group, const IniValues& ini)
{
    if (stored_classic(ini)) {
        return kOff; // (Classic: every group at Off - the groups without levels at their original values)
    }
    return stored_level(group, ini);
}

IniValues follow_levels(const IniValues& ini)
{
    IniValues read = ini;
    for (const Group& group : groups()) {
        const int level = named_level(group, ini);
        if (level == kCustom) {
            continue;
        }
        for (const PresetValue& each : writes(group, level)) {
            put(&read, each.key, each.value);
        }
    }
    return read;
}

std::string set_by_level(const IniValues& ini, const char* key)
{
    const int index = group_of(key);
    if (index < 0) {
        return {};
    }
    const Group& group = core::at(groups(), static_cast<size_t>(index));
    const int level = named_level(group, ini);
    if (level == kCustom) {
        return {};
    }
    for (const Row& row : group.rows) {
        const char* wanted = core::at(row.at, static_cast<size_t>(level));
        if (wanted != nullptr && lower(row.key) == lower(key) && !same(lookup_of(ini)(row.key), wanted)) {
            return group.level_key == nullptr ? std::string("the look is Classic")
                                               : std::string(group.name) + " is at " + level_id(level);
        }
    }
    return {};
}

bool level_keyed(const char* key)
{
    if (lower(key) == kLookKey) {
        return true;
    }
    // (a group with levels: its level key and every member; one without: the values the look writes - its rows)
    return std::ranges::any_of(groups(), [key](const Group& group) {
        if (group.level_key == nullptr) {
            return std::ranges::any_of(group.rows, [key](const Row& row) { return lower(row.key) == lower(key); });
        }
        return lower(group.level_key) == lower(key) ||
               std::ranges::any_of(group.members, [key](const char* member) { return lower(member) == lower(key); });
    });
}

int level_of(const Group& group, const IniValues& ini)
{
    const IniValues read = follow_levels(ini);
    return detect(group, lookup_of(read), stored_level(group, ini));
}

int look_of(const IniValues& ini)
{
    const IniValues read = follow_levels(ini);
    return is_classic(lookup_of(read)) ? 0 : 1;
}

namespace {

// The levels chosen: group id -> level.
using Chosen = std::vector<std::pair<std::string, int>>;

// `made` as they come, then the level keys that follow from the values they make (the level chosen kept where levels
// share their values); only what differs from `before`.
// (round LIVELOOK) The ini's value of a [Graphics] key with its default (lookup_of without the aliases: as written).
std::string written_value(const IniValues& ini, const char* key)
{
    const auto found = ini.find(ini_slot("Graphics", key));
    if (found != ini.end()) {
        return found->second;
    }
    const Setting* setting = setting_of(key);
    return setting == nullptr ? std::string() : std::string(setting->fallback);
}

Writes with_keys(const IniValues& before, const Writes& made, const Chosen& chosen_in)
{
    // (a level key or the look among the values: a choice of that level - its values first, the other values over them)
    Chosen chosen = chosen_in;
    Writes values;
    for (const auto& [key, value] : made) {
        if (lower(key) == kLookKey) {
            if (lower(value) == "classic") {
                for (const Group& group : groups()) {
                    chosen.emplace_back(group.id, kOff);
                }
            }
            continue;
        }
        const auto keyed = std::ranges::find_if(groups(), [&key](const Group& group) {
            return group.level_key != nullptr && lower(group.level_key) == lower(key);
        });
        if (keyed != groups().end()) {
            chosen.emplace_back(keyed->id, level_from_id(value));
            continue;
        }
        values.emplace_back(key, value);
    }
    // (from what the game reads now: a named level's values, not its members' keys)
    IniValues after = follow_levels(before);
    for (const auto& [id, level] : chosen) {
        for (const Group& group : groups()) {
            if (id != group.id) {
                continue;
            }
            if (group.level_key != nullptr) {
                put(&after, group.level_key, level_id(level));
            }
            for (const PresetValue& each : writes(group, level)) {
                put(&after, each.key, each.value);
            }
        }
    }
    after.erase(ini_slot("Graphics", kLookKey)); // (the look follows from the values below)
    for (const auto& [key, value] : values) {
        put(&after, key.c_str(), value);
    }
    Writes all = values;
    const Lookup value = lookup_of(after);
    for (const Group& group : groups()) {
        if (group.level_key != nullptr) {
            all.emplace_back(group.level_key, level_id(detect(group, value, stored_level(group, after))));
        }
    }
    all.emplace_back(kLookKey, is_classic(value) ? "classic" : "enhanced");
    Writes changed;
    for (const auto& [key, wanted] : all) {
        const auto found = before.find(ini_slot("Graphics", key.c_str()));
        if (found == before.end() || !same(found->second, wanted)) {
            changed.emplace_back(key, wanted);
        }
    }
    // (every table value the ini's own key doesn't hold: written - a group turned Custom keeps the values it ran with,
    // and a stale key under a named level is put right)
    for (const Group& group : groups()) {
        for (const Row& row : group.rows) {
            const bool listed = std::ranges::any_of(changed, [&row](const auto& each) { return lower(each.first) == lower(row.key); });
            const std::string wanted = written_value(after, row.key);
            if (!listed && !same(written_value(before, row.key), wanted)) {
                changed.emplace_back(row.key, wanted);
            }
        }
    }
    return changed;
}

Writes table_writes(const Group& group, int level)
{
    Writes made;
    for (const PresetValue& each : writes(group, level)) {
        made.emplace_back(each.key, each.value);
    }
    return made;
}

} // namespace

Writes choose_level(const IniValues& ini, const Group& group, int level)
{
    return with_keys(ini, table_writes(group, level), {{group.id, level}});
}

Writes choose_classic(const IniValues& ini)
{
    Writes made;
    Chosen chosen;
    for (const Group& group : groups()) {
        for (const auto& each : table_writes(group, kOff)) {
            made.push_back(each);
        }
        if (group.level_key != nullptr) {
            chosen.emplace_back(group.id, kOff);
        }
    }
    return with_keys(ini, made, chosen);
}

Writes choose_enhanced(const IniValues& ini, int level)
{
    Writes made;
    Chosen chosen;
    for (const Group& group : groups()) {
        if (group.level_key != nullptr) {
            for (const auto& each : table_writes(group, level)) {
                made.push_back(each);
            }
            chosen.emplace_back(group.id, level);
        }
    }
    return with_keys(ini, made, chosen);
}

Writes change_settings(const IniValues& ini, const Writes& made) { return with_keys(ini, made, {}); }

Writes change_setting(const IniValues& ini, const char* key, const char* value)
{
    return with_keys(ini, {{key, value}}, {});
}

Writes other_look(const IniValues& ini, int enhanced_level)
{
    return look_of(ini) == 0 ? choose_enhanced(ini, std::max(kLow, enhanced_level)) : choose_classic(ini);
}

namespace {

// The setting's value in `ini` (its default when the ini has none).
std::string value_in(const IniValues& ini, const Setting& setting)
{
    const auto found = ini.find(ini_slot(setting.section, setting.key));
    return found == ini.end() ? std::string(setting.fallback) : found->second;
}

// `slot` in `ini` set as it is in `from` (removed when `from` has none).
void copy_slot(IniValues* ini, const IniValues& from, const std::string& slot)
{
    const auto then = from.find(slot);
    if (then == from.end()) {
        ini->erase(slot);
    } else {
        (*ini)[slot] = then->second;
    }
}

} // namespace

IniValues running_ini(const IniValues& now, const IniValues& at_start)
{
    IniValues runs = now;
    for (const Setting& setting : settings()) {
        if (setting.apply == Apply::kRelaunch) {
            copy_slot(&runs, at_start, ini_slot(setting.section, setting.key));
        }
    }
    return runs;
}

IniValues with_preview(const IniValues& runs, const IniValues& preview)
{
    IniValues shown = runs;
    for (const Setting& setting : settings()) {
        const std::string slot = ini_slot(setting.section, setting.key);
        if ((setting.apply == Apply::kLive || setting.apply == Apply::kPreset) && preview.contains(slot)) {
            shown[slot] = preview.at(slot);
        }
    }
    return shown;
}

bool waits(const Setting& setting, const IniValues& now, const IniValues& running, std::string* running_value)
{
    const std::string runs = value_in(running, setting);
    if (running_value != nullptr) {
        *running_value = runs;
    }
    return !same(value_in(now, setting), runs);
}

std::string check_tables()
{
    std::string problems;
    const auto add = [&problems](const std::string& line) { problems += line + "\n"; };
    std::set<std::string> seen;
    for (const Group& group : groups()) {
        const std::string name = std::string("level group ") + group.id;
        for (const char* member : group.members) {
            const Setting* setting = setting_of(member);
            if (setting == nullptr) {
                add(name + ": member " + member + " isn't a [Graphics] setting");
                continue;
            }
            if (!seen.insert(lower(member)).second) {
                add(name + ": member " + member + " is in two groups");
            }
            if (setting->group == config::Group::kNone || setting->retired != nullptr) {
                add(name + ": member " + member + " isn't offered by the screen");
            }
        }
        if (group.level_key != nullptr && setting_of(group.level_key) == nullptr) {
            add(name + ": its level key " + group.level_key + " isn't a setting");
        }
        for (const Row& row : group.rows) {
            const Setting* setting = setting_of(row.key);
            if (setting == nullptr) {
                add(name + ": " + row.key + " isn't a [Graphics] setting");
                continue;
            }
            if (std::ranges::none_of(group.members, [&row](const char* member) { return lower(member) == lower(row.key); })) {
                add(name + ": " + row.key + " is in the table but not among the members");
            }
            for (int level = 0; level < kLevelCount; ++level) {
                const char* value = core::at(row.at, static_cast<size_t>(level));
                if (value != nullptr && match_choice(*setting, value) < 0) {
                    add(name + ": " + row.key + "=" + value + " (" + level_id(level) + ") is no choice of the setting");
                }
                if (value != nullptr && level > 0 && group.level_key == nullptr) {
                    add(name + ": a group without levels has values above Off");
                }
            }
        }
        // (round CLASSICLOOK) Classic is the original's picture whatever the player had before: every setting a group
        // with levels shows has its Off value, or is out of effect at the Off values (a knob of an effect Off turns off)
        for (const char* member : group.level_key != nullptr ? group.members : std::vector<const char*>{}) {
            const bool has_off = std::ranges::any_of(group.rows, [member](const Row& row) {
                return lower(row.key) == lower(member) && row.at.front() != nullptr;
            });
            if (!has_off && setting_of(member) != nullptr && classic_resolution().at("Graphics", member).in_effect) {
                add(name + ": " + member + " has no Off value and stays in effect in Classic");
            }
        }
        // (round LIVELOOK) the look switches live: no member of a group with levels is read only at start-up
        for (const char* member : group.level_key != nullptr ? group.members : std::vector<const char*>{}) {
            const Setting* setting = setting_of(member);
            if (setting != nullptr && setting->apply == Apply::kRelaunch) {
                add(name + ": " + member + " is read only at start-up - the look couldn't switch while the game runs");
            }
        }
        // (a level is a set of values: Off differs from every other level, so Classic is never mistaken for one)
        if (group.level_key != nullptr) {
            for (int level = 1; level < kLevelCount; ++level) {
                bool differs = false;
                for (const Row& row : group.rows) {
                    const char* off = row.at.front();
                    const char* other = core::at(row.at, static_cast<size_t>(level));
                    differs = differs || (off != nullptr && other != nullptr && !same(off, other));
                }
                if (!differs) {
                    add(name + ": Off and " + level_id(level) + " have the same values");
                }
            }
        }
    }
    return problems;
}

} // namespace config::levels
