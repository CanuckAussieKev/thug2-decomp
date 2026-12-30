// NOT ORIGINAL - thug2_options_check.exe: the settings model (engine/config/settings_model.h) and the new front end's
// Options screen over it (frontend/new_frontend_options.h), checked without the game:
//   - the model's own checks (check_model) and the screen's tables: every offered setting in one tab, the Style and
//     Camera tabs, every choice written to an ini text and read back with the rest of the text kept, the presets;
//   - README's settings tables against the model: every declared key has a row and every row's key is declared, with
//     the same default;
//   - every rule: each need on another setting (broken: the setting out of effect; met: in effect), each capability
//     (taken away: out of effect), each choice's need and its stand-in, each force and each conflict - and the resolver
//     on several machines (no ray tracing GPU, the 32-bit game, AMD, an RTX 40, an RTX 50, no Vulkan);
//   - (round SETTINGS1) the recommended settings (engine/config/settings_recommend.h): the tables complete, every family
//     placed in its class, and fake machines -> the values expected, each one the settings model takes as it is.
// Exit code 0 when everything holds. The README's path: the first argument, else the source tree's.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <ios>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tests/no_error_dialogs.h"
#include "base/core/checked_index.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_look.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_recommend.h"
#include "engine/config/settings_text.h"
#include "frontend/new_frontend_options.h"

#ifndef THUG2_README
#define THUG2_README "README.md"
#endif

