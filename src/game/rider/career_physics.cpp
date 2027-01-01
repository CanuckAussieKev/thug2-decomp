// NOT ORIGINAL (round CAREERPHYSICS) - a ported career's skater physics (game/rider/career_physics.h).

#include "base/maths/x87.h"
#include "base/maths/speed_units.h"
#include "game/rider/career_physics.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "base/maths/mat4.h"
#include "base/maths/random.h"
#include "base/maths/vec4.h"
#include "engine/gfx/anim_blend.h"
#include "engine/gfx/cas_options.h"
#include "engine/objects/anim_movies.h"
#include "engine/objects/camera_util.h"
#include "engine/objects/collision_component.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/dormancy.h"
#include "engine/objects/entity.h"
#include "engine/objects/game_hooks.h"
#include "engine/objects/input_component.h"
#include "engine/objects/motion.h"
#include "engine/objects/path_follower.h"
#include "engine/objects/signal.h"
#include "engine/objects/tracker.h"
#include "engine/render/collision_state.h"
#include "engine/sound/sfx.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/token_reader.h"
#include "engine/sound/surface_kind.h"
#include "engine/sys/stopwatch.h"
#include "game/skate/career.h"
#include "game/skate/career_cheats.h"
#include "game/skate/preload_cfuncs.h"
#include "game/skate/skate_module.h"
#include "game/rider/finalize_physics.h"
#include "game/rider/rider.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace skater::career_physics {

