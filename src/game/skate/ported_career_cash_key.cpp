// The debug cash hotkey (ported_career_cash_key.h).

#include "game/skate/ported_career_cash_key.h"

#include <array>
#include <cstddef>
#include <string>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/ext/extension.h"
#include "engine/pad_input/input_source.h"
#include "engine/sys/mlp.h"
#include "game/front_end/front_end.h"
#include "game/skate/ported_career.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"

namespace ported_career::cash_key {

namespace {

constexpr std::size_t kSettingBytes = 32;
constexpr int kDefaultAmount = 1000;
constexpr std::size_t kNoticeBytes = 96;

// NOT ORIGINAL grouping - the hotkey's state, made on first use and never destroyed.
struct KeyState {
    bool on_ = false;
    bool read_ = false;
    int key_ = SDL_SCANCODE_F5;
    int amount_ = kDefaultAmount;
    bool key_up_ = true;
};

KeyState& key_state()
{
    static core::NoDestroy<KeyState> state;
    return state.get();
}

void read_settings()
{
    KeyState& state = key_state();
    state.read_ = true;
    state.on_ = config_int("debug", "cash_hotkey", 0) != 0;
    if (!state.on_) {
        return;
    }
    state.amount_ = config_int("debug", "cash_hotkey_amount", kDefaultAmount);
    if (state.amount_ <= 0) {
        state.amount_ = kDefaultAmount;
    }
    std::array<char, kSettingBytes> setting = {""};
    build_info::fetch_text(build_info::kKeybinds, "CashHotkey", "", setting.data(), sizeof(setting));
    auto by_name = [](const std::string& text) { return platform::scancode_from_name(text); };
    auto by_number = [](int code) { return platform::scancode_from_sdl2(code); };
    state.key_ = sys::screenshot::parse_key(setting.data(), SDL_SCANCODE_F5, by_name, by_number);
    get_log("cash hotkey: on - %s adds $%d to a ported career's cash ([debug] cash_hotkey)",
            SDL_GetScancodeName(static_cast<SDL_Scancode>(state.key_)), state.amount_);
}

class CashKeyExtension final : public ext::Extension {
public:
    void menu_frame(modules::FrontEnd* /*front_end*/, bool /*game_owned*/) override
    {
        KeyState& state = key_state();
        if (!state.read_) {
            read_settings();
        }
        if (!state.on_) {
            return;
        }
        const input::KeyState keys = input::keys();
        const bool down = !keys.empty() && state.key_ > 0 && state.key_ < SDL_SCANCODE_COUNT &&
                          (core::at(keys, state.key_) != 0U);
        const bool pressed = down && state.key_up_;
        state.key_up_ = !down;
        if (!pressed || frame_loop::frames_run() == 0 || !add_debug_cash(state.amount_)) {
            return;
        }
        std::array<char, kNoticeBytes> text{};
        text::format_to(text, "DEBUG: +$%d - CASH $%d", state.amount_, career_cash());
        ext::show_notice(text.data());
    }
};

} // namespace

ext::Extension& extension()
{
    static CashKeyExtension cash_key;
    return cash_key;
}

} // namespace ported_career::cash_key