namespace {

namespace options = frontend::new_frontend::options;
namespace t = config::text;

struct CheckState {
    int failures = 0;
    int checked = 0;
};

CheckState& check_state()
{
    static CheckState state;
    return state;
}

void expect(bool ok, const std::string& what)
{
    ++check_state().checked;
    if (!ok) {
        ++check_state().failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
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
    return a.size() == b.size() && _stricmp(a.c_str(), b.c_str()) == 0;
}

// --- the machines ---

config::Capabilities rtx50()
{
    constexpr int kSeries = 50;
    constexpr int kRefresh = 144;
    return {.vulkan = true,
            .ray_queries = true,
            .x64 = true,
            .vendor = config::kVendorNvidia,
            .rtx = kSeries,
            .surface_maps = true,
            .material_library = true,
            .height_maps = false,
            .relief_maps = true,
            .refresh_hz = kRefresh,
            .gpu = "NVIDIA GeForce RTX 5070 Ti"};
}
config::Capabilities rtx40()
{
    config::Capabilities caps = rtx50();
    caps.rtx = config::rtx_series("NVIDIA GeForce RTX 4080");
    caps.gpu = "NVIDIA GeForce RTX 4080";
    return caps;
}
config::Capabilities amd()
{
    config::Capabilities caps = rtx50();
    caps.vendor = config::kVendorAmd;
    caps.rtx = 0;
    caps.gpu = "AMD Radeon RX 7900 XT";
    return caps;
}
config::Capabilities no_rt_gpu()
{
    constexpr uint32_t kIntel = 0x8086;
    config::Capabilities caps = rtx50();
    caps.vendor = kIntel;
    caps.rtx = 0;
    caps.ray_queries = false;
    caps.gpu = "Intel(R) UHD Graphics 630";
    return caps;
}
config::Capabilities x86_build()
{
    config::Capabilities caps = rtx50();
    caps.x64 = false;
    return caps;
}
config::Capabilities no_vulkan()
{
    config::Capabilities caps;
    caps.x64 = true;
    return caps;
}

// The machine `caps` without capability `cap`.
config::Capabilities without(config::Capabilities caps, config::Cap cap)
{
    switch (cap) {
    case config::Cap::kVulkan:
        caps.vulkan = false;
        break;
    case config::Cap::kRayQueries:
        caps.ray_queries = false;
        break;
    case config::Cap::k64Bit:
        caps.x64 = false;
        break;
    case config::Cap::kNvidia:
        caps.vendor = config::kVendorAmd;
        caps.rtx = 0;
        break;
    case config::Cap::kRtx:
        caps.rtx = 0;
        break;
    case config::Cap::kRtx40:
        caps.rtx = config::rtx_series("RTX 3080");
        break;
    case config::Cap::kRtx50:
        caps.rtx = config::rtx_series("RTX 4080");
        break;
    case config::Cap::kSurfaceMaps:
        caps.surface_maps = false;
        break;
    case config::Cap::kMaterialLibrary:
        caps.material_library = false;
        break;
    case config::Cap::kHeightMaps:
        caps.height_maps = false;
        break;
    case config::Cap::kReliefMaps:
        caps.relief_maps = false;
        break;
    case config::Cap::kLevelWithoutFog:
    default:
        break;
    }
    return caps;
}

using Ini = std::vector<std::pair<std::string, std::string>>; // ("section/key" or a [Graphics] key, value)

// A key's slot: "section/key", or a [Graphics] key.
std::string slot_of(const std::string& key)
{
    const size_t slash = key.find('/');
    return slash == std::string::npos ? config::ini_slot("Graphics", key.c_str())
                                      : config::ini_slot(key.substr(0, slash).c_str(), key.substr(slash + 1).c_str());
}

config::Inputs inputs_of(const config::Capabilities& caps, const Ini& ini)
{
    config::Inputs inputs{.ini = {}, .caps = caps, .level = {}};
    for (const auto& [key, value] : ini) {
        inputs.ini[slot_of(key)] = value;
    }
    return inputs;
}

config::Resolution resolve(const config::Capabilities& caps, const Ini& ini) { return config::resolve(inputs_of(caps, ini)); }

// Every effect on (as far as they go together: no art style, no upscaler, msaa - the settings that need those are the
// exclusive ones below).
Ini everything_on()
{
    Ini ini;
    for (const config::Setting& setting : config::settings()) {
        if (setting.kind == config::Kind::kSwitch && setting.retired == nullptr) {
            ini.emplace_back(config::ini_slot(setting.section, setting.key), "1");
        }
    }
    // (round SKATERLIGHT: no multisampling asked - under ray tracing it would turn the upscaler on at full size)
    const Ini extra = {{"renderer", "vulkan"},
                       {"msaa", "0"},
                       {"AntiAliasing", "0"},
                       {"rt_shadow_rays", "4"},
                       {"rt_displacement", "1"},
                       {"tod", "noon"},
                       {"tod_cycle", "on"},
                       {"rt_lights", "1"},
                       {"rt_grade", "level"},
                       {"rt_style", "off"},
                       {"upscaler", "off"},
                       {"frame_generation", "off"},
                       {"reflex", "on"},
                       {"present_mode", "mailbox"},
                       {"features/start_level", "TR"},
                       {"Miscellaneous/OnlineGameName", "thugpro"}};
    for (const auto& [key, value] : extra) {
        ini.emplace_back(slot_of(key), value);
    }
    // (AntiAliasing and msaa: out of effect under ray tracing)
    return ini;
}

Ini with(Ini ini, const std::string& key, const std::string& value)
{
    const std::string slot = slot_of(key);
    std::erase_if(ini, [&](const auto& each) { return slot_of(each.first) == slot; });
    ini.emplace_back(slot, value);
    return ini;
}

// The settings out of effect with every effect on: each needs a choice another excludes (an art style's knobs, the
// upscaler's, AntiAliasing beside msaa), or is retired.
bool exclusive(const config::Setting& setting)
{
    const std::string key = setting.key;
    if (setting.retired != nullptr) {
        return true;
    }
    constexpr std::array kStyleKnobs = {"rt_style_", "rt_fisheye_", "rt_cel_"};
    // (round SKATERLIGHT: msaa out under ray tracing - the upscaler anti-aliases at full size in its place)
    constexpr std::array kOthers = {"AntiAliasing",      "msaa",        "upscale_quality",          "dlaa",
                                    "ray_reconstruction",
                                    "upscale_sharpness", "fsr_version", "frame_generation_provider",
                                    "rt_white_point"}; // (round LOOK: ACES has its own)
    return std::ranges::any_of(kStyleKnobs, [&key](const char* each) { return key.starts_with(each); }) ||
           std::ranges::any_of(kOthers, [&key](const char* each) { return key == each; });
}

std::string name_of(const config::Setting& setting) { return std::string("[") + setting.section + "] " + setting.key; }

// --- the model and the screen's tables ---

void check_tables()
{
    const std::string problems = options::check_tables();
    expect(problems.empty(), "the model and the tables:\n" + problems);
    std::set<int> seen;
    size_t rows = 0;
    for (const options::GroupSet& group : options::bunches()) {
        expect(!group.rows.empty(), std::string("group ") + group.id + " has rows");
        for (const int row : group.rows) {
            seen.insert(row);
            ++rows;
        }
    }
    expect(rows == options::get_specs().size() && seen.size() == rows, "every offered setting in one tab, once");
    // (the Graphics tab: the guided setup, the look, then each group - every graphics setting in one group, once; the
    // art styles' knobs and the colour grade's in the Style group, the camera effects in Image)
    const std::vector<int> closed = options::graphics_rows({});
    expect(closed.size() == 2 + config::levels::groups().size(), "the Graphics tab closed: the setup, the look and the heads");
    const std::vector<config::levels::Group>& level_groups = config::levels::groups();
    std::vector<bool> all_open(level_groups.size(), true);
    const std::vector<int> opened = options::graphics_rows(all_open);
    std::set<int> in_tab;
    for (const options::GroupSet& group : options::bunches()) {
        if (std::strcmp(group.id, "graphics") == 0) {
            in_tab.insert(group.rows.begin(), group.rows.end());
        }
    }
    expect(std::set<int>(opened.begin(), opened.end()) == in_tab, "the Graphics tab opened shows every graphics row, once");
    expect(opened.size() == in_tab.size(), "no row of the Graphics tab twice");
    for (size_t g = 0; g < level_groups.size(); ++g) {
        if (std::strcmp(core::at(level_groups, g).id, "style") == 0) {
            for (const char* key : core::at(level_groups, g).members) {
                const std::string name = key;
                expect(name.starts_with("rt_style") || name.starts_with("rt_cel") || name.starts_with("rt_fisheye") ||
                           name.starts_with("rt_grade"),
                       name + " isn't a style's or the grade's setting");
            }
        }
    }
    expect(options::get_find("Graphics", "rt_cel") < 0, "no row writes rt_cel (cel shading is rt_style=cel)");
    expect(options::get_find("Graphics", "rt_fisheye") < 0, "no row writes rt_fisheye (the lens is rt_style=fisheye)");
    expect(options::get_find("Graphics", "graphics_preset") < 0, "the old preset isn't a row any more");
    // (round CS: a live setting names who puts it to use - the renderer's part when it is the renderer's; one read
    // only at start-up says why)
    for (const config::Setting& setting : config::settings()) {
        if (setting.apply == config::Apply::kLive) {
            expect(setting.owner != config::Owner::kNone, name_of(setting) + " is live: it names its owner");
            expect((setting.owner == config::Owner::kRenderer) == (setting.effect != config::Effect::kNone),
                   name_of(setting) + ": a renderer part only with the renderer as its owner");
        }
        if (setting.apply == config::Apply::kRelaunch && setting.retired == nullptr) {
            expect(setting.restart != nullptr && *setting.restart != '\0', name_of(setting) + " waits for a restart: it says why");
        }
    }
}

// (round CS) Every setting reached by its names and every value the Options screen offers taken as written - the
// console's and the automation's `set` / `get` / `toggle` (engine/config/settings_live.h: find_named, check_value); the
// ini writer's removal keeping the rest of the file; the settings that wait for a restart printed.
void check_live()
{
    const std::vector<config::Setting>& all = config::settings();
    std::string restarts;
    for (size_t i = 0; i < all.size(); ++i) {
        const config::Setting& setting = core::at(all, i);
        const std::string name = name_of(setting);
        const std::string slash = std::string(setting.section) + "/" + setting.key;
        const int by_slash = config::live::find_named(slash, nullptr);
        expect(by_slash == static_cast<int>(i), slash + " is found by section/key");
        expect(config::live::find_named("[" + std::string(setting.section) + "]" + setting.key, nullptr) == static_cast<int>(i),
               name + " is found by [section]key");
        const int by_key = config::live::find_named(setting.key, nullptr);
        expect(by_key >= 0 && std::strcmp(core::at(all, by_key).key, setting.key) == 0, name + " is found by its key");
        if (setting.apply == config::Apply::kRelaunch && setting.retired == nullptr) {
            restarts += "  " + slash + " - " + (setting.restart != nullptr ? setting.restart : "") + "\n";
        }
        std::string normal;
        std::string why;
        if (setting.retired != nullptr || setting.apply == config::Apply::kPreset) {
            expect(!config::live::check_value(setting, setting.fallback, &normal, &why) && !why.empty(),
                   name + " can't be set (retired or the preset's): said why");
            continue;
        }
        for (const config::Choice& choice : setting.choices) {
            expect(config::live::check_value(setting, choice.value, &normal, &why) &&
                       (setting.kind == config::Kind::kNumber ? same_value(normal, choice.value) : normal == choice.value),
                   name + " takes " + choice.value + (why.empty() ? "" : " (" + why + ")"));
        }
        expect(config::live::check_value(setting, setting.fallback, &normal, &why) || setting.kind == config::Kind::kNumber,
               name + " takes its default");
        switch (setting.kind) {
        case config::Kind::kSwitch: {
            // (a toggle: on and off as the console writes them, and back)
            std::string on;
            std::string off;
            expect(config::live::check_value(setting, "on", &on, &why) && on == "1", name + ": on is 1");
            expect(config::live::check_value(setting, "OFF", &off, &why) && off == "0", name + ": off is 0");
            expect(!config::live::check_value(setting, "maybe", &normal, &why) && !why.empty(), name + ": maybe refused");
            const config::IniKey at{.section = setting.section, .key = setting.key};
            const std::string turned_on = config::ini_set("[x]\r\na=1\r\n", at, on);
            std::string read_on;
            std::string read_off;
            const bool was_on = config::ini_get(turned_on, at, &read_on) && config::truthy(read_on);
            const bool now_off = config::ini_get(config::ini_set(turned_on, at, off), at, &read_off) && !config::truthy(read_off);
            expect(was_on && now_off, name + " toggles on and back off");
            break;
        }
        case config::Kind::kNumber:
            expect(config::live::check_value(setting, "1.5", &normal, &why) && normal == "1.5", name + " takes a number");
            expect(!config::live::check_value(setting, "far", &normal, &why), name + ": a word refused");
            break;
        case config::Kind::kChoice:
            if (!setting.open) {
                expect(!config::live::check_value(setting, "no_such_choice", &normal, &why) && !why.empty(),
                       name + ": a value that is no choice refused");
            }
            break;
        case config::Kind::kText:
            break;
        }
    }
    std::string why;
    expect(config::live::find_named("Graphics/no_such_key", &why) < 0 && !why.empty(), "an unknown key is refused");
    // (the one writer: a key removed - its default - and set, every other line, comment and line ending kept)
    for (const char* eol : {"\r\n", "\n"}) {
        const std::string e = eol;
        const std::string text = "; settings" + e + "[Graphics]" + e + "msaa=4" + e + "; a comment" + e + "rt_ao=1" + e + e +
                                 "[features]" + e + "mouse_menus=0" + e;
        const std::string removed = config::ini_remove(text, {.section = "Graphics", .key = "msaa"});
        expect(removed == "; settings" + e + "[Graphics]" + e + "; a comment" + e + "rt_ao=1" + e + e + "[features]" + e +
                              "mouse_menus=0" + e,
               "a key removed, the rest as it was (" + std::string(e == "\n" ? "LF" : "CRLF") + ")");
        expect(config::ini_remove(text, {.section = "Graphics", .key = "upscaler"}) == text, "a key not there: nothing removed");
        expect(config::ini_remove(text, {.section = "features", .key = "msaa"}) == text, "a key of another section: kept");
        const std::string set = config::ini_set(removed, {.section = "Graphics", .key = "msaa"}, "8");
        expect(set.find("msaa=8" + e) != std::string::npos && set.find(e == "\n" ? "\r" : "\x01") == std::string::npos,
               "set again with the file's own line ending");
        expect(!set.starts_with("\xEF\xBB\xBF"), "no byte-order mark added");
    }
    std::printf("settings read only at start-up (they say why):\n%s", restarts.c_str());
}

// (round LIVELOOK) The look switches while the game runs: ray tracing - the one member of a group with levels read only at
// start-up before - is put to use at once (the device is made for it wherever it could run; read_ray_tracing installs
// or releases it), so choosing Classic while the game runs ray tracing runs Classic at once, every setting as the ini
// has it - nothing held for the next start (round CLASSICLOOK's hold is gone). Settings read only at start-up outside
// the look still wait, alone.
void check_look_live()
{
    namespace levels = config::levels;
    const auto slot = [](const char* key) { return config::ini_slot("Graphics", key); };
    const config::Setting& tracing = core::at(config::settings(), config::find("Graphics", "ray_tracing"));
    const config::Setting& sun = core::at(config::settings(), config::find("Graphics", "rt_sun"));
    expect(tracing.apply == config::Apply::kLive && tracing.effect == config::Effect::kRayTracing,
           "ray tracing changes while the game runs (installed or released on the device)");
    for (const levels::Group& group : levels::groups()) {
        if (group.level_key == nullptr) {
            continue;
        }
        for (const char* member : group.members) {
            const int index = config::find("Graphics", member);
            expect(index >= 0 && core::at(config::settings(), static_cast<size_t>(index)).apply != config::Apply::kRelaunch,
                   std::string(group.name) + ": " + member + " changes without a restart (the look switches live)");
        }
    }
    const config::IniValues start = {{slot("ray_tracing"), "1"}, {slot("rt_sun"), "1"}};
    const config::IniValues classic = {{slot("ray_tracing"), "0"}, {slot("rt_sun"), "0"}};
    const config::IniValues runs = levels::running_ini(classic, start);
    const auto value = [&slot](const config::IniValues& ini, const char* key) {
        const auto found = ini.find(slot(key));
        return found == ini.end() ? std::string() : found->second;
    };
    expect(value(runs, "ray_tracing") == "0" && value(runs, "rt_sun") == "0", "Classic chosen while ray tracing runs: runs at once");
    expect(!levels::waits(tracing, classic, runs, nullptr) && !levels::waits(sun, classic, runs, nullptr),
           "nothing of the look waits for the next start");
    // (the look-compare key: the other look, run over the ini without writing it - what changes at once only)
    const config::IniValues enhanced_ini = {{slot("look"), "enhanced"}, {slot("level_lighting"), "high"}};
    const auto look_after = [](const config::IniValues& ini, const levels::Writes& writes) {
        config::IniValues after = ini;
        for (const auto& [key, written] : writes) {
            after[config::ini_slot("Graphics", key.c_str())] = written;
        }
        return levels::look_of(after);
    };
    expect(look_after(enhanced_ini, levels::other_look(enhanced_ini, 3)) == 0, "the other look than Enhanced: Classic");
    const config::IniValues classic_ini = {{slot("look"), "classic"}};
    expect(look_after(classic_ini, levels::other_look(classic_ini, 3)) == 1, "the other look than Classic: Enhanced");
    const config::IniValues ran_ini = {{slot("rt_dof"), "0"}, {slot("building_relief"), "0"}};
    const config::IniValues previewed = levels::with_preview(
        ran_ini, {{slot("rt_dof"), "1"}, {slot("building_relief"), "1"}, {slot("ray_tracing"), "1"}});
    const config::Setting& relief = core::at(config::settings(), config::find("Graphics", "building_relief"));
    expect(value(previewed, "rt_dof") == "1" && value(previewed, "ray_tracing") == "1", "a preview runs what changes at once");
    expect(relief.apply == config::Apply::kReload && value(previewed, "building_relief") == "0",
           "a preview leaves what a level's load makes as it is");
    expect(levels::with_preview(ran_ini, {}) == ran_ini, "no preview: the ini's values");
    // (a setting read only at start-up still waits - alone)
    const auto relaunch = std::ranges::find_if(config::settings(), [](const config::Setting& setting) {
        return setting.apply == config::Apply::kRelaunch && std::string_view(setting.section) == "Graphics";
    });
    if (relaunch != config::settings().end()) {
        const std::string key = config::ini_slot(relaunch->section, relaunch->key);
        const config::IniValues before = {{key, "a"}, {slot("rt_sun"), "1"}};
        const config::IniValues now = {{key, "b"}, {slot("rt_sun"), "0"}};
        const config::IniValues ran = levels::running_ini(now, before);
        expect(ran.at(key) == "a" && value(ran, "rt_sun") == "0",
               std::string("a start-up setting (") + relaunch->key + ") waits alone; the rest runs at once");
    }
}

void check_ini()
{
    const std::string sample = "; settings\r\n[features]\r\nmouse_menus=0\r\n\r\n[Graphics]\r\nResolutionX=1280\r\n"
                               "msaa = 4\r\n\r\n[Miscellaneous]\r\nOnlineGameName=\r\n";
    for (const options::Spec& spec : options::get_specs()) {
        if (spec.apply == options::Apply::kPreset || spec.setting < 0) {
            continue; // (no key of its own)
        }
        const options::IniKey at{.section = spec.section, .key = spec.key};
        std::string value;
        const bool present = options::ini_get(sample, at, &value);
        const int before = options::choice_of(spec, value, present);
        for (size_t i = 0; i < spec.choices.size(); ++i) {
            const char* written = core::at(spec.choices, i).value;
            const std::string text = options::ini_set(sample, at, written);
            std::string read;
            const bool found = options::ini_get(text, at, &read);
            const std::string name = std::string("[") + spec.section + "] " + spec.key + "=" + written;
            expect(found && read == written, name + " written and read back");
            expect(options::choice_of(spec, read, found) == static_cast<int>(i), name + " is choice " + std::to_string(i));
            std::string kept;
            expect(options::ini_get(text, {.section = "Graphics", .key = "ResolutionX"}, &kept) && kept == "1280",
                   name + " keeps the other keys");
            expect(text.starts_with("; settings\r\n"), name + " keeps the comment");
            // (and the model reads it as that choice)
            const config::Resolution resolution = config::resolve({.ini = config::ini_values(text), .caps = rtx50(), .level = {}});
            expect(same_value(core::at(resolution.items, spec.setting).asked, written), name + " is what the model reads");
        }
        expect(before >= 0 && std::cmp_less(before, spec.choices.size()), std::string(spec.key) + " read from the sample");
    }
    // (a section named twice: only the first is read, as Windows reads it, and a key is written there)
    const std::string twice = "[Graphics]\r\nmsaa=2\r\n[Graphics]\r\nrt_ao=1\r\n";
    expect(!options::ini_get(twice, {.section = "Graphics", .key = "rt_ao"}, nullptr), "a second [Graphics] isn't read");
    expect(!config::ini_values(twice).contains("graphics/rt_ao"), "the model doesn't read a second [Graphics] either");
    std::string value;
    const std::string set = options::ini_set(twice, {.section = "Graphics", .key = "rt_ao"}, "0");
    expect(options::ini_get(set, {.section = "Graphics", .key = "rt_ao"}, &value) && value == "0",
           "a key written into the first [Graphics]");
    // (old spellings: rt_style=1 is toon, tod_cycle=1 is on, upscale_quality=native is dlaa; a switch's 2 is on)
    const config::Resolution old = resolve(rtx50(), {{"rt_style", "1"}, {"tod_cycle", "1"}, {"upscale_quality", "native"}, {"rt_bloom", "2"}});
    expect(old.value("rt_style") == "toon" && old.value("tod_cycle") == "on" && old.at("upscale_quality").asked == "dlaa" &&
               old.on("rt_bloom"),
           "older spellings read as their choices");
    const config::Resolution bad = resolve(rtx50(), {{"rt_grade", "sepia"}, {"rt_gi_distance", "far"}});
    expect(bad.value("rt_grade") == "off" && bad.at("rt_grade").reason == t::kNotAChoice, "a value that is no choice: the default, said so");
    expect(same_value(bad.at("rt_gi_distance").asked, "600"), "a number that isn't one: the default");
}

void check_presets()
{
    // (the installer's graphics preset: still a setting the recommendation writes through; not a row of the screen)
    const int preset = config::find("Graphics", "graphics_preset");
    expect(preset >= 0, "the graphics preset is declared");
    if (preset < 0) {
        return;
    }
    const config::Setting& spec_setting = core::at(config::settings(), preset);
    expect(spec_setting.group == config::Group::kNone, "the graphics preset isn't offered by the screen");
    expect(options::preset_values(0).empty(), "Custom sets nothing");
    expect(options::preset_of("") == 1, "an empty ini is Original");
    for (int choice = 1; std::cmp_less(choice, spec_setting.choices.size()); ++choice) {
        std::string text = "[Graphics]\r\nrt_gi_distance=700\r\n";
        for (const options::PresetValue& set : options::preset_values(choice)) {
            text = options::ini_set(text, {.section = "Graphics", .key = set.key}, set.value);
        }
        expect(options::preset_of(text) == choice,
               std::string("the ") + core::at(spec_setting.choices, choice).label + " preset recognised once written");
        const std::string changed =
            options::ini_set(text, {.section = "Graphics", .key = "rt_clouds"}, options::preset_of(text) == 3 ? "0" : "1");
        expect(options::preset_of(changed) != choice, std::string("the ") + core::at(spec_setting.choices, choice).label + " preset left by a change");
    }
    // (Ultra on an RTX 50: every effect it sets in effect)
    Ini ultra;
    for (const options::PresetValue& set : options::preset_values(3)) {
        ultra.emplace_back(set.key, set.value);
    }
    const config::Resolution resolution = resolve(rtx50(), ultra);
    for (const options::PresetValue& set : options::preset_values(3)) {
        if (std::string_view(set.value) != "0") {
            expect(resolution.on(set.key), std::string("Ultra on an RTX 50: ") + set.key + " in effect");
        }
    }
}

// --- README's settings tables ---

struct ReadmeRow {
    std::string section;
    std::string key;
    std::string fallback;
    int line;
};

std::string readme_default(std::string text)
{
    std::erase(text, '`');
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    while (!text.empty() && text.front() == ' ') {
        text.erase(text.begin());
    }
    if (text == "(none)" || text == "(empty)" || text == "empty" || text == "(the game's)") {
        return {};
    }
    return text;
}

std::vector<std::string> split(const std::string& text, const std::string& by)
{
    std::vector<std::string> parts;
    size_t at = 0;
    while (true) {
        const size_t next = text.find(by, at);
        parts.push_back(text.substr(at, next == std::string::npos ? std::string::npos : next - at));
        if (next == std::string::npos) {
            break;
        }
        at = next + by.size();
    }
    return parts;
}

// The rows of README's settings tables in the sections the model declares.
std::vector<ReadmeRow> readme_rows(const std::string& path, bool* found)
{
    std::ifstream file(path);
    *found = file.good();
    std::vector<ReadmeRow> rows;
    std::set<std::string> sections;
    for (const config::Setting& setting : config::settings()) {
        std::string lower = setting.section;
        std::ranges::transform(lower, lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        sections.insert(lower);
    }
    const std::regex heading(R"(^\*\*`\[([^\]]+)\]`\*\*)");
    const std::regex token("`([^`]*)`");
    std::string line;
    bool in_settings = false;
    std::string section;
    int number = 0;
    while (std::getline(file, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("## ")) {
            in_settings = line.starts_with("## Settings");
            continue;
        }
        std::smatch match;
        if (!in_settings) {
            continue;
        }
        if (std::regex_search(line, match, heading)) {
            section = match[1].str();
            continue;
        }
        if (!line.starts_with("| `")) {
            continue;
        }
        const std::vector<std::string> cells = split(line, "|");
        if (cells.size() < 4) {
            continue;
        }
        const std::string& keys = core::at(cells, 1);
        // (each `token`: a key, "[section] key", or "[section]" alone - a place holder for its default)
        std::vector<std::pair<std::string, std::string>> tokens;
        std::string row_section = section;
        for (std::sregex_iterator it(keys.begin(), keys.end(), token), end; it != end; ++it) {
            std::string text = (*it)[1].str();
            if (text.starts_with("[")) {
                const size_t close = text.find(']');
                row_section = text.substr(1, close - 1);
                text = close + 1 < text.size() ? text.substr(close + 2) : std::string();
            }
            tokens.emplace_back(row_section, text);
        }
        std::vector<std::string> defaults = split(core::at(cells, 2), " / ");
        if (defaults.size() != tokens.size() && defaults.size() > 1) {
            std::vector<std::string> more = split(defaults.back(), ", ");
            defaults.pop_back();
            defaults.insert(defaults.end(), more.begin(), more.end());
        }
        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto& [row_of, key] = core::at(tokens, i);
            std::string lower = row_of;
            std::ranges::transform(lower, lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (key.empty() || key.find(' ') != std::string::npos || !sections.contains(lower)) {
                continue;
            }
            const std::string fallback = defaults.size() == tokens.size() ? core::at(defaults, i) : defaults.front();
            rows.push_back({.section = row_of, .key = key, .fallback = readme_default(fallback), .line = number});
        }
    }
    return rows;
}

void check_readme(const std::string& path)
{
    bool found = false;
    const std::vector<ReadmeRow> rows = readme_rows(path, &found);
    expect(found, "README found at " + path);
    if (!found) {
        return;
    }
    expect(rows.size() > 200, "README's settings tables read (" + std::to_string(rows.size()) + " rows)");
    std::set<int> documented;
    for (const ReadmeRow& row : rows) {
        const int index = config::find(row.section.c_str(), row.key.c_str());
        const std::string where = "README line " + std::to_string(row.line) + ": [" + row.section + "] " + row.key;
        expect(index >= 0, where + " is declared in the settings model");
        if (index < 0) {
            continue;
        }
        documented.insert(index);
        const config::Setting& setting = core::at(config::settings(), index);
        expect(same_value(row.fallback, setting.fallback),
               where + ": README's default " + row.fallback + ", the model's " + setting.fallback);
    }
    const std::vector<config::Setting>& all = config::settings();
    for (size_t i = 0; i < all.size(); ++i) {
        if (core::at(all, i).apply != config::Apply::kPreset) {
            expect(documented.contains(static_cast<int>(i)), name_of(core::at(all, i)) + " has a README row");
        }
    }
}

// --- the rules ---

// A setting a condition is about, and values that meet or break it (a plain is / is-not on one setting).
struct Toggle {
    std::string key;
    std::string meets;
    std::string breaks;
};
bool toggle_of(const config::Cond& cond, Toggle* out)
{
    const bool negated = cond.op == config::Cond::Op::kNot && cond.parts.size() == 1 && cond.parts.front().op == config::Cond::Op::kIs;
    const config::Cond& is = negated ? cond.parts.front() : cond;
    if (is.op != config::Cond::Op::kIs || is.values.empty()) {
        return false;
    }
    const int index = config::find(is.key);
    if (index < 0) {
        return false;
    }
    const config::Setting& other = core::at(config::settings(), index);
    const auto listed = [&is](const std::string& value) {
        return std::ranges::any_of(is.values, [&](const char* each) { return same_value(value, each); });
    };
    // (a value of the other setting that isn't listed: its off value, a choice, or any text)
    std::string unlisted;
    if (other.off != nullptr && !listed(other.off)) {
        unlisted = other.off;
    } else {
        for (const config::Choice& choice : other.choices) {
            if (!listed(choice.value) && choice.needs.empty()) {
                unlisted = choice.value;
                break;
            }
        }
    }
    if (unlisted.empty() && (other.kind == config::Kind::kText || other.kind == config::Kind::kNumber)) {
        unlisted = other.kind == config::Kind::kText ? "XX" : "7";
    }
    if (unlisted.empty()) {
        return false;
    }
    out->key = config::ini_slot(other.section, other.key);
    out->meets = negated ? unlisted : is.values.front();
    out->breaks = negated ? is.values.front() : unlisted;
    return true;
}

void check_everything_on()
{
    const config::Resolution resolution = resolve(rtx50(), everything_on());
    const std::vector<config::Setting>& all = config::settings();
    for (size_t i = 0; i < all.size(); ++i) {
        const config::Setting& setting = core::at(all, i);
        if (setting.apply == config::Apply::kPreset) {
            continue;
        }
        const config::Resolved& item = core::at(resolution.items, i);
        if (exclusive(setting)) {
            expect(!item.in_effect || setting.retired == nullptr,
                   name_of(setting) + ": retired, never in effect");
            continue;
        }
        expect(item.in_effect, "RTX 50, every effect on: " + name_of(setting) + " in effect (" + item.reason + ")");
    }
}

// Each need on another setting: broken, the setting is out of effect; met (with every effect on), it is in effect.
void check_needs()
{
    const Ini base = everything_on();
    int toggled = 0;
    int held = 0;
    const std::vector<config::Setting>& all = config::settings();
    for (size_t i = 0; i < all.size(); ++i) {
        const config::Setting& setting = core::at(all, i);
        for (const config::Need& need : setting.needs) {
            Toggle toggle;
            if (!toggle_of(need.cond, &toggle)) {
                continue;
            }
            const std::string rule = name_of(setting) + " needs " + toggle.key;
            const config::Resolution broken = resolve(rtx50(), with(base, toggle.key, toggle.breaks));
            // (a setting another rule holds where it is - the relit mode under the time of day, Ray Reconstruction with
            // no DLSS - can't be broken this way: its own checks below)
            const int other = config::find(toggle.key.substr(toggle.key.find('/') + 1).c_str());
            if (other < 0 || !same_value(core::at(broken.items, other).value, toggle.breaks)) {
                ++held;
                continue;
            }
            ++toggled;
            const config::Resolved& off = core::at(broken.items, i);
            expect(!off.in_effect && !off.reason.empty(), rule + ": out of effect with " + toggle.key + "=" + toggle.breaks);
            if (setting.off != nullptr) {
                expect(same_value(off.value, setting.off), rule + ": its off value while out of effect");
            }
            const config::Resolution met = resolve(rtx50(), with(base, toggle.key, toggle.meets));
            if (!exclusive(setting)) {
                expect(core::at(met.items, i).in_effect, rule + ": in effect with " + toggle.key + "=" + toggle.meets);
            }
        }
    }
    expect(toggled > 150 && held < 15,
           "the needs on other settings toggled (" + std::to_string(toggled) + ", " + std::to_string(held) + " held)");
}

// (round LD2 - docs/design/lights-data.md) The relit mode and the passes tier are gone: rt_relit, its rays, direct_light
// and indirect_light are retired (never in effect, the row says why); ray tracing alone lets the lighting passes and the
// time of day run - nothing forces a mode on.
void check_light_file_tier()
{
    const config::Resolution old = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_relit", "1"}, {"rt_relit_sky_rays", "24"},
                                                     {"rt_relit_sun_rays", "4"}, {"direct_light", "passes"},
                                                     {"indirect_light", "passes"}});
    for (const char* key : {"rt_relit", "rt_relit_sky_rays", "rt_relit_sun_rays"}) {
        expect(!old.at(key).in_effect && old.at(key).reason == t::kRetiredLightFile, std::string(key) + ": retired - light files");
    }
    for (const char* key : {"direct_light", "indirect_light"}) {
        expect(!old.at(key).in_effect && old.at(key).reason == t::kRetiredPassesTier, std::string(key) + ": retired - the passes tier");
    }
    const config::Resolution lit = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_shadows", "1"}, {"rt_ao", "1"}, {"rt_gi", "1"},
                                                     {"rt_lights", "auto"}, {"tod", "night"}, {"tod_cycle", "on"},
                                                     {"rt_fog", "1"}, {"rt_fog_god_rays", "1"}});
    expect(lit.on("rt_shadows") && lit.on("rt_ao") && lit.on("rt_gi") && lit.value("rt_lights") == "auto" &&
               lit.value("tod") == "night" && lit.on("tod_cycle") && lit.on("rt_fog_god_rays"),
           "ray tracing alone: the lighting passes, the lamps, the time of day and the god rays as asked");
    const config::Resolution no_rt = resolve(rtx50(), {{"ray_tracing", "0"}, {"rt_shadows", "1"}, {"tod", "night"}});
    expect(!no_rt.on("rt_shadows") && no_rt.value("tod") == "night",
           "without ray tracing: no lighting pass; the time of day the original's states (tod_manager.h)");
}