namespace {

constexpr uint32_t kSkaterPhysics = 0x8CBC89DD; // skater_physics
constexpr uint32_t kTrick = 0x270F56E1;         // Trick (the component type)
constexpr uint32_t kPedLogic = 0x6EFDDFB8;      // PedLogic (the component type: THUG2's ped AI)

constexpr size_t kDifferenceCount = static_cast<size_t>(EngineDifference::kCount);
// The profile's `engine` flags (the pipeline's career_physics.ts writes the converter's PHYSICS_ENGINE there).
constexpr std::array<const char*, kDifferenceCount> kDifferenceNames = {{
    "wobble_from_manual_params",
    "no_robot_rail",
    "speed_cap_whole_velocity",
    "air_jump_only_in_vert_air",
    "air_lean_in_vert_air",
    "upright_at_any_tilt",
    "bash_counts_every_press",
    "no_brake_while_turning",
    "wallride_no_top_landing",
    "air_spin_before_lean",
    "break_vert_keeps_up_speed",
    "vert_wall_no_lowering",
    "vert_wall_any_normal",
    "air_step_up_when_rising",
    "no_air_side_collision",
    "ceiling_onto_hit",
    "ceiling_unit_off_hit",
    "bonk_backs_off_wall",
    "no_air_ledge_snap",
    "wallride_while_tricking",
    "wall_lean_push_right_time",
    "side_feelers_every_side",
    "wall_ahead_onto_hit",
    "wall_bounce_always_flails",
    "no_rail_corner_transfer",
    "rail_leaves_at_any_face",
    "no_rail_feeler_going_on",
    "rail_overshoot_always_carried",
    "regrind_any_alignment",
    "no_rail_end_distance_check",
    "lip_facing_up_by_allow_angle",
    "rail_velocity_not_levelled",
    "rail_snap_straight_down_unaligned",
    "same_grind_whole_rail",
    "balance_start_by_kind_only",
    "adjust_balance_manual_only",
    "balance_cleared_at_reset",
    "exception_ends_balance",
    "bonk_no_object_push",
    "ground_turn_float_rate",
    "ground_snap_acos_unclamped",
    "upright_while_rotating",
    "spine_lean",
    "turns_before_grind",
    "turn_fixed_rate",
    "flip_mirrors_pose",
    "cheat_frame_time",
    "cheat_slomo",
    "script_after_tricks",
    "wait_since_start",
    "wait_whole_ms",
    "ground_step_runs_on",
    "renderware_collision",
    "ground_kept_at_contact",
    "uber_frig_straight_back",
    "ground_backwards_undoes_turn",
    "turn_angle_acos_unclamped",
    "play_anim_steps_at_once",
    "bash_sets_speed",
    "turn_angle_in_place",
    "gravity_after_spin",
    "static_world_only",
    "exceptions_at_object_step",
    "ped_ai_own_streams",
    "jump_speed_before_take_off",
    "terrain_sound_own_streams",
    "cam_anim_skip_by_skater_input",
    "random_seed_at_run_start",
    "anim_wait_keeps_other_waits",
    "frame_end_feeler_plumb",
    "friction_in_doubles",
    "sparks_end_off_the_rail",
    "goals_after_objects",
    "goal_timers_off_run_clock",
    "landing_frame_keeps_ground_gaps",
    "lip_start_rides_object",
    "object_exists_reads_id_zero",
    "object_sound_range_from_wave",
    "balance_ramped_safe_push",
    "stats_bail_reset_ungated",
    "wait_frames_in_sixtieths",
    "wait_frame_sync",
    "turn_angle_sums_xyz",
    "bash_kept_at_reset",
    "wallride_no_wall_above_test",
    "wallride_no_min_speed",
    "wallride_no_ceiling",
    "wallride_left_in_place",
    "no_free_revert",
    "manual_keeps_braking",
    "straight_down_stop_any_air",
    "balance_buttons_current",
    "grind_start_no_coin_toss",
    "bonk_sound_every_bonk",
    "deflect_copies_display",
    "rail_feeler_move_from_frame_start",
    "corner_feeler_one_lift",
    "skitch_keeps_to_ground",
    "wallride_object_change_skate_off",
    "landing_step_up_no_ride_timer",
    "vert_wall_follow_while_riding",
    "recover_during_spine",
    "anim_wait_unclamped",
    "lip_start_no_gap_scan",
    "balance_frame_scale_last",
    "wallplant_press_tested_last",
    "wallplant_while_tricking",
    "no_late_wallplant",
    "wallride_right_after_wallplant",
    "turn_round_keeps_flip",
    "no_shoulder_spin_delay",
    "spin_buttons_independent",
    "vert_target_feeler_from_point",
    "balance_same_type_only",
    "walk_ground_control_scalar",
    "walk_acid_drop_at_once",
    "walk_rotate_upright_on_dismount",
    "walk_uber_frig_stops",
    "ground_turn_ramp_divides",
    "walk_air_steer_keeps_speed",
    "camera_blend_rounds_frame",
    "walk_camera_settles_closer",
    "walk_camera_swing_rounded",
    "rail_jump_triggers_once",
    "wait_anim_time_divides",
    "vert_wall_turned_face_lost",
    "line_triangle_sums_in_axis_order",
    "square_up_dots_sum_y_x_z",
    "vector_sums_x_y_z",
    "friction_rate_first",
    "acos_in_double",
    "random_range_divides",
    "mph_in_steps",
    "axis_angle_from_stored_cosine",
    "acid_drop_ease_scale_first",
    "new_objects_update_same_frame",
    "collision_two_updates_late",
    "friction_along_direction",
    "align_dot_sums_y_z_x",
    "align_velocity_at_any_speed",
    "wall_deflect_float_sine",
    "normal_blend_frames_first",
    "turn_last_step_through_rate",
    "turn_angle_dot_x_y_z",
    "side_collision_any_state",
    "side_push_distance_x_y_z",
    "path_lengths_x_y_z",
    "path_arc_radius_short_first",
    "node_angles_z_x_y",
    "hover_spread_fixed",
    "preselect_by_redraw",
    "square_up_while_paused",
    "suspend_as_source",
    "random_part_by_redraw",
    "level_reset_at_run_start",
    "stick_to_ground_at_once",
    "goal_clock_is_run_clock",
    "first_update_by_class",
    "hover_on_ms_clock",
    "profile_equals_as_source",
    "skater_after_level_nodes",
    "path_step_divides_by_heading",
    "path_corner_carry",
    "game_object_script_first",
    "chase_camera_one_probe",
    "chase_camera_last_drawn_matrix",
    "viewer_noted_after_objects",
}};

struct Profile {
    script::StructPtr values = script::make_struct();    // the profile (a copy of the career's `physics`)
    script::StructPtr structure = script::make_struct(); // skater_physics with the profile's values on top
    std::array<bool, kDifferenceCount> differences{};    // the profile's `engine` flags (read every frame: kept)
    bool in_use = false;
};

Profile& state()
{
    static core::NoDestroy<Profile> instance;
    return instance.get();
}

// (round PHYS12) kPlayAnimStepsAtOnce's rule: every object (THPS3.exe steps in the animation's own play).
bool any_play_steps_at_once(objects::GameEntity* /*owner*/) { return true; }

// (round T4DIFFS1) kAnimWaitUnclamped's rule: the local skater's waits (its game's only WaitAnim was the skater's).
bool skater_anim_wait_unclamped(objects::GameEntity* owner) { return owner != nullptr && owner->is_local_skater() != 0U; }

// (round PHYS17) kExceptionsAtObjectStep's rule: an object's own script (round PHYS18: every object's - THPS3's objects
// all have the exception step: the skater's at 0x004A8B22, run_skater_exception_step; the others' at 0x0048B661,
// object_exception_step). A script of no object has no exceptions to wait.
bool object_exception_waits(script::Script* script)
{
    const objects::Entity* object = script->entity().get_pull();
    return object != nullptr && object->own_script() == script &&
           dynamic_cast<const objects::GameEntity*>(object) != nullptr;
}

// (round PHYS18) kExceptionsAtObjectStep's step for every object but the local skater (whose step comes in its update,
// after the rail and lip test: run_skater_exception_step): at the end of its frame. THPS3's moving objects
// (0x0048B630, from 0x00489410 / 0x004891C0 / 0x00494ED0) update their script (0x00427940), test their radii (0x0048F5B0:
// SkaterInRadius / SkaterOutOfRadius posted), run the exception step (+0x2C, 0x0048F820) and then move; ours' radius
// events come from the ObjectProximity component, so the step after the components runs them the frame they're posted,
// as THPS3's (a newly bound script's moves start the next frame: one frame after THPS3's). In table order (THPS3's
// object records are in the order they were set).
void object_exception_step(objects::GameEntity* object)
{
    if (object->is_local_skater() != 0U) {
        return;
    }
    script::Script* script = static_cast<objects::Entity*>(object)->own_script();
    if (script != nullptr && script->signal_routes() != nullptr) {
        script->signal_routes()->run_triggered(script, nullptr);
    }
}

// (round PHYS19) kPedAiOwnStreams' streams: the stand-ins' own, seeded as the game seeds its own at start-up
// (maths::seed_random - the same constants) when the profile comes into use, so a career's stand-ins draw the same
// sequence each time it starts.
constexpr uint32_t kStandInSeed = 0;
maths::RandomStreams& stand_in_streams()
{
    static maths::RandomStreams streams = maths::seeded_streams(kStandInSeed);
    return streams;
}

// (round PHYS20) kTerrainSoundOwnStreams' streams: the terrain sound choice's own, seeded as the stand-ins' when the
// profile comes into use.
maths::RandomStreams& terrain_sound_streams()
{
    static maths::RandomStreams streams = maths::seeded_streams(kStandInSeed);
    return streams;
}

// The object a draw is made for: the running script's (a script runs on an object's behalf whichever object's frame is
// running - an event's handler, a spawned script), else the object whose frame is running.
objects::Entity* drawing_object()
{
    if (script::Script* script = script::get_running_script()) {
        return script->entity().get_pull();
    }
    return objects::GameEntity::ticking();
}

// kPedAiOwnStreams' stream router: the stand-ins' streams for an object with THUG2's ped AI (the PedLogic component).
maths::RandomStreams* ped_ai_streams()
{
    auto* object = dynamic_cast<objects::GameEntity*>(drawing_object());
    if (object == nullptr || object->fetch_module(kPedLogic) == nullptr) {
        return nullptr;
    }
    static bool logged = false;
    if (!logged) {
        logged = true;
        get_log("career physics: a stand-in's ped AI (object %08x) draws from its own random streams", object->ident());
    }
    return &stand_in_streams();
}

// (round PHYS21) kCamAnimSkipBySkaterInput's gate: the local skater's input on - neither DisablePlayerInput nor
// NetDisablePlayerInput (THPS4.exe 0x004B34F0 tests +0x97A and +0x97B). No local skater: no skip.
bool skater_input_on()
{
    const auto* skater = static_cast<const objects::Rider*>(objects::game_hooks().home_rider());
    const objects::PadInputModule* input = skater != nullptr ? skater->pad_input() : nullptr;
    return input != nullptr && !input->disabled() && !input->net_disabled();
}

} // namespace

