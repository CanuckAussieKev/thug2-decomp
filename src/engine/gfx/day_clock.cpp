// NOT ORIGINAL - the time of day's clock in the game (day_clock.h).
#include "engine/gfx/day_clock.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/maths/vec4.h"
#include "engine/config/settings_state.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/engine_scene_list.h"
#include "engine/gfx/game_hooks.h"
#include "engine/gfx/graphics_options.h"
#include "engine/gfx/lens_flare.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/rain.h"
#include "engine/gfx/rt_clouds.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_light_census.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/snow.h"
#include "engine/gfx/tod_manager.h"
#include "engine/net/session_query.h"
#include "engine/sys/stopwatch.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace render::day_clock {

namespace {

constexpr double kRadians = std::numbers::pi / 180.0;
constexpr std::array<uint32_t, rt::kTodStates> kStateNames{gfx::kMorning, gfx::kAfternoon, gfx::kEvening, gfx::kNight};
constexpr int kSystems = gfx::CtodManager::kSystems;
// The clock's light steps (hours): 1/120 of an hour - 30 seconds of the day; a 24-minute cycle steps twice a second.
constexpr double kStepsPerHour = 120.0;
constexpr double kSecondsPerMinute = 60.0;
// The eye's adaptation runs by the simulation's steps too (one is 1/60 s - the loop's rate), slow motion or not.
constexpr double kStepSeconds = 1.0 / 60.0;
// The level's colours sent again once a channel has moved this much (the manager's 0 - 255).
constexpr int kColourStep = 2;
constexpr uint8_t kHalfAlpha = 0x80;
constexpr uint32_t kByteMask = 0xFFU;
constexpr uint32_t kGreenShift = 8U;
constexpr uint32_t kBlueShift = 16U;
constexpr int kMostByte = 255;
// (round STILL) the level colour that leaves a colour as it is (0 - 255 as 0 - 2: the game's 128)
constexpr int kNeutralLevel = 128;

uint32_t rgba(int red, int green, int blue)
{
    return static_cast<uint32_t>(static_cast<uint8_t>(red)) |
           static_cast<uint32_t>(static_cast<uint8_t>(green)) << kGreenShift |
           static_cast<uint32_t>(static_cast<uint8_t>(blue)) << kBlueShift | static_cast<uint32_t>(kHalfAlpha) << 24U;
}

bool near_colour(uint32_t a, uint32_t b)
{
    for (const uint32_t shift : {0U, kGreenShift, kBlueShift}) {
        const int one = static_cast<int>((a >> shift) & kByteMask);
        const int other = static_cast<int>((b >> shift) & kByteMask);
        if (std::abs(one - other) >= kColourStep) {
            return false;
        }
    }
    return true;
}

rt::TodState state_of(uint32_t name)
{
    for (std::size_t i = 0; i < kStateNames.size(); ++i) {
        if (core::at(kStateNames, i) == name) {
            return static_cast<rt::TodState>(i);
        }
    }
    return rt::TodState::kAfternoon;
}

uint32_t name_of(rt::TodState state) { return core::at(kStateNames, static_cast<std::size_t>(state)); }

// The level's main scene (the first that isn't a sky), its checksum; 0: none.
uint32_t level_scene()
{
    constexpr int kMostScenes = 256;
    const memory::ListNode* node = first_scene_node();
    for (int guard = 0; node != nullptr && !node->is_head() && guard < kMostScenes; ++guard) {
        const auto* scene = static_cast<const WorldScene*>(node->data());
        if (scene != nullptr && !scene->is_sky()) {
            return scene->checksum();
        }
        node = node->next();
    }
    return 0;
}

// A system's colouring: the colours wanted, those the sectors have, and a sweep through the groups' parts (one a
// frame) that brings them there.
struct Colouring {
    uint32_t level = 0;
    uint32_t sky = 0;
    uint32_t sent_level = 0;
    uint32_t sent_sky = 0;
    bool sent = false;
    bool sweeping = false;
    uint32_t sweep_level = 0;
    uint32_t sweep_sky = 0;
    int group = 0;
    int part = 0;
    // (the relit mode) the models' colour - the level's own, lit where each stands (colour_models_by_place)
    bool models_own = false;
    uint32_t models = 0;
};

// The level's light file, as far as the clock needs it (engine/gfx/light_file.h - its own sun, or none of its own; its
// compass): read once when the level arrives.
struct LevelHead {
    bool read = false;
    bool light_file = false;
    bool file_sun = false;
    std::array<float, 3> file_toward{};
    bool north_set = false; // (the level's compass) its north given by its light file
    double north_heading = 0.0;
};

struct Clock {
    uint32_t level = 0;
    uint64_t loads = 0; // (round CS: engine_scene_list.h world_scene_loads when the level was taken - the same level
                        // loaded again is a new level: it sets its own time of day as it loads)
    LevelHead data;
    bool driving = false;
    bool native_known = false;
    rt::NativeDay native;
    uint32_t own_state = 0;   // the manager's state when the clock took the level over
    sun::Placed own_sun{};    // the sun then
    bool started = false;
    rt::TodChoice choice;
    double hours = 0.0;
    double days = 0.0; // (round S) whole days the clock has run since it started (the moon ages with them)
    std::array<std::array<gfx::TodParams, rt::kTodStates>, kSystems> params{};
    std::array<bool, kSystems> have_params{};
    bool params_read = false;
    gfx::TodParams sent_params{};
    bool params_sent = false;
    std::array<Colouring, kSystems> colouring{};
    uint64_t sets_seen = 0; // (tod_manager.h tod_state_sets) the manager's sets when the clock took over or last set
    bool scripts_took_over = false; // a script set the level's state since (the park editor's lighting, a network peer)
    uint64_t took_over_settings = 0;
    bool sun_placed = false;
    rt::DayVec placed_sun{};
    // (round ONESUN) the level's own time's day while the clock doesn't drive (publish_own): fitted again when its
    // inputs change - the level's time-of-day state, the sun the game shows
    bool own_day_known = false;
    rt::NativeInputs own_day_inputs;
    rt::NativeDay own_day;
    std::string status = "tod: level (the level as it is)";
};

// (round S2) The lighting's cuts (rt_daylight.h DayLight::cut): the light published last and its cut - kept apart from
// Clock, which starts again when the level's scripts give the clock the level back.
struct Cuts {
    uint64_t cut = 0;
    bool known = false;
    uint32_t level = 0;
    rt::TodChoice choice;
    double moon_setting = 0.0;
    rt::DayLight last;
};
Cuts& cuts()
{
    static Cuts state;
    return state;
}

// The cut for `light` (the clock's, about to be published): the same as the last one while only the running clock moved
// it (tod_cycle: the hours, and with them the sun, the moon and the light), a new one when anything else did - another
// level, a time, a moon or a weather set, the clouds' cover.
uint64_t cut_for(const rt::DayLight& light, uint32_t level, const rt::TodChoice& choice, const rt::TodSettings& settings)
{
    Cuts& own = cuts();
    const rt::DayLight& last = own.last;
    const bool same_inputs = own.known && own.level == level && own.choice == choice &&
                             own.moon_setting == settings.moon_age && last.cloud_cover == light.cloud_cover;
    const bool moved = last.hours != light.hours || last.illuminance_lux != light.illuminance_lux ||
                       last.moon_age != light.moon_age || last.sun != light.sun || last.lamps != light.lamps;
    if (!same_inputs || (!settings.cycle && moved)) {
        ++own.cut;
    }
    own.known = true;
    own.level = level;
    own.choice = choice;
    own.moon_setting = settings.moon_age;
    own.last = light;
    return own.cut;
}
// (the exposure is the camera's alone - the HDR pass meters the picture: gpu_vulkan/vulkan_hdr.h; changed by the
// physical air: the clock's own exposure, a second controller, retired)

Clock& clock()
{
    static Clock state;
    return state;
}

// The level's own sun as the game shows it (the sprite's theta and phi - when the clock took over, where it drives),
// if shown.
bool own_game_sun(const sun::Placed& shown, rt::DayVec* toward)
{
    if (!shown.shown) {
        return false;
    }
    const double theta = shown.theta;
    const double phi = shown.phi;
    *toward = {static_cast<float>(std::sin(theta) * std::cos(phi)), static_cast<float>(std::sin(phi)),
               static_cast<float>(std::cos(theta) * std::cos(phi))};
    return std::sin(phi) > 0.0;
}

// The level's light file read (engine/gfx/light_file.h): its own sun and its north (round LD2 - the level's data, not the
// renderer's: the simulation's facts about the level, known when it arrives).
void read_level_data(Clock& own)
{
    own.data = LevelHead{.read = true};
    const std::string path = text::format("%s%s\\%s", build_info::executable_directory(), rt::kLightFileFolder,
                                          rt::light_file_name(own.level).c_str());
    std::string text;
    rt::LightFile file;
    if (fs::read_text(path, &text) && rt::read_light_file(text, &file, nullptr) && file.scene == own.level) {
        own.data.light_file = true;
        own.data.file_sun = file.sun_given;
        own.data.file_toward = file.sun_toward;
        own.data.north_set = file.north_given;
        own.data.north_heading = static_cast<double>(file.north_heading);
    }
}

// The level's own day's inputs (rt_daylight.h native_inputs - the one rule): the light file's sun, else the sun the game
// shows (`shown`), else none; at the level's time-of-day state `state`.
rt::NativeInputs own_inputs(const Clock& own, const sun::Placed& shown, uint32_t state)
{
    rt::OwnSunFacts facts{.file_sun = own.data.light_file && own.data.file_sun,
                          .file_toward = own.data.file_toward,
                          .north_set = own.data.north_set,
                          .north_heading = own.data.north_heading};
    facts.game_sun = own_game_sun(shown, &facts.game_toward);
    return rt::native_inputs(facts, state_of(state));
}

void log_native(const Clock& own, const rt::NativeInputs& in, const rt::NativeDay& native)
{
    const rt::SkyPlace sun = rt::heading_of(native.toward);
    get_log("tod: level %08x's own time %s - its sun %s (heading %.0f, %.0f degrees up), latitude %.1f, north at "
            "heading %.1f%s",
            own.level, rt::tod_text({.preset = rt::TodPreset::kClock, .hours = static_cast<float>(native.hours)}).c_str(),
            in.from_bake ? "its light file's" : (in.have_sun ? "the game's" : "assumed"), sun.azimuth, sun.elevation,
            native.path.latitude, native.path.north_heading, in.north_set ? " (the level's data)" : "");
}

// The level's own day where the clock drives: from its state and the sun the game showed when the clock took it over.
void know_native(Clock& own)
{
    if (own.native_known) {
        return;
    }
    const rt::NativeInputs in = own_inputs(own, own.own_sun, own.own_state);
    own.native = rt::fit_native_day(in);
    own.native_known = true;
    log_native(own, in, own.native);
}

// The moon's age `days` of the clock's running after the setting's.
double moon_age_at(const rt::TodSettings& settings, double days)
{
    return std::fmod(settings.moon_age + days, rt::kSynodicMonth);
}

// (round ONESUN - rt_daylight.h light_source kLevelOwn) The level's own time's lighting state published: the model's day
// (as the clock makes it) stopped at the level's own time, for the level's time-of-day state now - the clock isn't
// driving, so nothing of the original's is touched (its state, its parameters, its sun sprite: the level's own, or the
// original's own day's). The state a script or the original's own day sets is followed: the day is fitted again as it
// changes.
void publish_own(Clock& own, const gfx::CtodManager* manager, const rt::TodChoice& choice, const rt::TodSettings& settings)
{
    // (where the clock had taken the level over - it waits while the original runs its day - the sun and state it found)
    const sun::Placed shown = own.driving ? own.own_sun : sun::placed();
    const uint32_t state = manager != nullptr ? manager->current_state() : 0U;
    const rt::NativeInputs in = own_inputs(own, shown, state);
    if (!own.own_day_known || in != own.own_day_inputs) {
        own.own_day = rt::fit_native_day(in);
        own.own_day_inputs = in;
        own.own_day_known = true;
        log_native(own, in, own.own_day);
    }
    const double hours = own.own_day.hours;
    rt::DayLight light = rt::day_light_at(
        own.own_day, hours,
        {.moon_age = moon_age_at(settings, hours / rt::kHoursPerDay), .cloud_cover = rt::cloud_coverage()});
    light.own_time = true; // (the game's own time-of-day state stands: its fog is the level's)
    light.pre_exposure = rt::pre_exposure_for(light);
    light.cut = cut_for(light, own.level, choice, settings);
    rt::set_day_light(light);
    const rt::SkyPlace sun = rt::heading_of(light.sun);
    own.status = text::format("tod: level - the level's own time %s, the sun %.1f degrees up%s; %.4g lux on the ground, "
                              "lamps %.2f, pre-exposure %.4g",
                              rt::tod_text({.preset = rt::TodPreset::kClock, .hours = static_cast<float>(light.hours)}).c_str(),
                              sun.elevation, light.moonlit ? ", moonlit" : "", static_cast<double>(light.illuminance_lux),
                              static_cast<double>(light.lamps), static_cast<double>(rt::frame_pre_exposure()));
}

// The weather's cover - the snow's sky among its sources (rt_clouds.h: one cloud model lights the level, draws the
// clouds and casts their shadows) - told before the lighting state is made (round S).
void tell_weather()
{
    const float snow_cover = snow::overcast_share();
    rt::set_cloud_cover(rt::CloudCoverSource::kSnow, snow_cover > 0.0F ? snow_cover : -1.0F);
    const double rain_cover = rain::cloud_cover(rain::settings().rate); // (the rain's deck: rain.h)
    rt::set_cloud_cover(rt::CloudCoverSource::kRain, rain_cover > 0.0 ? static_cast<float>(rain_cover) : -1.0F);
}

void read_params(Clock& own, gfx::CtodManager& manager)
{
    if (own.params_read) {
        return;
    }
    own.params_read = true;
    for (int system = 0; system < kSystems; ++system) {
        bool all = true;
        for (std::size_t state = 0; state < rt::kTodStates; ++state) {
            all = all && manager.state_params(system, core::at(kStateNames, state),
                                              &core::at(core::at(own.params, system), state));
        }
        core::at(own.have_params, system) = all;
    }
}

gfx::TodParams blended(const Clock& own, int system, const rt::TodBlend& blend)
{
    const auto& states = core::at(own.params, system);
    const gfx::TodParams& from = core::at(states, static_cast<std::size_t>(blend.from));
    if (blend.fraction <= 0.0F || blend.from == blend.to) {
        return from;
    }
    return gfx::CtodManager::get_lerp(from, core::at(states, static_cast<std::size_t>(blend.to)), blend.fraction);
}

// One part of a system's sweep a step; a new sweep when its colours moved.
void colour_step(Clock& own, gfx::CtodManager& manager, int system)
{
    Colouring& colours = core::at(own.colouring, system);
    if (!colours.sweeping) {
        if (colours.sent && near_colour(colours.level, colours.sent_level) && near_colour(colours.sky, colours.sent_sky)) {
            return;
        }
        colours.sweeping = true;
        colours.sweep_level = colours.level;
        colours.sweep_sky = colours.sky;
        colours.group = 0;
        colours.part = 0;
    }
    const int groups = manager.light_groups(system);
    // (a part a step while the clock runs - tod_cycle -, as the original's own transitions; a time set - a level
    // loaded, tod changed - all at once, so no frame shows the level's colour arriving group by group)
    const bool at_once = !rt::tod_settings().cycle;
    do {
        if (colours.group >= groups) {
            break;
        }
        manager.colour_group_part(system, colours.group, colours.part, colours.sweep_level, colours.sweep_sky);
        if (++colours.part >= manager.group_parts(system, colours.group)) {
            colours.part = 0;
            ++colours.group;
        }
    } while (at_once);
    if (colours.group >= groups) {
        colours.sweeping = false;
        colours.sent = true;
        colours.sent_level = colours.sweep_level;
        colours.sent_sky = colours.sweep_sky;
    }
}

// (the relit mode - the one lighting path) The models given the level's own colour times the light where each stands
// (CtodManager::colour_models_by_place) once a sweep is done, every step: they move, objects are made, the light
// changes.
void models_step(gfx::CtodManager& manager, const Colouring& colours)
{
    if (!colours.models_own || colours.sweeping) {
        return;
    }
    manager.colour_models_by_place(colours.models);
}

// (the relit mode - the one lighting path) The objects' and characters' lights: the level's own state's, as the bake
// was lit - the light now reaches them where they are (pc_lights.cpp: the key light times the lighting state's direct
// light, the fill and the ambient times the light field's indirect ratio there - engine/gfx/rt_light_field.h).
void own_lights(const gfx::TodParams& own, gfx::TodParams* params)
{
    params->ambient_red_ = own.ambient_red_;
    params->ambient_green_ = own.ambient_green_;
    params->ambient_blue_ = own.ambient_blue_;
    params->ambient_mod_lo_ = own.ambient_mod_lo_;
    params->ambient_mod_hi_ = own.ambient_mod_hi_;
    params->heading0 = own.heading0;
    params->pitch0 = own.pitch0;
    params->red0 = own.red0;
    params->green0 = own.green0;
    params->blue0 = own.blue0;
    params->mod_lo0_ = own.mod_lo0_;
    params->mod_hi0_ = own.mod_hi0_;
    params->heading_a_ = own.heading_a_;
    params->pitch1 = own.pitch1;
    params->red1 = own.red1;
    params->green1 = own.green1;
    params->blue1 = own.blue1;
    params->mod_lo1_ = own.mod_lo1_;
    params->mod_hi1_ = own.mod_hi1_;
}

// The original's side at the clock's time: its state (not in a network session - lighting_only), its parameters, its
// colours.
void apply_original(Clock& own, gfx::CtodManager& manager, const rt::DayLight& light, bool lighting_only)
{
    read_params(own, manager);
    const rt::TodBlend& blend = light.blend;
    const uint32_t nearest = name_of(blend.fraction < 0.5F ? blend.from : blend.to);
    if (!lighting_only && nearest != manager.current_state() && !gfx::tod_lights_locked() &&
        manager.can_set_tod_instant(nearest)) {
        constexpr std::array<const char*, rt::kTodStates> kNames{"morning", "afternoon", "evening", "night"};
        // (round INTROCOVER) set before the level is first shown - under the loading screen's cover, on the step of the
        // original's hide: the level's loaded state, its transition run to its end now (tod_manager.h TodSet) - no step of
        // the level's own runs under the cover for it, so its first frames (an intro camera) are seen; once shown (the
        // cycle, tod changed while playing) the original's transition, over its frames
        const bool loaded = render::level_cover::covered();
        get_log("tod: the level's %s state set (%s)", core::at(kNames, static_cast<std::size_t>(state_of(nearest))),
                loaded ? "as it loaded: its scripts for it run to their end now" : "its scripts for it run");
        manager.set_tod_instant(nearest, loaded ? gfx::TodSet::kLoaded : gfx::TodSet::kTransition);
        own.sets_seen = gfx::tod_state_sets(); // (its own set)
        own.params_sent = false;
        for (Colouring& colours : own.colouring) {
            colours.sent = false; // (set_tod_instant coloured every sector with its state's colours)
            colours.sweeping = false;
        }
    }
    const bool relit = rt::sun_relight().relights;
    const bool sky_drawn = rt::sky_replacement().on;
    if (!relit) {
        rt::note_light_path(rt::LightPath::kParticlesWhole); // (the light energy audit's census: one value for every particle)
    }
    const auto native = static_cast<std::size_t>(own.native.state);
    // (the sky's parts - render_pc/sky_scenery.h) the light now over the level's own, channel by channel, as the level's
    // colour has it (its system's, not a sky's): what the sky scene's scenery is lit by while the backend draws the sky
    std::array<float, 3> scenery_ratio{1.0F, 1.0F, 1.0F};
    for (int system = 0; system < kSystems; ++system) {
        if (!core::at(own.have_params, system) || manager.systems().at(static_cast<std::size_t>(system)).sky) {
            continue;
        }
        const gfx::TodParams now = blended(own, system, blend);
        const gfx::TodParams& level_own = core::at(core::at(own.params, system), native);
        const auto ratio = [](int now_level, int own_level) {
            return static_cast<float>(now_level) / static_cast<float>(std::max(own_level, 1));
        };
        scenery_ratio = {ratio(now.lev_red_, level_own.lev_red_), ratio(now.lev_green_, level_own.lev_green_),
                         ratio(now.lev_blue_, level_own.lev_blue_)};
        break;
    }
    for (int system = 0; system < kSystems; ++system) {
        if (!core::at(own.have_params, system)) {
            continue;
        }
        const bool sky_system = manager.systems().at(static_cast<std::size_t>(system)).sky;
        gfx::TodParams params = blended(own, system, blend);
        const gfx::TodParams& own_params = core::at(core::at(own.params, system), native);
        Colouring& colours = core::at(own.colouring, system);
        colours.level = rgba(params.lev_red_, params.lev_green_, params.lev_blue_);
        // (the relit mode lights the bake itself: the scenes' colour stays the level's; what it doesn't relight vertex
        // by vertex is lit by the same light where it is - the one lighting path, engine/gfx/rt_light_field.h: the
        // objects' models their own colour times the light where each stands, the objects and characters lit by the
        // game's lights the level's own state's lights (pc_lights.cpp scales them where they are), the particles -
        // params' lev, theirs alone - their own colour, lit per pixel by the front layer: round STILL)
        colours.models_own = relit && !sky_system;
        if (relit) {
            colours.level = rgba(own_params.lev_red_, own_params.lev_green_, own_params.lev_blue_);
            colours.models = colours.level;
            own_lights(own_params, &params);
            // (round STILL) The particles' colour is their own - the level colour neutral (128: x 1). The relit mode
            // lights them per pixel (the front layer - ff_shaders.cpp share_front: their colour is the albedo the light
            // falls on), so the level's light on them - before, its own colour x its light as a whole, 0 at night - was
            // a second light on top, and the per-pixel path, finding nothing of their colour left, put a neutral grey in
            // its place: Training's dark green smoke from the half pipe's grate (its own colour 19, 33, 20) drawn as a
            // bright teal plume. Before round FRONT this was their only light.
            params.lev_red_ = kNeutralLevel;
            params.lev_green_ = kNeutralLevel;
            params.lev_blue_ = kNeutralLevel;
        }
        // (the backend's sky has its own night; changed by the sky's parts - render_pc/sky_scenery.h: what it draws of
        // the sky scene is its scenery, lit as the world is - the scene's own colour times the light now over the
        // level's own, channel by channel: the level's colour's ratio, the relit mode's level light included above)
        if (sky_drawn) {
            const auto lit = [](int own_sky, float ratio) {
                return std::clamp(static_cast<int>(std::lround(static_cast<float>(own_sky) * ratio)), 0, kMostByte);
            };
            params.sky_red_ = lit(own_params.sky_red_, std::get<0>(scenery_ratio));
            params.sky_green_ = lit(own_params.sky_green_, std::get<1>(scenery_ratio));
            params.sky_blue_ = lit(own_params.sky_blue_, std::get<2>(scenery_ratio));
        }
        colours.sky = rgba(params.sky_red_, params.sky_green_, params.sky_blue_);
        if (!sky_system && !manager.level_lights_reset() &&
            (!own.params_sent || std::memcmp(&params, &own.sent_params, sizeof(params)) != 0)) {
            manager.apply_tod_params(params);
            own.sent_params = params;
            own.params_sent = true;
        }
        colour_step(own, manager, system);
        models_step(manager, colours);
    }
}

// The original's sun sprite and lens flare at the clock's sun (hidden while it is down).
void place_sun(Clock& own, const rt::DayLight& light)
{
    if (own.sun_placed && own.placed_sun == light.sun) {
        return;
    }
    own.sun_placed = true;
    own.placed_sun = light.sun;
    const rt::SkyPlace place = rt::heading_of(light.sun);
    sun::Settings settings{};
    settings.theta = static_cast<float>(place.azimuth * kRadians);
    settings.phi = static_cast<float>(place.elevation * kRadians);
    settings.shown = place.elevation > 0.0;
    sun::set_sun(&settings, sun::kTheta | sun::kPhi | sun::kShown);
}

// The level's own state and sun back (the clock turned off in it) - its state only where the clock moved it.
void give_back(Clock& own, gfx::CtodManager* manager)
{
    if (!own.driving) {
        return;
    }
    if (manager != nullptr && manager->params_set() && own.own_state != 0 &&
        manager->current_state() != own.own_state && !rt::tod_settings().lighting_only && !gfx::tod_lights_locked() &&
        manager->can_set_tod_instant(own.own_state)) {
        manager->set_tod_instant(own.own_state);
    }
    sun::Settings settings{};
    settings.theta = own.own_sun.theta;
    settings.phi = own.own_sun.phi;
    settings.color = own.own_sun.color;
    settings.shown = own.own_sun.shown;
    sun::set_sun(&settings, sun::kTheta | sun::kPhi | sun::kColor | sun::kShown);
    get_log("tod: off - the level's own time of day back");
    const uint32_t level = own.level;
    const uint64_t loads = own.loads;
    const LevelHead data = own.data;
    own = Clock{.level = level, .loads = loads, .data = data};
}

} // namespace