// (the time of day's clock - engine/gfx/day_clock.h) A network session: the time of day stays in effect, limited to its
// lighting (the level's own time-of-day states - objects and collision every player shares - left as they are), each
// of its rows saying so; not limited offline, nor online while it doesn't run (tod=level, no cycle).
void check_network_limit()
{
    const Ini asked = {{"ray_tracing", "1"}, {"tod", "dusk"}, {"tod_cycle", "on"}};
    config::Inputs online = inputs_of(rtx50(), asked);
    online.level = {.known = true, .network = true};
    const config::Resolution limited = config::resolve(online);
    for (const char* key : {"tod", "tod_cycle"}) {
        expect(limited.at(key).in_effect && limited.at(key).limits.size() == 1 &&
                   limited.at(key).limits.front() == t::kTodLightingOnline,
               std::string("online: ") + key + " in effect, its lighting only");
    }
    expect(limited.value("tod") == "dusk" && limited.limited.size() == 1, "online: the time asked, one limit in force");
    online.level.network = false;
    const config::Resolution offline = config::resolve(online);
    expect(offline.at("tod").limits.empty() && offline.limited.empty(), "offline: no limit");
    config::Inputs idle = inputs_of(rtx50(), {{"ray_tracing", "1"}});
    idle.level = {.known = true, .network = true};
    expect(config::resolve(idle).limited.empty(), "online with the level's own time (tod=level, no cycle): no limit");
}

// Each capability a setting needs: without it, the setting is out of effect with the capability's words (or its root's).
void check_capabilities()
{
    int taken = 0;
    const config::Resolution base = resolve(rtx50(), everything_on());
    const std::vector<config::Setting>& all = config::settings();
    for (size_t i = 0; i < all.size(); ++i) {
        const config::Setting& setting = core::at(all, i);
        for (const config::Need& need : setting.needs) {
            if (need.cond.op != config::Cond::Op::kHas || need.cond.cap == config::Cap::kLevelWithoutFog ||
                need.cond.cap == config::Cap::kLevelOutdoor) { // (the level's facts: own cases below)
                continue;
            }
            ++taken;
            const config::Resolution lacking = resolve(without(rtx50(), need.cond.cap), everything_on());
            const config::Resolved& item = core::at(lacking.items, i);
            expect(!item.in_effect && !item.reason.empty(), name_of(setting) + ": out of effect without its capability");
            expect(core::at(base.items, i).in_effect || exclusive(setting), name_of(setting) + ": in effect with it");
        }
    }
    expect(taken >= 7, "the capabilities taken away (" + std::to_string(taken) + ")");
    // (the level's fog: the haze is for levels without)
    config::Inputs foggy = inputs_of(rtx50(), everything_on());
    foggy.level = {.known = true, .fog = true};
    const config::Resolution fog = config::resolve(foggy);
    expect(!fog.at("rt_fog_haze").in_effect && fog.at("rt_fog_haze").reason == t::kLevelHasFog,
           "a level with fog of its own: no haze");

    expect(fog.on("rt_fog"), "a level with fog of its own: the volumetric fog still on");
    // (added by the snow) snow on outdoor levels only - the level's fact; its three knobs with it; Vulkan, no ray tracing
    const Ini snowy = {{"snow", "1"}, {"snow_depth", "6"}, {"snow_trail_quality", "3"}, {"snowfall", "1"}};
    const config::Resolution outside = resolve(no_rt_gpu(), snowy);
    expect(outside.on("snow") && outside.on("snowfall") && outside.value("snow_depth") == "6" &&
               outside.value("snow_trail_quality") == "3",
           "snow on an outdoor level without a ray tracing GPU");
    config::Inputs indoor_inputs = inputs_of(rtx50(), snowy);
    indoor_inputs.level.outdoor = false;
    const config::Resolution indoor = config::resolve(indoor_inputs);
    expect(!indoor.on("snow") && indoor.at("snow").reason == t::kLevelIndoors, "an indoor level: no snow, and why");
    expect(!indoor.at("snow_depth").in_effect && !indoor.at("snowfall").in_effect, "an indoor level: snow's knobs out");
    expect(!resolve(no_vulkan(), snowy).on("snow") && resolve(no_vulkan(), snowy).at("snow").reason == t::kNoVulkanGpu,
           "no Vulkan: no snow, at the root");
    expect(!resolve(rtx50(), {}).on("snow"), "snow off by default");
    // (added by the rain) a rate in mm/h on outdoor levels only; Vulkan (no ray tracing needed: then it reaches everywhere)
    const Ini rainy = {{"rain", "4"}};
    expect(resolve(no_rt_gpu(), rainy).on("rain") && resolve(no_rt_gpu(), rainy).number("rain", 0.0F) == 4.0F,
           "rain (4 mm/h) on an outdoor level without a ray tracing GPU");
    config::Inputs rain_indoors = inputs_of(rtx50(), rainy);
    rain_indoors.level.outdoor = false;
    expect(!config::resolve(rain_indoors).on("rain") && config::resolve(rain_indoors).at("rain").reason == t::kLevelIndoors,
           "an indoor level: no rain, and why");
    expect(!resolve(no_vulkan(), rainy).on("rain"), "no Vulkan: no rain");
    expect(!resolve(rtx50(), {}).on("rain") && !resolve(rtx50(), {{"rain", "0"}}).on("rain"), "rain off by default and at 0");
    // (added by the paint trails) Vulkan, no ray tracing; indoors too; its width and colour with it; a colour of the
    // player's own (an open choice: #RRGGBB) kept as written
    const Ini painted = {{"paint_trails", "1"}, {"paint_trail_scale", "1.5"}, {"paint_trail_colour", "#12ab34"}};
    const config::Resolution painting = resolve(no_rt_gpu(), painted);
    expect(painting.on("paint_trails") && painting.value("paint_trail_scale") == "1.5" &&
               painting.value("paint_trail_colour") == "#12ab34",
           "paint trails without a ray tracing GPU, a colour of the player's own kept");
    config::Inputs painted_indoors = inputs_of(rtx50(), painted);
    painted_indoors.level.outdoor = false;
    expect(config::resolve(painted_indoors).on("paint_trails"), "paint trails indoors too");
    expect(!resolve(no_vulkan(), painted).on("paint_trails") && resolve(no_vulkan(), painted).at("paint_trails").reason == t::kNoVulkanGpu,
           "no Vulkan: no paint trails, and why");
    expect(!resolve(rtx50(), {}).on("paint_trails") && !resolve(rtx50(), {}).at("paint_trail_colour").in_effect,
           "paint trails off by default, their knobs out");
    expect(resolve(rtx50(), {{"paint_trails", "1"}}).value("paint_trail_colour").empty(), "the paint's colour by player by default");
    // (the offline relit data) the draw-time de-lighting, the bounce pass, the in-game analysis's knobs retired - never
    // in effect, "No longer used" / relit's own bounce
    const config::Resolution asked_retired = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_pbr", "1"}, {"rt_delight", "1"},
                                                              {"rt_gi", "1"}});
    for (const char* key : {"rt_delight", "rt_delight_strength"}) {
        expect(!asked_retired.at(key).in_effect && !asked_retired.at(key).reason.empty(),
               std::string(key) + ": retired (" + asked_retired.at(key).reason + ")");
    }
    // (lighting round A) the bounce light per pixel back - from the relit light store, relit on with it; one shadow
    // model (strength, the sky test, the bake's agreement retired); relit as the surfaces' colours lit (its blend with
    // the bake and its residual retired)
    expect(asked_retired.at("rt_gi").in_effect, "rt_gi: in effect (the bounce light per pixel in a view not lit per surface)");
    const config::Resolution old_keys =
        resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_relit", "1"}, {"rt_shadows", "1"}, {"rt_shadow_strength", "0.5"},
                          {"rt_shadow_match_bake", "1"}, {"rt_shadow_covered", "0"}, {"rt_shadow_sky_rays", "5"}});
    for (const char* key : {"rt_shadow_strength", "rt_shadow_match_bake", "rt_shadow_covered", "rt_shadow_sky_rays"}) {
        expect(!old_keys.at(key).in_effect && old_keys.at(key).reason == t::kOneShadowModel,
               std::string(key) + ": retired - one shadow model");
    }
    check_light_file_tier();
    check_network_limit();
}

