// NOT ORIGINAL - (round SETTINGS1) the recommended graphics settings (settings_recommend.h).

#include "engine/config/settings_recommend.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_text.h"

namespace config::recommend {

namespace t = config::text;

namespace {

constexpr uint32_t kNvidia = kVendorNvidia;
constexpr uint32_t kAmd = kVendorAmd;
constexpr uint32_t kIntel = 0x8086;

// (the 8, 12 and 16 GB cards report a little less than their size: their heaps' sizes after the driver's own)
constexpr uint64_t kUnder4Gb = 3500;
constexpr uint64_t kUnder8Gb = 7500;
constexpr uint64_t kUnder12Gb = 11500;
constexpr uint64_t kAbout16Gb = 15500;

// The output bands (pixels: 1920x1200 is 1080p's, 3440x1440 the ultrawide 1440p's).
constexpr int64_t k1080pPixels = 1920LL * 1200LL;
constexpr int64_t k1440pPixels = 3440LL * 1440LL;

constexpr int kOriginalFps = 60;
constexpr int kTargetFps = 120;
constexpr unsigned kFirstPrintable = 0x20U; // (JSON escapes the control characters below it)

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return text;
}

bool word_char(char ch) { return std::isalnum(static_cast<unsigned char>(ch)) != 0; }

// Whether `name` (lower-case) holds `words` as whole words.
bool holds_words(const std::string& name, std::string_view words)
{
    for (size_t at = name.find(words); at != std::string::npos; at = name.find(words, at + 1)) {
        const size_t end = at + words.size();
        const bool starts = at == 0 || !word_char(core::at(name, at - 1));
        const bool ends = end >= name.size() || !word_char(core::at(name, end));
        if (starts && ends) {
            return true;
        }
    }
    return false;
}

bool same_value(const std::string& a, const std::string& b)
{
    char* end_a = nullptr;
    char* end_b = nullptr;
    const double x = std::strtod(a.c_str(), &end_a);
    const double y = std::strtod(b.c_str(), &end_b);
    if (!a.empty() && !b.empty() && *end_a == '\0' && *end_b == '\0') {
        return x == y;
    }
    return lower(a) == lower(b);
}

GpuClass lower_class(GpuClass gpu_class)
{
    return gpu_class > GpuClass::kEntry ? static_cast<GpuClass>(static_cast<int>(gpu_class) - 1) : gpu_class;
}

const Plan* find_plan(GpuClass gpu_class, const std::string& output)
{
    const GpuClass wanted = gpu_class == GpuClass::kNone ? GpuClass::kEntry : gpu_class;
    for (const Plan& plan : plans()) {
        if (plan.gpu_class == wanted && output == plan.output) {
            return &plan;
        }
    }
    return nullptr;
}

const char* quality_reason(const std::string& quality)
{
    if (quality == "dlaa") {
        return t::kRecQualityDlaa;
    }
    if (quality == "quality") {
        return t::kRecQualityQuality;
    }
    if (quality == "balanced") {
        return t::kRecQualityBalanced;
    }
    if (quality == "performance") {
        return t::kRecQualityPerformance;
    }
    return t::kRecQualityUltra;
}

// A row of one setting of the model.
Row single(const char* key, std::string value, const char* reason)
{
    Row row{.id = key, .value = value, .reason = reason, .alternatives = {}, .writes = {}};
    row.writes.emplace_back(find("Graphics", key), std::move(value));
    return row;
}

constexpr const char* kPresetRow = "graphics_preset";
constexpr const char* kResolutionRow = "resolution";
constexpr const char* kWindowRow = "window";

// The preset's writes (graphics_preset's choice `preset`, as the Options screen writes them).
std::vector<std::pair<int, std::string>> preset_writes(const std::string& preset)
{
    std::vector<std::pair<int, std::string>> writes;
    const Setting& setting = core::at(settings(), find(kPresetRow));
    for (const PresetValue& each : preset_values(match_choice(setting, preset))) {
        writes.emplace_back(find(setting.section, each.key), each.value);
    }
    return writes;
}

IniValues merged(const IniValues& ini, const std::vector<Row>& rows)
{
    IniValues values = ini;
    for (const Row& row : rows) {
        for (const auto& [index, value] : row.writes) {
            const Setting& setting = core::at(settings(), index);
            values[ini_slot(setting.section, setting.key)] = value;
        }
    }
    return values;
}

// A write the model takes as it is: its effective value the one written, and in effect unless it turns something off.
bool holds(const Resolution& resolution, int index, const std::string& value)
{
    const Setting& setting = core::at(settings(), index);
    const Resolved& resolved = resolution.at(setting.section, setting.key);
    return same_value(resolved.value, value) && (resolved.in_effect || !truthy(value));
}

bool row_holds(const Resolution& resolution, const Row& row)
{
    return std::ranges::all_of(row.writes, [&resolution](const auto& write) { return holds(resolution, write.first, write.second); });
}

// The preset's reason.
const char* preset_reason(const std::string& preset, const Capabilities& caps)
{
    if (preset == "ultra") {
        return t::kRecPresetUltra;
    }
    if (preset == "high") {
        return t::kRecPresetHigh;
    }
    return caps.vulkan && caps.ray_queries && caps.x64 ? t::kRecPresetOriginalHeavy : t::kRecPresetOriginalNoRt;
}

std::string size_text(int width, int height) { return std::to_string(width) + "x" + std::to_string(height); }

// The rows the tables give, before the model has its say.
std::vector<Row> planned(const Machine& machine, const Plan& plan)
{
    const Inputs inputs{.ini = {}, .caps = machine.caps, .level = {}};
    std::vector<Row> rows;
    rows.push_back(single("renderer", "vulkan", t::kRecRenderer));
    Row preset{.id = kPresetRow, .value = plan.preset, .reason = preset_reason(plan.preset, machine.caps), .alternatives = {}, .writes = preset_writes(plan.preset)};
    rows.push_back(std::move(preset));
    if (plan.quality == nullptr) {
        rows.push_back(single("upscaler", "off", t::kRecUpscalerOff));
    } else {
        for (const UpscalerPlan& each : upscaler_plans()) {
            if (!capable(inputs, each.needs)) {
                continue;
            }
            const bool dlss = std::string_view(each.upscaler) == "dlss";
            rows.push_back(single("upscaler", each.upscaler, dlss ? t::kRecUpscalerDlss : t::kRecUpscalerFsr));
            rows.push_back(single("upscale_quality", plan.quality, quality_reason(plan.quality)));
            if (each.ray_reconstruction != nullptr) {
                rows.push_back(single("ray_reconstruction", each.ray_reconstruction, t::kRecRayReconstruction));
            }
            const bool ours = std::string_view(each.denoiser) == "ours";
            rows.push_back(single("denoiser", each.denoiser, ours ? t::kRecDenoiserOurs : t::kRecDenoiserAuto));
            break;
        }
    }
    rows.push_back(single("frame_generation", "off", t::kRecFrameGenerationOff));
    rows.push_back(single("reflex", "on", t::kRecReflex));
    // The frame cap: the display's refresh rate, never past the project's 120 FPS target (the user, 2026-12-07); 60 Hz
    // and below keep the original's 60.
    const int refresh = machine.caps.refresh_hz;
    if (refresh >= kTargetFps) {
        rows.push_back(single("max_fps", std::to_string(kTargetFps), t::kRecMaxFpsCap));
    } else if (refresh > kOriginalFps) {
        rows.push_back(single("max_fps", std::to_string(refresh), t::kRecMaxFpsRefresh));
    } else {
        rows.push_back(single("max_fps", "0", t::kRecMaxFpsOriginal));
    }
    if (machine.display.width > 0 && machine.display.height > 0) {
        Row resolution{.id = kResolutionRow,
                       .value = size_text(machine.display.width, machine.display.height),
                       .reason = t::kRecResolution,
                       .alternatives = {},
                       .writes = {}};
        resolution.writes.emplace_back(find("Graphics", "ResolutionX"), std::to_string(machine.display.width));
        resolution.writes.emplace_back(find("Graphics", "ResolutionY"), std::to_string(machine.display.height));
        rows.push_back(std::move(resolution));
    }
    Row window{.id = kWindowRow, .value = "fullscreen", .reason = t::kRecFullScreen, .alternatives = {}, .writes = {}};
    window.writes.emplace_back(find("Graphics", "Windowed"), "0");
    window.writes.emplace_back(find("Graphics", "Borderless"), "0");
    rows.push_back(std::move(window));
    return rows;
}

// The presets from `preset` down (ultra, high, original).
std::vector<std::string> presets_down_from(const std::string& preset)
{
    const std::vector<std::string> all = {"ultra", "high", "original"};
    const auto at = std::ranges::find(all, preset);
    return {at == all.end() ? all.end() - 1 : at, all.end()};
}

// The model's say: a row whose setting isn't in effect here is left out; a choice it replaces is taken as it replaces it
// (its reason the model's); a preset it can't run all of is stepped down. Until nothing changes.
void settle(const Machine& machine, const IniValues& ini, std::vector<Row>* rows)
{
    constexpr int kMostRounds = 8;
    for (int round = 0; round < kMostRounds; ++round) {
        const Resolution resolution = resolve({.ini = merged(ini, *rows), .caps = machine.caps, .level = {}});
        bool changed = false;
        for (auto row = rows->begin(); row != rows->end();) {
            if (row->id == kPresetRow) {
                if (!row_holds(resolution, *row) && row->value != "original") {
                    const std::vector<std::string> down = presets_down_from(row->value);
                    const std::string next = down.size() > 1 ? core::at(down, 1) : down.front();
                    row->value = next;
                    row->reason = preset_reason(next, machine.caps);
                    row->writes = preset_writes(next);
                    changed = true;
                }
                ++row;
                continue;
            }
            if (row->writes.size() != 1) {
                ++row;
                continue;
            }
            const Setting& setting = core::at(settings(), row->writes.front().first);
            const Resolved& resolved = resolution.at(setting.section, setting.key);
            if (!resolved.in_effect) {
                row = rows->erase(row);
                changed = true;
                continue;
            }
            if (!same_value(resolved.value, row->value)) {
                row->value = resolved.value;
                row->writes.front().second = resolved.value;
                if (!resolved.reason.empty()) {
                    row->reason = resolved.reason;
                }
                changed = true;
            }
            ++row;
        }
        if (!changed) {
            return;
        }
    }
}

// The values the model allows for each row on this machine.
void fill_alternatives(const Machine& machine, const IniValues& ini, std::vector<Row>* rows)
{
    const Resolution resolution = resolve({.ini = merged(ini, *rows), .caps = machine.caps, .level = {}});
    for (Row& row : *rows) {
        if (row.id == kPresetRow) {
            for (const std::string& preset : presets_down_from("ultra")) {
                std::vector<Row> trial = *rows;
                for (Row& each : trial) {
                    if (each.id == kPresetRow) {
                        each.writes = preset_writes(preset);
                    }
                }
                const Resolution tried = resolve({.ini = merged(ini, trial), .caps = machine.caps, .level = {}});
                const auto preset_row = std::ranges::find(trial, std::string(kPresetRow), &Row::id);
                if (row_holds(tried, *preset_row)) {
                    row.alternatives.insert(row.alternatives.begin(), preset);
                }
            }
        } else if (row.id == kResolutionRow) {
            for (const DisplayMode& mode : machine.modes) {
                const std::string size = size_text(mode.width, mode.height);
                if (std::ranges::find(row.alternatives, size) == row.alternatives.end()) {
                    row.alternatives.push_back(size);
                }
            }
            if (std::ranges::find(row.alternatives, row.value) == row.alternatives.end()) {
                row.alternatives.insert(row.alternatives.begin(), row.value);
            }
        } else if (row.id == kWindowRow) {
            row.alternatives = {"fullscreen", "borderless", "windowed"};
        } else {
            const Setting& setting = core::at(settings(), row.writes.front().first);
            const Resolved& resolved = resolution.at(setting.section, setting.key);
            if (setting.kind == Kind::kSwitch && setting.choices.empty()) {
                row.alternatives = {"0", "1"};
            }
            for (size_t i = 0; i < setting.choices.size(); ++i) {
                const Choice& choice = core::at(setting.choices, i);
                if (choice.label != nullptr && (i >= resolved.blocked.size() || core::at(resolved.blocked, i).empty())) {
                    row.alternatives.emplace_back(choice.value);
                }
            }
            if (std::ranges::none_of(row.alternatives, [&row](const std::string& each) { return same_value(each, row.value); })) {
                row.alternatives.push_back(row.value);
            }
        }
    }
}

void json_string(std::string* out, const std::string& text)
{
    *out += '"';
    for (const char ch : text) {
        switch (ch) {
        case '"':
            *out += "\\\"";
            break;
        case '\\':
            *out += "\\\\";
            break;
        case '\n':
            *out += "\\n";
            break;
        case '\r':
            *out += "\\r";
            break;
        case '\t':
            *out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(ch) < kFirstPrintable) {
                *out += ::text::format("\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(ch)));
            } else {
                *out += ch;
            }
        }
    }
    *out += '"';
}

std::string hex(uint32_t value)
{
    return ::text::format("0x%04x", static_cast<unsigned>(value));
}

} // namespace

