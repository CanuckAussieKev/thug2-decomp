// NOT ORIGINAL - [debug] jump_log, the engine's half (see jump_log.h).

#include "engine/objects/jump_log.h"

#include <cstdint>
#include <string>

#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/qb.h"
#include "engine/script/trace_hooks.h"
#include "engine/sys/mlp.h"
#include "base/core/format.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace objects::jump_log {

namespace {
constexpr uint32_t kWindowFrames = 90; // (a game second and a half at 60 Hz)
constexpr int kWindowLines = 80;
constexpr uint32_t kOllied = 0x8FFEFB28;     // Ollied
constexpr uint32_t kSkaterJump = 0x8687163A; // SkaterJump

struct Window {
    uint32_t ident = 0;
    uint32_t until = 0; // frame; 0 = closed
    int lines = 0;
};

Window& window()
{
    static Window state;
    return state;
}

uint32_t frame() { return frame_loop::frames_run(); }

bool window_open_for(uint32_t ident)
{
    const Window& state = window();
    return state.until != 0U && frame() <= state.until && state.ident == ident && state.lines < kWindowLines;
}

uint32_t ident_of(const script::Script* script)
{
    const Entity* object = script->entity().get_pull();
    return object ? object->ident() : 0U;
}

// The script observer: while the window is open, a script started on the skater and every command its scripts run.
void observe(const script::Script* script, script::trace_hooks::CommandKind kind, uint32_t name, uint32_t object,
             script::Struct* /*args*/)
{
    using script::trace_hooks::CommandKind;
    static_cast<void>(object); // (a started script's own object is the script's: bind_script assigned it before the hook)
    if (!script->entity().get_pull() || !window_open_for(ident_of(script))) { // (scripts of no object are not the skater's)
        return;
    }
    ++window().lines;
    const char* what = kind == CommandKind::kStart ? "script started" : "command";
    line(text::format("%s %s (running in %s, %u frames after the release)%s", what, name_of(name).c_str(),
                      name_of(script->script_title()).c_str(), frame() - (window().until - kWindowFrames),
                      window().lines == kWindowLines ? " - line limit reached" : ""));
}
} // namespace

bool on()
{
    static build_info::LiveInt switch_on{"debug", "jump_log", 0};
    return switch_on.on();
}

std::string name_of(uint32_t checksum)
{
    const char* name = script::kept_qb_name(checksum);
    if (!name) {
        name = script::look_up_hash_name(checksum);
    }
    return name ? std::string(name) : text::format("0x%08X", checksum);
}

void line(const std::string& text)
{
    get_log("jump-log: f=%u %s", frame(), text.c_str());
}

bool is_jump_event(uint32_t type)
{
    return type == kJumpDownEvent || type == kJumpUpEvent || type == kOllied || type == kSkaterJump;
}

void open_window(uint32_t ident, const char* why)
{
    if (!on()) {
        return;
    }
    window() = {.ident = ident, .until = frame() + kWindowFrames, .lines = 0};
    line(text::format("watching the object's scripts for %u frames (%s)", kWindowFrames, why));
}

void tick()
{
    const bool wanted = on();
    script::trace_hooks::Hooks& hooks = script::trace_hooks::hooks();
    if (wanted && !hooks.observer) {
        hooks.observer = observe;
    } else if (!wanted && hooks.observer == observe) {
        hooks.observer = nullptr;
        window() = {};
    }
    if (window().until != 0U && frame() > window().until) {
        window() = {};
    }
}

} // namespace objects::jump_log