// The machines: what a typical ini resolves to on each.
void check_machines()
{
    const Ini ini = {{"ray_tracing", "1"}, {"rt_shadows", "1"},     {"rt_shadow_rays", "4"},     {"rt_ao", "1"},
                     {"upscaler", "dlss"}, {"frame_generation", "4x"}, {"ray_reconstruction", "1"}, {"rt_pbr", "1"},
                     {"msaa", "4"},        {"grass", "1"}};
    // RTX 50: everything as asked; DLSS-G makes 4x, Reflex on with it
    const config::Resolution r50 = resolve(rtx50(), ini);
    expect(r50.on("rt_shadows") && r50.on("rt_pbr"), "RTX 50: the effects on");
    expect(r50.value("frame_generation") == "4x" && r50.value("upscaler") == "dlss", "RTX 50: 4x frame generation over DLSS");
    expect(r50.on("ray_reconstruction"), "RTX 50: Ray Reconstruction in effect");
    expect(r50.value("reflex") == "on" && r50.at("reflex").forced && r50.at("reflex").reason == t::kOnForFrameGeneration,
           "RTX 50: Reflex on - DLSS frame generation needs it");
    // (round SKATERLIGHT: ray tracing's reason first - a ray-traced view is single-sampled whether it upscales or not)
    expect(!r50.at("msaa").in_effect && r50.value("msaa") == "0" && r50.at("msaa").reason == t::kMsaaUnderRayTracing,
           "RTX 50: msaa off under ray tracing");
    const config::Resolution up_only = resolve(rtx50(), {{"upscaler", "dlss"}, {"msaa", "4"}});
    expect(!up_only.at("msaa").in_effect && up_only.at("msaa").reason == t::kOffWhileUpscaling,
           "RTX 50 without ray tracing: msaa off while upscaling");
    expect(!r50.on("rt_ao_denoise") || !r50.on("rt_ao"), "RTX 50: no AO denoiser while Ray Reconstruction cleans it up");
    expect(!r50.on("rt_ao_denoise") && r50.at("rt_ao_denoise").reason == t::kRayReconstructionDenoises,
           "RTX 50: the occlusion's denoiser left to Ray Reconstruction");
    expect(r50.on("grass"), "RTX 50: grass");
    // RTX 40: DLSS-G at 2x - 3x and 4x need an RTX 50
    const config::Resolution r40 = resolve(rtx40(), ini);
    expect(r40.value("frame_generation") == "2x" && r40.at("frame_generation").reason == t::kMultiNeedsRtx50,
           "RTX 40: 4x asked, 2x made");
    expect(!core::at(r40.at("frame_generation").blocked, 3).empty() && core::at(r40.at("frame_generation").blocked, 1).empty(),
           "RTX 40: 4x not offered, 2x offered");
    expect(r40.value("reflex") == "on", "RTX 40: Reflex on with DLSS-G");
    expect(r40.on("ray_reconstruction"), "RTX 40: Ray Reconstruction");
    // AMD: FSR for both; no Reflex, no Ray Reconstruction
    const config::Resolution ramd = resolve(amd(), ini);
    expect(ramd.value("upscaler") == "fsr" && ramd.at("upscaler").reason == t::kDlssNeedsRtx, "AMD: DLSS asked, FSR used");
    expect(ramd.value("frame_generation") == "2x", "AMD: FSR frame generation, 2x");
    expect(!ramd.on("reflex") && !ramd.at("reflex").forced, "AMD: no Reflex");
    expect(!ramd.on("ray_reconstruction") && ramd.at("ray_reconstruction").reason == t::kNeedsDlss,
           "AMD: no Ray Reconstruction - it needs DLSS");
    expect(ramd.on("rt_shadows"), "AMD: ray tracing works");
    expect(ramd.on("rt_ao_denoise"), "AMD: the occlusion's own denoiser");
    // no ray tracing GPU: every ray-traced effect out, with the root reason
    const config::Resolution nort = resolve(no_rt_gpu(), ini);
    expect(!nort.on("ray_tracing") && nort.at("ray_tracing").reason == t::kNeedsRayGpu, "no RT GPU: ray tracing out");
    for (const char* key : {"rt_shadows", "rt_ao"}) {
        expect(!nort.at(key).in_effect && nort.at(key).reason == t::kNeedsRayGpu,
               std::string("no RT GPU: ") + key + " out - " + nort.at(key).reason);
    }
    expect(nort.on("rt_pbr") && nort.on("grass"), "no RT GPU: per-pixel lighting and grass still on");
    // the 32-bit game: no ray tracing, no upscaler or frame generation
    const config::Resolution r86 = resolve(x86_build(), ini);
    expect(!r86.on("ray_tracing") && r86.at("ray_tracing").reason == t::kNeeds64Bit, "x86: ray tracing out - 64-bit");
    expect(!r86.on("rt_shadows") && r86.at("rt_shadows").reason == t::kNeeds64Bit, "x86: shadows out, at the root");
    expect(r86.value("upscaler") == "off" && r86.value("frame_generation") == "off", "x86: no upscaler or frame generation");
    expect(r86.on("msaa"), "x86: msaa in effect (no upscaler)");
    // no Vulkan: Direct3D 9, its reason; the Vulkan effects out; the time of day and smooth curves still in effect
    const config::Resolution nvk = resolve(no_vulkan(), with(with(ini, "tod", "dusk"), "rt_tessellation", "1"));
    expect(nvk.value("renderer") == "d3d9" && nvk.at("renderer").reason == t::kNoVulkanGpu, "no Vulkan: Direct3D 9");
    expect(!nvk.on("rt_shadows") && nvk.at("rt_shadows").reason == t::kNoVulkanGpu, "no Vulkan: shadows out at the root");
    expect(!nvk.on("grass") && nvk.at("grass").reason == t::kNoVulkanGpu, "no Vulkan: grass out, at the root");
    expect(nvk.value("tod") == "dusk" && nvk.on("rt_tessellation"), "no Vulkan: the time of day and smooth curves");
    // renderer=d3d9 asked on a Vulkan machine
    const config::Resolution d3d = resolve(rtx50(), with(ini, "renderer", "d3d9"));
    expect(!d3d.on("rt_shadows") && d3d.at("rt_shadows").reason == t::kNeedsVulkan, "renderer=d3d9: Vulkan's effects out");
    expect(d3d.value("upscaler") == "off" && d3d.on("msaa"), "renderer=d3d9: no upscaler, msaa back");
    // rtx_series
    expect(config::rtx_series("NVIDIA GeForce RTX 5070 Ti") == 50 && config::rtx_series("NVIDIA GeForce RTX 4090") == 40 &&
               config::rtx_series("NVIDIA GeForce RTX 2060 SUPER") == 20 && config::rtx_series("NVIDIA GeForce GTX 1080") == 0 &&
               config::rtx_series("NVIDIA RTX A4000") == 30,
           "RTX series from the device's name");
}

