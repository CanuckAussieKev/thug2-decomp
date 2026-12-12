// NOT ORIGINAL - [debug] music_log (engine/audio/music_log.h).

#include "engine/audio/music_log.h"

#include <cstdint>
#include <string>

#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/qb.h"
#include "engine/sys/mlp.h"
#include "base/core/format.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace audio::music_log {

namespace {

std::string name_of(uint32_t checksum)
{
    const char* name = script::kept_qb_name(checksum);
    if (!name) {
        name = script::look_up_hash_name(checksum);
    }
    return name ? std::string(name) : text::format("%08X", checksum);
}

// The scripts it runs in, innermost first ("a < b < c": a called by b, called by c).
std::string scripts_of(script::Context context)
{
    if (!context) {
        return "code";
    }
    const script::Script* script = context.script();
    std::string text = name_of(script->script_title());
    const auto frames = script->call_stack();
    for (int depth = script->call_depth() - 1; depth >= 0; --depth) {
        if (static_cast<size_t>(depth) >= frames.size()) {
            continue;
        }
        text += " < " + name_of(frames[static_cast<size_t>(depth)].script_id_);
    }
    return text;
}

} // namespace

bool on()
{
    static build_info::LiveInt switch_on{"debug", "music_log", 0};
    return switch_on.on();
}

void pause_command(bool music, int value, script::Context context, bool before, bool after)
{
    if (!on()) {
        return;
    }
    get_log("music-log: f=%u %s %d in %s - %s %s -> %s", frame_loop::frames_run(), music ? "PauseMusic" : "PauseStream", value,
            scripts_of(context).c_str(), music ? "music" : "streams", before ? "paused" : "playing", after ? "paused" : "playing");
}

void track_started(const char* name)
{
    if (!on()) {
        return;
    }
    get_log("music-log: f=%u track %s starts", frame_loop::frames_run(), name ? name : "(none)");
}

} // namespace audio::music_log
