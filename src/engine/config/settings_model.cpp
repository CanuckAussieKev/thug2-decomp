// NOT ORIGINAL - the settings model's declarations (settings_model.h): every setting once, in the Options screen's
// order within each tab, with its rules. The words are settings_text.h's; the values and defaults README's settings
// table (thug2_options_check holds them against each other).

#include "engine/config/settings_model.h"

#include <array>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/config/settings_text.h"

namespace config {

namespace {

namespace t = config::text;

// A declaration under construction: Decl("Graphics", "rt_shadows", Kind::kSwitch, "0").tab(...).needs(...).
class Decl {
public:
    Decl(const char* section, const char* key, Kind kind, const char* fallback)
    {
        setting_.section = section;
        setting_.key = key;
        setting_.kind = kind;
        setting_.fallback = fallback;
        if (kind == Kind::kSwitch) {
            setting_.off = "0";
            setting_.choices = {{.value = "0", .label = t::kOff}, {.value = "1", .label = t::kOn}};
        }
    }
    // Offered by the Options screen in `group`'s tab.
    Decl&& tab(Group group, const char* label, const char* help = "") &&
    {
        setting_.group = group;
        setting_.label = label;
        setting_.help = help;
        return std::move(*this);
    }
    Decl&& pick(std::vector<Choice> choices) &&
    {
        setting_.choices = std::move(choices);
        return std::move(*this);
    }
    // Put to use at once: the renderer's part `effect` read again.
    Decl&& live(Effect effect) &&
    {
        setting_.apply = Apply::kLive;
        setting_.effect = effect;
        setting_.owner = Owner::kRenderer;
        return std::move(*this);
    }
    // (round CS) Put to use at once by `owner` (not the renderer's parts).
    Decl&& live(Owner owner) &&
    {
        setting_.apply = Apply::kLive;
        setting_.owner = owner;
        return std::move(*this);
    }
    Decl&& preset() &&
    {
        setting_.apply = Apply::kPreset;
        return std::move(*this);
    }
    // (round CS) Put to use by loading the level again (read as a level loads).
    Decl&& reload() &&
    {
        setting_.apply = Apply::kReload;
        return std::move(*this);
    }
    // (round CS) Read only when the game starts - why nothing short of a new process changes it.
    Decl&& restart(const char* why) &&
    {
        setting_.apply = Apply::kRelaunch;
        setting_.restart = why;
        return std::move(*this);
    }
    Decl&& need(Cond cond, const char* reason = nullptr) &&
    {
        setting_.needs.push_back({.cond = std::move(cond), .reason = reason});
        return std::move(*this);
    }
    Decl&& off(const char* value) &&
    {
        setting_.off = value;
        return std::move(*this);
    }
    Decl&& open() &&
    {
        setting_.open = true;
        return std::move(*this);
    }
    Decl&& alias(const char* from, const char* to) &&
    {
        setting_.aliases.push_back({.from = from, .to = to});
        return std::move(*this);
    }
    Decl&& retire(const char* why) &&
    {
        setting_.retired = why;
        return std::move(*this);
    }
    [[nodiscard]] Setting take() && { return std::move(setting_); }

private:
    Setting setting_;
};

Decl gfx(const char* key, Kind kind, const char* fallback) { return {"Graphics", key, kind, fallback}; }
Decl feature(const char* key, Kind kind, const char* fallback) { return {"features", key, kind, fallback}; }
Decl debug(const char* key, Kind kind, const char* fallback) { return {"debug", key, kind, fallback}; }

// Numbers' choices: each value its own label ("2x" / "50%" written out where the screen shows them so).
Choice c(const char* value, const char* label) { return {.value = value, .label = label}; }

// --- the conditions every effect shares ---

Cond vulkan() { return is("renderer", {"vulkan"}); }
Cond ray_tracing() { return on("ray_tracing"); }

// The time of day runs (engine/gfx/rt_daylight.h tod_may_run): a time other than the level's, the clock running, or a
// level of tod_levels given a time of its own.
bool tod_levels_set(const Reader& reader)
{
    const std::string list = reader.value("tod_levels");
    std::string_view rest(list);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        const std::string_view entry = rest.substr(0, comma);
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        const size_t colon = entry.find(':');
        if (colon == std::string_view::npos) {
            break; // (as parse_tod_levels: the entries before a bad one used)
        }
        std::string_view tod = entry.substr(colon + 1);
        while (!tod.empty() && tod.front() == ' ') {
            tod.remove_prefix(1);
        }
        while (!tod.empty() && tod.back() == ' ') {
            tod.remove_suffix(1);
        }
        if (!tod.empty() && tod != "level") {
            return true;
        }
    }
    return false;
}
Cond tod_runs()
{
    return any({is_not("tod", {"level"}), is("tod_cycle", {"on"}), computed(&tod_levels_set, {"tod_levels"})});
}

// DLSS upscales: asked for (its choice needs an RTX), or auto on an RTX (vulkan_upscale.cpp: DLSS first on NVIDIA).
Cond dlss_upscaling() { return any({is("upscaler", {"dlss"}), all({is("upscaler", {"auto"}), has(Cap::kRtx)})}); }
Cond fsr_upscaling() { return any({is("upscaler", {"fsr"}), all({is("upscaler", {"auto"}), negate(has(Cap::kRtx))})}); }
// DLSS frame generation makes the frames (an RTX 40 / 50, not told to use FSR's).
Cond dlss_frames()
{
    return all({is_not("frame_generation", {"off"}), has(Cap::kRtx40), negate(asked_is("frame_generation_provider", {"fsr"}))});
}

// More frames shown than the display shows: max_fps (0: the original's 60, uncapped: no limit) times frame
// generation's multiplier, past its refresh rate.
bool past_refresh(const Reader& reader)
{
    const int refresh = reader.caps().refresh_hz;
    const std::string mode = reader.value("frame_generation");
    if (refresh <= 0 || mode.size() != 2 || mode.back() != 'x') {
        return false;
    }
    const double multiplier = mode.front() - '0';
    constexpr double kRounding = 0.5; // (a refresh rate of 143.9 Hz is 144)
    const std::string fps = reader.value("max_fps");
    if (fps == "uncapped") {
        return true;
    }
    constexpr double kOriginalRate = 60.0;
    char* end = nullptr;
    const double asked = std::strtod(fps.c_str(), &end);
    const double rate = end == fps.c_str() || asked <= 0.0 ? kOriginalRate : asked;
    return rate * multiplier > static_cast<double>(refresh) + kRounding;
}

// A group's level: Off, Low, ... Ultra, and Custom - the values match none (settings_levels.h).
std::vector<Choice> level_choices()
{
    return {c("off", t::kOff),   c("low", t::kLow),   c("medium", t::kMedium),
            c("high", t::kHigh), c("ultra", t::kGfxUltra), c("custom", t::kPresetCustom)};
}

std::vector<Choice> percent(const std::vector<std::pair<const char*, const char*>>& list)
{
    std::vector<Choice> choices;
    choices.reserve(list.size());
    for (const auto& [value, label] : list) {
        choices.push_back(c(value, label));
    }
    return choices;
}

std::vector<Decl> declarations()
{
    using G = Group;
    using E = Effect;
    using O = Owner;
    using K = Kind;
    return {
        // ===== Graphics: the preset, the renderer (app/renderer_choice.h), the frame pacing (engine/sys/frame_pacing.h),
        // engine/gfx/graphics_options.h, smooth curves (render_pc/mesh_smoothing.h)
        // (the Options screen's Graphics tab offers the look and the groups' levels instead - settings_levels.h; this one
        // is still what the installer's recommendation writes through, settings_recommend.h)
        gfx("graphics_preset", K::kChoice, "")
            .pick({c("", t::kPresetCustom), c("original", t::kPresetOriginal), c("high", t::kPresetHigh), c("ultra", t::kPresetUltra)})
            .preset(),
        // (the graphics levels - settings_levels.h: the look, and each group's level; a group at a named level takes that
        // level's values - follow_levels -, one at Custom its settings' own)
        gfx("look", K::kChoice, "enhanced")
            .tab(G::kGraphics, t::kOptLook, t::kOptLookHelp)
            .pick({c("classic", t::kLookClassic), c("enhanced", t::kLookEnhanced)})
            .live(O::kSelf),
        gfx("level_lighting", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxLighting, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_shadows", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxShadows, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_reflections", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxReflections, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_sky", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxSky, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_surfaces", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxSurfaces, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_scenery", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxScenery, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("level_image", K::kChoice, "custom")
            .tab(G::kGraphics, t::kGfxImage, t::kOptLevelHelp)
            .pick(level_choices())
            .live(O::kSelf),
        gfx("renderer", K::kChoice, "vulkan")
            .tab(G::kGraphics, t::kOptRenderer, t::kOptRendererHelp)
            .pick({{.value = "vulkan", .label = "Vulkan", .needs = {{.cond = has(Cap::kVulkan), .reason = t::kNoVulkanGpu}}, .instead = "d3d9"},
                   c("d3d9", "Direct3D 9")})
            .restart(t::kRestartRenderer),
        gfx("ray_tracing", K::kSwitch, "0")
            .tab(G::kGraphics, t::kOptRayTracing, t::kOptRayTracingHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::kRayQueries))
            .need(has(Cap::k64Bit))
            // (round LIVELOOK: the device is made with ray tracing wherever the game could run it - switched live)
            .live(E::kRayTracing),
        gfx("max_fps", K::kChoice, "0")
            .tab(G::kGraphics, t::kOptMaxFps, t::kOptMaxFpsHelp)
            .pick({c("0", t::kMaxFpsOriginal), c("120", "120"), c("144", "144"), c("165", "165"), c("240", "240"), c("uncapped", t::kMaxFpsUncapped)})
            .open()
            .live(O::kPacing),
        // (frame generation and Reflex: gpu_vulkan/vulkan_framegen.h - FSR's makes 2x at most, DLSS-G's 4x on an RTX 50)
        gfx("frame_generation", K::kChoice, "off")
            .tab(G::kGraphics, t::kOptFrameGeneration, t::kOptFrameGenerationHelp)
            .pick({c("off", t::kOff),
                   c("2x", "2x"),
                   {.value = "3x", .label = "3x", .needs = {{.cond = all({has(Cap::kRtx50), negate(asked_is("frame_generation_provider", {"fsr"}))}), .reason = t::kMultiNeedsRtx50}}, .instead = "2x"},
                   {.value = "4x", .label = "4x", .needs = {{.cond = all({has(Cap::kRtx50), negate(asked_is("frame_generation_provider", {"fsr"}))}), .reason = t::kMultiNeedsRtx50}}, .instead = "2x"}})
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::k64Bit))
            .off("off")
            .restart(t::kRestartFrameGeneration),
        gfx("frame_generation_provider", K::kChoice, "auto")
            .tab(G::kGraphics, t::kOptFrameGenerationProvider, t::kHelpFrameGenerationProvider)
            .pick({c("auto", t::kAuto),
                   {.value = "dlss", .label = "DLSS", .needs = {{.cond = has(Cap::kRtx40), .reason = t::kDlssgNeedsRtx40}}, .instead = "fsr"},
                   c("fsr", "FSR")})
            .need(is_not("frame_generation", {"off"}))
            .off("auto")
            .restart(t::kRestartFrameGeneration),
        gfx("reflex", K::kChoice, "off")
            .tab(G::kGraphics, t::kOptReflex, t::kOptReflexHelp)
            .pick({c("off", t::kOff), c("on", t::kOn), c("boost", t::kReflexBoost)})
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::k64Bit))
            .need(has(Cap::kNvidia))
            .off("off")
            .restart(t::kRestartFrameGeneration),
        gfx("present_mode", K::kChoice, "vsync")
            .tab(G::kGraphics, t::kOptPresentMode, t::kOptPresentModeHelp)
            .pick({c("vsync", t::kOn), c("mailbox", t::kPresentMailbox), c("immediate", t::kPresentImmediate)})
            .live(O::kPacing),
        // (the frame-rate counter: devtools/fps_counter.h)
        gfx("show_fps", K::kSwitch, "0").tab(G::kGraphics, t::kOptShowFps, t::kOptShowFpsHelp).live(O::kPacing),
        gfx("anisotropy", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptAnisotropy, t::kOptAnisotropyHelp)
            .pick({c("0", t::kOff), c("2", "2x"), c("4", "4x"), c("8", "8x"), c("16", "16x")})
            .live(O::kDisplay),
        // (multisampling: off while upscaling - the upscaler's back buffer is single-sampled; round SKATERLIGHT: off under
        // ray tracing - a ray-traced view is lit pixel by pixel (gpu_vulkan/vulkan_surface_light.h) on single-sampled
        // targets, its anti-aliasing the upscaler's at full size - forces() below)
        gfx("msaa", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptMsaa, t::kOptMsaaHelp)
            .pick({c("0", t::kOff), c("2", "2x"), c("4", "4x"), c("8", "8x")})
            .need(negate(ray_tracing()), t::kMsaaUnderRayTracing)
            .need(is("upscaler", {"off"}), t::kOffWhileUpscaling)
            .off("0")
            .live(O::kDisplay),
        gfx("draw_distance_scale", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptDrawDistance, t::kOptDrawDistanceHelp)
            .pick({c("1", "1x"), c("1.5", "1.5x"), c("2", "2x"), c("3", "3x")})
            .live(O::kView),
        // (round NOCULL: it scaled the distance objects stopped being drawn at - nothing is culled by distance now)
        gfx("lod_distance_scale", K::kNumber, "1").retire(t::kRetiredLodDistance),
        gfx("rt_tessellation", K::kSwitch, "0").tab(G::kGraphics, t::kOptTessellation, t::kOptTessellationHelp).reload(),
        gfx("rt_tess_max_deviation", K::kNumber, "2")
            .tab(G::kGraphics, t::kOptTessDeviation, t::kOptTessDeviationHelp)
            .pick({c("1", "1"), c("2", "2"), c("3", "3"), c("4", "4")})
            .need(on("rt_tessellation"))
            .reload(),
        // (smooth_tess.h "Smoothing": rails and poles rounded, hard edges kept by the meshes' normals)
        gfx("rt_tess_smooth", K::kSwitch, "0").tab(G::kGraphics, t::kOptTessSmooth, t::kOptTessSmoothHelp).need(on("rt_tessellation")).reload(),
        gfx("rt_tess_smooth_strength", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptTessSmoothStrength, t::kOptTessSmoothStrengthHelp)
            .pick({c("0.5", "50%"), c("0.75", "75%"), c("1", "100%")})
            .need(on("rt_tess_smooth"))
            .reload(),
        gfx("rt_tess_level", K::kNumber, "3")
            .tab(G::kGraphics, t::kOptTessLevel, t::kOptTessLevelHelp)
            .pick({c("2", "2"), c("3", "3"), c("4", "4"), c("6", "6"), c("8", "8")})
            .need(on("rt_tessellation"))
            .reload(),
        gfx("rt_tess_test_heights", K::kSwitch, "0").need(on("rt_tessellation")).reload(),
        gfx("rt_displacement", K::kNumber, "0")
            .need(on("rt_tessellation"))
            .need(any({has(Cap::kHeightMaps), on("rt_tess_test_heights")}), t::kNeedsHeightMaps)
            .off("0")
            .reload(),
        // (added by building relief: facade_relief.h - the building fronts' windows, sills and bands as geometry, made at
        // load from the facade structures beside the level textures)
        gfx("building_relief", K::kSwitch, "1")
            .tab(G::kGraphics, t::kOptBuildingRelief, t::kOptBuildingReliefHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::kReliefMaps))
            .off("0")
            .reload(),
        gfx("building_relief_strength", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptBuildingReliefStrength, t::kHelpBuildingReliefStrength)
            .pick({c("0.5", t::kLow), c("1", t::kMedium), c("1.5", t::kHigh)})
            .need(on("building_relief"))
            .reload(),
        // PartyMod's (engine/gfx/settings.cpp, platform/sdl_window.cpp)
        gfx("ResolutionX", K::kNumber, "0").live(O::kDisplay),
        gfx("ResolutionY", K::kNumber, "0").live(O::kDisplay),
        gfx("dpi_aware", K::kSwitch, "1").restart(t::kRestartDpi),
        gfx("Windowed", K::kSwitch, "0").tab(G::kGraphics, t::kOptWindowed, t::kOptWindowedHelp).live(O::kDisplay),
        gfx("Borderless", K::kSwitch, "0").tab(G::kGraphics, t::kOptBorderless, t::kOptBorderlessHelp).live(O::kDisplay),
        gfx("AntiAliasing", K::kSwitch, "0")
            .need(negate(ray_tracing()), t::kMsaaUnderRayTracing)
            .need(is("upscaler", {"off"}), t::kOffWhileUpscaling)
            .need(is("msaa", {"0"}), t::kMsaaIsUsed)
            .live(O::kDisplay),
        gfx("HQShadows", K::kSwitch, "0").tab(G::kGraphics, t::kOptHqShadows, t::kOptHqShadowsHelp).live(O::kView),
        gfx("DistanceClipping", K::kSwitch, "0").tab(G::kGraphics, t::kOptClipping, t::kOptClippingHelp).live(O::kView),
        gfx("ClippingDistance", K::kNumber, "100")
            .tab(G::kGraphics, t::kOptClippingDistance, t::kHelpClippingdistance)
            .pick({c("25", "25%"), c("50", "50%"), c("75", "75%"), c("100", "100%")})
            .need(on("DistanceClipping"))
            .live(O::kView),
        gfx("Fog", K::kSwitch, "0").tab(G::kGraphics, t::kOptDistanceFog, t::kOptDistanceFogHelp).live(O::kView),
        gfx("DisableBlur", K::kSwitch, "1")
            .tab(G::kGraphics, t::kOptScreenBlur, t::kOptScreenBlurHelp)
            .pick({c("1", t::kOff), c("0", t::kOn)})
            .live(O::kView),
        gfx("OcclusionCulling", K::kSwitch, "1").tab(G::kGraphics, t::kOptOcclusionCulling, t::kOptOcclusionCullingHelp).live(O::kView),
        gfx("vulkan_device", K::kNumber, "-1").need(vulkan(), t::kNeedsVulkan).restart(t::kRestartDevice),
        gfx("vulkan_validation", K::kSwitch, "0").need(vulkan(), t::kNeedsVulkan).restart(t::kRestartDevice),
        // (the split comparison: devtools/compare_split.h - Direct3D 9 draws both sides the same)
        gfx("compare_split", K::kSwitch, "0").need(vulkan(), t::kNeedsVulkan).live(O::kCompare),
        gfx("compare_divider", K::kNumber, "0.5").need(on("compare_split")).live(O::kCompare),
        gfx("compare_labels", K::kSwitch, "1").need(on("compare_split")).live(O::kCompare),

        // ===== Lighting: the sun every effect lights by (engine/gfx/rt_scene.h scene_sun), the time of day
        // (engine/gfx/rt_daylight.h), shadows (gpu_vulkan/vulkan_rt_shadows.h), occlusion and bounce light
        // (vulkan_rt_effects.h), the lamps (vulkan_rt_lights.h)
        // (round S: the sun is the level's own, or the clock's - the game's sun and per-level opt-outs retired; the
        // console's `rt sun source` keeps a fixed direction for experiments)
        gfx("rt_sun_source", K::kText, "level").retire(t::kRetiredSunSource),
        gfx("tod", K::kChoice, "level")
            .tab(G::kLighting, t::kOptTod, t::kOptTodHelp)
            .pick({c("level", t::kOptSunLevel), c("dawn", t::kTodDawn), c("morning", t::kTodMorning), c("noon", t::kTodNoon),
                   c("afternoon", t::kTodAfternoon), c("dusk", t::kTodDusk), c("night", t::kTodNight)})
            .open()
            .off("level")
            .live(E::kTimeOfDay),
        gfx("tod_cycle", K::kChoice, "off")
            .tab(G::kLighting, t::kOptTodCycle, t::kOptTodCycleHelp)
            .pick({c("off", t::kOff), c("on", t::kOn)})
            .alias("0", "off")
            .alias("1", "on")
            .off("off")
            .live(E::kTimeOfDay),
        gfx("tod_cycle_minutes", K::kNumber, "24")
            .tab(G::kLighting, t::kOptTodCycleMinutes, t::kHelpTodCycleMinutes)
            .pick({c("12", "12 min"), c("24", "24 min"), c("48", "48 min"), c("96", "96 min")})
            .need(is("tod_cycle", {"on"}))
            .live(E::kTimeOfDay),
        // (round S) the moon's phase when the clock starts (new, first, full, last or its age in days)
        gfx("tod_moon", K::kChoice, "full")
            .tab(G::kLighting, t::kOptTodMoon, t::kOptTodMoonHelp)
            .pick({c("new", t::kMoonNew), c("first", t::kMoonFirst), c("full", t::kMoonFull), c("last", t::kMoonLast)})
            .open()
            .need(tod_runs(), t::kNeedsTimeOfDay)
            .live(E::kTimeOfDay),
        gfx("tod_levels", K::kText, "")
            .off("")
            .live(E::kTimeOfDay),
        gfx("rt_shadows", K::kSwitch, "0")
            .tab(G::kLighting, t::kOptShadows, t::kOptShadowsHelp)
            .need(ray_tracing())
            .live(E::kShadows),
        // (lighting round A - one shadow model: the sun's visibility at every lit pixel, never a blend or a darkening
        // over the bake - its strength, the sky test and the bake's agreement retired)
        gfx("rt_shadow_strength", K::kNumber, "0.5").retire(t::kOneShadowModel),
        // (round S - one sun and one moon: the shadows' penumbra is the light's own disc, never a chosen size)
        gfx("rt_shadow_softness", K::kNumber, "0").retire(t::kRetiredLightSize),
        gfx("rt_shadow_objects", K::kSwitch, "1")
            .tab(G::kLighting, t::kOptShadowObjects, t::kOptShadowObjectsHelp)
            .need(on("rt_shadows"))
            .live(E::kShadows),
        gfx("rt_shadow_rays", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptShadowRays, t::kOptShadowRaysHelp)
            .pick({c("1", "1"), c("2", "2"), c("4", "4"), c("8", "8"), c("16", "16")})
            .need(on("rt_shadows"))
            .live(E::kShadows),
        gfx("rt_shadow_match_bake", K::kSwitch, "1").retire(t::kOneShadowModel),
        gfx("rt_shadow_covered", K::kSwitch, "0").retire(t::kOneShadowModel),
        gfx("rt_shadow_sky_rays", K::kNumber, "5").retire(t::kOneShadowModel),
        gfx("rt_ao", K::kSwitch, "0").tab(G::kLighting, t::kOptAo, t::kOptAoHelp).need(ray_tracing()).live(E::kAo),
        // (round O: occlusion is the indirect light's visibility - no strength; its reach one light field cell)
        gfx("rt_ao_strength", K::kNumber, "0.6").retire(t::kRetiredOneLight),
        gfx("rt_ao_radius", K::kNumber, "48").retire(t::kRetiredOneLight),
        gfx("rt_ao_rays", K::kNumber, "4")
            .tab(G::kLighting, t::kOptAoRays, t::kHelpRtAoRays)
            .pick({c("1", "1"), c("2", "2"), c("4", "4"), c("8", "8")})
            .need(on("rt_ao"))
            .live(E::kAo),
        gfx("rt_ao_characters", K::kNumber, "1").retire(t::kRetiredOneLight), // (round O: one rule for every object)
        // (the denoisers: left to DLSS Ray Reconstruction while it runs - vulkan_upscale.h)
        gfx("rt_ao_denoise", K::kSwitch, "1")
            .need(on("rt_ao"))
            .need(negate(on("ray_reconstruction")), t::kRayReconstructionDenoises)
            .live(E::kAo),
        // (lighting round A: the bounce light per pixel in a view not lit per surface - cel shading, MSAA; round LD2:
        // its hits lit by the lighting state - no light store read)
        gfx("rt_gi", K::kSwitch, "0")
            .tab(G::kLighting, t::kOptGi, t::kOptGiHelp)
            .need(ray_tracing())
            .live(E::kGi),
        gfx("rt_gi_strength", K::kNumber, "1").retire(t::kRetiredOneLight), // (round O: the bounce added whole)
        gfx("rt_gi_rays", K::kNumber, "4")
            .tab(G::kLighting, t::kOptGiRays, t::kHelpRtGiRays)
            .pick({c("1", "1"), c("2", "2"), c("4", "4"), c("8", "8")})
            .need(on("rt_gi"))
            .live(E::kGi),
        gfx("rt_gi_distance", K::kNumber, "600")
            .tab(G::kGraphics, t::kOptGiDistance, t::kOptGiDistanceHelp)
            .pick({c("300", t::kShort), c("600", t::kMedium), c("1200", t::kLong)})
            .need(on("rt_gi"))
            .live(E::kGi),
        gfx("rt_gi_denoise", K::kSwitch, "1")
            .need(on("rt_gi"))
            .need(negate(on("ray_reconstruction")), t::kRayReconstructionDenoises)
            .live(E::kGi),
        // (Auto, the default: lit only in the dark - the time of day's night or a dark level)
        gfx("rt_lights", K::kChoice, "auto")
            .tab(G::kLighting, t::kOptLights, t::kOptLightsHelp)
            .pick({c("0", t::kOff), c("auto", t::kAuto), c("1", t::kOn)})
            .need(ray_tracing())
            .off("0")
            .live(E::kLights),
        gfx("rt_lights_strength", K::kNumber, "1")
            .tab(G::kLighting, t::kOptLightsStrength, t::kHelpRtLightsStrength)
            .pick({c("0.35", t::kLow), c("0.6", t::kMedium), c("1", t::kHigh), c("2", "Max")})
            .need(is_not("rt_lights", {"0"}))
            .live(E::kLights),
        gfx("rt_lights_shadowed", K::kNumber, "4")
            .tab(G::kLighting, t::kOptLightsShadowed, t::kHelpRtLightsShadowed)
            .pick({c("1", "1"), c("2", "2"), c("4", "4"), c("8", "8")})
            .need(is_not("rt_lights", {"0"}))
            .live(E::kLights),
        // (round LD2: the passes tier deleted - the lamps' direct light is ReSTIR DI's, the indirect light ReSTIR GI's,
        // in every view lit per surface)
        gfx("direct_light", K::kText, "auto").retire(t::kRetiredPassesTier),
        gfx("indirect_light", K::kText, "auto").retire(t::kRetiredPassesTier),
        gfx("rt_lights_max", K::kNumber, "64")
            .tab(G::kGraphics, t::kOptLightsMax, t::kOptLightsMaxHelp)
            .pick({c("16", "16"), c("32", "32"), c("64", "64"), c("128", "128"), c("256", "256")})
            .need(is_not("rt_lights", {"0"}))
            .live(E::kLights),
        gfx("rt_lights_emissive", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptLightsEmissive, t::kOptLightsEmissiveHelp)
            .pick(percent({{"0", "Off"}, {"0.5", "50%"}, {"1", "100%"}, {"2", "200%"}}))
            .need(is_not("rt_lights", {"0"}))
            .live(E::kLights),

        // ===== Surfaces: per-pixel lighting and the surface maps
        // (gpu_vulkan/vulkan_surface.h), detail materials (vulkan_detail.h), reflections (vulkan_rt_reflections.h),
        // grass (vulkan_grass.h), decals and clutter (vulkan_scatter.h), water (vulkan_water.h)
        // (round LD2 - docs/design/lights-data.md: nothing of the original's bake lights a ray-traced level - every level
        // is lit by its light file's lamps and the sun, moon and sky; the relit mode and its rays are gone)
        gfx("rt_relit", K::kSwitch, "0").retire(t::kRetiredLightFile),
        gfx("rt_relit_sky_rays", K::kNumber, "24").retire(t::kRetiredLightFile),
        gfx("rt_relit_sun_rays", K::kNumber, "4").retire(t::kRetiredLightFile),
        gfx("rt_pbr", K::kSwitch, "0")
            .tab(G::kSurfaces, t::kOptPbr, t::kOptPbrHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::kSurfaceMaps))
            .live(E::kPbr),
        // (round M - the material table and the light model decide them: rt_material_table.h, rt_brdf.h)
        gfx("rt_pbr_specular", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("rt_pbr_normal_strength", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("rt_pbr_objects", K::kSwitch, "1").tab(G::kGraphics, t::kOptPbrObjects, t::kOptPbrObjectsHelp).need(on("rt_pbr")).live(E::kPbr),
        // (added by surface relief: parallax occlusion mapping on the surface-mapped brick, stone, gravel...)
        gfx("rt_relief", K::kSwitch, "0").tab(G::kSurfaces, t::kOptRelief, t::kOptReliefHelp).need(on("rt_pbr")).live(E::kPbr),
        gfx("rt_relief_strength", K::kNumber, "1").retire(t::kRetiredMaterials),
        // (the material library makes it fuller; without it each surface's kind still comes from its surface map)
        gfx("rt_detail", K::kSwitch, "0").tab(G::kSurfaces, t::kOptDetail, t::kOptDetailHelp).need(on("rt_pbr")).live(E::kDetail),
        gfx("rt_detail_strength", K::kNumber, "1").retire(t::kRetiredMaterials),
        // (the offline relit data, not draw-time de-lighting)
        gfx("rt_delight", K::kSwitch, "0").retire(t::kRetired),
        gfx("rt_delight_strength", K::kNumber, "0.5").retire(t::kRetired),
        // (added for the characters: their surface maps, skin, cloth and hair - on top of rt_pbr)
        gfx("rt_characters", K::kSwitch, "1")
            .tab(G::kSurfaces, t::kOptCharacters, t::kOptCharactersHelp)
            .need(on("rt_pbr"))
            .live(E::kPbr),
        gfx("rt_characters_skin", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("rt_characters_cloth", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("rt_characters_hair", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("rt_reflections", K::kSwitch, "0")
            .tab(G::kSurfaces, t::kOptReflections, t::kOptReflectionsHelp)
            .need(ray_tracing())
            .live(E::kReflections),
        // (retired by the reflections' one light model: how much a surface reflects is its material's - the light
        // model's E for its F0 and roughness (engine/gfx/rt_brdf.h), Fresnel always: a strength scaled a physical
        // amount and "off" was a non-physical mirror; glass's roughness is the material table's glass)
        gfx("rt_reflection_strength", K::kNumber, "0.5").retire(t::kRetiredMaterials),
        gfx("rt_reflection_fresnel", K::kSwitch, "1").retire(t::kRetiredMaterials),
        // (retired by the physical air: glass reflects as glass does - F0 0.04)
        gfx("rt_glass_reflectance", K::kNumber, "0.2").retire(t::kRetiredPhysical),
        gfx("rt_glass_roughness", K::kNumber, "0.05").retire(t::kRetiredMaterials),
        // (retired too: it multiplied the surface-mapped surfaces' reflections - a factor on a physical term. Not kept
        // as a cost switch: a mapped surface leaves its environment's specular to the pass, so the only consistent
        // "off" is the surface keeping its own estimate, which rt_reflections=0 is; and the pass already traces only
        // the texels smoother than kReflectionRoughest)
        gfx("rt_reflection_surfaces", K::kNumber, "1").retire(t::kRetiredMaterials),
        gfx("grass", K::kSwitch, "0").tab(G::kSurfaces, t::kOptGrass, t::kOptGrassHelp).need(vulkan(), t::kNeedsVulkan).live(E::kGrass),
        gfx("grass_density", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptGrassDensity, t::kHelpGrassDensity)
            .pick({c("0.5", t::kLow), c("1", t::kMedium), c("1.5", t::kHigh), c("2.5", "Thick")})
            .need(on("grass"))
            .live(E::kGrass),
        gfx("grass_height", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptGrassHeight, t::kHelpGrassHeight)
            .pick({c("0.6", "Short"), c("1", t::kMedium), c("1.5", "Long"), c("2.2", "Wild")})
            .need(on("grass"))
            .live(E::kGrass),
        // (round CULL2: the distance the blades sank into the ground by - grass is drawn as far as it is seen now,
        // thinned with the distance)
        gfx("grass_distance", K::kNumber, "50").retire(t::kRetiredGrassDistance),
        // (snow: a layer over every outdoor level's open ground, its trails, its spray, snow falling - vulkan_snow.h)
        gfx("snow", K::kSwitch, "0")
            .tab(G::kSurfaces, t::kOptSnow, t::kOptSnowHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::kLevelOutdoor))
            .live(E::kSnow),
        gfx("snow_depth", K::kNumber, "8")
            .tab(G::kSurfaces, t::kOptSnowDepth, t::kHelpSnowDepth)
            .pick({c("3", "Dusting"), c("8", t::kMedium), c("14", "Deep"), c("20", "Powder day")})
            .need(on("snow"))
            .live(E::kSnow),
        gfx("snow_trail_quality", K::kNumber, "2")
            .tab(G::kSurfaces, t::kOptSnowTrails, t::kHelpSnowTrailQuality)
            .pick({c("1", t::kLow), c("2", t::kMedium), c("3", t::kHigh)})
            .need(on("snow"))
            .live(E::kSnow),
        gfx("snowfall", K::kSwitch, "1").tab(G::kSurfaces, t::kOptSnowfall).need(on("snow")).live(E::kSnow),
        // (rain: the rate in mm of water an hour - everything else follows from it; vulkan_rain.h, engine/gfx/rain.h)
        gfx("rain", K::kNumber, "0")
            .tab(G::kSurfaces, t::kOptRain, t::kOptRainHelp)
            .pick({c("0", t::kOff), c("1", "Light"), c("4", "Moderate"), c("12", "Heavy"), c("40", "Downpour")})
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::kLevelOutdoor))
            .live(E::kRain),
        // (paint trails: every skater's line of paint, widening and splattering with its combo - vulkan_paint.h)
        gfx("paint_trails", K::kSwitch, "0")
            .tab(G::kGameplay, t::kOptPaint, t::kOptPaintHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kPaint),
        gfx("paint_trail_scale", K::kNumber, "1")
            .tab(G::kGameplay, t::kOptPaintScale, t::kHelpSnowfall)
            .pick({c("0.6", "Thin"), c("1", t::kMedium), c("1.5", "Wide"), c("2", "Huge")})
            .need(on("paint_trails"))
            .live(E::kPaint),
        gfx("paint_trail_colour", K::kChoice, "")
            .tab(G::kGameplay, t::kOptPaintColour)
            .pick({c("", "By player"), c("pink", "Pink"), c("cyan", "Cyan"), c("lime", "Lime"), c("orange", "Orange"),
                   c("yellow", "Yellow"), c("violet", "Violet"), c("red", "Red"), c("white", "White")})
            .open()
            .need(on("paint_trails"))
            .live(E::kPaint),
        gfx("rt_decals", K::kSwitch, "0").tab(G::kSurfaces, t::kOptDecals, t::kOptDecalsHelp).need(vulkan(), t::kNeedsVulkan).live(E::kScatter),
        gfx("rt_decals_density", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptDecalsDensity, t::kHelpRtDecalsDensity)
            .pick({c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh), c("3", "Grimy")})
            .need(on("rt_decals"))
            .live(E::kScatter),
        gfx("clutter", K::kSwitch, "0").tab(G::kSurfaces, t::kOptClutter, t::kOptClutterHelp).need(vulkan(), t::kNeedsVulkan).live(E::kScatter),
        gfx("clutter_density", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptClutterDensity, t::kHelpClutterDensity)
            .pick({c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh), c("3", "Messy")})
            .need(on("clutter"))
            .live(E::kScatter),
        gfx("rt_water", K::kSwitch, "0").tab(G::kSurfaces, t::kOptWater, t::kOptWaterHelp).need(vulkan(), t::kNeedsVulkan).live(E::kWater),
        // (added by the physical waves: the weather's wind 10 m up, metres a second - engine/gfx/wind.h; auto: the air's
        // weather's, rt_fog_air. Each water body's waves are its wind's, fetch's and depth's - water_waves.h)
        gfx("rt_wind", K::kText, "auto")
            .tab(G::kSurfaces, t::kOptWaterWind, t::kOptWindHelp)
            .pick({c("auto", t::kAuto), c("0", "Still"), c("2", "Light air"), c("5", "Breeze"), c("9", "Fresh"),
                   c("14", "Strong")})
            .live(E::kWater), // (round W: the one wind - water, grass, clutter, snow, rain and clouds; not only rt_water's)
        // (retired by the physical waves: the waves' height and the wind's strength and way are the weather's wind over
        // each body - rt_wind)
        gfx("rt_water_waves", K::kNumber, "1").retire(t::kRetiredWaves),
        gfx("rt_water_wind", K::kNumber, "1").retire(t::kRetiredWaves),
        gfx("rt_water_clarity", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptWaterClarity, t::kHelpRtWaterClarity)
            .pick({c("0.5", "Murky"), c("1", "Normal"), c("2", "Clear"), c("3", "Crystal")})
            .need(on("rt_water"))
            .live(E::kWater),
        gfx("rt_water_foam", K::kNumber, "1")
            .tab(G::kSurfaces, t::kOptWaterFoam, t::kHelpRtWaterFoam)
            .pick({c("0", t::kOff), c("0.5", "50%"), c("1", "100%"), c("2", "200%")})
            .need(on("rt_water"))
            .live(E::kWater),
        gfx("rt_water_tint", K::kText, "auto")
            .tab(G::kSurfaces, t::kOptWaterTint, t::kHelpRtWaterTint)
            .pick({c("auto", t::kAuto), c("0.08,0.3,0.42", "Deep blue"), c("0.1,0.45,0.45", "Tropical"), c("0.2,0.32,0.22", "Green")})
            .need(on("rt_water"))
            .live(E::kWater),
        // (the surface moved by the waves: render_pc/water_geometry.h - a level's water is split as it loads)
        gfx("rt_water_geometry", K::kSwitch, "1")
            .tab(G::kSurfaces, t::kOptWaterGeometry, t::kOptWaterGeometryHelp)
            .need(on("rt_water"))
            .live(E::kWater),
        gfx("rt_water_wind_heading", K::kText, "auto").retire(t::kRetiredWaves),
        gfx("rt_water_screen_reflections", K::kSwitch, "1").retire(t::kRetiredWaterReflections), // (round U2)

        // ===== Sky: the sky and clouds (gpu_vulkan/vulkan_rt_sky_pass.h), the sun, its rays, the bloom and the sky model
        // (vulkan_rt_sun.h, vulkan_rt_sky.h), the fog and haze (vulkan_rt_fog.h)
        gfx("rt_sky", K::kSwitch, "0").tab(G::kSky, t::kOptSky, t::kOptSkyHelp).need(vulkan(), t::kNeedsVulkan).live(E::kSky),
        gfx("rt_clouds", K::kSwitch, "0").tab(G::kSky, t::kOptClouds, t::kOptCloudsHelp).need(on("rt_sky")).live(E::kSky),
        gfx("rt_cloud_coverage", K::kText, "auto")
            .tab(G::kSky, t::kOptCloudCoverage, t::kHelpRtCloudCoverage)
            .pick({c("auto", t::kAuto), c("0", "Clear"), c("0.25", "25%"), c("0.5", "50%"), c("0.75", "75%"), c("1", "Overcast")})
            .need(on("rt_clouds"))
            .live(E::kSky),
        gfx("rt_cloud_quality", K::kNumber, "1")
            .tab(G::kSky, t::kOptCloudQuality, t::kHelpRtCloudQuality)
            .pick({c("0", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(on("rt_clouds"))
            .live(E::kSky),
        gfx("rt_cloud_speed", K::kNumber, "1").retire(t::kRetiredCloudSpeed), // (round W: the one wind)
        gfx("rt_cloud_shadows", K::kSwitch, "0").tab(G::kGraphics, t::kOptCloudShadows, t::kOptCloudShadowsHelp).need(on("rt_clouds")).live(E::kSky),
        gfx("rt_sky_match", K::kNumber, "0.8").retire(t::kRetired), // (the sky is the time of day's atmosphere alone)
        gfx("rt_sky_model", K::kSwitch, "0").tab(G::kSky, t::kOptSkyModel, t::kOptSkyModelHelp).need(ray_tracing()).live(E::kSun),
        gfx("rt_sun", K::kSwitch, "0").tab(G::kSky, t::kOptSun, t::kOptSunHelp).need(vulkan(), t::kNeedsVulkan).live(E::kSun),
        // (retired by the physical air: the sun's colour is the atmosphere's, its disc the real sun's size)
        gfx("rt_sun_colour", K::kText, "auto").retire(t::kRetiredPhysical),
        gfx("rt_sun_size", K::kNumber, "1").retire(t::kRetiredPhysical),
        // (an older ini's screen-space rays: the volumetric light's shafts replaced them - rt_fog, rt_fog_strength)
        gfx("rt_shafts", K::kSwitch, "0").retire(t::kRetiredShafts),
        gfx("rt_shaft_strength", K::kNumber, "0.8").retire(t::kRetiredShafts),
        gfx("rt_fog", K::kSwitch, "0").tab(G::kSky, t::kOptFog, t::kOptFogHelp).need(ray_tracing()).live(E::kFog),
        // (changed by the physical air: the weather - how clear the air is, a visibility - rt_sky.h Weather: the sky's
        // aerosol and the level's air, one medium. An older ini's "cinematic" is hazy. The air is lit by the relit
        // level's sun alone: without the level relit there is no sunlit air - rt_volume_light.h MediumLight)
        gfx("rt_fog_air", K::kChoice, "clear")
            .tab(G::kSky, t::kOptAtmosphere, t::kOptAtmosphereHelp)
            .pick({c("clear", t::kAirClear), c("hazy", t::kAirHazy), c("misty", t::kAirMisty)})
            .alias("0", "clear")
            .alias("1", "hazy")
            .alias("cinematic", "hazy")
            .alias("2", "misty")
            .need(any({on("rt_fog"), on("rt_sky"), on("rt_sky_model")}), t::kNeedsFogOrSky)
            .live(E::kFog),
        gfx("rt_fog_strength", K::kNumber, "1").retire(t::kRetiredPhysical),
        // (added by the god rays: the shadows of the light the air scatters near the sun resolved at the screen's
        // resolution - its streaks through branches and past towers; on or off - rt_volume_light.h god_ray_peak. Lit by
        // the relit level's sun alone, as the air)
        gfx("rt_fog_god_rays", K::kSwitch, "1")
            .tab(G::kSky, t::kOptGodRays, t::kOptGodRaysHelp)
            .need(on("rt_fog"))
            .live(E::kFog),
        gfx("rt_fog_quality", K::kNumber, "1")
            .tab(G::kSky, t::kOptShaftQuality, t::kHelpRtFogQuality)
            .pick({c("0", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(on("rt_fog"))
            .live(E::kFog),
        // (the haze is the fog pass's in a level without fog: the pass runs with rt_fog alone - vulkan_rt_fog.cpp)
        gfx("rt_fog_haze", K::kSwitch, "1")
            .tab(G::kSky, t::kOptHaze, t::kOptHazeHelp)
            .need(on("rt_fog"))
            .need(has(Cap::kLevelWithoutFog))
            .live(E::kFog),
        // (retired by the physical air: the haze is the weather's aerosol - rt_fog_air -, its phase the aerosol's)
        gfx("rt_fog_haze_density", K::kNumber, "0.3").retire(t::kRetiredPhysical),
        gfx("rt_fog_haze_height", K::kNumber, "600").retire(t::kRetiredPhysical),
        gfx("rt_fog_mode", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptFogMode, t::kOptFogModeHelp)
            .pick({c("0", t::kFogReplaces), c("1", t::kFogKeepsLevels)})
            .need(on("rt_fog"))
            .live(E::kFog),
        gfx("rt_fog_density", K::kNumber, "1")
            .tab(G::kGraphics, t::kOptFogDensity, t::kHelpRtFogDensity)
            .pick({c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh), c("4", "Thick")})
            .need(on("rt_fog"))
            .live(E::kFog),
        gfx("rt_fog_height", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptFogHeight, t::kOptFogHeightHelp)
            .pick({c("0", t::kFogEven), c("300", t::kFogLow), c("800", t::kFogGround)})
            .need(on("rt_fog"))
            .live(E::kFog),
        gfx("rt_fog_anisotropy", K::kNumber, "0.75").retire(t::kRetiredPhysical),
        // (0: rt_fog_quality's steps)
        gfx("rt_fog_steps", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptFogSteps, t::kOptFogStepsHelp)
            .pick({c("0", t::kAuto), c("32", "32"), c("64", "64"), c("128", "128")})
            .need(on("rt_fog"))
            .live(E::kFog),

        // ===== Colour: the camera - its exposure and tone mapping (gpu_vulkan/vulkan_hdr.h) -, the bloom and the lens
        // (vulkan_rt_sun.h). (Retired by round F, a linear frame: rt_hdr - on Vulkan the frame is always linear light in
        // float targets, mapped to the display once; it changed the lighting - clamps, a screen blend -, not only the
        // output. An HDR display's output is to come as its own key.)
        gfx("rt_hdr", K::kSwitch, "0").retire(t::kRetiredLinearFrame),
        // (round LOOK) a level's own look (its light file's `look` - settings_look.h) over the player's values
        gfx("level_looks", K::kSwitch, "1").tab(G::kColour, t::kOptLevelLooks, t::kOptLevelLooksHelp).need(ray_tracing()).live(O::kSelf),
        gfx("rt_exposure", K::kNumber, "0")
            .tab(G::kColour, t::kOptExposure, t::kHelpRtExposure)
            .pick({c("-1", "-1"), c("-0.5", "-0.5"), c("0", "0"), c("0.5", "+0.5"), c("1", "+1")})
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr),
        // (added by the low sun's glare; round S: the eye's adaptation, on / off - any number above 0 is on: its range is
        // the eye's, never a number of stops)
        gfx("rt_exposure_adapt", K::kNumber, "1")
            .tab(G::kColour, t::kOptExposureAdapt, t::kOptExposureAdaptHelp)
            .pick({c("0", t::kOff), c("1", t::kOn)})
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr),
        // (round EX) local exposure (gpu_vulkan/vulkan_hdr.h): UE5's, its new-project parameters
        gfx("rt_local_exposure", K::kSwitch, "1")
            .tab(G::kColour, t::kOptLocalExposure, t::kOptLocalExposureHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr)
            .off("0"),
        // (round U0b LIGHT COLOUR) the camera's auto white balance (gpu_vulkan/vulkan_hdr.h, engine/gfx/rt_white_balance.h);
        // 0: round L's fixed daylight white
        gfx("rt_white_balance", K::kSwitch, "1")
            .tab(G::kColour, t::kOptWhiteBalance, t::kOptWhiteBalanceHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr)
            .off("0"),
        // (round EX: 2, ACES's reference rendering and output transforms, the default)
        gfx("rt_tonemap", K::kNumber, "2")
            .tab(G::kColour, t::kOptTonemap, t::kHelpRtTonemap)
            .pick({c("0", "Game"), c("1", "Filmic"), c("2", "ACES")})
            .need(vulkan(), t::kNeedsVulkan)
            .off("0")
            .live(E::kHdr),
        gfx("rt_white_point", K::kNumber, "1.25")
            .tab(G::kColour, t::kOptWhitePoint, t::kHelpRtWhitePoint)
            .pick({c("1", "1"), c("1.25", "1.25"), c("2", "2"), c("4", "4")})
            .need(vulkan(), t::kNeedsVulkan)
            .need(is_not("rt_tonemap", {"2"}), t::kNeedsOtherCurve) // (ACES has a white of its own - vulkan_hdr.h)
            .live(E::kHdr),
        gfx("rt_saturation", K::kNumber, "1")
            .tab(G::kColour, t::kOptSaturation, t::kHelpRtSaturation)
            .pick(percent({{"0.8", "80%"}, {"1", "100%"}, {"1.2", "120%"}, {"1.4", "140%"}}))
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr),
        gfx("rt_contrast", K::kNumber, "1")
            .tab(G::kColour, t::kOptContrast, t::kHelpRtContrast)
            .pick(percent({{"0.9", "90%"}, {"1", "100%"}, {"1.1", "110%"}, {"1.2", "120%"}}))
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kHdr),
        gfx("rt_grade_lut", K::kText, "").need(vulkan(), t::kNeedsVulkan).live(E::kHdr),
        gfx("rt_bloom", K::kSwitch, "0").tab(G::kColour, t::kOptBloom, t::kOptBloomHelp).need(vulkan(), t::kNeedsVulkan).live(E::kSun),
        // (retired by the physical air: the glare is the eye's - vulkan_rt_sun.h kGlarePerOctave)
        gfx("rt_bloom_strength", K::kNumber, "0.05").retire(t::kRetiredPhysical),
        gfx("rt_lens_dirt", K::kSwitch, "0").tab(G::kGraphics, t::kOptLensDirt, t::kOptLensDirtHelp).need(any({on("rt_bloom"), on("rt_sun")}), t::kNeedsBloomOrSun).live(E::kSun),

        // ===== Camera: motion blur, depth of field, the colour grade (gpu_vulkan/vulkan_camera_fx.h)
        gfx("rt_motion_blur", K::kSwitch, "0")
            .tab(G::kCamera, t::kOptMotionBlur, t::kOptMotionBlurHelp)
            .need(vulkan(), t::kNeedsVulkan)
            .live(E::kCameraFx),
        gfx("rt_motion_blur_strength", K::kNumber, "0.5")
            .tab(G::kCamera, t::kOptMotionBlurStrength, t::kHelpRtMotionBlurStrength)
            .pick({c("0.25", t::kLow), c("0.5", t::kMedium), c("0.75", t::kHigh), c("1", "Max")})
            .need(on("rt_motion_blur"))
            .live(E::kCameraFx),
        gfx("rt_dof", K::kSwitch, "0").tab(G::kCamera, t::kOptDof, t::kOptDofHelp).need(vulkan(), t::kNeedsVulkan).live(E::kCameraFx),
        // (the lens's f-number since round DOF - engine/gfx/camera_lens.h; the old Low / Medium strengths read as those
        // steps - the old High and Max, 0.7 and 1, are f-numbers of the new steps as they stand: Max and High)
        gfx("rt_dof_strength", K::kNumber, "1.4")
            .tab(G::kCamera, t::kOptDofStrength, t::kHelpRtDofStrength)
            .pick({c("2.8", t::kLow), c("1.4", t::kMedium), c("1", t::kHigh), c("0.7", "Max")})
            .alias("0.2", "2.8")
            .alias("0.4", "1.4")
            .need(on("rt_dof"))
            .live(E::kCameraFx),
        gfx("rt_grade", K::kChoice, "off")
            .tab(G::kCamera, t::kOptGrade, t::kOptGradeHelp)
            .pick({c("off", t::kOff), c("neutral", t::kGradeNeutral), c("warm", t::kGradeWarm), c("cool", t::kGradeCool),
                   c("filmic", t::kGradeFilmic), c("bleach", t::kGradeBleach), c("skate_video", t::kGradeSkateVideo),
                   c("level", t::kGradeLevel)})
            .need(vulkan(), t::kNeedsVulkan)
            .off("off")
            .live(E::kCameraFx),
        gfx("rt_grade_strength", K::kNumber, "1")
            .tab(G::kCamera, t::kOptGradeStrength, t::kHelpRtGradeStrength)
            .pick(percent({{"0.5", "50%"}, {"0.75", "75%"}, {"1", "100%"}}))
            .need(is_not("rt_grade", {"off", "neutral"}), t::kNeedsLook)
            .live(E::kCameraFx),
        // (an art style with a vignette / grain of its own keeps it: vulkan_camera_fx.cpp)
        gfx("rt_grade_vignette", K::kNumber, "0")
            .tab(G::kCamera, t::kOptGradeVignette, t::kHelpRtGradeVignette)
            .pick({c("0", t::kOff), c("0.35", t::kLow), c("0.65", t::kMedium), c("1", t::kHigh)})
            .need(is_not("rt_grade", {"off"}))
            .need(negate(is("rt_style", {"noir", "thermal"})), t::kStyleOwnVignette)
            .live(E::kCameraFx),
        gfx("rt_grade_grain", K::kNumber, "0")
            .tab(G::kCamera, t::kOptGradeGrain, t::kHelpRtGradeGrain)
            .pick({c("0", t::kOff), c("0.35", t::kLow), c("0.65", t::kMedium), c("1", t::kHigh)})
            .need(is_not("rt_grade", {"off"}))
            .need(negate(is("rt_style", {"noir", "thermal", "comic", "sketch"})), t::kStyleOwnGrain)
            .live(E::kCameraFx),
        gfx("rt_grade_levels", K::kText, "").need(is("rt_grade", {"level"}), t::kNeedsPerLevelGrade).live(E::kCameraFx),

        // ===== Style: the art styles (gpu_vulkan/vulkan_style.h, vulkan_style_looks.h, vulkan_style_film.h) - rt_style
        // first, then each style's knobs; cel is cel shading (engine/gfx/rt_cel.h), fisheye the lens (vulkan_fisheye.h)
        gfx("rt_style", K::kChoice, "off")
            .tab(G::kStyle, t::kOptStyle, t::kOptStyleHelp)
            .pick({c("off", t::kOff), c("toon", t::kStyleToon), c("cel", t::kStyleCel), c("comic", t::kStyleComic),
                   c("sketch", t::kStyleSketch), c("vhs", t::kStyleVhs), c("retro", t::kStyleRetro),
                   c("watercolour", t::kStyleWatercolour), c("noir", t::kStyleNoir), c("thermal", t::kStyleThermal),
                   c("fisheye", t::kStyleFisheye), c("fisheye_vhs", t::kStyleFisheyeVhs)})
            .alias("0", "off")
            .alias("1", "toon")
            .need(vulkan(), t::kNeedsVulkan)
            .off("off")
            .live(E::kStyle),
        gfx("rt_style_strength", K::kNumber, "1")
            .tab(G::kStyle, t::kOptStyleStrength, t::kHelpRtStyleStrength)
            .pick(percent({{"0.5", "50%"}, {"0.75", "75%"}, {"1", "100%"}}))
            .need(is("rt_style", {"toon", "comic", "sketch", "vhs", "retro", "watercolour", "noir", "thermal", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_fisheye_strength", K::kNumber, "0.75")
            .tab(G::kStyle, t::kOptFisheyeStrength, t::kHelpRtFisheyeStrength)
            .pick({c("0.4", t::kLow), c("0.6", t::kMedium), c("0.75", t::kHigh), c("1", "Max")})
            .need(is("rt_style", {"fisheye", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kCameraFx),
        gfx("rt_fisheye_vignette", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptFisheyeVignette, t::kHelpRtFisheyeVignette)
            .pick({c("0", t::kOff), c("0.25", t::kLow), c("0.5", t::kMedium), c("1", t::kHigh)})
            .need(is("rt_style", {"fisheye", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kCameraFx),
        gfx("rt_fisheye_circle", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptFisheyeCircle, t::kOptFisheyeCircleHelp)
            .pick({c("0", t::kFisheyeFullFrame), c("0.5", t::kFisheyeRounded), c("1", t::kFisheyePorthole)})
            .need(is("rt_style", {"fisheye", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kCameraFx),
        gfx("rt_style_smooth", K::kNumber, "4")
            .tab(G::kStyle, t::kOptStyleSmooth, t::kHelpRtStyleSmooth)
            .pick({c("0", t::kOff), c("2", t::kLow), c("4", t::kMedium), c("6", t::kHigh)})
            .need(is("rt_style", {"toon", "comic", "sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_bands", K::kNumber, "5")
            .tab(G::kStyle, t::kOptStyleBands, t::kHelpRtStyleBands)
            .pick({c("0", t::kOff), c("3", "3"), c("4", "4"), c("5", "5"), c("7", "7")})
            .need(is("rt_style", {"toon", "comic"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_outlines", K::kNumber, "1")
            .tab(G::kStyle, t::kOptStyleOutlines, t::kHelpRtStyleOutlines)
            .pick({c("0", t::kOff), c("0.5", "50%"), c("0.75", "75%"), c("1", "100%")})
            .need(is("rt_style", {"toon", "comic", "sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_outline_width", K::kNumber, "1")
            .tab(G::kStyle, t::kOptStyleOutlineWidth, t::kHelpRtStyleOutlineWidth)
            .pick({c("0.5", "Thin"), c("1", t::kMedium), c("1.5", "Bold"), c("2", "Heavy")})
            .need(is("rt_style", {"toon", "comic", "sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_saturation", K::kNumber, "1.15")
            .tab(G::kStyle, t::kOptStyleSaturation, t::kHelpRtStyleSaturation)
            .pick(percent({{"1", "100%"}, {"1.15", "115%"}, {"1.3", "130%"}, {"1.5", "150%"}}))
            .need(is("rt_style", {"toon", "comic"}), t::kNeedsStyle)
            .live(E::kStyle),
        // (cel shading's knobs - engine/gfx/rt_cel.h)
        gfx("rt_cel_bands", K::kNumber, "3")
            .tab(G::kStyle, t::kOptCelBands, t::kHelpRtCelBands)
            .pick({c("2", "2"), c("3", "3"), c("4", "4")})
            .need(is("rt_style", {"cel"}), t::kNeedsStyle)
            .live(E::kCel),
        gfx("rt_cel_shadow_colour", K::kText, "0.62,0.66,0.86")
            .tab(G::kStyle, t::kOptCelShadow, t::kHelpRtCelShadowColour)
            .pick({c("0.62,0.66,0.86", t::kCelShadowCool), c("0.72,0.62,0.82", t::kCelShadowDusk),
                   c("0.82,0.68,0.6", t::kCelShadowWarm), c("0.66,0.66,0.66", t::kCelShadowGrey)})
            .need(is("rt_style", {"cel"}), t::kNeedsStyle)
            .live(E::kCel),
        gfx("rt_cel_rim", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptCelRim, t::kHelpRtCelRim)
            .pick({c("0", t::kOff), c("0.3", t::kLow), c("0.5", t::kMedium), c("0.8", t::kHigh)})
            .need(is("rt_style", {"cel"}), t::kNeedsStyle)
            .live(E::kCel),
        gfx("rt_cel_outline_width", K::kNumber, "1")
            .tab(G::kStyle, t::kOptCelOutlines, t::kHelpRtCelOutlineWidth)
            .pick({c("0", t::kOff), c("0.6", "Thin"), c("1", t::kMedium), c("1.6", "Bold")})
            .need(is("rt_style", {"cel"}), t::kNeedsStyle)
            .live(E::kCel),
        gfx("rt_cel_flatten", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptCelFlatten, t::kHelpRtCelFlatten)
            .pick({c("0", t::kOff), c("0.3", t::kLow), c("0.5", t::kMedium), c("0.8", t::kHigh)})
            .need(is("rt_style", {"cel"}), t::kNeedsStyle)
            .live(E::kCel),
        // (an older ini's rt_cel line: cel shading is rt_style=cel now)
        gfx("rt_cel", K::kSwitch, "0").retire(t::kRetired),
        gfx("rt_style_comic_halftone", K::kNumber, "5")
            .tab(G::kStyle, t::kOptStyleHalftone, t::kHelpRtStyleComicHalftone)
            .pick({c("0", t::kOff), c("4", "Fine"), c("5", t::kMedium), c("7", "Bold")})
            .need(is("rt_style", {"comic"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_sketch_hatch", K::kNumber, "5")
            .tab(G::kStyle, t::kOptStyleHatch, t::kHelpRtStyleSketchHatch)
            .pick({c("4", "Tight"), c("5", t::kMedium), c("7", "Loose")})
            .need(is("rt_style", {"sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_sketch_wash", K::kNumber, "0.35")
            .tab(G::kStyle, t::kOptStyleWash, t::kHelpRtStyleSketchWash)
            .pick({c("0", t::kOff), c("0.35", t::kLow), c("0.65", t::kMedium), c("1", t::kHigh)})
            .need(is("rt_style", {"sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_paper", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptStylePaper, t::kHelpRtStylePaper)
            .pick({c("0", "White"), c("0.5", "Cream"), c("1", "Aged")})
            .need(is("rt_style", {"comic", "sketch"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_grain", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptStyleGrain, t::kHelpRtStyleGrain)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kHigh)})
            .need(is("rt_style", {"comic", "sketch", "noir", "thermal"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vignette", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptStyleVignette, t::kHelpRtStyleVignette)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kHigh)})
            .need(is("rt_style", {"noir", "thermal"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_noir_contrast", K::kNumber, "1.8")
            .tab(G::kStyle, t::kOptStyleContrast, t::kHelpRtStyleNoirContrast)
            .pick({c("1.3", t::kLow), c("1.8", t::kMedium), c("2.5", t::kHigh)})
            .need(is("rt_style", {"noir"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_noir_dark", K::kText, "0,0,0")
            .tab(G::kStyle, t::kOptStyleDark, t::kHelpRtStyleNoirDark)
            .pick({c("0,0,0", "Black"), c("0.04,0.16,0.2", "Teal"), c("0.05,0.06,0.16", "Navy")})
            .need(is("rt_style", {"noir"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_noir_light", K::kText, "0.95,0.92,0.84")
            .tab(G::kStyle, t::kOptStyleLight, t::kHelpRtStyleNoirLight)
            .pick({c("0.95,0.92,0.84", "Paper"), c("1,1,1", "White"), c("1,0.62,0.3", "Orange")})
            .need(is("rt_style", {"noir"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_thermal_focus", K::kNumber, "0.6")
            .tab(G::kStyle, t::kOptStyleFocus, t::kHelpRtStyleThermalFocus)
            .pick({c("0", t::kOff), c("0.6", t::kMedium), c("1", t::kHigh)})
            .need(is("rt_style", {"thermal"}), t::kNeedsStyle)
            .live(E::kStyle),
        // (the vhs, retro and watercolour styles' knobs: gpu_vulkan/vulkan_style_film.h)
        gfx("rt_style_vhs_fisheye", K::kNumber, "0.35")
            .tab(G::kStyle, t::kOptVhsFisheye, t::kHelpRtStyleVhsFisheye)
            .pick({c("0", t::kOff), c("0.2", t::kLow), c("0.35", t::kMedium), c("0.6", t::kHigh), c("1", "Max")})
            .need(is("rt_style", {"vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_bleed", K::kNumber, "1")
            .tab(G::kStyle, t::kOptVhsBleed, t::kHelpRtStyleVhsBleed)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("1.5", t::kHigh), c("2", "Max")})
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_wobble", K::kNumber, "1")
            .tab(G::kStyle, t::kOptVhsWobble, t::kHelpRtStyleVhsWobble)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_noise", K::kNumber, "1")
            .tab(G::kStyle, t::kOptVhsNoise, t::kHelpRtStyleVhsNoise)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_scanlines", K::kNumber, "0.5")
            .tab(G::kStyle, t::kOptVhsScanlines, t::kHelpRtStyleVhsScanlines)
            .pick({c("0", t::kOff), c("0.25", t::kLow), c("0.5", t::kMedium), c("1", t::kHigh)})
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_saturation", K::kNumber, "0.7")
            .tab(G::kStyle, t::kOptVhsSaturation, t::kHelpRtStyleVhsSaturation)
            .pick(percent({{"0.5", "50%"}, {"0.7", "70%"}, {"1", "100%"}, {"1.2", "120%"}}))
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_vhs_overlay", K::kSwitch, "1")
            .tab(G::kStyle, t::kOptVhsOverlay, t::kOptVhsOverlayHelp)
            .need(is("rt_style", {"vhs", "fisheye_vhs"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_retro_lines", K::kNumber, "240")
            .tab(G::kStyle, t::kOptRetroLines, t::kHelpRtStyleRetroLines)
            .pick({c("180", "180p"), c("240", "240p"), c("360", "360p"), c("480", "480p")})
            .need(is("rt_style", {"retro"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_retro_bits", K::kNumber, "5")
            .tab(G::kStyle, t::kOptRetroBits, t::kHelpRtStyleRetroBits)
            .pick({c("3", "9-bit"), c("4", "12-bit"), c("5", "15-bit"), c("6", "18-bit"), c("8", "24-bit")})
            .need(is("rt_style", {"retro"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_retro_dither", K::kNumber, "1")
            .tab(G::kStyle, t::kOptRetroDither, t::kHelpRtStyleRetroDither)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kHigh)})
            .need(is("rt_style", {"retro"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_retro_snap", K::kNumber, "1")
            .tab(G::kStyle, t::kOptRetroSnap, t::kHelpRtStyleRetroSnap)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kHigh)})
            .need(is("rt_style", {"retro"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_retro_affine", K::kNumber, "1")
            .tab(G::kStyle, t::kOptRetroAffine, t::kHelpRtStyleRetroAffine)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kHigh)})
            .need(is("rt_style", {"retro"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_bleed", K::kNumber, "1")
            .tab(G::kStyle, t::kOptWatercolourBleed, t::kHelpRtStyleWatercolourBleed)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("1.5", t::kHigh), c("2", "Max")})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_flow", K::kNumber, "1")
            .tab(G::kStyle, t::kOptWatercolourFlow, t::kHelpRtStyleWatercolourFlow)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_granulation", K::kNumber, "1")
            .tab(G::kStyle, t::kOptWatercolourGranulation, t::kHelpRtStyleWatercolourGranulation)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_edges", K::kNumber, "1")
            .tab(G::kStyle, t::kOptWatercolourEdges, t::kHelpRtStyleWatercolourEdges)
            .pick({c("0", t::kOff), c("0.5", t::kLow), c("1", t::kMedium), c("2", t::kHigh)})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_paper", K::kNumber, "0.6")
            .tab(G::kStyle, t::kOptWatercolourPaper, t::kHelpRtStyleWatercolourPaper)
            .pick({c("0", t::kOff), c("0.3", t::kLow), c("0.6", t::kMedium), c("1", t::kHigh)})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),
        gfx("rt_style_watercolour_outlines", K::kNumber, "0.35")
            .tab(G::kStyle, t::kOptWatercolourOutlines, t::kHelpRtStyleWatercolourOutlines)
            .pick({c("0", t::kOff), c("0.2", t::kLow), c("0.35", t::kMedium), c("0.6", t::kHigh)})
            .need(is("rt_style", {"watercolour"}), t::kNeedsStyle)
            .live(E::kStyle),

        // ===== Upscaling (gpu_vulkan/vulkan_upscale.h): the device's targets and the provider are made for it
        gfx("upscaler", K::kChoice, "off")
            .tab(G::kUpscaling, t::kOptUpscaler, t::kOptUpscalerHelp)
            .pick({c("off", t::kOff),
                   c("auto", t::kAuto),
                   {.value = "dlss", .label = "DLSS", .needs = {{.cond = has(Cap::kRtx), .reason = t::kDlssNeedsRtx}}, .instead = "fsr"},
                   c("fsr", "FSR")})
            .need(vulkan(), t::kNeedsVulkan)
            .need(has(Cap::k64Bit))
            .off("off")
            .live(O::kDisplay),
        gfx("upscale_quality", K::kChoice, "quality")
            .tab(G::kUpscaling, t::kOptUpscaleQuality, t::kOptUpscaleQualityHelp)
            .pick({{.value = "dlaa", .label = "DLAA", .needs = {{.cond = is("dlaa", {"1"}), .reason = t::kNeedsDlaaSwitch}}, .instead = "quality"},
                   c("quality", "Quality"), c("balanced", "Balanced"), c("performance", "Perf"), c("ultra", "Ultra perf")})
            .alias("native", "dlaa")
            .need(is_not("upscaler", {"off"}))
            .live(O::kDisplay),
        // (the user, 2026-12-24) the upscaler at full size: measured at 1.7 - 2x Quality's frame time for a picture hard
        // to tell from it - a switch of its own, never one of upscale_quality's steps nor turned on by another setting
        gfx("dlaa", K::kSwitch, "0")
            .tab(G::kUpscaling, t::kOptDlaa, t::kOptDlaaHelp)
            .need(is_not("upscaler", {"off"}))
            .live(O::kDisplay),
        gfx("ray_reconstruction", K::kSwitch, "0")
            .tab(G::kUpscaling, t::kOptRayReconstruction, t::kOptRayReconstructionHelp)
            .need(dlss_upscaling(), t::kNeedsDlss)
            .need(ray_tracing())
            .live(O::kDisplay),
        // (round DENOISE - gpu_vulkan/vulkan_denoise.h) what cleans up the path tracer's light: auto - Ray Reconstruction
        // where it denoises the view (round RR1: alone - the built-in one doesn't run in front of it), the built-in
        // denoiser elsewhere; rr - Ray Reconstruction only; ours - the built-in one always
        gfx("denoiser", K::kChoice, "auto")
            .tab(G::kUpscaling, t::kOptDenoiser, t::kOptDenoiserHelp)
            .pick({c("auto", t::kAuto), c("rr", t::kOptDenoiserRr), c("ours", t::kOptDenoiserOurs)})
            .need(ray_tracing())
            .live(O::kDisplay),
        gfx("upscale_sharpness", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptSharpness, t::kHelpUpscaleSharpness)
            .pick(percent({{"0", "Off"}, {"0.25", "25%"}, {"0.5", "50%"}, {"0.75", "75%"}, {"1", "100%"}}))
            .need(fsr_upscaling(), t::kNeedsFsr)
            .live(O::kDisplay),
        gfx("fsr_version", K::kNumber, "0")
            .tab(G::kGraphics, t::kOptFsrVersion, t::kHelpFsrVersion)
            .pick({c("0", t::kFsrNewest), c("3", "FSR 3.1")})
            .need(fsr_upscaling(), t::kNeedsFsr)
            .live(O::kDisplay),

        // ===== Interface, Gameplay, Online, Mods, Sound: the game's features ([features] and others)
        feature("mouse_menus", K::kSwitch, "1").tab(G::kInterface, t::kOptMouse, t::kOptMouseHelp).live(O::kSwitch),
        // (render_pc/load_cover.h)
        feature("board_wipe", K::kChoice, "1")
            .tab(G::kInterface, t::kOptBoardWipe, t::kOptBoardWipeHelp)
            .pick({c("0", t::kOff), c("1", t::kBoardWipeAny), c("2", t::kBoardWipeOriginal), c("3", t::kBoardWipeKickflip), c("4", t::kBoardWipeRidesAway)})
            .live(O::kSelf),
        feature("board_wipe_twice", K::kSwitch, "0").tab(G::kInterface, t::kOptBoardWipeTwice, t::kOptBoardWipeTwiceHelp).live(O::kSelf),
        feature("loading_console", K::kSwitch, "1").tab(G::kInterface, t::kOptLoadingConsole, t::kOptLoadingConsoleHelp).live(O::kSelf),
        // (game/front_end/live_pause.h)
        feature("live_pause", K::kChoice, "1")
            .tab(G::kGameplay, t::kOptLivePause, t::kOptLivePauseHelp)
            .pick({c("0", t::kOptLivePauseFreeze), c("1", t::kOptLivePauseLive)})
            .live(O::kSwitch),
        feature("skip_intro_movies", K::kSwitch, "0").tab(G::kGameplay, t::kOptSkipIntro, t::kOptSkipIntroHelp).restart(t::kRestartStartUp),
        feature("restart_tester", K::kSwitch, "1").tab(G::kGameplay, t::kOptRestartTester, t::kOptRestartTesterHelp).live(O::kSwitch),
        feature("clips", K::kSwitch, "1").live(O::kSelf),
        feature("clip_scale", K::kNumber, "50").live(O::kSelf),
        feature("clip_max_seconds", K::kNumber, "300").live(O::kSelf),
        feature("clip_quality", K::kNumber, "80").live(O::kSelf),
        feature("clip_fps", K::kNumber, "60").live(O::kSelf),
        feature("screenshots", K::kSwitch, "1").tab(G::kGameplay, t::kOptScreenshots, t::kOptScreenshotsHelp).live(O::kSelf),
        Decl("frontend", "respect_locks", K::kChoice, "0")
            .tab(G::kGameplay, t::kOptLocks, t::kOptLocksHelp)
            .pick({c("0", t::kOptLocksAll), c("1", t::kOptLocksUnlocked)})
            .live(O::kSwitch),
        // (round MENUCAM: the main menu's camera, saved by its key - game/front_end/menu_camera.h; read at each level's
        // launch and when saved)
        Decl("frontend", "menu_camera", K::kText, "").live(O::kSelf),
        // (round T1TWININPUT: a ported career's trigger tests as its game's own - game/rider/controls.h; no Options row
        // yet, the careers' controls menu is to come)
        Decl("career", "source_input_rules", K::kSwitch, "0").live(O::kSelf),
        Decl("Miscellaneous", "OnlineGameName", K::kChoice, "")
            .tab(G::kOnline, t::kOptIdentity, t::kOptIdentityHelp)
            .pick({c("", t::kIdentityThug2), c("thugpro", t::kIdentityThugpro)})
            .open()
            .restart(t::kRestartOnline),
        Decl("online", "thugpro_peer", K::kSwitch, "0").tab(G::kOnline, t::kOptThugproChat, t::kOptThugproChatHelp).live(O::kSelf),
        feature("thugpro_parts", K::kChoice, "1")
            .tab(G::kOnline, t::kOptThugproParts, t::kOptThugproPartsHelp)
            .pick({c("0", t::kOff), c("1", t::kOptThugproPartsHidden), c("2", t::kOptThugproPartsShown)})
            .restart(t::kRestartParts),
        feature("anteara_mod", K::kSwitch, "0").tab(G::kMods, t::kOptAnteara, t::kOptAntearaHelp).restart(t::kRestartScripts),
        feature("thaw_bmx", K::kSwitch, "0").tab(G::kMods, t::kOptBmx, t::kOptBmxHelp).restart(t::kRestartScripts),
        feature("debug_mode", K::kSwitch, "0").tab(G::kMods, t::kOptDebug, t::kOptDebugHelp).live(O::kSelf),
        // (engine/audio/continue_music.h)
        feature("continue_music", K::kSwitch, "0").tab(G::kSound, t::kOptContinueMusic, t::kOptContinueMusicHelp).live(O::kSwitch),
        // [features] the ini's alone
        // (round CS: each read again at its next use, or put to use by its owner - engine/config/settings_live.h; the
        // rest read only as the game starts, each saying why)
        feature("mute_audio", K::kSwitch, "0").live(O::kAudio),
        feature("mute_unfocused", K::kSwitch, "1").live(O::kAudio),
        feature("cursor_by_device", K::kSwitch, "1").live(O::kInput),
        feature("single_player_any_pad", K::kSwitch, "1").live(O::kInput),
        feature("debug_editor", K::kSwitch, "0").live(O::kSelf),
        feature("start_level", K::kText, "").restart(t::kRestartStartUp),
        feature("edit_level", K::kText, "").restart(t::kRestartStartUp),
        feature("start_at", K::kText, "").need(is_not("start_level", {""}), t::kNeedsStartLevel).restart(t::kRestartStartUp),
        feature("level_select_loading_screens", K::kSwitch, "1").live(O::kSelf),
        feature("thaw_bmx_wheels", K::kSwitch, "1").need(on("thaw_bmx")).restart(t::kRestartBikeRide),
        feature("thaw_bmx_shadow", K::kSwitch, "1").need(on("thaw_bmx")).live(O::kSelf),
        feature("ts_scripts", K::kSwitch, "0").restart(t::kRestartScripts),
        feature("language", K::kText, "").restart(t::kRestartScripts),
        feature("create_100_cas", K::kSwitch, "1").live(O::kSelf),
        feature("allow_multiple_instances", K::kSwitch, "0").restart(t::kRestartStartUp),
        feature("automation", K::kSwitch, "0").restart(t::kRestartStartUp),
        feature("debug_rail_speed", K::kSwitch, "0").live(O::kSelf),
        feature("debug_collision", K::kSwitch, "0").live(O::kSelf),
        feature("debug_sprites", K::kSwitch, "0").live(O::kSelf),
        // [debug]
        debug("collision_events", K::kSwitch, "0").live(O::kSelf),
        debug("anim_watch", K::kSwitch, "0").live(O::kSelf), // (engine/objects/anim_watch.h)
        debug("jump_log", K::kSwitch, "0").live(O::kSelf),
        debug("music_log", K::kSwitch, "0").live(O::kSelf), // (engine/audio/music_log.h)
        debug("sound_volumes", K::kSwitch, "0").live(O::kSelf), // (round SOUNDDROP: engine/sound/sfx_voices.cpp)
        debug("balance_log", K::kSwitch, "0").live(O::kSelf), // (round PHYSDIFF: game/rider/career_physics.h)
        debug("look_compare", K::kSwitch, "0").restart(t::kRestartStartUp), // (round LIVELOOK: app/look_compare.h)
        debug("cash_hotkey", K::kSwitch, "0").restart(t::kRestartStartUp), // (round C4CASHLVL: read once, at the first menu frame)
        debug("cash_hotkey_amount", K::kNumber, "1000").need(on("cash_hotkey")).restart(t::kRestartStartUp),
        debug("collision_event_screenshots", K::kSwitch, "1").need(on("collision_events")).live(O::kSelf),
        debug("rail_pass_events", K::kSwitch, "1").need(on("collision_events")).live(O::kSelf),
        debug("frame_profile", K::kSwitch, "0").live(O::kSelf),
        debug("window_any_size", K::kSwitch, "0").restart(t::kRestartStartUp), // (round RETHINK0: platform/sdl_window.cpp)
        debug("viewer_network", K::kSwitch, "0").live(O::kSelf), // (round FIX-SDK: the model viewer's port, loopback only)
        debug("gpu_crash_markers", K::kSwitch, "1").restart(t::kRestartDevice),
        debug("cold_shaders", K::kSwitch, "0").restart(t::kRestartDevice), // (round STUTTER: gpu_vulkan/vulkan_pipeline_count.h)
        debug("latency_probe", K::kSwitch, "0").restart(t::kRestartStartUp),
        debug("load_test", K::kNumber, "0").live(O::kSelf),
        debug("rt_contract_check", K::kSwitch, "0").need(ray_tracing()).live(O::kSelf),
        // (round BATCH13: the new lighting's vertex-colour rules, read once - render_pc/rt_record.cpp, rt_world_paint.cpp)
        debug("own_colours", K::kSwitch, "1").need(ray_tracing()).restart(t::kRestartStartUp),
        debug("world_paint", K::kSwitch, "1").need(ray_tracing()).restart(t::kRestartStartUp),
        debug("world_paint_regions", K::kSwitch, "0").need(on("world_paint")).restart(t::kRestartStartUp),
        debug("rt_opacity_micromaps", K::kSwitch, "1").need(ray_tracing()).restart(t::kRestartDevice),
        debug("rt_clutter", K::kSwitch, "1").need(ray_tracing()).live(O::kSelf),
        debug("rt_particles", K::kSwitch, "1").need(ray_tracing()).live(O::kSelf),
        debug("particles", K::kSwitch, "1").live(O::kSelf), // (round HAZE: 0 - drawn and traced neither)
        debug("rt_lights_log", K::kSwitch, "0").need(is_not("rt_lights", {"0"})).live(E::kLights),
        debug("rt_water_view", K::kSwitch, "0").need(on("rt_water")).live(E::kWater),
        // (round LAMPS - render_pc/draft/lamp_inventory.h: the lamp table and its view over the frame)
        debug("lamp_inventory", K::kSwitch, "0").need(ray_tracing()).live(O::kSelf),
        // (round LD1 - render_pc/draft/lamp_inventory.h: the level's light file drafted from the inventory)
        debug("lights_draft", K::kSwitch, "0").need(ray_tracing()).live(O::kSelf),
        // (round FA - gpu_vulkan/vulkan_debug_view.h: one term of the light at a time, or the flicker as a heat map; the
        // camera effects' part of the renderer draws it)
        debug("rt_debug_view", K::kChoice, "off")
            .need(ray_tracing())
            .pick({c("off", "Off"), c("lamps", "Lamps"), c("lamps_specular", "Lamps specular"), c("gi", "Bounce"),
                   c("gi_specular", "Bounce specular"), c("sky", "Sky, sun and moon"), c("sun", "Sun and moon alone"), c("reflections", "Reflections"),
                   c("fog", "Fog"), c("front", "Front layer"), c("emission", "Emission"), c("sky_seen", "Sky taken away"),
                   c("sky_drawn", "Sky as drawn"), c("flicker", "Flicker")})
            .live(E::kCameraFx),
        // (round RAMP1 - render_pc/mesh_normals.h: 0 loads and shades the meshes without normals as before, flat)
        debug("rt_smooth_normals", K::kSwitch, "1").reload(),
        // (the curves' bound: how far a curve's strips may stand off its round surface, in units - shade_normals.h)
        debug("rt_smooth_normals_gap", K::kNumber, "6").need(on("rt_smooth_normals")).reload(),
        // (rt_brdf.h lift_bound: how far over its triangle a light ray may start; 0 no bound. Read at start-up)
        debug("rt_lift_bound", K::kNumber, "6").restart(t::kRestartStartUp),
        debug("rt_water_materials", K::kSwitch, "0").need(on("rt_water")).live(O::kSelf),
        debug("tess_log", K::kSwitch, "0").need(on("rt_tessellation")).reload(),
        debug("thaw_bmx_steer", K::kSwitch, "0").need(on("thaw_bmx")).live(O::kSelf),
        debug("thaw_bmx_wheels", K::kSwitch, "0").need(on("thaw_bmx")).live(O::kSelf),
        debug("soft_bounds", K::kSwitch, "0").restart(t::kRestartStartUp),
        // [Miscellaneous] PartyMod's, and the online identity
        Decl("Miscellaneous", "UsePS2Controls", K::kSwitch, "1").live(O::kInput),
        Decl("Miscellaneous", "UIControls", K::kSwitch, "1").live(O::kInput),
        Decl("Miscellaneous", "PreferGlyphs", K::kSwitch, "0").live(O::kGlyphs),
        Decl("Miscellaneous", "GlyphStyle", K::kNumber, "1").live(O::kGlyphs),
        Decl("Miscellaneous", "OnlineDomain", K::kText, "openspy.net").restart(t::kRestartOnline),
        Decl("Miscellaneous", "OnlineGameKey", K::kText, "").restart(t::kRestartOnline),
        Decl("Miscellaneous", "Debug", K::kSwitch, "0").restart(t::kRestartStartUp),
        // [demo] a demo saved as a video (devtools/demo_video.h: read as each video is made)
        Decl("demo", "video_fps", K::kNumber, "60").live(O::kSelf),
        Decl("demo", "video_quality", K::kNumber, "80").live(O::kSelf),
        Decl("demo", "video_codec", K::kText, "auto").live(O::kSelf),
        Decl("demo", "video_scale", K::kNumber, "100").live(O::kSelf),
    };
}

} // namespace

const std::vector<GroupInfo>& groups()
{
    static const std::vector<GroupInfo> kGroups = {
        {.group = Group::kGraphics, .id = "graphics", .name = t::kGroupGraphics},
        {.group = Group::kInterface, .id = "interface", .name = t::kGroupInterface},
        {.group = Group::kGameplay, .id = "gameplay", .name = t::kGroupGameplay},
        {.group = Group::kOnline, .id = "online", .name = t::kGroupOnline},
        {.group = Group::kMods, .id = "mods", .name = t::kGroupMods},
        {.group = Group::kSound, .id = "sound", .name = t::kGroupSound},
    };
    return kGroups;
}

const std::vector<Setting>& settings()
{
    static const std::vector<Setting> kSettings = [] {
        std::vector<Decl> declared = declarations();
        std::vector<Setting> made;
        made.reserve(declared.size());
        for (Decl& each : declared) {
            made.push_back(std::move(each).take());
        }
        return made;
    }();
    return kSettings;
}

const std::vector<Force>& forces()
{
    // (frame generation makes its frames from the upscaler's motion vectors and depth: with none asked for, the upscaler
    // runs at its quality step (upscale_quality; never DLAA by itself); DLSS-G needs Reflex running; THUGPRO's lobbies speak its
    // messages)
    static const std::vector<Force> kForces = {
        {.key = "upscaler",
         .value = "auto",
         .when = all({asked_is("upscaler", {"off"}), is_not("frame_generation", {"off"})}),
         .reason = t::kOnForFrameGeneration},
        {.key = "upscale_quality", .value = "dlaa", .when = is("dlaa", {"1"}), .reason = t::kDlaaIsOn},
        // (round SKATERLIGHT) multisampling asked for under ray tracing: a ray-traced view is lit pixel by pixel on
        // single-sampled targets (gpu_vulkan/vulkan_surface_light.h view_can_be_lit) - a multisampled one fell back to a
        // tier where nothing gave the skater, peds and cars their indirect light (black under cover). Its anti-aliasing
        // is the upscaler's, as path-traced games anti-alias.
        {.key = "upscaler",
         .value = "auto",
         .when = all({asked_is("upscaler", {"off"}), ray_tracing(),
                      any({negate(asked_is("msaa", {"0"})), asked_is("AntiAliasing", {"1"})})}),
         .reason = t::kOnForRayTracedAa},
        {.key = "reflex", .value = "on", .when = all({asked_is("reflex", {"off"}), dlss_frames()}), .reason = t::kOnForFrameGeneration},
        {.key = "thugpro_peer", .value = "1", .when = is("OnlineGameName", {"thugpro"}), .reason = t::kOnForThugproLobbies},
    };
    return kForces;
}

const std::vector<Conflict>& conflicts()
{
    static const std::vector<Conflict> kConflicts = {
        {.keys = {"frame_generation", "present_mode"},
         .when = all({is_not("frame_generation", {"off"}), is("present_mode", {"vsync"})}),
         .reason = t::kVsyncHoldsFrames},
        {.keys = {"frame_generation", "max_fps"},
         .when = all({is_not("frame_generation", {"off"}), computed(&past_refresh, {"frame_generation", "max_fps"})}),
         .reason = t::kPastRefresh},
    };
    return kConflicts;
}

const std::vector<Limit>& limits()
{
    // (the time of day in a network session - engine/gfx/day_clock.h: the clock lights the level, never sets the
    // level's own time-of-day states - their scripts make and remove the level's objects, collision and trigger scripts
    // among them, which every player must share; the original never changes them in a multiplayer game either)
    static const std::vector<Limit> kLimits = {
        {.keys = {"tod", "tod_cycle", "tod_levels"},
         .when = all({has(Cap::kNetworkGame), tod_runs()}),
         .reason = t::kTodLightingOnline},
    };
    return kLimits;
}

const std::vector<PresetValue>& preset_values(int choice)
{
    // Original - every effect off, the game as it was; High - the cheaper effects (shadows, occlusion, reflections, the
    // sky and sun, the volumetric light, bloom, smooth curves); Ultra - every effect on. Upscaling is left as it
    // is (it trades sharpness for speed, whatever the preset).
    // (rt_gi back with lighting round A - the bounce light per pixel from the relit light store - on in Ultra. High's
    // light shafts were the screen-space rays, rt_shafts, until the volumetric light: they are the fog pass's now -
    // rt_fog on in High)
    constexpr std::array kKeys = {"ray_tracing", "rt_shadows",   "rt_ao",     "rt_reflections", "rt_pbr",
                                  "rt_fog",      "rt_sky",       "rt_sky_model", "rt_clouds",   "rt_sun",
                                  "rt_bloom",    "rt_tessellation", "rt_gi"};
    constexpr std::array<const char*, kKeys.size()> kOriginal = {"0", "0", "0", "0", "0", "0", "0",
                                                                 "0", "0", "0", "0", "0", "0"};
    constexpr std::array<const char*, kKeys.size()> kHigh = {"1", "1", "1", "1", "0", "1", "1",
                                                             "1", "0", "1", "1", "1", "0"};
    constexpr std::array<const char*, kKeys.size()> kUltra = {"1", "1", "1", "1", "1", "1", "1",
                                                              "1", "1", "1", "1", "1", "1"};
    const auto list = [&kKeys](const std::array<const char*, kKeys.size()>& values) {
        std::vector<PresetValue> made;
        made.reserve(kKeys.size());
        for (size_t i = 0; i < kKeys.size(); ++i) {
            made.push_back({.key = core::at(kKeys, i), .value = core::at(values, i)});
        }
        return made;
    };
    static const std::vector<PresetValue> kNone;
    static const std::vector<PresetValue> kOriginalList = list(kOriginal);
    static const std::vector<PresetValue> kHighList = list(kHigh);
    static const std::vector<PresetValue> kUltraList = list(kUltra);
    switch (choice) {
    case 1:
        return kOriginalList;
    case 2:
        return kHighList;
    case 3:
        return kUltraList;
    default:
        return kNone;
    }
}

} // namespace config