// The choices' needs, the forces and the conflicts, one by one.
void check_forces_and_conflicts()
{
    // frame generation turns the upscaler on, at its quality step, when none is asked for
    const config::Resolution fg = resolve(rtx50(), {{"frame_generation", "2x"}});
    expect(fg.value("upscaler") == "auto" && fg.at("upscaler").forced && fg.at("upscaler").reason == t::kOnForFrameGeneration,
           "frame generation: the upscaler on");
    expect(fg.value("upscale_quality") == "quality" && !fg.at("upscale_quality").forced, "frame generation: never DLAA by itself");
    // DLAA: its own switch - the only thing that gives it, whatever upscale_quality asks for
    const config::Resolution dlaa = resolve(rtx50(), {{"upscaler", "dlss"}, {"dlaa", "1"}, {"upscale_quality", "balanced"}});
    expect(dlaa.value("upscale_quality") == "dlaa" && dlaa.at("upscale_quality").forced &&
               dlaa.at("upscale_quality").reason == t::kDlaaIsOn,
           "dlaa=1: full size");
    const config::Resolution asked = resolve(rtx50(), {{"upscaler", "dlss"}, {"upscale_quality", "dlaa"}});
    expect(asked.value("upscale_quality") == "quality" && asked.at("upscale_quality").reason == t::kNeedsDlaaSwitch,
           "upscale_quality=dlaa without the switch: Quality, said so");
    const config::Resolution no_upscaler = resolve(rtx50(), {{"upscaler", "off"}, {"dlaa", "1"}});
    expect(no_upscaler.value("upscaler") == "off" && !no_upscaler.at("dlaa").in_effect, "dlaa without an upscaler: out of effect");
    const config::Resolution fg_dlss = resolve(rtx50(), {{"frame_generation", "2x"}, {"upscaler", "dlss"}, {"upscale_quality", "balanced"}});
    expect(!fg_dlss.at("upscaler").forced && fg_dlss.value("upscale_quality") == "balanced",
           "frame generation with an upscaler asked for: as asked");
    // (round SKATERLIGHT) multisampling under ray tracing: a ray-traced view is lit per pixel on single-sampled targets -
    // msaa (and the original's AntiAliasing) out, the upscaler on in its place; without ray tracing as asked
    const config::Resolution rt_msaa = resolve(rtx50(), {{"ray_tracing", "1"}, {"msaa", "2"}});
    expect(!rt_msaa.at("msaa").in_effect && rt_msaa.at("msaa").reason == t::kMsaaUnderRayTracing,
           "ray tracing: msaa out of effect");
    expect(rt_msaa.value("upscaler") == "auto" && rt_msaa.at("upscaler").forced &&
               rt_msaa.at("upscaler").reason == t::kOnForRayTracedAa && rt_msaa.value("upscale_quality") == "quality",
           "ray tracing with msaa asked: the upscaler at Quality");
    const config::Resolution rt_aa = resolve(rtx50(), {{"ray_tracing", "1"}, {"AntiAliasing", "1"}});
    expect(!rt_aa.on("AntiAliasing") && rt_aa.value("upscaler") == "auto" && rt_aa.value("upscale_quality") == "quality",
           "ray tracing with AntiAliasing asked: the upscaler at Quality");
    const config::Resolution rt_no_aa = resolve(rtx50(), {{"ray_tracing", "1"}});
    expect(rt_no_aa.value("upscaler") == "off" && !rt_no_aa.at("upscaler").forced,
           "ray tracing without anti-aliasing asked: no upscaler forced");
    const config::Resolution rt_up = resolve(rtx50(), {{"ray_tracing", "1"}, {"msaa", "2"}, {"upscaler", "dlss"},
                                                       {"upscale_quality", "balanced"}});
    expect(!rt_up.at("upscaler").forced && rt_up.value("upscale_quality") == "balanced",
           "ray tracing, msaa and an upscaler asked: the upscaler as asked");
    const config::Resolution raster_msaa = resolve(rtx50(), {{"msaa", "2"}});
    expect(raster_msaa.on("msaa") && raster_msaa.value("upscaler") == "off", "no ray tracing: msaa as asked");
    const config::Resolution nort_msaa = resolve(no_rt_gpu(), {{"ray_tracing", "1"}, {"msaa", "2"}});
    expect(nort_msaa.on("msaa") && nort_msaa.value("upscaler") == "off", "no ray-tracing GPU: msaa as asked");
    // the provider: DLSS-G on an RTX 40 / 50, else FSR; told FSR, no Reflex forced
    const config::Resolution fsr_frames = resolve(rtx50(), {{"frame_generation", "4x"}, {"frame_generation_provider", "fsr"}});
    expect(fsr_frames.value("frame_generation") == "2x" && fsr_frames.value("reflex") == "off",
           "FSR's frame generation: 2x, Reflex as asked");
    const config::Resolution dlssg_amd = resolve(amd(), {{"frame_generation", "2x"}, {"frame_generation_provider", "dlss"}});
    expect(dlssg_amd.value("frame_generation_provider") == "fsr" && dlssg_amd.at("frame_generation_provider").reason == t::kDlssgNeedsRtx40,
           "DLSS-G asked on AMD: FSR's");
    const config::Resolution no_fg = resolve(rtx50(), {{"frame_generation_provider", "dlss"}});
    expect(!no_fg.at("frame_generation_provider").in_effect, "a provider without frame generation: out of effect");
    const config::Resolution tod = resolve(rtx50(), {{"ray_tracing", "1"}, {"tod", "night"}});
    // (round S) the moon's phase: in effect with the clock
    expect(tod.at("tod_moon").in_effect && tod.value("tod_moon") == "full", "tod_moon: full by default, with the clock");
    expect(!resolve(rtx50(), {}).at("tod_moon").in_effect, "tod_moon: out of effect without the clock");
    const config::Resolution cycle = resolve(rtx50(), {{"ray_tracing", "1"}, {"tod_cycle", "on"}});
    expect(cycle.at("tod_cycle_minutes").in_effect, "the day cycle: its length in effect");
    const config::Resolution tod_nort = resolve(no_rt_gpu(), {{"ray_tracing", "1"}, {"tod", "night"}});
    expect(!tod_nort.at("tod_cycle_minutes").in_effect, "no day cycle: its length out of effect");
    // (round S) rt_sun_source and rt_shadow_softness retired: the clock's sun is the sun; the shadows' cone the light's own
    const config::Resolution retired = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_sun_source", "game"},
                                                         {"rt_shadow_softness", "2"}, {"tod", "dusk"}});
    expect(!retired.at("rt_sun_source").in_effect && !retired.at("rt_shadow_softness").in_effect &&
               retired.at("tod").conflicts.empty(),
           "rt_sun_source / rt_shadow_softness retired: the clock's sun, the light's own size");
    // THUGPRO's lobbies speak its messages
    const config::Resolution thugpro = resolve(rtx50(), {{"Miscellaneous/OnlineGameName", "thugpro"}});
    expect(thugpro.on("thugpro_peer") && thugpro.at("thugpro_peer").forced, "THUGPRO lobbies: its chat on");
    // conflicts: frame generation under V-sync; more frames than the display shows
    const config::Resolution vsync = resolve(rtx50(), {{"frame_generation", "2x"}});
    expect(!vsync.at("present_mode").conflicts.empty() && vsync.at("present_mode").conflicts.front() == t::kVsyncHoldsFrames,
           "frame generation with V-sync: a conflict");
    const config::Resolution mailbox = resolve(rtx50(), {{"frame_generation", "2x"}, {"present_mode", "mailbox"}});
    expect(mailbox.active.empty(), "frame generation, 60 x 2 under 144 Hz, mailbox: no conflict");
    const config::Resolution fast = resolve(rtx50(), {{"frame_generation", "4x"}, {"present_mode", "immediate"}, {"max_fps", "120"}});
    expect(!fast.at("max_fps").conflicts.empty() && fast.at("max_fps").conflicts.front() == t::kPastRefresh,
           "120 x 4 on a 144 Hz display: a conflict");
    config::Capabilities fast_display = rtx50();
    fast_display.refresh_hz = 480;
    expect(resolve(fast_display, {{"frame_generation", "4x"}, {"present_mode", "immediate"}, {"max_fps", "120"}}).active.empty(),
           "120 x 4 on a 480 Hz display: none");
    // the haze, its air and the sky model; smooth curves' strength; the grade under an art style with its own
    // (changed by the physical air) the weather: clear by default; the ini's old numbers and "cinematic" as its steps;
    // the sky's aerosol too - in effect with the real sky or the sky model alone
    const config::Resolution air = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}});
    expect(air.value("rt_fog_air") == "clear" && air.at("rt_fog_air").in_effect, "the weather: clear");
    const config::Resolution air_two =
        resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_fog_air", "2"}});
    expect(air_two.value("rt_fog_air") == "misty", "rt_fog_air=2: misty");
    expect(resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_fog_air", "cinematic"}}).value("rt_fog_air") ==
               "hazy",
           "an older ini's cinematic air: hazy");
    expect(resolve(rtx50(), {{"rt_sky", "1"}, {"rt_fog_air", "hazy"}}).at("rt_fog_air").in_effect,
           "the weather with the real sky alone: in effect");
    expect(!resolve(rtx50(), {{"rt_fog_air", "hazy"}}).at("rt_fog_air").in_effect,
           "the weather without the fog or a sky: out");
    // (round DOF) the depth of field's strength is the lens's f-number: f/1.4 by default; an older ini's Low and Medium
    // read as the same steps
    expect(resolve(rtx50(), {{"rt_dof", "1"}}).value("rt_dof_strength") == "1.4", "the depth of field: f/1.4 by default");
    expect(resolve(rtx50(), {{"rt_dof", "1"}, {"rt_dof_strength", "0.2"}}).value("rt_dof_strength") == "2.8" &&
               resolve(rtx50(), {{"rt_dof", "1"}, {"rt_dof_strength", "0.4"}}).value("rt_dof_strength") == "1.4",
           "an older ini's depth of field strengths 0.2 / 0.4 (Low / Medium): f/2.8, f/1.4");
    // (added by the god rays) on by default with the fog; on or off (an older ini's strong: on)
    expect(air.value("rt_fog_god_rays") == "1" && air.at("rt_fog_god_rays").in_effect, "the god rays: on by default");
    expect(resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_fog_god_rays", "2"}})
                   .value("rt_fog_god_rays") == "1",
           "rt_fog_god_rays=2 (an older ini's strong): on");
    // (retired by the physical air: the knobs that tuned the light toward a look)
    for (const char* retired : {"rt_fog_strength", "rt_fog_anisotropy", "rt_fog_haze_density", "rt_fog_haze_height",
                                "rt_sun_size", "rt_sun_colour", "rt_bloom_strength"}) {
        expect(!resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_bloom", "1"}, {"rt_sun", "1"},
                                  {retired, "2"}})
                    .at(retired)
                    .in_effect,
               std::string(retired) + " is retired (physical)");
    }
    expect(!resolve(rtx50(), {{"ray_tracing", "1"}}).at("rt_fog_god_rays").in_effect,
           "the god rays need rt_fog");
    // (added by the low sun's glare; round S: the eye - on / off) the auto exposure on by default - (round F) on Vulkan
    // whatever rt_hdr says
    const config::Resolution metered = resolve(rtx50(), {});
    expect(metered.value("rt_exposure_adapt") == "1" && metered.at("rt_exposure_adapt").in_effect,
           "rt_exposure_adapt: on by default on Vulkan (the eye's adaptation)");
    // (round EX) the camera as shipping engines model it: local exposure on, ACES the default tone curve; local
    // exposure off by its switch
    expect(metered.value("rt_local_exposure") == "1" && metered.at("rt_local_exposure").in_effect,
           "rt_local_exposure: on by default on Vulkan");
    expect(metered.value("rt_tonemap") == "2" && metered.at("rt_tonemap").in_effect,
           "rt_tonemap: 2 (ACES) by default on Vulkan");
    expect(resolve(rtx50(), {{"rt_local_exposure", "0"}}).value("rt_local_exposure") == "0",
           "rt_local_exposure=0: off");
    // (round U0b LIGHT COLOUR) the camera's auto white balance on by default on Vulkan; 0: the fixed daylight white
    expect(metered.value("rt_white_balance") == "1" && metered.at("rt_white_balance").in_effect,
           "rt_white_balance: on (auto) by default on Vulkan");
    expect(resolve(rtx50(), {{"rt_white_balance", "0"}}).value("rt_white_balance") == "0",
           "rt_white_balance=0: the fixed daylight white");
    // (round F - a linear, scene-referred frame) rt_hdr is retired: the frame is linear light whatever it says, so no
    // other setting's effective value moves with it - the scene the renderer is given is the same
    {
        const config::Resolution hdr_off = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_hdr", "0"}});
        const config::Resolution hdr_on = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}, {"rt_hdr", "1"}});
        expect(!hdr_on.at("rt_hdr").in_effect, "rt_hdr retired (round F: the frame is always linear light)");
        std::size_t differ = 0;
        for (std::size_t i = 0; i < hdr_on.items.size() && i < hdr_off.items.size(); ++i) {
            const config::Resolved& on = core::at(hdr_on.items, i);
            const config::Resolved& off = core::at(hdr_off.items, i);
            differ += (on.value != off.value || on.in_effect != off.in_effect) && on.asked == off.asked ? 1U : 0U;
        }
        expect(differ == 0 && hdr_on.items.size() == hdr_off.items.size(),
               "rt_hdr 0 / 1: every other setting's effective value the same (" + std::to_string(differ) + " differ)");
    }
    const config::Resolution haze = resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_fog", "1"}});
    expect(haze.on("rt_fog_haze"), "the haze with volumetric fog: on");
    expect(!resolve(rtx50(), {{"ray_tracing", "1"}, {"rt_sky_model", "1"}}).at("rt_fog_haze").in_effect,
           "the haze without volumetric fog: out of effect (the fog pass draws it)");
    const config::Resolution tess = resolve(rtx50(), {{"rt_tessellation", "1"}});
    expect(!tess.at("rt_tess_smooth_strength").in_effect, "smooth curves without smooth shapes: its strength out");
    const config::Resolution noir = resolve(rtx50(), {{"rt_style", "noir"}, {"rt_grade", "warm"}, {"rt_grade_vignette", "0.65"}});
    expect(!noir.at("rt_grade_vignette").in_effect && noir.at("rt_grade_vignette").reason == t::kStyleOwnVignette,
           "noir: the grade's vignette out - the style's own");
    expect(noir.at("rt_style_vignette").in_effect && noir.at("rt_style_noir_contrast").in_effect, "noir: its own knobs in");
    // ray reconstruction: DLSS upscaling alone (auto on an RTX is DLSS)
    expect(resolve(rtx50(), {{"ray_tracing", "1"}, {"upscaler", "auto"}, {"ray_reconstruction", "1"}}).on("ray_reconstruction"),
           "auto on an RTX: DLSS, Ray Reconstruction");
    expect(!resolve(rtx50(), {{"ray_tracing", "1"}, {"upscaler", "fsr"}, {"ray_reconstruction", "1"}}).on("ray_reconstruction"),
           "FSR: no Ray Reconstruction");
    const config::Resolution fsr = resolve(amd(), {{"upscaler", "auto"}, {"upscale_sharpness", "0.5"}});
    expect(fsr.at("upscale_sharpness").in_effect, "auto on AMD is FSR: its sharpening in effect");
    expect(!resolve(rtx50(), {{"upscaler", "auto"}, {"upscale_sharpness", "0.5"}}).at("upscale_sharpness").in_effect,
           "auto on an RTX is DLSS: no FSR sharpening");
    // rt_displacement: height maps or the test pattern
    expect(resolve(rtx50(), {{"rt_tessellation", "1"}, {"rt_displacement", "2"}}).value("rt_displacement") == "0",
           "displacement without height maps: 0");
    expect(resolve(rtx50(), {{"rt_tessellation", "1"}, {"rt_displacement", "2"}, {"rt_tess_test_heights", "1"}}).on("rt_displacement"),
           "displacement with the test pattern");
    // (added by building relief) on by default with Vulkan and the facade files; off without either; its strength
    // needs it
    expect(resolve(rtx50(), {}).on("building_relief"), "building relief: on by default with Vulkan and the files");
    config::Capabilities no_files = rtx50();
    no_files.relief_maps = false;
    expect(!resolve(no_files, {}).on("building_relief"), "building relief: off without the facade files");
    expect(!resolve(no_vulkan(), {}).on("building_relief"), "building relief: off without Vulkan");
    expect(!resolve(rtx50(), {{"building_relief", "0"}}).at("building_relief_strength").in_effect,
           "building relief off: its strength out");

    // retired: rt_cel
    expect(!resolve(rtx50(), {{"rt_cel", "1"}}).at("rt_cel").in_effect, "rt_cel is retired");
    // the screen's rows: greyed with the reason, the value in use shown
    const std::vector<options::RowState> rows = options::row_states(fg);
    const int upscaler = options::get_find("Graphics", "upscaler");
    expect(upscaler >= 0 && core::at(rows, upscaler).forced &&
               core::at(core::at(options::get_specs(), upscaler).choices, core::at(rows, upscaler).shown).value == std::string("auto"),
           "the Options screen: the forced upscaler shows Auto");
    const std::vector<options::RowState> nort_rows = options::row_states(resolve(no_rt_gpu(), {{"ray_tracing", "1"}, {"rt_shadows", "1"}}));
    const int shadows = options::get_find("Graphics", "rt_shadows");
    expect(shadows >= 0 && !core::at(nort_rows, shadows).in_effect && core::at(nort_rows, shadows).reason == t::kNeedsRayGpu,
           "the Options screen: Shadows greyed - needs a ray tracing GPU");
}

