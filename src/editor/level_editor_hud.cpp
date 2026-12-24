// NOT ORIGINAL - the level editor's messages (ours). See level_editor_hud.h.

#include "editor/level_editor_hud.h"
#include "editor/level_editor_lang.h"
#include "platform/run_log.h"

#include <cstdint>
#include <string>

#include "base/core/no_destroy.h"
#include "platform/sdl_time.h"

namespace frontend::level_editor::hud {
namespace {

constexpr double kMillisecondsPerSecond = 1000.0;

// NOT ORIGINAL grouping - level_editor_hud.cpp's state (were globals). Made on first use, never destroyed.
struct LevelEditorHudState {
    std::string message_;
    uint32_t message_until_{};
};

LevelEditorHudState& level_editor_hud_state()
{
    static core::NoDestroy<LevelEditorHudState> state;
    return state.get();
}

} // namespace

void get_reset()
{
    level_editor_hud_state().message_.clear();
    level_editor_hud_state().message_until_ = 0;
}

const std::string& current_message() { return level_editor_hud_state().message_; }

void get_message(const std::string& text, double seconds)
{
    // (each new message in the log too: what the user was told, for a crash report and the automation channel's tests)
    // (logged as written - English: the automation channel's tests read it - and shown in the player's language)
    const std::string shown = lang::tr(text);
    if (!text.empty() && shown != level_editor_hud_state().message_) {
        get_log("level editor: message - %s", text.c_str());
    }
    level_editor_hud_state().message_ = shown;
    level_editor_hud_state().message_until_ = platform::ticks_ms() + static_cast<uint32_t>(seconds * kMillisecondsPerSecond);
}

void tick()
{
    if (!level_editor_hud_state().message_.empty() &&
        static_cast<int32_t>(platform::ticks_ms() - level_editor_hud_state().message_until_) >= 0) {
        level_editor_hud_state().message_.clear();
    }
}

} // namespace frontend::level_editor::hud