void use(script::Struct* profile, uint32_t career)
{
    Profile& p = state();
    // (round CAREERFIX) a career that ran the game in its cheat's slow motion gives it back at normal speed, as its game
    // did when the cheat went off (kCheatSlomo): THUG2 reads no such cheat
    if (p.in_use && core::at(p.differences, static_cast<size_t>(EngineDifference::kCheatSlomo)) &&
        frame_clock::get_time_scale() == fetch_float(checksums::hash_from_text("slomo_speed"))) {
        frame_clock::set_slomo(1.0F);
    }
    p.values->get_clear();
    p.structure->get_clear();
    p.differences = {};
    p.in_use = profile != nullptr;
    objects::GameEntity::set_late_script_test(p.in_use ? &skater_script_after_tricks : nullptr);
    script::set_timed_wait_rule(script::TimedWaitRule::kOriginal); // (round PHYSFIX: the profile's below)
    script::set_wait_frames_rule(script::WaitFramesRule::kOriginal); // (round T1BAIL: the profile's below)
    script::set_wait_frame_sync(false);                              // (round T1DIFFS1: the profile's below)
    render::set_collision_maths(render::CollisionMaths::kThug2);   // (round PHYS7: the profile's below)
    maths::set_square_up_sums(maths::SquareUpSums::kZyx);           // (round TWIN14: the profile's below)
    maths::set_vector_sums(maths::VectorSums::kThug2);              // (round TWIN15: the profile's below)
    maths::set_acos_in_double(false);                               // (round TWIN17: the profile's below)
    maths::set_node_angles_zxy(false);                              // (round TWINTH18: the profile's below)
    script::set_random_range_divides(false);                        // (round TWIN19: the profile's below)
    maths::set_mph_in_steps(false);                                 // (round TWIN19: the profile's below)
    maths::set_axis_angle_from_stored_cosine(false);                // (round TWIN19: the profile's below)
    gfx::set_play_steps_at_once(nullptr);                          // (round PHYS12: the profile's below)
    gfx::set_anim_wait_keeps_other_waits(false);                   // (round T4DIFFS1: it outlived the career)
    gfx::set_anim_wait_unclamped(nullptr);                         // (round T4DIFFS1: the profile's below)
    gfx::set_anim_times_divide(false);                             // (round TWIN7PHYS: the profile's below)
    objects::set_exception_wait_rule(nullptr);                     // (round PHYS17: the profile's below)
    objects::GameEntity::set_exception_step(nullptr);              // (round PHYS18: the profile's below)
    maths::set_stream_router(nullptr);                             // (round PHYS19: the profile's below)
    surface_kind::set_choice_streams(nullptr);                     // (round PHYS20: the profile's below)
    objects::set_cam_anim_skip_gate(nullptr);                      // (round PHYS21: the profile's below)
    objects::set_object_exists_reads_id_zero(false);               // (round LIONS2: the profile's below)
    objects::set_new_objects_update_same_frame(false);             // (round TWINTH9: the profile's below)
    objects::set_first_update_by_class(objects::FirstUpdateRule::kWhole); // (round TWINTH23: the profile's below)
    objects::set_skater_after_level_nodes(false);            // (round TWINTH27: the profile's below)
    objects::set_path_step_divides(false);                   // (round TWINTH28: the profile's below)
    objects::set_path_corner_carry(false);                   // (round TWINTH28: the profile's below)
    sound::AudioMixer::set_object_sound_range_from_wave(false);    // (round SOUNDDROP: the profile's below)
    // (round PHYS8 / PHYS9) the game thread's x87 maths is at 24 bits in every mode - THPS3's RenderWare and THPS4's
    // Direct3D 8 device set it as THUG2's Direct3D 9 one did (base/maths/fpu_precision.h): nothing to change here
    if (!p.in_use) {
        if (career != 0U) {
            get_log("career physics: THUG2's skater physics back (career %08x ended)", career);
        }
        return;
    }
    p.values->append_structure_if_any(profile);
    // (THUG2's skater_physics first - the members the source game has no value for keep THUG2's -, the profile's on top)
    p.structure->append_structure_if_any(script::read_sub_struct(kSkaterPhysics));
    p.structure->append_structure_if_any(profile);
    int count = 0;
    for (script::Component* c = p.values->step_to_entry(nullptr); c; c = p.values->step_to_entry(c)) {
        ++count;
    }
    get_log("career physics: career %08x's skater physics in use (%d values of its game's physics.qb)", career, count);
    script::Struct* engine = nullptr;
    if (p.values->read_sub_struct(checksums::hash_from_text("engine"), &engine, 0) && engine) {
        for (size_t i = 0; i < kDifferenceCount; ++i) {
            const char* name = core::at(kDifferenceNames, i);
            core::at(p.differences, i) = engine->has_bare_flag(checksums::hash_from_text(name));
            if (core::at(p.differences, i)) {
                get_log("career physics: its game's engine: %s", name);
            }
        }
    }
    // (round PHYSFIX: its scripts' timed waits counted as its game counted them)
    script::set_timed_wait_rule(differs(EngineDifference::kWaitSinceStart) ? script::TimedWaitRule::kSinceStart
                                : differs(EngineDifference::kWaitWholeMs)  ? script::TimedWaitRule::kWholeMs
                                                                           : script::TimedWaitRule::kOriginal);
    // (round T1BAIL: and Wait n frames' milliseconds worked out as its game worked them)
    script::set_wait_frames_rule(differs(EngineDifference::kWaitFramesInSixtieths) ? script::WaitFramesRule::kSixtieths
                                                                                   : script::WaitFramesRule::kOriginal);
    // (round T1DIFFS1: Wait 999 frames a frame sync where its game made it one)
    script::set_wait_frame_sync(differs(EngineDifference::kWaitFrameSync));
    // (round PHYS12: an animation played stepped at once as its game stepped it)
    gfx::set_play_steps_at_once(differs(EngineDifference::kPlayAnimStepsAtOnce) ? &any_play_steps_at_once : nullptr);
    // (round PHYS25: a WaitAnim the script left behind forgotten, as its game forgot it)
    gfx::set_anim_wait_keeps_other_waits(differs(EngineDifference::kAnimWaitKeepsOtherWaits));
    // (round T4DIFFS1: the skater's WaitAnim past its animation's end, as its game waited)
    gfx::set_anim_wait_unclamped(differs(EngineDifference::kAnimWaitUnclamped) ? &skater_anim_wait_unclamped : nullptr);
    // (round TWIN7PHYS: WaitAnim's time divided as its game divided it)
    gfx::set_anim_times_divide(differs(EngineDifference::kWaitAnimTimeDivides));
    // (round PHYS17: the skater's exceptions run at its exception step, as its game ran them)
    // (round PHYS18: every object's)
    objects::set_exception_wait_rule(differs(EngineDifference::kExceptionsAtObjectStep) ? &object_exception_waits : nullptr);
    objects::GameEntity::set_exception_step(differs(EngineDifference::kExceptionsAtObjectStep) ? &object_exception_step
                                                                                              : nullptr);
    // (round PHYS19: the stand-ins' ped AI drawing from streams of their own, its game's streams left to its own code)
    if (differs(EngineDifference::kPedAiOwnStreams)) {
        stand_in_streams() = maths::seeded_streams(kStandInSeed);
        maths::set_stream_router(&ped_ai_streams);
    }
    // (round PHYS20: a terrain sound chosen without a draw from its game's streams, as its game chose one)
    if (differs(EngineDifference::kTerrainSoundOwnStreams)) {
        terrain_sound_streams() = maths::seeded_streams(kStandInSeed);
        surface_kind::set_choice_streams(&terrain_sound_streams());
        get_log("career physics: terrain sounds are chosen from their own random streams");
    }
    // (round LIONS2: ObjectExists without an id looking up id 0, as its game's did)
    objects::set_object_exists_reads_id_zero(differs(EngineDifference::kObjectExistsReadsIdZero));
    // (round TWINTH9: an object made after the frame's object walk updated in that frame, as its game updated it)
    objects::set_new_objects_update_same_frame(differs(EngineDifference::kNewObjectsUpdateSameFrame));
    // (round TWINTH12: an object's collision where its model was drawn, two of its updates late, as its game placed it)
    objects::set_collision_two_updates_late(differs(EngineDifference::kCollisionTwoUpdatesLate));
    // (round SOUNDDROP: an object's sound started from its wave's range, as its game's did)
    sound::AudioMixer::set_object_sound_range_from_wave(differs(EngineDifference::kObjectSoundRangeFromWave));
    // (round PHYS21: a skippable camera animation skipped through the skater's pad, as its game did)
    objects::set_cam_anim_skip_gate(differs(EngineDifference::kCamAnimSkipBySkaterInput) ? &skater_input_on : nullptr);
    // (round PHYS7: its collision's line-triangle maths as its game's)
    // (round TWIN14: or THUG2's test in its game's order of operations)
    render::set_collision_maths(differs(EngineDifference::kRenderWareCollision) ? render::CollisionMaths::kRenderWare
                                : differs(EngineDifference::kLineTriangleSumsInAxisOrder)
                                    ? render::CollisionMaths::kThug1
                                    : render::CollisionMaths::kThug2);
    // (round TWIN14: its matrix square-up's dot products in its game's order)
    maths::set_square_up_sums(differs(EngineDifference::kSquareUpDotsSumYXZ) ? maths::SquareUpSums::kYxz
                                                                             : maths::SquareUpSums::kZyx);
    // (round TWIN15: its vector library's sums in its game's order)
    maths::set_vector_sums(differs(EngineDifference::kVectorSumsXyz) ? maths::VectorSums::kXyz
                                                                     : maths::VectorSums::kThug2);
    // (round TWINTH13: its vector align's dot product in its game's order)
    maths::set_align_dot_yzx(differs(EngineDifference::kAlignDotSumsYzx));
    // (round TWINTH18: a node's Angles composed in its game's order - its skater, objects and cars)
    maths::set_node_angles_zxy(differs(EngineDifference::kNodeAnglesZxy));
    // (round TWIN17: its C runtime's acos)
    maths::set_acos_in_double(differs(EngineDifference::kAcosInDouble));
    // (round TWIN19: its scripts' RandomRange)
    script::set_random_range_divides(differs(EngineDifference::kRandomRangeDivides));
    maths::set_mph_in_steps(differs(EngineDifference::kMphInSteps));
    maths::set_axis_angle_from_stored_cosine(differs(EngineDifference::kAxisAngleFromStoredCosine));
    // (round TWINTH16: its path follower's lengths and arc radius as its game worked them)
    objects::set_path_lengths_by_helper(differs(EngineDifference::kPathLengthsXyz));
    objects::set_path_radius_short_first(differs(EngineDifference::kPathArcRadiusShortFirst));
    // (round TWINTH18: Obj_Hover's period spread as its game drew it)
    objects::set_hover_spread_fixed(differs(EngineDifference::kHoverSpreadFixed));
    // (round TWINTH19: the random pedestrians' parts preselected as its game drew them)
    commands::set_preselect_by_redraw(differs(EngineDifference::kPreselectByRedraw));
    // (round TWINTH19: the skater's matrices squared up while PausePhysics holds it, as its game did)
    objects::set_square_up_while_paused(differs(EngineDifference::kSquareUpWhilePaused));
    // (round TWINTH19: moving objects' and peds' updates suspended by distance as its game did)
    objects::set_suspend_as_source(differs(EngineDifference::kSuspendAsSource));
    // (round TWINTH20: the random pedestrians' parts drawn at their creation as its game drew them)
    objects::set_random_part_by_redraw(differs(EngineDifference::kRandomPartByRedraw));
    // (round TWINTH22: an object stuck to the ground put on it at once, as its game did)
    objects::set_stick_to_ground_at_once(differs(EngineDifference::kStickToGroundAtOnce));
    // (round TWINTH23: an object's first update steps no script, as its game's)
    objects::set_first_update_by_class(differs(EngineDifference::kFirstUpdateByClass) ? objects::FirstUpdateRule::kByClass
                                       : differs(EngineDifference::kGameObjectScriptFirst)
                                           ? objects::FirstUpdateRule::kGameObjects
                                           : objects::FirstUpdateRule::kWhole);
    // (round TWINTH24: Obj_Hover's bob phased by the ms clock, as its game did)
    objects::set_hover_on_ms_clock(differs(EngineDifference::kHoverOnMsClock));
    // (round TWINTH27: the skater updated before the level's node objects, as its game's task list ran them)
    objects::set_skater_after_level_nodes(differs(EngineDifference::kSkaterAfterLevelNodes));
    // (round TWINTH28: a moving object's path step over its heading's dot, as its game's path tick divided it)
    objects::set_path_step_divides(differs(EngineDifference::kPathStepDividesByHeading));
    // (round TWINTH28: a corner's overshoot carried into the next straight, as its game's path tick kept it)
    objects::set_path_corner_carry(differs(EngineDifference::kPathCornerCarry));
}

