// NOT ORIGINAL (round TWINTH29) - the source games' script commands THUG2 hasn't (source_commands.h).
#include "game/skate/source_commands.h"

#include <array>
#include <cstdint>

#include "base/core/checksums.h"
#include "engine/audio/music_api.h"
#include "engine/audio/stream.h"
#include "engine/objects/entity.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/goals/goal_minigame.h"
#include "game/rider/rider.h"
#include "game/skate/skate_module.h"
#include "platform/run_log.h"

namespace source_commands {

namespace {

const uint32_t kEnd = checksums::hash_from_text("End");

// THPS4's DebugFn flags (0x00AB752C, 0x00AB752D)
struct State {
    bool bouncy_far_suspension = false; // (0x00AB752C: 8123 sets it, 8124 clears it)
    bool debug_second = false;          // (0x00AB752D: 765 sets it, 766 clears it)
};
State& state()
{
    static State s;
    return s;
}

// AttachToSkater [End] - THPS3.exe 0x00425100: the running script's object (+0x38C) becomes the skater (0x004384D0: the
// skate module's current skater), or with End none. What the script runs after it runs on that object: its member
// calls go to the skater (THPS3's interpreter 0x00427B2B calls the member on +0x38C; with none it does nothing). THPS3's
// competition scripts attach to the skater around their skater commands (comp_scripts.qb Comp_Wait_RunStart_setup,
// judges.qb placing_screen). Always true.
bool cfunc_attach_to_skater(script::Struct* params, script::Context context)
{
    if (!context) {
        return true;
    }
    if (params->has_bare_flag(kEnd)) {
        context.entity().get_release();
        return true;
    }
    modules::Skate* skate = modules::Skate::sole();
    context.entity().assign_value(skate != nullptr ? skate->get_home_rider() : nullptr);
    return true;
}

// StreamIsAvailable [<channel>] - THPS3.exe 0x00417680: with a channel number, whether that stream channel is free
// (0x004C71B0: a number past the platform's channels, 0x004C71A0, is not; a channel is free unless its stream is
// playing, 0x00407D70); without one, whether a stream could start (0x004C7260 - true whenever the script global it
// looks for first, 0x62DF9442, is undefined, as it is in THPS3's data). False while streamed sound is off (no sound
// system: 0x004C7260 / 0x004C71B0's first test). The channels are the engine's (audio::stream_slots), as THPS3 asked its
// own platform's. THPS3's skate shop asks it before each of its people's lines (jku_scripts.qb JKU_SkateShop_SSState...).
bool cfunc_stream_is_available(script::Struct* params, script::Context /*context*/)
{
    if (audio::streams_off()) {
        return false;
    }
    int channel = 0;
    if (!params->fetch_int_value(0U, &channel, 0)) {
        return true;
    }
    if (channel < 0 || channel >= audio::kStreamSlots) {
        return false;
    }
    return !audio::stream_slots().at(static_cast<size_t>(channel)).get_playing();
}

// DebugFn <n> - THPS4.exe 0x00511C60: prints "debug fn <n>", and 8123 / 8124 set / clear the flag 0x00AB752C (bouncy
// objects made meanwhile suspended at 2.5 x their distance - bouncy_far_suspension), 765 / 766 the flag 0x00AB752D
// (read by THPS4's pause handling 0x0050491A and its renderer 0x00540C31). Always true. THPS4's San Francisco
// security-guard goal and its goal rewards / save menus call it.
bool cfunc_debug_fn(script::Struct* params, script::Context /*context*/)
{
    int n = 0;
    params->fetch_int_value(0U, &n, 1);
    get_log("debug fn %d", n);
    State& s = state();
    switch (n) {
    case 8123:
        s.bouncy_far_suspension = true;
        break;
    case 8124:
        s.bouncy_far_suspension = false;
        break;
    case 765:
        s.debug_second = true;
        break;
    case 766:
        s.debug_second = false;
        break;
    default:
        break;
    }
    return true;
}

// StartRecordingAfresh / ReplayRecordSimpleScriptCall scriptname=<s> [skaterscript] - THPS4.exe 0x0053B840 /
// 0x0053B290: its replay's recording begun again (the replay's buffers and dummies cleared, recording on) and a script
// call written into the recording (only while recording). The engine has no replay (THUG2 records none and plays none -
// RunningReplay is always false): nothing to record into. Both answer true, as THPS4's recording ones do.
bool cfunc_replay_recording(script::Struct* /*params*/, script::Context /*context*/) { return true; }

} // namespace

bool bouncy_far_suspension() { return state().bouncy_far_suspension; }

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "AttachToSkater", .function = &cfunc_attach_to_skater},        // (THPS3)
        {.name = "StreamIsAvailable", .function = &cfunc_stream_is_available},  // (THPS3)
        {.name = "DebugFn", .function = &cfunc_debug_fn},                       // (THPS4)
        {.name = "StartRecordingAfresh", .function = &cfunc_replay_recording},  // (THPS4)
        {.name = "ReplayRecordSimpleScriptCall", .function = &cfunc_replay_recording}, // (THPS4)
        // (THPS4: its minigames' cash, 0x004F2860, under THPS4's own name - the career copy's scripts call it as
        // PortedCareer_AwardMinigameCash, thps4_minigames.ts; free skate's object scripts - Canada's targets, the Zoo's
        // poop, School's wire ride - by THPS4's name. False unless the minigame goal is there and paid: in free skate
        // none is, as THPS4's 0x004FA680 finds none outside its career)
        {.name = "GoalManager_AwardMinigameCash", .function = &goals::cfunc_award_minigame_cash},
    });
    script::install_script_functions(kFunctions);
}

} // namespace source_commands