void step()
{
    Clock& own = clock();
    // (a network session: the settings model limits the time of day to its lighting - settings_model.h limits)
    if (config::set_network_game(net::in_net_game())) {
        graphics_options::reload_live("tod");
    }
    gfx::CtodManager* manager = gfx::tod_manager();
    const uint32_t level = level_scene();
    const uint64_t loads = render::world_scene_loads();
    if (level != own.level || loads != own.loads) {
        // (a new level - or the same loaded again - sets its own time of day as it loads: nothing to give back)
        own = Clock{.level = level, .loads = loads};
    }
    const GameHooks& hooks = game_hooks();
    // (the front end: the skate module's level is load_mainmenu - or there is none)
    constexpr uint32_t kLoadMainMenu = 0xE92ECAFE; // load_mainmenu
    const uint32_t script = hooks.level_script == nullptr ? 0U : hooks.level_script();
    const bool front_end = script == 0U || script == kLoadMainMenu;
    if (!own.data.read && level != 0) {
        read_level_data(own); // (the level's facts first: the settings read next may move with them)
    }
    const rt::TodSettings settings = rt::tod_settings();
    const rt::TodChoice choice = rt::tod_choice_for(settings, level, &checksums::hash_from_text);
    const bool wanted = level != 0 && !front_end && manager != nullptr && manager->params_set() &&
                        (choice.preset != rt::TodPreset::kLevel || settings.cycle);
    // (round ONESUN - rt_daylight.h light_source: one lighting state a frame) Where the clock doesn't make it, the
    // level's own time does wherever the light model lights the level (ray tracing on: render_pc/rt_light_world lights
    // the world by this state alone); without the model nothing is published - the original's lighting as it is.
    const bool model_lights = rt::ray_tracing() != nullptr;
    const auto leave = [&own, manager, level, model_lights, &choice, &settings](const char* status) {
        if (rt::light_source({.level = level != 0, .model_lights = model_lights}) == rt::LightSource::kLevelOwn) {
            tell_weather();
            publish_own(own, manager, choice, settings);
            return;
        }
        own.status = status;
        rt::set_day_light({});
    };
    if (!wanted) {
        give_back(own, manager);
        leave("tod: level (the level as it is)");
        return;
    }
    // (the original runs its own day - a career level's cycle, a cutscene's temporary state: it wins, the clock waits)
    if (manager->runs_its_day() || manager->temporary_state()) {
        leave("tod: waiting - the level runs its own time of day");
        return;
    }
    // (a script set the level's state since the clock took it over or last set it - the park editor's lighting,
    // THUGPRO's time of day from a peer, a goal: tod_state_sets counted it; the original wins until tod is changed again)
    if (own.driving && gfx::tod_state_sets() != own.sets_seen) {
        own.scripts_took_over = true;
        own.took_over_settings = rt::tod_settings_serial();
        own.driving = false;
        get_log("tod: the level's scripts set its time of day - the clock leaves it to them until tod changes");
    }
    if (own.scripts_took_over) {
        if (rt::tod_settings_serial() == own.took_over_settings) {
            leave("tod: paused - the level's scripts set its time of day");
            return;
        }
        // (tod changed: the clock takes the level over again, from its state now)
        own = Clock{.level = level, .loads = own.loads, .data = own.data};
    }
    if (!own.driving) {
        own.own_state = manager->current_state();
        own.own_sun = sun::placed();
        own.sets_seen = gfx::tod_state_sets();
        own.driving = true;
        get_log("tod: %s%s in level %08x (its own state %08x)%s", rt::tod_text(choice).c_str(),
                settings.cycle ? " - the clock running" : "", level, own.own_state,
                settings.lighting_only ? " - a network session: the lighting only" : "");
    }
    know_native(own);
    // the time: from the choice when it changes, then running with the cycle by the simulation's steps - game time, slow
    // motion with it, stopped while the game is paused (as the original's own day: CtodManager::tick_frame)
    if (!own.started || choice != own.choice) {
        own.hours = rt::preset_hours(choice, own.native);
        own.days = 0.0;
        own.choice = choice;
        own.started = true;
    } else if (settings.cycle && (hooks.game_halted == nullptr || !hooks.game_halted())) {
        own.hours += frame_clock::get_slomo_frame_seconds() * rt::kHoursPerDay /
                     (static_cast<double>(settings.cycle_minutes) * kSecondsPerMinute);
        if (own.hours >= rt::kHoursPerDay) {
            own.days += std::floor(own.hours / rt::kHoursPerDay);
        }
        own.hours = std::fmod(own.hours, rt::kHoursPerDay);
    }
    const double stepped = std::round(own.hours * kStepsPerHour) / kStepsPerHour;
    // (round S) the weather's cover and the moon's age, a day older each day the clock runs
    tell_weather();
    const double age = moon_age_at(settings, own.days + (stepped / rt::kHoursPerDay));
    rt::DayLight light =
        rt::day_light_at(own.native, stepped, {.moon_age = age, .cloud_cover = rt::cloud_coverage()});
    // (round PX: published physical, with the frame's pre-exposure - the camera's - latched with it, applied as it is read)
    light.pre_exposure = rt::pre_exposure_for(light);
    light.cut = cut_for(light, level, choice, settings);
    rt::set_day_light(light);
    apply_original(own, *manager, light, settings.lighting_only);
    place_sun(own, light);
    const rt::SkyPlace sun = rt::heading_of(light.sun);
    own.status = text::format("tod: %s%s - %s, the sun %.1f degrees up%s; %.4g lux on the ground (%s; the moon %.1f days "
                              "old), clouds %.2f keeping %.3f of it, lamps %.2f, pre-exposure %.4g%s",
                              rt::tod_text(choice).c_str(), settings.cycle ? " (running)" : "",
                              rt::tod_text({.preset = rt::TodPreset::kClock, .hours = static_cast<float>(light.hours)}).c_str(),
                              sun.elevation, light.moonlit ? ", moonlit" : "", static_cast<double>(light.illuminance_lux),
                              light.moonlit ? "the moon" : "the sun", light.moon_age, static_cast<double>(light.cloud_cover),
                              static_cast<double>(light.cloud_beam), static_cast<double>(light.lamps),
                              static_cast<double>(rt::frame_pre_exposure()), settings.lighting_only ? " (online: lighting only)" : "");
}

const char* status() { return clock().status.c_str(); }

bool light_ready()
{
    // (published in the step before the frame; the level's own scripts for the state the clock set - its night geometry
    // and fake lights, shown over their frames - ended)
    return !gfx::tod_transition_running();
}

std::string state_line()
{
    const Clock& own = clock();
    if (!own.driving || !own.started || !own.sun_placed) {
        return {};
    }
    const gfx::CtodManager* manager = gfx::tod_manager();
    return text::format("%.17g %08x %.9g %.9g %.9g", own.hours, manager != nullptr ? manager->current_state() : 0U,
                        static_cast<double>(std::get<0>(own.placed_sun)), static_cast<double>(std::get<1>(own.placed_sun)),
                        static_cast<double>(std::get<2>(own.placed_sun)));
}

} // namespace render::day_clock