bool skater_script_after_tricks(objects::GameEntity* object)
{
    if (!differs(EngineDifference::kScriptAfterTricks) || object->is_local_skater() == 0U) {
        return false;
    }
    const objects::ObjectModule* trick = object->fetch_module(kTrick);
    return trick != nullptr && (trick->flag_bits() & objects::kComponentFlagSuspended) == 0U;
}

void run_skater_exception_step(objects::GameEntity* skater)
{
    if (!differs(EngineDifference::kExceptionsAtObjectStep)) {
        return;
    }
    script::Script* script = static_cast<objects::Entity*>(skater)->own_script();
    if (script != nullptr && script->signal_routes() != nullptr) {
        // (the profile's exception_order: its game's skater exception list - THPS3.exe 0x004ABA60 makes the skater's
        // records in the order of its global `Exceptions`)
        script::Array* order = nullptr;
        state().values->fetch_list(checksums::hash_from_text("exception_order"), &order, 0);
        script->signal_routes()->run_triggered(script, order);
    }
}

maths::Mat4& update_start_display_matrix()
{
    static maths::Mat4 display{};
    return display;
}

void note_update_start_display(const maths::Mat4& display) { update_start_display_matrix() = display; }

const maths::Mat4& update_start_display() { return update_start_display_matrix(); }

