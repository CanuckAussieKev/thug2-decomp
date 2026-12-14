// NOT ORIGINAL - [debug] jump_log, the engine's half (see jump_log.h).

#include "engine/objects/jump_log.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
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
constexpr uint32_t kStartGap = 0x65B9EC39;   // StartGap
constexpr uint32_t kEndGap = 0xE5399FB2;     // EndGap
constexpr uint32_t kGapId = 0x3B442E26;      // GapID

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

// (round FLOATGOAL) The commands that start, stop or pause a sound, a stream or the music, and that start or end a gap -
// logged whenever a script runs one, on any object (sound_line): which sound an object's script plays can't be heard in
// a muted test game, and a gap's start shows nothing on screen.
// (Not Obj_AdjustSound: cars' scripts change their loops' pitch every few frames.)
bool is_sound_command(uint32_t name)
{
    static constexpr std::array<uint32_t, 11> kSoundCommands = {
        0xAFA20E18U, // Obj_PlaySound
        0xDB05A233U, // Obj_PlayStream
        0x74F14AC3U, // PlayStream
        0x4E4132D6U, // Obj_StopSound
        0xA738AEB8U, // Obj_StopStream
        0x08CC4648U, // StopStream
        0xCB5D990AU, // PauseMusic
        0x5151B2B1U, // PlaySound
        0x54311FBAU, // PauseStream
        0x65B9EC39U, // StartGap
        0xE5399FB2U, // EndGap
    };
    return std::ranges::find(kSoundCommands, name) != kSoundCommands.end();
}

// "jump-log: f=<frame> sound <command> <its first unnamed name> on <object> in <script>".
void sound_line(const script::Script* script, uint32_t name, uint32_t object, script::Struct* args)
{
    uint32_t first = 0;
    if (args) {
        args->read_hash_value(0U, &first, 0);
        args->read_hash_value(kGapId, &first, 0); // (a gap's: its GapID)
    }
    const uint32_t on_object = object != 0U ? object : ident_of(script);
    line(text::format("%s %s %s on %s in %s", name == kStartGap || name == kEndGap ? "gap" : "sound", name_of(name).c_str(), first != 0U ? name_of(first).c_str() : "-",
                      on_object != 0U ? name_of(on_object).c_str() : "no object", name_of(script->script_title()).c_str()));
}

// The script observer: while the window is open, a script started on the skater and every command its scripts run;
// and always the sound commands (sound_line).
void observe(const script::Script* script, script::trace_hooks::CommandKind kind, uint32_t name, uint32_t object,
             script::Struct* args)
{
    using script::trace_hooks::CommandKind;
    if (kind != CommandKind::kStart && is_sound_command(name)) {
        sound_line(script, name, object, args);
    }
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

bool watching(uint32_t ident) { return on() && window().until != 0U && frame() <= window().until && window().ident == ident; }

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