const char* class_id(GpuClass gpu_class)
{
    switch (gpu_class) {
    case GpuClass::kEntry:
        return "entry";
    case GpuClass::kLow:
        return "low";
    case GpuClass::kMid:
        return "mid";
    case GpuClass::kHigh:
        return "high";
    case GpuClass::kTop:
        return "top";
    case GpuClass::kNone:
    default:
        return "none";
    }
}

// The families. The class is the path tracer's speed against the anchor - an RTX 5070 Ti, "high": the Ultra preset with
// DLSS Quality and Ray Reconstruction at 2560x1440 near 120 FPS - from public benchmarks of ray-traced / path-traced games
// (no frame generation): top above ~1.1x the anchor, high ~0.8-1.1x, mid ~0.55-0.8x, low ~0.3-0.55x, entry below.
// AMD's and Intel's cards sit lower than their raster speed says: the path tracer is ray-bound.
const std::vector<GpuFamily>& gpu_families()
{
    using G = GpuClass;
    static const std::vector<GpuFamily> kFamilies = {
        // NVIDIA RTX 50
        {.vendor = kNvidia, .name = "rtx 5090", .gpu_class = G::kTop},
        {.vendor = kNvidia, .name = "rtx 5080", .gpu_class = G::kTop},
        {.vendor = kNvidia, .name = "rtx 5070 ti", .gpu_class = G::kHigh},
        {.vendor = kNvidia, .name = "rtx 5070", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 5060 ti", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 5060", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 5050", .gpu_class = G::kLow},
        // RTX 40
        {.vendor = kNvidia, .name = "rtx 4090", .gpu_class = G::kTop},
        {.vendor = kNvidia, .name = "rtx 4080", .gpu_class = G::kTop},
        {.vendor = kNvidia, .name = "rtx 4070 ti", .gpu_class = G::kHigh},
        {.vendor = kNvidia, .name = "rtx 4070 super", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 4070", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 4060 ti", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 4060", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 4050", .gpu_class = G::kLow},
        // RTX 30
        {.vendor = kNvidia, .name = "rtx 3090", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 3080", .gpu_class = G::kMid},
        {.vendor = kNvidia, .name = "rtx 3070", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 3060", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 3050", .gpu_class = G::kEntry},
        // RTX 20
        {.vendor = kNvidia, .name = "rtx 2080 ti", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 2080", .gpu_class = G::kLow},
        {.vendor = kNvidia, .name = "rtx 2070", .gpu_class = G::kEntry},
        {.vendor = kNvidia, .name = "rtx 2060", .gpu_class = G::kEntry},
        {.vendor = kNvidia, .name = "rtx 2050", .gpu_class = G::kEntry},
        // AMD Radeon RX 9000 / 7000 / 6000
        {.vendor = kAmd, .name = "rx 9070 xt", .gpu_class = G::kMid},
        {.vendor = kAmd, .name = "rx 9070", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 9060 xt", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 9060", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 7900 xtx", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 7900 xt", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 7900 gre", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 7800 xt", .gpu_class = G::kLow},
        {.vendor = kAmd, .name = "rx 7700", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 7600", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6950", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6900", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6800", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6700", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6600", .gpu_class = G::kEntry},
        {.vendor = kAmd, .name = "rx 6500", .gpu_class = G::kEntry},
        // Intel Arc
        {.vendor = kIntel, .name = "arc b580", .gpu_class = G::kLow},
        {.vendor = kIntel, .name = "arc b570", .gpu_class = G::kEntry},
        {.vendor = kIntel, .name = "arc a770", .gpu_class = G::kEntry},
        {.vendor = kIntel, .name = "arc a750", .gpu_class = G::kEntry},
        {.vendor = kIntel, .name = "arc a580", .gpu_class = G::kEntry},
        {.vendor = kIntel, .name = "arc a380", .gpu_class = G::kEntry},
    };
    return kFamilies;
}

const std::vector<const char*>& laptop_words()
{
    static const std::vector<const char*> kWords = {"laptop", "mobile", "max-q"};
    return kWords;
}

// An unknown GPU (a newer card, a workstation card): by its memory, conservatively - a discrete ray tracing GPU with
// 16 GB is "low", anything else "entry".
const std::vector<Fallback>& fallbacks()
{
    static const std::vector<Fallback> kFallbacks = {
        {.ray_queries = true, .discrete = true, .memory_mb = kAbout16Gb, .gpu_class = GpuClass::kLow},
        {.ray_queries = false, .discrete = false, .memory_mb = 0, .gpu_class = GpuClass::kEntry},
    };
    return kFallbacks;
}

const std::vector<MemoryCap>& memory_caps()
{
    static const std::vector<MemoryCap> kCaps = {
        {.below_mb = kUnder4Gb, .at_most = GpuClass::kEntry},
        {.below_mb = kUnder8Gb, .at_most = GpuClass::kLow},
        {.below_mb = kUnder12Gb, .at_most = GpuClass::kMid},
    };
    return kCaps;
}

const std::vector<Output>& outputs()
{
    static const std::vector<Output> kOutputs = {
        {.id = "1080p", .max_pixels = k1080pPixels},
        {.id = "1440p", .max_pixels = k1440pPixels},
        {.id = "4k", .max_pixels = std::numeric_limits<int64_t>::max()},
    };
    return kOutputs;
}

// The plans. The anchor: high at 1440p = Ultra + Quality (internal 1707x960). The others keep about the anchor's
// internal pixels per unit of speed: 1080p Quality renders 1280x720, Balanced 1114x626; 1440p Balanced 1485x835,
// Performance 1280x720; 4K Balanced 2227x1253, Performance 1920x1080, Ultra performance 1280x720. Entry: the original
// look (no ray tracing, nothing to upscale).
const std::vector<Plan>& plans()
{
    using G = GpuClass;
    static const std::vector<Plan> kPlans = {
        {.gpu_class = G::kTop, .output = "1080p", .preset = "ultra", .quality = "dlaa"},
        {.gpu_class = G::kTop, .output = "1440p", .preset = "ultra", .quality = "quality"},
        {.gpu_class = G::kTop, .output = "4k", .preset = "ultra", .quality = "balanced"},
        {.gpu_class = G::kHigh, .output = "1080p", .preset = "ultra", .quality = "quality"},
        {.gpu_class = G::kHigh, .output = "1440p", .preset = "ultra", .quality = "quality"},
        {.gpu_class = G::kHigh, .output = "4k", .preset = "ultra", .quality = "performance"},
        {.gpu_class = G::kMid, .output = "1080p", .preset = "ultra", .quality = "quality"},
        {.gpu_class = G::kMid, .output = "1440p", .preset = "ultra", .quality = "balanced"},
        {.gpu_class = G::kMid, .output = "4k", .preset = "ultra", .quality = "ultra"},
        {.gpu_class = G::kLow, .output = "1080p", .preset = "high", .quality = "balanced"},
        {.gpu_class = G::kLow, .output = "1440p", .preset = "high", .quality = "performance"},
        {.gpu_class = G::kLow, .output = "4k", .preset = "high", .quality = "ultra"},
        {.gpu_class = G::kEntry, .output = "1080p", .preset = "original", .quality = nullptr},
        {.gpu_class = G::kEntry, .output = "1440p", .preset = "original", .quality = nullptr},
        {.gpu_class = G::kEntry, .output = "4k", .preset = "original", .quality = nullptr},
    };
    return kPlans;
}

const std::vector<QualityPlan>& quality_plans()
{
    // (a step more careful than plans(): Low for the weakest class that can ray trace, Medium for a low one, High for a
    // mid one, Ultra from the class of the RTX 5070 Ti up - the project's 120 FPS target at 1440p with the upscaler.
    // No GPU the new renderer can use - no Vulkan, no ray queries, the 32-bit game: Classic)
    static const std::vector<QualityPlan> kPlans = {
        {.gpu_class = GpuClass::kNone, .level = 0},
        {.gpu_class = GpuClass::kEntry, .level = 1},
        {.gpu_class = GpuClass::kLow, .level = 2},
        {.gpu_class = GpuClass::kMid, .level = 3},
        {.gpu_class = GpuClass::kHigh, .level = 4},
        {.gpu_class = GpuClass::kTop, .level = 4},
    };
    return kPlans;
}

Machine machine_of(const Capabilities& caps)
{
    Machine machine;
    machine.caps = caps;
    machine.device_id = caps.device_id;
    machine.integrated = caps.integrated;
    machine.memory_mb = caps.memory_mb;
    machine.display.refresh_hz = caps.refresh_hz;
    return machine;
}

int recommended_level(const Machine& machine)
{
    if (!machine.caps.vulkan || !machine.caps.ray_queries || !machine.caps.x64) {
        return 0;
    }
    const GpuClass gpu_class = classify(machine).first;
    for (const QualityPlan& plan : quality_plans()) {
        if (plan.gpu_class == gpu_class) {
            return plan.level;
        }
    }
    return 0;
}

const char* recommended_upscale_quality(const Machine& machine)
{
    const GpuClass gpu_class = classify(machine).first;
    // (the display's size is unknown here as often as not: 1440p, the project's target, when it is)
    const int64_t pixels = static_cast<int64_t>(machine.display.width) * machine.display.height;
    std::string output = "1440p";
    if (pixels > 0) {
        output = outputs().back().id;
        for (const Output& each : outputs()) {
            if (pixels <= each.max_pixels) {
                output = each.id;
                break;
            }
        }
    }
    const Plan* plan = find_plan(gpu_class, output);
    return plan == nullptr ? nullptr : plan->quality;
}

std::vector<std::pair<const char*, const char*>> upscaling_writes(const Machine& machine, const char* quality)
{
    std::vector<std::pair<const char*, const char*>> writes;
    if (quality == nullptr) {
        writes.emplace_back("upscaler", "off");
        return writes;
    }
    Inputs inputs;
    inputs.caps = machine.caps;
    for (const UpscalerPlan& each : upscaler_plans()) {
        if (!capable(inputs, each.needs)) {
            continue;
        }
        writes.emplace_back("upscaler", each.upscaler);
        writes.emplace_back("upscale_quality", quality);
        if (each.ray_reconstruction != nullptr) {
            writes.emplace_back("ray_reconstruction", each.ray_reconstruction);
        }
        writes.emplace_back("denoiser", each.denoiser);
        return writes;
    }
    writes.emplace_back("upscaler", "off");
    return writes;
}

// An RTX: DLSS with Ray Reconstruction (the denoiser left to it where it runs); anything else: FSR and our denoiser.
const std::vector<UpscalerPlan>& upscaler_plans()
{
    static const std::vector<UpscalerPlan> kPlans = {
        {.needs = Cap::kRtx, .upscaler = "dlss", .ray_reconstruction = "1", .denoiser = "auto"},
        {.needs = Cap::kVulkan, .upscaler = "fsr", .ray_reconstruction = nullptr, .denoiser = "ours"},
    };
    return kPlans;
}

std::pair<GpuClass, std::string> classify(const Machine& machine)
{
    const Capabilities& caps = machine.caps;
    if (!caps.vulkan) {
        return {GpuClass::kNone, "no Vulkan 1.3 GPU"};
    }
    const std::string name = lower(caps.gpu);
    const GpuFamily* best = nullptr;
    for (const GpuFamily& family : gpu_families()) {
        if ((family.vendor == 0 || family.vendor == caps.vendor) && holds_words(name, family.name) &&
            (best == nullptr || std::string_view(family.name).size() > std::string_view(best->name).size())) {
            best = &family;
        }
    }
    GpuClass gpu_class = GpuClass::kEntry;
    std::string how;
    if (best != nullptr) {
        gpu_class = best->gpu_class;
        how = std::string("named: ") + best->name;
        if (std::ranges::any_of(laptop_words(), [&name](const char* word) { return holds_words(name, word); })) {
            gpu_class = lower_class(gpu_class);
            how += ", a laptop's (one class lower)";
        }
    } else {
        for (const Fallback& fallback : fallbacks()) {
            if ((!fallback.ray_queries || caps.ray_queries) && (!fallback.discrete || !machine.integrated) &&
                machine.memory_mb >= fallback.memory_mb) {
                gpu_class = fallback.gpu_class;
                how = "not in the table: by its memory (" + std::to_string(machine.memory_mb) + " MB)";
                break;
            }
        }
    }
    if (!caps.ray_queries || !caps.x64) {
        gpu_class = GpuClass::kEntry;
        how += caps.ray_queries ? "; the 32-bit game can't ray trace" : "; no ray tracing on it";
    }
    for (const MemoryCap& cap : memory_caps()) {
        if (machine.memory_mb > 0 && machine.memory_mb < cap.below_mb && gpu_class > cap.at_most) {
            gpu_class = cap.at_most;
            how += "; " + std::to_string(machine.memory_mb) + " MB of memory caps it at " + class_id(cap.at_most);
        }
    }
    return {gpu_class, how};
}

Recommendation recommend(const Machine& machine_in, const IniValues& ini)
{
    // (judged on the hardware: the data the installer makes - surface maps, the material library, the building relief
    // files - taken as made, so a preset isn't stepped down for maps not made yet; what the GPU, the build and the display
    // can't do still decides)
    Machine machine = machine_in;
    machine.caps.surface_maps = true;
    machine.caps.material_library = true;
    machine.caps.relief_maps = true;
    Recommendation made;
    const auto [gpu_class, how] = classify(machine);
    made.gpu_class = gpu_class;
    made.class_reason = how;
    const int64_t pixels = static_cast<int64_t>(machine.display.width) * machine.display.height;
    made.output = outputs().back().id;
    for (const Output& output : outputs()) {
        if (pixels <= output.max_pixels) {
            made.output = output.id;
            break;
        }
    }
    const Plan* plan = find_plan(gpu_class, made.output);
    if (plan == nullptr) {
        made.problem = std::string("no plan for ") + class_id(gpu_class) + " at " + made.output + "\n";
        return made;
    }
    made.rows = planned(machine, *plan);
    settle(machine, ini, &made.rows);
    fill_alternatives(machine, ini, &made.rows);
    // The finished set, resolved again: every value written the effective one.
    const Resolution resolution = resolve({.ini = merged(ini, made.rows), .caps = machine.caps, .level = {}});
    for (const Row& row : made.rows) {
        for (const auto& [index, value] : row.writes) {
            const Setting& setting = core::at(settings(), index);
            if (!holds(resolution, index, value)) {
                const Resolved& resolved = resolution.at(setting.section, setting.key);
                made.problem += std::string(setting.key) + "=" + value + " is " + resolved.value +
                                (resolved.in_effect ? "" : " (not in effect)") + " here\n";
            }
        }
        if (std::ranges::none_of(row.alternatives, [&row](const std::string& each) { return same_value(each, row.value); })) {
            made.problem += row.id + "=" + row.value + " isn't among its alternatives\n";
        }
    }
    return made;
}

std::string ini_with(const std::string& text, const Recommendation& recommendation)
{
    std::string changed = text;
    for (const Row& row : recommendation.rows) {
        for (const auto& [index, value] : row.writes) {
            const Setting& setting = core::at(settings(), index);
            changed = ini_set(changed, {.section = setting.section, .key = setting.key}, value);
        }
    }
    return changed;
}

std::string report_json(const Machine& machine, const Recommendation& recommendation, const std::string& ini_path,
                        bool written)
{
    const Capabilities& caps = machine.caps;
    std::string out = "{\n  \"machine\": {\n    \"gpu\": ";
    json_string(&out, caps.gpu);
    out += ",\n    \"vendor\": \"" + hex(caps.vendor) + "\",\n    \"device_id\": \"" + hex(machine.device_id) + "\"";
    out += ",\n    \"memory_mb\": " + std::to_string(machine.memory_mb);
    out += std::string(",\n    \"integrated\": ") + (machine.integrated ? "true" : "false");
    out += std::string(",\n    \"vulkan\": ") + (caps.vulkan ? "true" : "false");
    out += std::string(",\n    \"ray_tracing\": ") + (caps.ray_queries ? "true" : "false");
    out += std::string(",\n    \"x64\": ") + (caps.x64 ? "true" : "false");
    out += ",\n    \"rtx_series\": " + std::to_string(caps.rtx);
    out += ",\n    \"display\": {\"width\": " + std::to_string(machine.display.width) +
           ", \"height\": " + std::to_string(machine.display.height) +
           ", \"refresh_hz\": " + std::to_string(caps.refresh_hz) + "}\n  },\n";
    out += "  \"class\": ";
    json_string(&out, class_id(recommendation.gpu_class));
    out += ",\n  \"class_reason\": ";
    json_string(&out, recommendation.class_reason);
    out += ",\n  \"output\": \"" + recommendation.output + "\",\n  \"ini\": ";
    json_string(&out, ini_path);
    out += std::string(",\n  \"written\": ") + (written ? "true" : "false") + ",\n  \"problem\": ";
    json_string(&out, recommendation.problem);
    out += ",\n  \"settings\": [";
    bool first_row = true;
    for (const Row& row : recommendation.rows) {
        out += first_row ? "\n" : ",\n";
        first_row = false;
        out += "    {\"id\": ";
        json_string(&out, row.id);
        out += ", \"value\": ";
        json_string(&out, row.value);
        out += ", \"reason\": ";
        json_string(&out, row.reason);
        out += ",\n     \"alternatives\": [";
        for (size_t i = 0; i < row.alternatives.size(); ++i) {
            out += i == 0 ? "" : ", ";
            json_string(&out, core::at(row.alternatives, i));
        }
        out += "],\n     \"writes\": {";
        for (size_t i = 0; i < row.writes.size(); ++i) {
            const auto& [index, value] = core::at(row.writes, i);
            const Setting& setting = core::at(settings(), index);
            out += i == 0 ? "" : ", ";
            json_string(&out, std::string(setting.section) + "/" + setting.key);
            out += ": ";
            json_string(&out, value);
        }
        out += "}}";
    }
    out += "\n  ]\n}\n";
    return out;
}

} // namespace config::recommend