namespace {
struct RunStartSeed {
    uint64_t last_start = 0; // the vblank count at the last run's start (0: start-up)
    bool keep = false;       // a recorded run's streams kept (keep_recorded_streams)
};
RunStartSeed& run_start_seed()
{
    static RunStartSeed seed;
    return seed;
}
} // namespace

void keep_recorded_streams(bool keep) { run_start_seed().keep = keep; }

void run_started()
{
    if (!differs(EngineDifference::kRandomSeedAtRunStart)) {
        return;
    }
    // (THPS3 cleared its count here in record and playback modes alike - 0x00408450's 0x00409B50 - and seeded with its
    // low 32 bits)
    RunStartSeed& r = run_start_seed();
    const uint64_t now = frame_clock::fetch_retrace_count();
    const auto seed = static_cast<uint32_t>(now - r.last_start);
    r.last_start = now;
    if (r.keep) {
        get_log("career physics: a recorded run plays - its random streams kept");
        return;
    }
    maths::seed_random(seed);
    get_log("career physics: the run's random streams seeded from the game clock (%u)", seed);
}

bool differs(EngineDifference difference)
{
    const Profile& p = state();
    return p.in_use && core::at(p.differences, static_cast<size_t>(difference));
}

namespace {
// THPS3.exe 0x0040FFB0's unit vector in place: x, y, z times 1 / the length when the length is above 0 (0x0058D744),
// each rounded to a float.
void unit_in_place(maths::Vec4& v)
{
    const maths::X87 length =
        maths::x87fn::sqrt(((maths::X87(v.x) * v.x) + (maths::X87(v.y) * v.y)) + (maths::X87(v.z) * v.z));
    if (length > 0.0) {
        const maths::X87 scale = 1.0 / length;
        v.x = static_cast<float>(scale * v.x);
        v.y = static_cast<float>(scale * v.y);
        v.z = static_cast<float>(scale * v.z);
    }
}

// THPS3.exe 0x0040FA20: v flattened onto the plane across the unit `normal` - the dot product kept unrounded, each part
// along the normal (x, y, z) rounded to a float before it is taken off, w's part taken off unrounded.
void flatten_in_place(maths::Vec4& v, const maths::Vec4& normal)
{
    const maths::X87 dot = ((maths::X87(normal.x) * v.x) + (maths::X87(v.z) * normal.z)) + (maths::X87(v.y) * normal.y);
    const auto along_x = static_cast<float>(dot * normal.x);
    const auto along_y = static_cast<float>(dot * normal.y);
    const auto along_z = static_cast<float>(dot * normal.z);
    v.x = static_cast<float>(maths::X87(v.x) - along_x);
    v.y = static_cast<float>(maths::X87(v.y) - along_y);
    v.z = static_cast<float>(maths::X87(v.z) - along_z);
    v.w = static_cast<float>(maths::X87(v.w) - (dot * normal.w));
}

// THPS3.exe 0x0040FFB0: the axis, then a and b, made unit / flat in place; the angle acos(a . b) unclamped (_CIacos),
// negative when (a x axis) . b is.
maths::X87 turn_around_axis_in_place(maths::Vec4& a, maths::Vec4& b, maths::Vec4& axis)
{
    unit_in_place(axis);
    flatten_in_place(a, axis);
    flatten_in_place(b, axis);
    unit_in_place(a);
    unit_in_place(b);
    const auto cx = static_cast<float>((maths::X87(a.z) * axis.y) - (maths::X87(a.y) * axis.z));
    const auto cy = static_cast<float>((maths::X87(a.x) * axis.z) - (maths::X87(a.z) * axis.x));
    const auto cz = static_cast<float>((maths::X87(axis.x) * a.y) - (maths::X87(a.x) * axis.y));
    // (NOT ORIGINAL, round TWINTH14: summed x, y, z in a career whose game had kTurnAngleDotXyz - THPS4.exe 0x004058B7)
    const maths::X87 dot = differs(EngineDifference::kTurnAngleDotXyz)
                               ? ((maths::X87(a.x) * b.x) + (maths::X87(a.y) * b.y)) + (maths::X87(a.z) * b.z)
                               : ((maths::X87(a.x) * b.x) + (maths::X87(a.z) * b.z)) + (maths::X87(b.y) * a.y);
    const maths::X87 angle = maths::x87fn::acos(dot);
    const maths::X87 side = ((maths::X87(cy) * b.y) + (maths::X87(cz) * b.z)) + (maths::X87(cx) * b.x);
    return side < 0.0 ? -angle : angle;
}

// (round T1DIFFS1) THUG.exe 0x00403820's unit vector in place: the squared length (y y + x x) + z z, its square root
// and 1 / it each stored as a float; x, y, z times that when the length is above 0, each stored.
void unit_in_place_xyz(maths::Vec4& v)
{
    const auto squared =
        static_cast<float>(((maths::X87(v.y) * v.y) + (maths::X87(v.x) * v.x)) + (maths::X87(v.z) * v.z));
    const auto length = static_cast<float>(maths::x87fn::sqrt(maths::X87(squared)));
    if (length > 0.0F) {
        const auto scale = static_cast<float>(1.0 / maths::X87(length));
        v.x = static_cast<float>(maths::X87(v.x) * scale);
        v.y = static_cast<float>(maths::X87(scale) * v.y);
        v.z = static_cast<float>(maths::X87(scale) * v.z);
    }
}

// (round T1DIFFS1) THUG.exe 0x00405AD0: v flattened onto the plane across `normal` - the dot product summed x, y, z and
// stored as a float, each part along the normal (x, y, z, w) stored, then taken off.
void flatten_in_place_xyz(maths::Vec4& v, const maths::Vec4& normal)
{
    const auto dot =
        static_cast<float>(((maths::X87(normal.x) * v.x) + (maths::X87(normal.y) * v.y)) + (maths::X87(normal.z) * v.z));
    const auto along_x = static_cast<float>(maths::X87(normal.x) * dot);
    const auto along_y = static_cast<float>(maths::X87(dot) * normal.y);
    const auto along_z = static_cast<float>(maths::X87(normal.z) * dot);
    const auto along_w = static_cast<float>(maths::X87(dot) * normal.w);
    v.x = static_cast<float>(maths::X87(v.x) - along_x);
    v.y = static_cast<float>(maths::X87(v.y) - along_y);
    v.z = static_cast<float>(maths::X87(v.z) - along_z);
    v.w = static_cast<float>(maths::X87(v.w) - along_w);
}

// (round T1DIFFS1) THUG.exe 0x00406150: the axis, then a and b, made unit / flat in place (0x0040615A-0x00406182); the
// cross product a x axis stored part by part, the dot a . b summed x, y, z and stored, clamped to [-1, 1], its acos
// (the C runtime's, 0x005F88D0) stored as a float, negative when (a x axis) . b, summed x, y, z, is.
maths::X87 turn_around_axis_in_place_xyz(maths::Vec4& a, maths::Vec4& b, maths::Vec4& axis)
{
    unit_in_place_xyz(axis);
    flatten_in_place_xyz(a, axis);
    flatten_in_place_xyz(b, axis);
    unit_in_place_xyz(a);
    unit_in_place_xyz(b);
    const auto cx = static_cast<float>((maths::X87(a.z) * axis.y) - (maths::X87(a.y) * axis.z));
    const auto cy = static_cast<float>((maths::X87(axis.z) * a.x) - (maths::X87(axis.x) * a.z));
    const auto cz = static_cast<float>((maths::X87(a.y) * axis.x) - (maths::X87(a.x) * axis.y));
    auto dot = static_cast<float>(((maths::X87(a.x) * b.x) + (maths::X87(a.y) * b.y)) + (maths::X87(a.z) * b.z));
    const auto side = static_cast<float>(((maths::X87(b.x) * cx) + (maths::X87(cy) * b.y)) + (maths::X87(cz) * b.z));
    if (dot > 1.0F) {
        dot = 1.0F;
    } else if (dot < -1.0F) {
        dot = -1.0F;
    }
    const auto angle = static_cast<float>(maths::x87fn::acos(maths::X87(dot)));
    return side < 0.0F ? -angle : angle;
}
} // namespace

