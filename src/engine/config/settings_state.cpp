// NOT ORIGINAL - the settings model at run time (settings_state.h).

#include "engine/config/settings_state.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_look.h"
#include "engine/config/settings_model.h"
#include "platform/platform_config.h"

namespace config {

namespace {

struct SettingsState {
    Capabilities caps;
    LevelFacts level;
    bool started = false;
    IniValues at_start; // (the ini when the game started: the start-up settings keep these values)
    Inputs running_inputs;
    Resolution running;
    IniValues overrides; // (set_overrides)
    IniValues preview;   // (round LIVELOOK - set_preview)
    IniValues level_look; // (round LOOK - set_level_look)
    uint64_t refreshes = 0; // (round CS: refresh_running's count - running_refreshes)
};

SettingsState& settings_state()
{
    static core::NoDestroy<SettingsState> state;
    return state.get();
}

// The ini now, with the start-up settings' values as they were at the start (settings_levels.h running_ini).
Inputs make_running_inputs()
{
    SettingsState& state = settings_state();
    Inputs inputs = current_inputs();
    if (!state.started) {
        state.at_start = inputs.ini;
        state.started = true;
    }
    inputs.ini = levels::running_ini(inputs.ini, state.at_start);
    // (round LIVELOOK) the look shown in place while the compare key is held: what changes at once only - what is made as
    // a level loads, or when the game starts, runs on as it is
    // (round LOOK) the level's own look under it, by the look that will run: none of it in Classic
    if (!state.level_look.empty() && levels::look_of(levels::with_preview(inputs.ini, state.preview)) != 0) {
        inputs.ini = look::with_level_look(inputs.ini, state.level_look);
    }
    inputs.ini = levels::with_preview(inputs.ini, state.preview);
    return inputs;
}

} // namespace

void set_capabilities(const Capabilities& caps)
{
    const int refresh = settings_state().caps.refresh_hz;
    settings_state().caps = caps;
    if (caps.refresh_hz == 0) {
        settings_state().caps.refresh_hz = refresh;
    }
    if (settings_state().started) {
        refresh_running();
    }
}

const Capabilities& capabilities() { return settings_state().caps; }

void set_display_refresh(int hz)
{
    settings_state().caps.refresh_hz = hz;
    if (settings_state().started) {
        refresh_running();
    }
}

void set_level_facts(const LevelFacts& level)
{
    settings_state().level = level;
    if (settings_state().started) {
        refresh_running();
    }
}

bool set_level_outdoor(bool outdoor)
{
    if (settings_state().level.outdoor == outdoor) {
        return false;
    }
    settings_state().level.outdoor = outdoor;
    if (settings_state().started) {
        refresh_running();
    }
    return true;
}

bool set_network_game(bool network)
{
    if (settings_state().level.network == network) {
        return false;
    }
    settings_state().level.network = network;
    if (settings_state().started) {
        refresh_running();
    }
    return true;
}


void set_overrides(IniValues values)
{
    settings_state().overrides = std::move(values);
    if (settings_state().started) {
        refresh_running();
    }
}

void set_preview(IniValues values)
{
    settings_state().preview = std::move(values);
    refresh_running();
}

bool previewing() { return !settings_state().preview.empty(); }

void set_level_look(IniValues values)
{
    settings_state().level_look = std::move(values);
    refresh_running();
}

const IniValues& level_look() { return settings_state().level_look; }

IniValues file_values() { return ini_values(build_info::file_text()); }

Inputs current_inputs()
{
    // (round LIVELOOK: a graphics group at a named level read as that level's values - settings_levels.h follow_levels)
    Inputs inputs{.ini = levels::follow_levels(file_values()), .caps = settings_state().caps, .level = settings_state().level};
    for (const auto& [slot, value] : settings_state().overrides) {
        inputs.ini[slot] = value;
    }
    return inputs;
}

Resolution current() { return resolve(current_inputs()); }

const Resolution& running()
{
    if (!settings_state().started) {
        refresh_running();
    }
    return settings_state().running;
}

const Inputs& running_inputs()
{
    if (!settings_state().started) {
        refresh_running();
    }
    return settings_state().running_inputs;
}

void refresh_running()
{
    SettingsState& state = settings_state();
    state.running_inputs = make_running_inputs();
    state.running = resolve(state.running_inputs);
    ++state.refreshes;
}

uint64_t running_refreshes() { return settings_state().refreshes; }

bool waits_for_restart(const Setting& setting, const IniValues& now, std::string* running_value)
{
    return levels::waits(setting, now, running_inputs().ini, running_value);
}

Resolution running_with(const std::vector<std::pair<std::string, std::string>>& graphics_overrides)
{
    Inputs inputs = running_inputs();
    for (const auto& [key, value] : graphics_overrides) {
        inputs.ini[ini_slot("Graphics", key.c_str())] = value;
    }
    return resolve(inputs);
}

std::string describe(const Resolution& resolution)
{
    std::string lines;
    const std::vector<Setting>& all = settings();
    for (size_t i = 0; i < all.size() && i < resolution.items.size(); ++i) {
        const Resolved& item = core::at(resolution.items, i);
        const Setting& setting = core::at(all, i);
        // (only what the ini asks for: a default out of effect - most effects' knobs without their switch - is no news)
        if (!item.set || (!item.changed && item.reason.empty())) {
            continue;
        }
        lines += std::string("[") + setting.section + "] " + setting.key + "=" + item.asked + " -> " +
                 (item.in_effect ? item.value : std::string("not in effect")) +
                 (item.reason.empty() ? std::string() : " (" + item.reason + ")") + "\n";
    }
    for (const int index : resolution.active) {
        const Conflict& conflict = core::at(conflicts(), index);
        std::string keys;
        for (const char* key : conflict.keys) {
            keys += (keys.empty() ? "" : " + ") + std::string(key);
        }
        lines += "conflict: " + keys + " - " + conflict.reason + "\n";
    }
    for (const int index : resolution.limited) {
        const Limit& limit = core::at(limits(), index);
        std::string keys;
        for (const char* key : limit.keys) {
            keys += (keys.empty() ? "" : " + ") + std::string(key);
        }
        lines += "limited: " + keys + " - " + limit.reason + "\n";
    }
    return lines;
}

} // namespace config