// --resolve <ini> [machine] [surface-maps] [refresh Hz]: an ini file resolved on one of the machines
// above (rtx50, rtx40, amd, no-rt, x86, no-vulkan): every setting the ini sets that is out of effect, set by another or
// not what was asked, with the reason, and the conflicts - a read-only look at what a player's ini does on a machine.
int resolve_file(const std::span<char*>& args)
{
    std::ifstream file(core::at(args, 2), std::ios::binary);
    if (!file.good()) {
        std::printf("can't read %s\n", core::at(args, 2));
        return EXIT_FAILURE;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    enum Arg : uint8_t { kFile = 2, kMachine, kSurfaceMaps, kRefresh };
    const std::string machine = args.size() > kMachine ? core::at(args, kMachine) : "rtx50";
    const std::map<std::string, config::Capabilities (*)()> machines = {{"rtx50", &rtx50}, {"rtx40", &rtx40}, {"amd", &amd},
                                                                        {"no-rt", &no_rt_gpu}, {"x86", &x86_build},
                                                                        {"no-vulkan", &no_vulkan}};
    const auto made = machines.find(machine);
    config::Capabilities caps = made != machines.end() ? made->second() : rtx50();
    if (args.size() > kSurfaceMaps) {
        caps.surface_maps = std::string(core::at(args, kSurfaceMaps)) == "1";
    }
    if (args.size() > kRefresh) {
        caps.refresh_hz = std::atoi(core::at(args, kRefresh));
    }
    const config::Resolution resolution = config::resolve({.ini = config::ini_values(text), .caps = caps, .level = {}});
    std::printf("%s on %s (%s, surface maps %s, %d Hz)\n", core::at(args, 2), caps.gpu.empty() ? "no Vulkan GPU" : caps.gpu.c_str(),
                caps.x64 ? "64-bit" : "32-bit", caps.surface_maps ? "yes" : "no", caps.refresh_hz);
    const std::vector<config::Setting>& all = config::settings();
    for (const char* heading : {"dead (set, not in effect)", "set by another setting / not as asked", "in conflict"}) {
        std::printf("\n%s:\n", heading);
        for (size_t i = 0; i < all.size(); ++i) {
            const config::Setting& setting = core::at(all, i);
            const config::Resolved& item = core::at(resolution.items, i);
            const bool dead = item.set && !item.in_effect;
            const bool moved = item.in_effect && item.changed;
            const bool fight = !item.conflicts.empty();
            const std::string which = heading;
            if ((which.starts_with("dead") && dead) || (which.starts_with("set by") && moved)) {
                std::printf("  %s=%s -> %s (%s)\n", name_of(setting).c_str(), item.asked.c_str(),
                            item.in_effect ? item.value.c_str() : "off", item.reason.c_str());
            } else if (which.starts_with("in conflict") && fight) {
                std::printf("  %s=%s: %s\n", name_of(setting).c_str(), item.value.c_str(), item.conflicts.front().c_str());
            }
        }
    }
    return EXIT_SUCCESS;
}

// --- (round SETTINGS1) the recommended settings ---

namespace recommend = config::recommend;

struct FakeMachine {
    const char* what;
    recommend::Machine machine;
    recommend::GpuClass gpu_class;
    std::vector<std::pair<const char*, const char*>> expected; // row id -> value (null: no such row)
};

recommend::Machine fake(config::Capabilities caps, const char* gpu, uint64_t memory_mb, int width, int height, int hz)
{
    recommend::Machine machine;
    caps.gpu = gpu;
    caps.rtx = caps.vendor == config::kVendorNvidia ? config::rtx_series(gpu) : 0;
    caps.refresh_hz = hz;
    machine.caps = caps;
    machine.memory_mb = memory_mb;
    machine.display = {.width = width, .height = height, .refresh_hz = hz};
    machine.modes = {{.width = width, .height = height, .refresh_hz = hz}, {.width = 1280, .height = 720, .refresh_hz = 60}};
    return machine;
}

const recommend::Row* row_of(const recommend::Recommendation& made, const char* id)
{
    const auto found = std::ranges::find(made.rows, std::string(id), &recommend::Row::id);
    return found == made.rows.end() ? nullptr : &*found;
}

void check_recommend_tables()
{
    using recommend::GpuClass;
    const std::vector<GpuClass> classes = {GpuClass::kEntry, GpuClass::kLow, GpuClass::kMid, GpuClass::kHigh, GpuClass::kTop};
    const config::Setting& preset = config::settings().at(static_cast<size_t>(config::find("graphics_preset")));
    const config::Setting& quality = config::settings().at(static_cast<size_t>(config::find("upscale_quality")));
    const config::Setting& upscaler = config::settings().at(static_cast<size_t>(config::find("upscaler")));
    const config::Setting& denoiser = config::settings().at(static_cast<size_t>(config::find("denoiser")));
    for (const GpuClass gpu_class : classes) {
        for (const recommend::Output& output : recommend::outputs()) {
            const auto count = std::ranges::count_if(recommend::plans(), [&](const recommend::Plan& plan) {
                return plan.gpu_class == gpu_class && std::string(plan.output) == output.id;
            });
            expect(count == 1, std::string("recommend: one plan for ") + recommend::class_id(gpu_class) + " at " + output.id);
        }
    }
    for (const recommend::Plan& plan : recommend::plans()) {
        const std::string what = std::string("recommend: the plan ") + recommend::class_id(plan.gpu_class) + " " + plan.output;
        expect(config::match_choice(preset, plan.preset) > 0, what + ": its preset is a preset");
        expect(plan.quality == nullptr || config::match_choice(quality, plan.quality) >= 0, what + ": its quality is a choice");
        expect((plan.quality == nullptr) == (plan.gpu_class == GpuClass::kEntry), what + ": upscaled unless entry");
    }
    for (const recommend::UpscalerPlan& plan : recommend::upscaler_plans()) {
        expect(config::match_choice(upscaler, plan.upscaler) >= 0 && config::match_choice(denoiser, plan.denoiser) >= 0,
               std::string("recommend: the upscaler plan ") + plan.upscaler + ": its values are choices");
    }
    // every family placed in its own class (a discrete ray tracing GPU with 16 GB, its name as the driver writes it)
    for (const recommend::GpuFamily& family : recommend::gpu_families()) {
        std::string name = family.name;
        expect(std::ranges::none_of(name, [](char ch) { return std::isupper(static_cast<unsigned char>(ch)) != 0; }),
               std::string("recommend: ") + family.name + " is lower-case");
        std::ranges::transform(name, name.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        config::Capabilities caps = rtx50();
        caps.vendor = family.vendor;
        constexpr uint64_t k16Gb = 16384;
        const recommend::Machine machine = fake(caps, ("Vendor " + name).c_str(), k16Gb, 2560, 1440, 144);
        expect(recommend::classify(machine).first == family.gpu_class,
               std::string("recommend: ") + family.name + " -> " + recommend::class_id(family.gpu_class) + " (got " +
                   recommend::class_id(recommend::classify(machine).first) + ")");
    }
}

// --- the graphics levels (settings_levels.h) and the Graphics tab's guided setup ---

namespace levels = config::levels;

config::IniValues with(config::IniValues ini, const levels::Writes& made)
{
    for (const auto& [key, value] : made) {
        ini[config::ini_slot("Graphics", key.c_str())] = value;
    }
    return ini;
}

bool writes_key(const levels::Writes& made, const char* key, const char* value)
{
    return std::ranges::any_of(made, [&](const auto& each) { return each.first == key && (value == nullptr || each.second == value); });
}

// A level's own look (settings_look.h): the panel's table, what a level can have, and where it goes over the ini's values.
void check_level_looks()
{
    namespace look = config::look;
    expect(look::check_table().empty(), "the look panel's table: " + look::check_table());
    std::string dropped;
    const look::Look kept = look::checked({{"rt_saturation", "1.3"}, {"rt_exposure", "bright"}, {"RT_CONTRAST", "1.1"},
                                           {"ray_tracing", "0"}, {"rt_grade", "Warm"}, {"nonsense", "1"}, {"tod", "18:30"}},
                                          &dropped);
    const look::Look wanted = {{"tod", "18:30"}, {"rt_contrast", "1.1"}, {"rt_saturation", "1.3"}, {"rt_grade", "warm"}};
    expect(kept == wanted, "a level's look: what a level can have, in the table's order and the model's spelling");
    for (const char* gone : {"rt_exposure", "ray_tracing", "nonsense"}) {
        expect(dropped.find(gone) != std::string::npos, std::string("a level's look: told that ") + gone + " is left out");
    }
    const auto value = [](const config::IniValues& ini, const char* key) {
        const auto found = ini.find(config::ini_slot("Graphics", key));
        return found == ini.end() ? std::string() : found->second;
    };
    config::IniValues enhanced = with({}, levels::choose_enhanced({}, levels::kLow));
    enhanced[config::ini_slot("Graphics", "rt_contrast")] = "0.9";
    const config::IniValues over = look::with_level_look(enhanced, look::slots(kept));
    expect(value(over, "rt_contrast") == "1.1" && value(over, "tod") == "18:30", "a level's look goes over the player's values");
    config::IniValues off = enhanced;
    off[config::ini_slot("Graphics", "level_looks")] = "0";
    expect(value(look::with_level_look(off, look::slots(kept)), "rt_contrast") == "0.9", "level_looks=0: the player's values");
    const config::IniValues classic = with(enhanced, levels::choose_classic(enhanced));
    expect(look::with_level_look(classic, look::slots(kept)) == classic, "Classic: no level's look");
}

void check_levels()
{
    const std::vector<levels::Group>& groups = levels::groups();
    expect(levels::check_tables().empty(), "the level tables: " + levels::check_tables());
    check_level_looks();
    // (every level of every group: the values it writes are read back as that level - from no ini at all, from the
    // keys alone, and with the group's key left out - and a changed knob reads Custom)
    for (const levels::Group& group : groups) {
        if (group.level_key == nullptr) {
            continue;
        }
        for (int level = 0; level < levels::kLevelCount; ++level) {
            const std::string what = std::string(group.id) + " at " + levels::level_id(level);
            const config::IniValues made = with({}, levels::choose_level({}, group, level));
            expect(levels::level_of(group, made) == level, what + " is read back from the ini it writes");
            config::IniValues unkeyed = made;
            unkeyed.erase(config::ini_slot("Graphics", group.level_key));
            const int found = levels::level_of(group, unkeyed);
            expect(found >= 0 && found <= level && levels::matches(group, levels::lookup_of(unkeyed), level),
                   what + " is found from the values alone (the lowest level that shares them)");
            // (one knob changed: Custom, in the ini as written by the screen)
            for (const levels::Row& row : group.rows) {
                const char* value = core::at(row.at, static_cast<size_t>(level));
                if (value == nullptr) {
                    continue;
                }
                const config::Setting& setting = core::at(config::settings(), config::find("Graphics", row.key));
                const char* other = nullptr;
                for (const config::Choice& choice : setting.choices) {
                    if (choice.label != nullptr && !levels::same(choice.value, value)) {
                        other = choice.value;
                        break;
                    }
                }
                if (other == nullptr) {
                    continue;
                }
                const levels::Writes changed = levels::change_setting(made, row.key, other);
                const config::IniValues after = with(made, changed);
                const bool custom_or_other = levels::level_of(group, after) != level;
                expect(custom_or_other, what + ": changing " + row.key + " leaves the level");
                if (levels::level_of(group, after) == levels::kCustom) {
                    expect(writes_key(changed, group.level_key, "custom"), what + ": changing " + row.key + " writes Custom");
                }
            }
        }
        // (Off is the original's look: it is the only level whose values every setting of the group has by default
        // nowhere - Off differs from every other level)
        for (int level = 1; level < levels::kLevelCount; ++level) {
            expect(!levels::matches(group, levels::lookup_of({}), level) || !levels::matches(group, levels::lookup_of({}), levels::kOff),
                   std::string(group.id) + ": the defaults aren't both Off and another level");
        }
    }
    // (an ini of individual values, no group keys: levels worked out - the old Ultra preset gives Lighting Ultra, and
    // one value off a level is Custom)
    config::IniValues old;
    for (const options::PresetValue& set : options::preset_values(3)) {
        old[config::ini_slot("Graphics", set.key)] = set.value;
    }
    const levels::Group& lighting = groups.front();
    expect(levels::level_of(lighting, old) == levels::kUltra, "an old ini with the Ultra preset's values: Lighting Ultra");
    old[config::ini_slot("Graphics", "rt_ao_rays")] = "3";
    expect(levels::level_of(lighting, old) == levels::kCustom, "an old ini with a value off every level: Custom");
    // (the look: Classic is every group Off; choosing it turns every effect off; choosing Enhanced a level sets every group)
    const config::IniValues classic = with({}, levels::choose_classic({}));
    expect(levels::look_of(classic) == 0 && levels::is_classic(levels::lookup_of(classic)), "Classic is read back as Classic");
    for (const levels::Group& group : groups) {
        if (group.level_key != nullptr) {
            expect(levels::level_of(group, classic) == levels::kOff, std::string("Classic: ") + group.id + " is Off");
        }
    }
    const config::Resolution original = config::resolve({.ini = classic, .caps = rtx50(), .level = {}});
    for (const config::Setting& setting : config::settings()) {
        if (setting.retired == nullptr && std::string_view(setting.section) == "Graphics" && setting.kind == config::Kind::kSwitch &&
            setting.effect != config::Effect::kNone) {
            expect(!original.on(setting.key), std::string("Classic on an RTX 50: ") + setting.key + " is off");
        }
    }
    expect(!original.on("ray_tracing") && original.value("upscaler") == "off" && original.value("rt_style") == "off" &&
               original.value("tod") == "level" && original.value("rt_tonemap") == "0" && original.value("DisableBlur") == "0" &&
               original.value("draw_distance_scale") == "1" && original.value("anisotropy") == "0",
           "Classic: the original's lighting, colours, blur and draw distance");
    // (round CLASSICLOOK: the original's launcher at its best - its high-quality shadow, its anti-aliasing's 2 samples)
    expect(original.on("HQShadows") && original.value("msaa") == "2" && !original.on("rt_dof") && !original.on("rt_motion_blur") &&
               original.value("rt_exposure") == "0" && original.value("rt_saturation") == "1" && original.value("rt_contrast") == "1",
           "Classic: the original's best options, no camera effects, the colours as drawn");
    // (Classic whatever the player had: an ini with depth of field and a colour of its own goes back to the original's)
    const config::IniValues tuned = config::ini_values("[Graphics]\nrt_dof=1\nrt_saturation=1.2\nrt_exposure=0.5\n");
    const config::Resolution back = config::resolve({.ini = with(tuned, levels::choose_classic(tuned)), .caps = rtx50(), .level = {}});
    expect(!back.on("rt_dof") && back.value("rt_saturation") == "1" && back.value("rt_exposure") == "0",
           "Classic over a tuned ini: depth of field off, the colours the original's");
    for (int level = levels::kLow; level <= levels::kUltra; ++level) {
        const config::IniValues enhanced = with({}, levels::choose_enhanced({}, level));
        expect(levels::look_of(enhanced) == 1, std::string("Enhanced ") + levels::level_id(level) + " reads as Enhanced");
        for (const levels::Group& group : groups) {
            if (group.level_key != nullptr) {
                const int found = levels::level_of(group, enhanced);
                expect(found == level, std::string("Enhanced ") + levels::level_id(level) + ": " + group.id + " is at it");
            }
        }
        // (one group changed afterwards: the others stay, the group's own is the level asked)
        const levels::Writes one = levels::choose_level(enhanced, groups.at(1), levels::kLow);
        const config::IniValues then = with(enhanced, one);
        expect(levels::level_of(groups.at(1), then) == levels::kLow && levels::level_of(groups.front(), then) == level,
               "one group's level changed, the others kept");
    }
    // (Low runs on any machine the effects can; Ultra, on the RTX 50, has every ray tracing effect in effect)
    const config::Resolution ultra = config::resolve({.ini = with({}, levels::choose_enhanced({}, levels::kUltra)), .caps = rtx50(), .level = {}});
    for (const char* key : {"ray_tracing", "rt_shadows", "rt_ao", "rt_gi", "rt_reflections", "rt_fog", "rt_clouds", "rt_pbr", "rt_tessellation"}) {
        expect(ultra.on(key), std::string("Ultra on an RTX 50: ") + key + " in effect");
    }
    // (the screen's rows: a head's choices, Custom possible only while it is, the writes of a pick)
    const std::vector<options::Spec>& specs = options::get_specs();
    const int head = options::get_find("Graphics", "level_lighting");
    const int look = options::get_find("Graphics", "look");
    expect(head >= 0 && look >= 0, "the screen has the look and the level rows");
    if (head >= 0 && look >= 0) {
        expect(core::at(specs, head).choices.size() == 6 && options::level_choice(core::at(specs, head), {}) >= 0,
               "a head offers Off, Low, Medium, High, Ultra and Custom");
        const std::vector<std::pair<int, std::string>> picked = options::writes_for(head, levels::kHigh, {}, rtx50());
        expect(!picked.empty(), "picking High writes its settings");
        const config::IniValues mine = [&] {
            config::IniValues ini;
            for (const auto& [index, value] : picked) {
                ini[config::ini_slot(core::at(config::settings(), index).section, core::at(config::settings(), index).key)] = value;
            }
            return ini;
        }();
        expect(options::level_choice(core::at(specs, head), mine) == levels::kHigh, "the pick reads back as High");
        expect(options::writes_for(head, options::kCustomChoice, {}, rtx50()).empty(), "Custom writes nothing");
        const auto to_classic = options::writes_for(look, 0, mine, rtx50());
        expect(std::ranges::any_of(to_classic, [&](const auto& w) { return std::string(core::at(config::settings(), w.first).key) == "ray_tracing" && w.second == "0"; }),
               "Classic writes ray tracing off");
        expect(options::writes_for(look, 1, mine, rtx50()).empty(), "Enhanced while Enhanced writes nothing");
    }
    // (first launch: no graphics choice in the ini)
    expect(options::first_run({}) && !options::first_run(classic) && !options::first_run(config::ini_values("[Graphics]\nray_tracing=0\n")),
           "the guided setup is for an ini with no graphics choice");
    expect(options::first_run(config::ini_values("[Graphics]\nResolutionX=1280\n")), "a resolution alone isn't a graphics choice");
}

// (round LIVELOOK) A group at a named level is that level's values as the table has them now; only a group at Custom
// keeps its members' keys (settings_levels.h follow_levels) - the reader, the writer and the report agree.
void check_follow()
{
    const std::vector<levels::Group>& groups = levels::groups();
    const auto resolved = [](const config::IniValues& ini) {
        return config::resolve({.ini = levels::follow_levels(ini), .caps = rtx50(), .level = {}});
    };
    // (an ini written by an older build's Classic: its then-values - depth of field, no skater shadow, no anti-aliasing)
    const config::IniValues stale = config::ini_values(
        "[Graphics]\nray_tracing=0\nrt_dof=1\nrt_dof_strength=2.8\nHQShadows=0\nmsaa=0\nlevel_lighting=off\nlevel_shadows=off\n"
        "level_reflections=off\nlevel_sky=off\nlevel_surfaces=off\nlevel_scenery=off\nlevel_image=off\nlook=classic\n");
    const config::Resolution old_classic = resolved(stale);
    expect(!old_classic.on("rt_dof") && old_classic.on("HQShadows") && old_classic.value("msaa") == "2",
           "a stale Classic ini: Classic's current values (no depth of field, the skater's shadow, 2 samples)");
    expect(levels::look_of(stale) == 0, "a stale Classic ini reads as Classic");
    for (const levels::Group& group : groups) {
        if (group.level_key != nullptr) {
            expect(levels::level_of(group, stale) == levels::kOff, std::string("a stale Classic ini: ") + group.id + " is Off");
        }
    }
    expect(levels::set_by_level(stale, "rt_dof") == std::string(config::text::kGfxImage) + " is at off" &&
               levels::set_by_level(stale, "HQShadows") == std::string(config::text::kGfxShadows) + " is at off" &&
               levels::set_by_level(stale, "rt_dof_strength").empty() && levels::set_by_level(stale, "ray_tracing").empty(),
           "the report names what a level sets over the ini's key (and nothing the ini already has so)");
    // (the same keys with the group at Custom: kept)
    config::IniValues custom = stale;
    custom.erase(config::ini_slot("Graphics", "look"));
    custom[config::ini_slot("Graphics", "level_image")] = "custom";
    custom[config::ini_slot("Graphics", "level_shadows")] = "custom";
    const config::Resolution kept = resolved(custom);
    expect(kept.on("rt_dof") && !kept.on("HQShadows") && kept.value("msaa") == "0" &&
               levels::level_of(groups.at(static_cast<size_t>(levels::group_of("rt_dof"))), custom) == levels::kCustom &&
               levels::set_by_level(custom, "rt_dof").empty(),
           "a group at Custom keeps its members' keys");
    // (every group at every level: the table's values over whatever its members' keys say)
    for (const levels::Group& group : groups) {
        if (group.level_key == nullptr) {
            continue;
        }
        for (int level = 0; level < levels::kLevelCount; ++level) {
            config::IniValues ini = {{config::ini_slot("Graphics", group.level_key), levels::level_id(level)}};
            for (const levels::Row& row : group.rows) {
                const char* wanted = core::at(row.at, static_cast<size_t>(level));
                const config::Setting& setting = core::at(config::settings(), config::find("Graphics", row.key));
                for (const config::Choice& choice : setting.choices) {
                    if (wanted != nullptr && !levels::same(choice.value, wanted)) {
                        ini[config::ini_slot("Graphics", row.key)] = choice.value; // (a value off the level)
                        break;
                    }
                }
            }
            expect(levels::matches(group, levels::lookup_of(levels::follow_levels(ini)), level) &&
                       levels::level_of(group, ini) == level,
                   std::string(group.id) + " stored at " + levels::level_id(level) + ": its values, not the stale keys");
        }
    }
    // (the look stored as Classic: the groups without levels at their original values too)
    config::IniValues upscaled = stale;
    upscaled[config::ini_slot("Graphics", "upscaler")] = "dlss";
    upscaled[config::ini_slot("Graphics", "rt_style")] = "cel";
    expect(resolved(upscaled).value("upscaler") == "off" && resolved(upscaled).value("rt_style") == "off",
           "Classic stored: no upscaler, no art style whatever their keys say");
    // (the writer: a member changed under a named level turns the group Custom - stored so - and writes the values the
    // group ran with; the stale keys put right)
    const levels::Writes tuned = levels::change_setting(stale, "anisotropy", "4");
    const config::IniValues after = with(stale, tuned);
    const levels::Group& image = groups.at(static_cast<size_t>(levels::group_of("anisotropy")));
    expect(writes_key(tuned, "level_image", "custom") && writes_key(tuned, "look", "enhanced") && writes_key(tuned, "rt_dof", "0") &&
               writes_key(tuned, "msaa", "2"),
           "a member changed at a named level: Custom stored, the level's values written over the stale keys");
    const config::Resolution custom_after = resolved(after);
    expect(levels::level_of(image, after) == levels::kCustom && custom_after.value("anisotropy") == "4" &&
               !custom_after.on("rt_dof") && custom_after.value("msaa") == "2",
           "read back: Custom, the change and the values it ran with");
    expect(levels::level_of(groups.at(static_cast<size_t>(levels::group_of("rt_shadows"))), after) == levels::kOff,
           "the other groups stay at their level");
    // (a level key written alone - the console's `set level_image low` - is a choice of that level)
    const config::IniValues low = with(stale, levels::change_setting(stale, "level_image", "low"));
    expect(levels::level_of(image, low) == levels::kLow && levels::matches(image, levels::lookup_of(low), levels::kLow),
           "a level key set alone writes the level's values");
    // (the look key written alone: Classic chosen)
    const config::IniValues enhanced = with({}, levels::choose_enhanced({}, levels::kHigh));
    const config::IniValues back = with(enhanced, levels::change_setting(enhanced, "look", "classic"));
    expect(levels::look_of(back) == 0 && levels::is_classic(levels::lookup_of(back)), "the look set to Classic alone writes Classic's values");
    expect(!levels::level_keyed("show_fps") && levels::level_keyed("rt_dof") && levels::level_keyed("level_image") &&
               levels::level_keyed("look"),
           "the keys the levels follow: members, level keys, the look");
}

void check_guided()
{
    using options::GuidedStep;
    const config::Capabilities caps = rtx50();
    expect(options::guided_choices(GuidedStep::kLook, caps).size() == 2, "step 1 offers Classic and Enhanced");
    expect(options::guided_choices(GuidedStep::kQuality, caps).size() == 4, "step 2 offers Low to Ultra");
    expect(options::guided_choices(GuidedStep::kUpscaling, caps).size() == 4, "step 3 offers four upscaling modes (no DLAA)");
    int marked = 0;
    for (const options::GuidedChoice& choice : options::guided_choices(GuidedStep::kQuality, caps)) {
        marked += choice.recommended ? 1 : 0;
    }
    expect(marked == 1, "step 2 marks one level recommended");
    expect(options::guided_next(GuidedStep::kLook, 0, caps) == GuidedStep::kNone, "Classic ends the setup");
    expect(options::guided_next(GuidedStep::kLook, 1, caps) == GuidedStep::kQuality, "Enhanced goes on to the level");
    expect(options::guided_next(GuidedStep::kQuality, 2, caps) == GuidedStep::kUpscaling, "the level goes on to upscaling");
    expect(options::guided_next(GuidedStep::kQuality, 2, no_vulkan()) == GuidedStep::kNone, "no upscaling step without Vulkan");
    expect(options::guided_next(GuidedStep::kQuality, 2, x86_build()) == GuidedStep::kNone, "no upscaling step in the 32-bit game");
    // (the writes of each step, on an RTX 50 from an empty ini)
    const auto key_of = [](const std::pair<int, std::string>& w) { return std::string(core::at(config::settings(), w.first).key); };
    const auto classic = options::guided_writes(GuidedStep::kLook, 0, {}, caps);
    expect(std::ranges::any_of(classic, [&](const auto& w) { return key_of(w) == "look" && w.second == "classic"; }), "step 1 Classic writes the look");
    expect(options::guided_writes(GuidedStep::kLook, 1, {}, caps).empty(), "step 1 Enhanced writes nothing yet");
    const auto high = options::guided_writes(GuidedStep::kQuality, 2, {}, caps);
    expect(std::ranges::any_of(high, [&](const auto& w) { return key_of(w) == "level_lighting" && w.second == "high"; }), "step 2 High writes every group's level");
    const auto boost = options::guided_writes(GuidedStep::kUpscaling, 1, {}, caps);
    expect(std::ranges::any_of(boost, [&](const auto& w) { return key_of(w) == "upscaler" && w.second == "dlss"; }) &&
               std::ranges::any_of(boost, [&](const auto& w) { return key_of(w) == "upscale_quality" && w.second == "quality"; }) &&
               std::ranges::any_of(boost, [&](const auto& w) { return key_of(w) == "dlaa" && w.second == "0"; }),
           "step 3 Quality on an RTX: DLSS at Quality, DLAA off");
    const auto fsr = options::guided_writes(GuidedStep::kUpscaling, 1, {}, amd());
    expect(std::ranges::any_of(fsr, [&](const auto& w) { return key_of(w) == "upscaler" && w.second == "fsr"; }), "step 3 on an AMD: FSR");
    const auto off = options::guided_writes(GuidedStep::kUpscaling, 0, {{config::ini_slot("Graphics", "upscaler"), "dlss"}}, caps);
    expect(std::ranges::any_of(off, [&](const auto& w) { return key_of(w) == "upscaler" && w.second == "off"; }), "step 3 Off writes the upscaler off");
    // (the level the machine is marked with)
    const struct {
        const char* gpu;
        uint64_t memory;
        int expected;
    } machines[] = {{"NVIDIA GeForce RTX 5090", 32768, 4}, {"NVIDIA GeForce RTX 5070 Ti", 16384, 4},
                    {"NVIDIA GeForce RTX 4070", 12288, 3}, {"NVIDIA GeForce RTX 4060", 8192, 2},
                    {"NVIDIA GeForce RTX 2060", 6144, 1}};
    for (const auto& machine : machines) {
        const recommend::Machine fake_machine = fake(rtx50(), machine.gpu, machine.memory, 2560, 1440, 144);
        const int level = recommend::recommended_level(fake_machine);
        expect(level == machine.expected, std::string(machine.gpu) + " recommended level " + std::to_string(level));
    }
    expect(recommend::recommended_level(fake(no_rt_gpu(), "Intel(R) UHD Graphics 630", 1024, 1920, 1080, 60)) == 0,
           "no ray tracing GPU: Classic recommended");
    expect(recommend::recommended_level(recommend::machine_of(no_vulkan())) == 0, "no Vulkan: Classic recommended");
}

void check_recommendations()
{
    check_recommend_tables();
    using recommend::GpuClass;
    constexpr uint64_t k8Gb = 8188;
    constexpr uint64_t k10Gb = 10240;
    constexpr uint64_t k12Gb = 12282;
    constexpr uint64_t k16Gb = 16303;
    constexpr uint64_t k24Gb = 24564;
    constexpr uint64_t kWorkstation = 97887;
    constexpr uint64_t kShared = 2048;
    const config::Capabilities rtx_amd = amd();
    const config::Capabilities no_rt = no_rt_gpu();
    constexpr int kLaptopWidth = 1920;
    constexpr int kLaptopHeight = 1080;
    constexpr int kLaptopHz = 60;
    recommend::Machine integrated = fake(no_rt, "Intel(R) UHD Graphics 630", kShared, kLaptopWidth, kLaptopHeight, kLaptopHz);
    integrated.integrated = true;
    // (the installer runs it before the surface maps and the other data are made: judged on the hardware alone)
    config::Capabilities no_data = rtx50();
    no_data.surface_maps = false;
    no_data.material_library = false;
    no_data.relief_maps = false;
    const std::vector<FakeMachine> machines = {
        {.what = "the anchor: an RTX 5070 Ti at 1440p 144 Hz",
         .machine = fake(rtx50(), "NVIDIA GeForce RTX 5070 Ti", k16Gb, 2560, 1440, 144),
         .gpu_class = GpuClass::kHigh,
         .expected = {{"renderer", "vulkan"}, {"graphics_preset", "ultra"}, {"upscaler", "dlss"}, {"upscale_quality", "quality"},
                      {"ray_reconstruction", "1"}, {"denoiser", "auto"}, {"frame_generation", "off"}, {"reflex", "on"},
                      {"max_fps", "120"}, {"resolution", "2560x1440"}, {"window", "fullscreen"}}},
        {.what = "the anchor before the installer made the data (no surface maps): Ultra still",
         .machine = fake(no_data, "NVIDIA GeForce RTX 5070 Ti", k16Gb, 2560, 1440, 165),
         .gpu_class = GpuClass::kHigh,
         .expected = {{"graphics_preset", "ultra"}, {"upscale_quality", "quality"}, {"max_fps", "120"}}},
        {.what = "an RTX 4090 at 4K 120 Hz",
         .machine = fake(rtx40(), "NVIDIA GeForce RTX 4090", k24Gb, 3840, 2160, 120),
         .gpu_class = GpuClass::kTop,
         .expected = {{"graphics_preset", "ultra"}, {"upscaler", "dlss"}, {"upscale_quality", "balanced"}, {"max_fps", "120"},
                      {"frame_generation", "off"}}},
        {.what = "an RTX 5090 at 1080p 240 Hz",
         .machine = fake(rtx50(), "NVIDIA GeForce RTX 5090", 32607, 1920, 1080, 240),
         .gpu_class = GpuClass::kTop,
         .expected = {{"graphics_preset", "ultra"}, {"upscale_quality", "quality"}, {"max_fps", "120"}}},
        {.what = "an RTX 3080 (10 GB) at 1440p",
         .machine = fake(rtx40(), "NVIDIA GeForce RTX 3080", k10Gb, 2560, 1440, 165),
         .gpu_class = GpuClass::kMid,
         .expected = {{"graphics_preset", "ultra"}, {"upscale_quality", "balanced"}, {"ray_reconstruction", "1"}}},
        {.what = "an RTX 3060 at 1080p 60 Hz",
         .machine = fake(rtx40(), "NVIDIA GeForce RTX 3060", k12Gb, 1920, 1080, 60),
         .gpu_class = GpuClass::kLow,
         .expected = {{"graphics_preset", "high"}, {"upscaler", "dlss"}, {"upscale_quality", "balanced"}, {"max_fps", "0"}}},
        {.what = "an RTX 4060 laptop at 1080p 165 Hz: one class lower",
         .machine = fake(rtx40(), "NVIDIA GeForce RTX 4060 Laptop GPU", k8Gb, 1920, 1080, 165),
         .gpu_class = GpuClass::kEntry,
         .expected = {{"graphics_preset", "original"}, {"upscaler", "off"}, {"upscale_quality", nullptr},
                      {"ray_reconstruction", nullptr}, {"denoiser", nullptr}, {"max_fps", "120"}, {"reflex", "on"}}},
        {.what = "an RTX 5080 with 7 GB (memory caps the class)",
         .machine = fake(rtx50(), "NVIDIA GeForce RTX 5080", 7000, 2560, 1440, 144),
         .gpu_class = GpuClass::kLow,
         .expected = {{"graphics_preset", "high"}, {"upscale_quality", "performance"}}},
        {.what = "a workstation RTX not in the table (by its memory)",
         .machine = fake(rtx40(), "NVIDIA RTX PRO 6000 Blackwell Workstation Edition", kWorkstation, 2560, 1440, 60),
         .gpu_class = GpuClass::kLow,
         .expected = {{"graphics_preset", "high"}, {"upscaler", "dlss"}, {"upscale_quality", "performance"}}},
        {.what = "an AMD RX 7900 XTX at 1440p 165 Hz: FSR and our denoiser",
         .machine = fake(rtx_amd, "AMD Radeon RX 7900 XTX", k24Gb, 2560, 1440, 165),
         .gpu_class = GpuClass::kLow,
         .expected = {{"graphics_preset", "high"}, {"upscaler", "fsr"}, {"upscale_quality", "performance"},
                      {"ray_reconstruction", nullptr}, {"denoiser", "ours"}, {"reflex", nullptr}, {"frame_generation", "off"}}},
        {.what = "an AMD RX 9070 XT at 4K 60 Hz",
         .machine = fake(rtx_amd, "AMD Radeon RX 9070 XT", k16Gb, 3840, 2160, 60),
         .gpu_class = GpuClass::kMid,
         .expected = {{"graphics_preset", "ultra"}, {"upscaler", "fsr"}, {"upscale_quality", "ultra"}, {"max_fps", "0"}}},
        {.what = "an unknown ray tracing GPU with 8 GB",
         .machine = fake(rtx_amd, "Some Future GPU", k8Gb, 1920, 1080, 75),
         .gpu_class = GpuClass::kEntry,
         .expected = {{"graphics_preset", "original"}, {"upscaler", "off"}, {"max_fps", "75"}}},
        {.what = "an integrated GPU without ray tracing",
         .machine = integrated,
         .gpu_class = GpuClass::kEntry,
         .expected = {{"renderer", "vulkan"}, {"graphics_preset", "original"}, {"upscaler", "off"}, {"reflex", nullptr}}},
        {.what = "the 32-bit game on an RTX 5070 Ti: no ray tracing, no upscalers",
         .machine = fake(x86_build(), "NVIDIA GeForce RTX 5070 Ti", k16Gb, 2560, 1440, 144),
         .gpu_class = GpuClass::kEntry,
         .expected = {{"graphics_preset", "original"}, {"upscaler", nullptr}, {"frame_generation", nullptr}, {"reflex", nullptr},
                      {"max_fps", "120"}}},
        {.what = "no Vulkan GPU: the model's Direct3D 9",
         .machine = fake(no_vulkan(), "", 0, 1920, 1080, 60),
         .gpu_class = GpuClass::kNone,
         .expected = {{"renderer", "d3d9"}, {"graphics_preset", "original"}, {"upscaler", nullptr}, {"max_fps", "0"}}},
    };
    // an ini with the player's own lines: kept, the decided keys replaced (and the retired keys texture_set / hd_ui of
    // an earlier version: unknown to the model, left alone)
    const std::string ini = "; my settings\r\n[Graphics]\r\nupscaler = fsr\r\ntexture_set=pbrify\r\nWindowDisplay=2\r\n"
                            "[features]\r\nhd_ui=1\r\n";
    const config::IniValues values = config::ini_values(ini);
    for (const FakeMachine& each : machines) {
        const recommend::Recommendation made = recommend::recommend(each.machine, values);
        const std::string what = std::string("recommend: ") + each.what;
        expect(made.problem.empty(), what + ": the model takes every value (" + made.problem + ")");
        expect(made.gpu_class == each.gpu_class, what + ": class " + recommend::class_id(each.gpu_class) + " (got " +
                                                     recommend::class_id(made.gpu_class) + ", " + made.class_reason + ")");
        for (const auto& [id, value] : each.expected) {
            const recommend::Row* row = row_of(made, id);
            if (value == nullptr) {
                expect(row == nullptr, what + ": no " + id + " row");
            } else {
                expect(row != nullptr && row->value == value,
                       what + ": " + id + " = " + value + " (got " + (row == nullptr ? "none" : row->value) + ")");
            }
        }
        // every row: a reason, its value among its alternatives (each one the model allows)
        config::Inputs inputs{.ini = values, .caps = each.machine.caps, .level = {}};
        for (const recommend::Row& row : made.rows) {
            expect(!row.reason.empty() && !row.writes.empty(), what + ": " + row.id + " has a reason and writes");
            expect(std::ranges::find(row.alternatives, row.value) != row.alternatives.end(),
                   what + ": " + row.id + "'s value is among its alternatives");
            const std::set<std::string> distinct(row.alternatives.begin(), row.alternatives.end());
            expect(distinct.size() == row.alternatives.size(), what + ": " + row.id + "'s alternatives each once");
            for (const auto& [index, value] : row.writes) {
                const std::string key = config::settings().at(static_cast<size_t>(index)).key;
                inputs.ini[config::ini_slot(config::settings().at(static_cast<size_t>(index)).section, key.c_str())] = value;
            }
        }
        // written into the ini and read back: each value, the player's other lines kept
        const std::string written = recommend::ini_with(ini, made);
        const config::IniValues read = config::ini_values(written);
        for (const recommend::Row& row : made.rows) {
            for (const auto& [index, value] : row.writes) {
                const config::Setting& setting = config::settings().at(static_cast<size_t>(index));
                const auto found = read.find(config::ini_slot(setting.section, setting.key));
                expect(found != read.end() && found->second == value, what + ": " + setting.key + " written");
            }
        }
        expect(written.starts_with("; my settings\r\n") && written.find("texture_set=pbrify\r\n") != std::string::npos &&
                   written.find("WindowDisplay=2\r\n") != std::string::npos && written.find("hd_ui=1\r\n") != std::string::npos,
               what + ": the player's other lines kept");
        // the preset written whole: the Options screen reads it back as that preset
        if (const recommend::Row* preset = row_of(made, "graphics_preset"); preset != nullptr) {
            const config::Resolution resolution = config::resolve(inputs);
            const int choice = config::match_choice(config::settings().at(static_cast<size_t>(config::find("graphics_preset"))), preset->value);
            expect(std::ranges::all_of(config::preset_values(choice), [&](const config::PresetValue& set) {
                       return resolution.at("Graphics", set.key).asked == set.value;
                   }),
                   what + ": the preset's every value written");
        }
        const std::string json = recommend::report_json(each.machine, made, "C:\\Games\\thug2-decomp.ini", true);
        expect(json.find("\"settings\": [") != std::string::npos && json.find("C:\\\\Games") != std::string::npos,
               what + ": the JSON report");
    }
}

} // namespace

// --keys: the settings model's keys, one per line, tab separated: section, key, default, the reason it is retired (empty:
// the game reads it). tools/game/ini_tidy.ts takes its lists from this - the one settings model.
int print_keys()
{
    for (const config::Setting& setting : config::settings()) {
        std::printf("%s\t%s\t%s\t%s\n", setting.section, setting.key, setting.fallback,
                    setting.retired != nullptr ? setting.retired : "");
    }
    return EXIT_SUCCESS;
}

// --follow <ini>: (round LIVELOOK) the ini's keys a graphics level sets over (settings_levels.h follow_levels: the group
// at a named level is that level's values, its member's key isn't read), one per line, tab separated: section, key, the
// ini's value, the value read, why. tools/game/ini_tidy.ts lists them - the one rule.
int print_follow(const char* path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        std::fprintf(stderr, "can't read %s\n", path);
        return EXIT_FAILURE;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const config::IniValues ini = config::ini_values(text);
    const config::IniValues read = levels::follow_levels(ini);
    for (const config::Setting& setting : config::settings()) {
        const std::string slot = config::ini_slot(setting.section, setting.key);
        const auto own = ini.find(slot);
        const auto used = read.find(slot);
        if (own != ini.end() && used != read.end() && !levels::same(own->second, used->second)) {
            std::printf("%s\t%s\t%s\t%s\t%s\n", setting.section, setting.key, own->second.c_str(), used->second.c_str(),
                        levels::set_by_level(ini, setting.key).c_str());
        }
    }
    return EXIT_SUCCESS;
}

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const std::span<char*> args(argv, static_cast<size_t>(argc));
    if (args.size() > 1 && std::string(core::at(args, 1)) == "--keys") {
        return print_keys();
    }
    if (args.size() > 2 && std::string(core::at(args, 1)) == "--follow") {
        return print_follow(core::at(args, 2));
    }
    if (args.size() > 2 && std::string(core::at(args, 1)) == "--resolve") {
        return resolve_file(args);
    }
    const std::string readme = args.size() > 1 ? args[1] : THUG2_README;
    check_look_live();
    check_tables();
    check_ini();
    check_presets();
    check_readme(readme);
    check_everything_on();
    check_needs();
    check_capabilities();
    check_machines();
    check_forces_and_conflicts();
    check_live();
    check_recommendations();
    check_levels();
    check_follow();
    check_guided();
    std::printf("options check: %d checks, %d failed\n", check_state().checked, check_state().failures);
    return check_state().failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