maths::X87 turn_around_axis(maths::Vec4& a, maths::Vec4& b, maths::Vec4& axis)
{
    if (differs(EngineDifference::kTurnAngleInPlace) && differs(EngineDifference::kTurnAngleSumsXyz)) {
        return turn_around_axis_in_place_xyz(a, b, axis);
    }
    if (differs(EngineDifference::kTurnAngleInPlace)) {
        return turn_around_axis_in_place(a, b, axis);
    }
    return differs(EngineDifference::kTurnAngleAcosUnclamped) ? maths::get_turn_around_axis_unclamped(a, b, axis)
                                                              : maths::get_turn_around_axis(a, b, axis);
}

float last_turn_step(float angle, float frame)
{
    if (!differs(EngineDifference::kTurnLastStepThroughRate)) {
        return angle;
    }
    const auto rate = static_cast<float>(maths::X87(angle) / frame);
    return static_cast<float>(maths::X87(rate) * frame);
}

maths::X87 camera_blend(float rate, float seconds)
{
    if (!differs(EngineDifference::kCameraBlendRoundsFrame)) {
        return objects::frame_blend(rate, seconds);
    }
    // THUG.exe 0x00435F10: the frames stored (x the double 60.0, 0x0062EEA8), the blend stored
    constexpr double kFramesPerSecond = 60.0;
    const auto frames = static_cast<float>(maths::X87(seconds) * kFramesPerSecond);
    const maths::X87 scaled = maths::X87(frames) * rate;
    return static_cast<float>(scaled / ((1.0F - maths::X87(rate)) + scaled));
}

