// The look-compare key (look_compare.h).

#include "app/look_compare.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <string>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/config/ini_text.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_recommend.h"
#include "engine/config/settings_state.h"
#include "engine/ext/extension.h"
#include "engine/pad_input/input_source.h"
#include "engine/sys/mlp.h"
#include "engine/sys/tool_gate.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"

namespace app::look_compare {

namespace {

constexpr std::size_t kSettingBytes = 32;

struct KeyState {
    bool on = false;
    bool read = false;
    int key = SDL_SCANCODE_F1;
    bool shown = false; // the other look drawn now
};

KeyState& key_state()
{
    static core::NoDestroy<KeyState> state;
    return state.get();
}

void read_settings()
{
    KeyState& state = key_state();
    state.read = true;
    state.on = config_int("debug", "look_compare", 0) != 0;
    if (!state.on) {
        return;
    }
    std::array<char, kSettingBytes> setting = {""};
    build_info::fetch_text(build_info::kKeybinds, "LookCompare", "", setting.data(), sizeof(setting));
    auto by_name = [](const std::string& text) { return platform::scancode_from_name(text); };
    auto by_number = [](int code) { return platform::scancode_from_sdl2(code); };
    state.key = sys::screenshot::parse_key(setting.data(), SDL_SCANCODE_F1, by_name, by_number);
    get_log("look compare: on - hold %s to see the other look ([debug] look_compare)",
            SDL_GetScancodeName(static_cast<SDL_Scancode>(state.key)));
}

// The other look run over the ini (true) or the ini's own again (false), timed.
void show(bool other)
{
    const auto start = std::chrono::steady_clock::now();
    config::IniValues values;
    const config::IniValues ini = config::current_inputs().ini;
    if (other) {
        const int level = config::recommend::recommended_level(config::recommend::machine_of(config::capabilities()));
        for (const auto& [key, value] : config::levels::other_look(ini, level)) {
            values[config::ini_slot("Graphics", key.c_str())] = value;
        }
    }
    config::live::preview(values);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    get_log("look compare: %s (%s) - %.1f ms", other ? "the other look shown" : "the look chosen back",
            config::levels::look_of(other ? config::running_inputs().ini : ini) == 0 ? "Classic" : "Enhanced", ms);
}

class LookCompareExtension final : public ext::Extension {
public:
    void menu_frame(modules::FrontEnd* /*front_end*/, bool /*game_owned*/) override
    {
        KeyState& state = key_state();
        if (!state.read) {
            read_settings();
        }
        if (!state.on) {
            return;
        }
        const input::KeyState keys = input::keys();
        const bool down = !keys.empty() && state.key > 0 && state.key < SDL_SCANCODE_COUNT && (core::at(keys, state.key) != 0U);
        if (down == state.shown || frame_loop::frames_run() == 0) {
            return;
        }
        if (down && !sys::tool_gate::key_allowed("the look compare (F1)")) { // (never in a career mode)
            return;
        }
        state.shown = down;
        show(down);
    }
};

} // namespace

ext::Extension& extension()
{
    static LookCompareExtension look_compare;
    return look_compare;
}

} // namespace app::look_compare
