// NOT ORIGINAL - (round SETTINGS1) -recommend-settings: the graphics settings recommended for this machine
// (recommend_settings.h).

#include "app/recommend_settings.h"

#include <windows.h>

#include <cmath>
#include <string>

#include "app/settings_capabilities.h"
#include "base/core/parse_number.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_recommend.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "fs_win32/win32_disk.h"
#include "game/front_end/start_level.h"
#include "platform/sdl_window.h"
#include "platform/std_streams.h"

namespace app {

namespace {

namespace recommend = config::recommend;

void say(const std::string& line) { platform::write_standard_error(line + "\n"); }

// The ini's value of [Graphics] `key` as a number (`fallback` when it has none).
int graphics_int(const config::IniValues& values, const char* key, int fallback)
{
    const auto found = values.find(config::ini_slot("Graphics", key));
    return found == values.end() || found->second.empty() ? fallback : text::to_int(found->second.c_str());
}

int rounded(float hz) { return static_cast<int>(std::lround(hz)); }

} // namespace

bool run_recommend_settings(int* exit_code)
{
    const std::string line = GetCommandLineA();
    using frontend::begin_level::option_value;
    const std::string ini_path = option_value(line, "recommend-settings");
    if (ini_path.empty()) {
        return false;
    }
    *exit_code = 1;
    fs::install_disk(fs::win32::disk()); // (this mode runs before the game's start-up installs it)
    const std::string json_path = option_value(line, "json");
    std::string text;
    if (!fs::read_text(ini_path, &text)) {
        if (fs::disk().kind(ini_path.c_str()) != fs::PathKind::kNone) {
            say("recommend: error - couldn't read " + ini_path);
            return true;
        }
        text.clear(); // (no file yet: one is made)
    }
    const config::IniValues values = config::ini_values(text);

    // The machine: the device the game would draw with, the display its full-screen window would open on.
    const FoundCapabilities found = probe_capabilities(graphics_int(values, "vulkan_device", -1));
    recommend::Machine machine;
    machine.caps = found.caps;
    machine.device_id = found.device_id;
    machine.integrated = found.integrated;
    machine.memory_mb = found.memory_mb;
    const sys::DisplayFacts display =
        sys::display_facts(graphics_int(values, "WindowDisplay", 0), graphics_int(values, "dpi_aware", 1) != 0);
    if (display.found) {
        machine.display = {.width = display.desktop.width,
                           .height = display.desktop.height,
                           .refresh_hz = rounded(display.desktop.refresh_hz)};
        machine.caps.refresh_hz = machine.display.refresh_hz;
        for (const sys::DisplayMode& mode : display.modes) {
            machine.modes.push_back({.width = mode.width, .height = mode.height, .refresh_hz = rounded(mode.refresh_hz)});
        }
    } else {
        say("recommend: no display - " + display.problem);
    }
    for (const std::string& each : display.listed) {
        say("recommend: display " + each);
    }
    say("recommend: GPU " + (found.device.empty() ? "none (" + found.problem + ")" : found.device) + ", " +
        std::to_string(found.memory_mb) + " MB; display " + std::to_string(display.number) + " " + display.name + " " +
        std::to_string(machine.display.width) + "x" + std::to_string(machine.display.height) + " at " +
        std::to_string(machine.display.refresh_hz) + " Hz");

    const recommend::Recommendation made = recommend::recommend(machine, values);
    say(std::string("recommend: class ") + recommend::class_id(made.gpu_class) + " (" + made.class_reason + "), output " +
        made.output);
    for (const recommend::Row& row : made.rows) {
        say("recommend: " + row.id + " = " + row.value + " - " + row.reason);
    }
    bool written = false;
    if (!made.problem.empty()) {
        say("recommend: error - the settings model refused: " + made.problem);
        *exit_code = 2;
    } else if (!config::live::write_file(ini_path, recommend::ini_with(text, made))) {
        say("recommend: error - couldn't write " + ini_path);
    } else {
        written = true;
        *exit_code = 0;
    }
    if (!json_path.empty()) {
        const fs::Written report = fs::write_text(json_path, recommend::report_json(machine, made, ini_path, written));
        if (!report.written || !report.closed) {
            say("recommend: error - couldn't write " + json_path);
            if (written) {
                *exit_code = 1;
            }
        }
    }
    return true;
}

} // namespace app