float cheat_frame_length(float length, bool in_air)
{
    const bool slomo = differs(EngineDifference::kCheatSlomo);
    const bool timed = differs(EngineDifference::kCheatFrameTime);
    if (!slomo && !timed) {
        return length;
    }
    // (the source games' names - their physics.qb's numbers, their cheats' flag constants, THPS3's / THPS4's CheatMatrix)
    static const uint32_t kCheatSlomoFlag = checksums::hash_from_text("CHEAT_SLOMO");
    static const uint32_t kCheatSimFlag = checksums::hash_from_text("CHEAT_SIM");
    static const uint32_t kCheatMatrixFlag = checksums::hash_from_text("CHEAT_MATRIX");
    static const uint32_t kCheatMatrixGlobal = checksums::hash_from_text("CheatMatrix");
    static const uint32_t kSlomoSpeed = checksums::hash_from_text("slomo_speed");
    static const uint32_t kMatrixSpeed = checksums::hash_from_text("Matrix_speed");
    static const uint32_t kSimSpeed = checksums::hash_from_text("Sim_speed");
    objects::RiderStoryProgress* career = modules::Skate::sole()->career().get();
    // (the flag's bit read as the source games' skater did - 0x004B5310 / 0x004DCA80 -, not is_code_on, which also
    // marks a net game's cheat flag)
    const auto on = [career](uint32_t cheat) {
        // (round T3CHEATS: a career that owns its cheats decides - its own flag, career_cheats.h)
        if (bool career_on = false; career_cheats::career_decides(cheat, &career_on)) {
            return career_on;
        }
        const int flag = script::fetch_int_value(cheat);
        return flag > 0 && career != nullptr && career->get_global_flag(flag);
    };
    if (slomo) {
        const float speed = fetch_float(kSlomoSpeed);
        if (on(kCheatSlomoFlag)) {
            frame_clock::set_slomo(speed);
        } else if (frame_clock::get_time_scale() == speed) {
            frame_clock::set_slomo(1.0F);
        }
        length = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    }
    if (timed) {
        if (in_air && (script::fetch_int_value(kCheatMatrixGlobal) != 0 || on(kCheatMatrixFlag))) {
            length *= fetch_float(kMatrixSpeed);
        }
        if (on(kCheatSimFlag)) {
            length *= fetch_float(kSimSpeed);
        }
    }
    return length;
}

