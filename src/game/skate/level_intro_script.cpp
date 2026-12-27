// NOT ORIGINAL (round T3INTRO) - THPS3's level intro script: level_intro_script.h has what THPS3.exe does and where.
#include "game/skate/level_intro_script.h"

#include <cstdint>

#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/objects/entity.h"
#include "engine/objects/movie_manager.h"
#include "game/front_end/front_end.h"
#include "game/rider/rider.h"
#include "game/rider/skater_camera_component.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module.h"
#include "platform/run_log.h"

namespace ported_career::level_intro {

namespace {

const uint32_t kTarget = checksums::hash_from_text("target");
const uint32_t kShouldRunIntroCamera = checksums::hash_from_text("should_run_intro_camera");

struct State {
    uint32_t last_level{};            // THPS3's +0x498: the load script of the level loaded last
    bool due{};                       // +0x490: run the level's intro (ShouldRunIntroScript answers it once)
    script::Script* script{};         // +0x494: the intro script (null: none)
    uint32_t script_name{};           // (for the log)
    bool suppressed{};                // (NOT ORIGINAL: suppress_for_twin)
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

// The intro script deleted (THPS3: 0x004275F0 then the free - in IntroScriptFinished, the level's cleanup).
void drop_script()
{
    State& s = state();
    if (s.script != nullptr) {
        script::host().destroy(s.script);
        s.script = nullptr;
        s.script_name = 0;
    }
}

// THPS3's skater camera updated once after the intro script's first step (SpawnLevelScript: skater +0x883C ->
// 0x004B8840(0), one ordinary frame of it), so a camera the step started is in place in this frame. THPS3's skater camera
// is THUG2's two: its chase camera (the camera object's SkaterCamera component, RiderChaseView - one frame of it) and,
// for its camera animations (its mode 0xE, PlaySkaterCamAnim 0x0041CBC0 -> 0x004BA6D0), the skate module's camera movies
// (THUG2's PlaySkaterCamAnim) - ticked and their camera chosen as the skate module's frame does (tick_movie_camera).
// THUG2's frame had already run both before the scripts (its task order: the skate module's logic 0, the objects -900,
// the front end's scripts -2000 - the highest first), so without this a camera the step started showed a frame late.
void update_skater_camera(modules::Skate* skate)
{
    constexpr uint32_t kSkaterCameraModule = 0x5E43A604; // SkaterCamera (the camera object's component)
    objects::Rider* skater = skate->get_home_rider();
    objects::Entity* camera = skater != nullptr ? skater->get_skater_camera() : nullptr;
    auto* view = camera != nullptr ? core::down_cast<objects::RiderChaseView>(
                                         core::down_cast<objects::GameEntity>(camera)->fetch_module(kSkaterCameraModule))
                                   : nullptr;
    if (view != nullptr && (view->flag_bits() & objects::kComponentFlagSuspended) == 0U) {
        view->tick_frame();
    }
    if (!objects::simulation_halted() && objects::view_mode() == 0) {
        skate->tick_movie_camera();
    }
}

} // namespace

void level_loading(uint32_t level)
{
    State& s = state();
    drop_script(); // (THPS3's cleanup ran before the load)
    s.due = s.last_level != level;
    s.last_level = level;
}

void level_tidied() { drop_script(); }

void suppress_for_twin(bool on) { state().suppressed = on; }

// THPS3's ShouldRunIntroScript (0x00422AD0).
bool cfunc_should_run_intro_script(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    const modules::FrontEnd* front_end = modules::front_end_instance().get();
    if (!goals::game_mode()->is_true(kShouldRunIntroCamera) || (front_end != nullptr && front_end->is_paused()) ||
        s.suppressed) {
        s.due = false;
    }
    // (THPS3 also clears it while a replay plays back - DAT_00850BC0 & 6: THUG2 plays none)
    const bool due = s.due;
    s.due = false;
    return due;
}

// THPS3's SpawnLevelScript target=<field> (0x00422620): the level's <field> script, its first Update now. True.
bool cfunc_spawn_level_script(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    uint32_t target = 0;
    params->read_hash_value(kTarget, &target, 1);
    modules::Skate* skate = modules::Skate::sole();
    script::Struct* level = script::read_sub_struct(skate->level_params());
    uint32_t name = 0;
    if (level == nullptr || !level->read_hash_value(target, &name, 0) || name == 0U) {
        return true; // (THPS3: the level's entry names no such script - nothing spawned, no line)
    }
    // (THPS3 writes the new one over a script still held, which then never runs again: let go of here)
    drop_script();
    script::Script* intro = script::host().create();
    if (intro == nullptr) {
        get_log("intro script: ERROR - no script for %s", script::find_checksum_name_or_unknown(name));
        return true;
    }
    s.script = intro;
    s.script_name = name;
    // (find_checksum_name_or_unknown answers in one shared buffer: one name a line)
    get_log("intro script: launching %s", script::find_checksum_name_or_unknown(name));
    get_log("intro script: (the level structure %s's", script::find_checksum_name_or_unknown(skate->level_params()));
    get_log("intro script:  %s)", script::find_checksum_name_or_unknown(target));
    script::host().bind_script(intro, name, nullptr, skate->get_home_rider());
    script::host().tick_frame(intro);
    update_skater_camera(skate);
    get_log("intro script: %s launched", script::find_checksum_name_or_unknown(name));
    return true;
}

// THPS3's IntroScriptFinished (0x00422BA0 -> 0x00437C10).
bool cfunc_intro_script_finished(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    if (s.script == nullptr) {
        get_log("intro script: none");
        return true;
    }
    if (script::host().tick_frame(s.script) != script::ScriptOutcome::kFinished) {
        return false;
    }
    get_log("intro script: %s finished", script::find_checksum_name_or_unknown(s.script_name));
    drop_script();
    return true;
}

} // namespace ported_career::level_intro
