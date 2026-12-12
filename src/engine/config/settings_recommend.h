#pragma once

// NOT ORIGINAL - (round SETTINGS1) the graphics settings the game recommends for a machine: what
// `thug2-decomp.exe -recommend-settings <ini>` writes (app/recommend_settings.h) and the installer's wizard shows.
//
// Pure (no device, no files): a Machine - the settings model's capabilities (settings_model.h Capabilities: Vulkan, ray
// tracing, the 64-bit game, the vendor, the RTX series, the refresh rate), the GPU's PCI device id, its memory and
// whether it is integrated, and the display's native size - goes in; rows of settings come out, each with the value
// chosen, the reason in the menus' words and the alternatives the settings model allows on that machine.
//
// Every choice is data:
//   - gpu_families(): a GPU's performance class from its name (the longest family that matches; a laptop's one class
//     lower), else by its memory and capabilities (fallbacks(): conservative); its memory caps the class (memory_caps());
//   - outputs(): the output size's band (1080p, 1440p, 4K) by its pixels;
//   - plans(): (class, band) -> the graphics preset and the upscaler's quality mode;
//   - upscaler_plans(): the machine's capabilities -> the upscaler, Ray Reconstruction and the denoiser.
// The settings model is the one judge: each row's values are resolved on the machine (resolve) - a choice the model
// replaces is taken as the model replaces it (no Vulkan: Direct3D 9), a row whose setting isn't in effect there is left
// out (the ini's line untouched), a preset the machine can't run all of is stepped down (the data the installer makes
// taken as made: only the GPU, the build and the display decide) - and the finished set is
// resolved again: every value written is the effective one (check: Recommendation::problem).

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "engine/config/settings_model.h"

namespace config::recommend {

// A GPU's performance class for the path tracer (kNone: no Vulkan device the game draws with).
enum class GpuClass : uint8_t { kNone, kEntry, kLow, kMid, kHigh, kTop };
const char* class_id(GpuClass gpu_class); // "none", "entry", "low", "mid", "high", "top"

struct DisplayMode {
    int width = 0;
    int height = 0;
    int refresh_hz = 0;
};

struct Machine {
    Capabilities caps;             // the settings model's (caps.refresh_hz: the display's; caps.gpu: the device's name)
    uint32_t device_id = 0;        // the GPU's PCI device id (0 unknown)
    bool integrated = false;       // an integrated GPU
    uint64_t memory_mb = 0;        // its largest device-local memory heap (0 unknown)
    DisplayMode display;           // the display's desktop mode: its native size and refresh (0 unknown)
    std::vector<DisplayMode> modes; // its full-screen modes (the resolution's alternatives; empty: the native one only)
};

// --- the tables ---

// A family of GPUs by name: `vendor` (0 any) and lower-case words the device's name holds (whole words: "rtx 5070"
// isn't "rtx 5070 ti" - the longest family that matches wins).
struct GpuFamily {
    uint32_t vendor = 0;
    const char* name = nullptr;
    GpuClass gpu_class = GpuClass::kEntry;
};
const std::vector<GpuFamily>& gpu_families();
// Words that mark a laptop's GPU (the class one lower).
const std::vector<const char*>& laptop_words();

// An unknown GPU: the first fallback it meets (ray tracing needed or not, memory at least).
struct Fallback {
    bool ray_queries = false;
    bool discrete = false;
    uint64_t memory_mb = 0;
    GpuClass gpu_class = GpuClass::kEntry;
};
const std::vector<Fallback>& fallbacks();

// Less memory than `below_mb`: the class at most `at_most` (the path tracer's scene, its targets and the textures).
struct MemoryCap {
    uint64_t below_mb = 0;
    GpuClass at_most = GpuClass::kEntry;
};
const std::vector<MemoryCap>& memory_caps();

// The output size's band: the first whose pixels reach the output's.
struct Output {
    const char* id = nullptr; // "1080p", "1440p", "4k"
    int64_t max_pixels = 0;
};
const std::vector<Output>& outputs();

// (class, band) -> the preset (graphics_preset's choice: "original", "high", "ultra") and the quality mode
// (upscale_quality's: "dlaa", "quality", "balanced", "performance", "ultra"; null: no upscaling).
struct Plan {
    GpuClass gpu_class = GpuClass::kEntry;
    const char* output = nullptr;
    const char* preset = nullptr;
    const char* quality = nullptr;
};
const std::vector<Plan>& plans();

// The upscaler by capabilities: the first whose needs the machine has.
struct UpscalerPlan {
    Cap needs = Cap::kVulkan;
    const char* upscaler = nullptr;      // upscaler's choice
    const char* ray_reconstruction = nullptr; // "1" / "0" (null: not written)
    const char* denoiser = nullptr;      // denoiser's choice
};
const std::vector<UpscalerPlan>& upscaler_plans();

// (the graphics levels, settings_levels.h) A GPU class -> the quality the guided setup marks as recommended:
// 0 is Classic (no GPU the new renderer can use), else the level (settings_levels.h kLow ... kUltra) the class runs well
// at 1440p with the upscaler on. recommended_level gives Classic for a machine without Vulkan, ray queries or the 64-bit
// game whatever its class.
struct QualityPlan {
    GpuClass gpu_class = GpuClass::kEntry;
    int level = 0;
};
const std::vector<QualityPlan>& quality_plans();

// The machine of the running game (its capabilities as the settings model holds them).
Machine machine_of(const Capabilities& caps);
// The level recommended for the machine (0 Classic, else 1 ... 4 as above).
int recommended_level(const Machine& machine);
// The upscaler's quality mode recommended for the machine at its display's size (upscale_quality's value; null: none).
const char* recommended_upscale_quality(const Machine& machine);
// What choosing the upscaling `quality` (upscale_quality's value; null: off) writes on this machine: the upscaler, its
// quality and, where the machine has them, Ray Reconstruction and the denoiser (the plans above).
std::vector<std::pair<const char*, const char*>> upscaling_writes(const Machine& machine, const char* quality);

// --- the answer ---

// One row the wizard shows: a setting of the model (`id` its key), or several written together - "graphics_preset" (the
// preset's settings, as the Options screen writes them), "resolution" (ResolutionX / ResolutionY), "window" (Windowed,
// Borderless).
struct Row {
    std::string id;
    std::string value;
    std::string reason;
    std::vector<std::string> alternatives; // the values the model allows on this machine (the chosen one among them)
    std::vector<std::pair<int, std::string>> writes; // settings() index -> its value
};

struct Recommendation {
    GpuClass gpu_class = GpuClass::kNone;
    std::string class_reason; // how the class was found ("named: rtx 5070 ti", "unknown: by memory"...)
    std::string output;       // the band's id
    std::vector<Row> rows;
    std::string problem; // what the model refused or replaced in the finished set ("" none - the check's)
};

// What the GPU is (its class and how it was found).
std::pair<GpuClass, std::string> classify(const Machine& machine);

// The recommendation for `machine` over the ini's values now (`ini`: the keys it doesn't write stay as they are). Judged on
// the hardware: the data the installer makes (surface maps, the material library, building relief) is taken as made.
Recommendation recommend(const Machine& machine_in, const IniValues& ini);

// `text` (an ini file's) with every row's writes - every other line, comment and key as it was.
std::string ini_with(const std::string& text, const Recommendation& recommendation);

// The wizard's report: the machine, the class, the band and each row (value, reason, alternatives, the ini keys it
// writes), as JSON.
std::string report_json(const Machine& machine, const Recommendation& recommendation, const std::string& ini_path,
                        bool written);

} // namespace config::recommend