bool balance_log_on()
{
    static build_info::LiveInt switch_on{"debug", "balance_log", 0};
    return switch_on.on();
}

const char* difference_name(EngineDifference difference)
{
    return core::at(kDifferenceNames, static_cast<size_t>(difference));
}

script::Struct* profile()
{
    Profile& p = state();
    return p.in_use ? p.values.get() : nullptr;
}

script::Struct* skater_structure()
{
    Profile& p = state();
    return p.in_use ? p.structure.get() : nullptr;
}

float fetch_float(uint32_t name)
{
    if (script::Struct* values = profile()) {
        float value = 0.0F;
        if (values->fetch_float(name, &value, 0)) {
            return value;
        }
    }
    return script::fetch_float(name);
}

int fetch_int(uint32_t name)
{
    if (script::Struct* values = profile()) {
        int value = 0;
        if (values->fetch_int_value(name, &value, 0)) {
            return value;
        }
        // (a float where THUG2 reads an integer: truncated, as the global's read does - symbol_integer)
        float real = 0.0F;
        if (values->fetch_float(name, &real, 0)) {
            return static_cast<int>(real);
        }
    }
    return script::fetch_int_value(name);
}

script::Struct* fetch_struct(uint32_t name)
{
    if (script::Struct* values = profile()) {
        script::Struct* structure = nullptr;
        if (values->read_sub_struct(name, &structure, 0) && structure) {
            return structure;
        }
    }
    return script::read_sub_struct(name);
}

script::Struct* stat_range(uint32_t name)
{
    script::Struct* values = profile();
    script::Struct* range = nullptr;
    if (values && values->read_sub_struct(name, &range, 0)) {
        return range;
    }
    return nullptr;
}

maths::X87 scaled(objects::GameEntity* skater, uint32_t name)
{
    if (script::Struct* range = stat_range(name)) {
        return core::down_cast<objects::Rider>(skater)->get_scaled_value(range);
    }
    return fetch_float(name);
}

bool source_cheat_on(SourceCheat cheat)
{
    static constexpr std::array<uint32_t, 4> kNames = {
        0x9BC667B5U, // CHEAT_SNOWBOARD
        0xF80B91B5U, // CHEAT_GIANT
        0x406E5A16U, // CHEAT_KID
        0xCA459091U, // CHEAT_FIRST_PERSON
    };
    return career_cheats::cheat_on(core::at(kNames, static_cast<size_t>(cheat)));
}

float source_cheat_draw_scale()
{
    constexpr float kGiantScale = 2.0F; // (0x004A7930: the scale doubled)
    constexpr float kKidScale = 0.3F;   // (0x0058EA30)
    if (source_cheat_on(SourceCheat::kGiant)) {
        return kGiantScale;
    }
    return source_cheat_on(SourceCheat::kKid) ? kKidScale : 1.0F;
}

} // namespace skater::career_physics
