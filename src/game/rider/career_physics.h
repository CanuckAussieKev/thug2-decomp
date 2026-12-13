#pragma once

#include <cstdint>

namespace script {
class Struct;
} // namespace script

namespace objects {
class GameEntity;
} // namespace objects

// NOT ORIGINAL (round CAREERPHYSICS) - a ported career's skater physics: the source game's physics.qb in place of
// THUG2's while that career runs. The profile is data - the career's ported_careers entry's `physics`, made by
// make_menu_level (thug2-content-pipeline, ported_careers.ts careerPhysics) from the source game's own physics.qb: its
// numbers, its stat ranges ({(low, high) <stat index> switch=(a, b) limit=n}, THUG2's form - the same formula in
// THPS3's 0x0049F530, THPS4's 0x004BC790 and THUG2's 0x005805B0) and its balance structures (ManualParams...).
//
// THUG2's skater reads a physics value one of three ways, and each reads the profile first while one is in use:
//   - the skater's physics structure, then the global (read_tuning_float, get_scaled_physics - 0x00580400 /
//     0x00580790): get_physics_structure gives the career's structure - THUG2's skater_physics with the profile's
//     values on top - for the local skater on its board (a vehicle keeps its own);
//   - a global read directly (the original's script::fetch_float / fetch_int_value / read_sub_struct of a physics
//     name): fetch_float / fetch_int / fetch_struct below - the profile's value, else the global;
//   - a global THUG2 holds as a plain number that the source game scales by a stat (THPS3's and THPS4's
//     Physics_Air_hang_Stat / Physics_Vert_hang_Stat - the hangtime stat): scaled below.
// With no profile in use every read is the global's, as the original's: THUG2's modes, free skate in the ported levels
// outside a career, net games (a career ends when the game mode changes - ported_career::game_mode_changed) keep
// THUG2's physics bit for bit.
namespace skater::career_physics {

// The profile put in use (a copy is kept; null: none - THUG2's physics). `career` names it in the log.
void use(script::Struct* profile, uint32_t career);
// The profile in use, or null.
[[nodiscard]] script::Struct* profile();
// The local skater's physics structure while a profile is in use (THUG2's skater_physics, the profile's values on
// top), else null.
[[nodiscard]] script::Struct* skater_structure();

// A physics global: the profile's number (or, for a stat range, null from these - see scaled), else the global's.
[[nodiscard]] float fetch_float(uint32_t name);
[[nodiscard]] int fetch_int(uint32_t name);
// A physics structure global (ManualParams, GrindParams...): the profile's, else the global's.
[[nodiscard]] script::Struct* fetch_struct(uint32_t name);
// A global the profile gives as a stat range: the range scaled by the skater's stats (Rider::get_scaled_value);
// otherwise the global's number, as fetch_float.
[[nodiscard]] double scaled(objects::GameEntity* skater, uint32_t name);
// The stat range the profile gives for `name` (GetScriptedStat's structure), or null.
[[nodiscard]] script::Struct* stat_range(uint32_t name);

// NOT ORIGINAL (round PHYSDIFF) - where the source game's engine itself worked differently from THUG2's (its code, not
// its values): the profile's `engine` flags, each a fact of the source executable that its converter states (the
// address with it there: thps3_career.ts / thps4_stats.ts PHYSICS_ENGINE). Off with no profile in use.
enum class EngineDifference : uint8_t {
    // The anim wobble (PlayAnim's Wobble) always ManualParams' wobble values, never a PlayAnim's WobbleParams nor
    // DefaultWobbleParams (THPS3.exe 0x004B29E0, called only at the skater's set-up and reset, 0x004AB3A0 / 0x004ACA10,
    // with ManualParams; it had no SetWobbleDetails).
    kWobbleFromManualParams,
    // A grind's start (Balance::kickoff) without THUG2's robot rail time and nudge (THPS3.exe 0x00489C30, THPS4.exe
    // 0x0049C9B0).
    kNoRobotRail,
    // The speed limits measure and cap the whole velocity, only its horizontal part in vert air (THPS3.exe
    // 0x0049E260: y left in unless the vert air flag is set).
    kSpeedCapWholeVelocity,
    // The jump's air speeds (Physics_air_Jump_Speed...) only in vert air, not from the ground on a vert face
    // (THPS3.exe 0x0049F850).
    kAirJumpOnlyInVertAir,
    // The air lean (up / down) in vert air too (THPS3.exe 0x0049CB60, no vert air test).
    kAirLeanInVertAir,
    // Kept upright in the air however steeply it faces up or down (THPS3.exe 0x0049CE20, no 0.95 tilt test).
    kUprightAtAnyTilt,
    // The bash speed-up counts every button press, Triangle's too (THPS3.exe 0x004B4800, THPS4.exe 0x004D8210).
    kBashCountsEveryPress,
    // Down with left or right held never brakes a skater rolling faster than 50 - not even rolling backwards
    // (THPS3.exe 0x0049D950, THPS4.exe 0x004BFE30's brake test).
    kNoBrakeWhileTurning,
    // A wall ride whose feeler ahead finds a face that isn't a wall leaves the wall into the air - no landing on a
    // top facing up (THPS3.exe 0x004A38C0).
    kWallrideNoTopLanding,
    kCount,
};
// Whether the career in use's game had `difference` (false with no profile in use).
[[nodiscard]] bool differs(EngineDifference difference);
// The profile's `engine` flag names, in EngineDifference's order (for the pipeline / logs).
[[nodiscard]] const char* difference_name(EngineDifference difference);

// NOT ORIGINAL (round PHYSDIFF) - [debug] balance_log (thug2-decomp.ini, default 0): "balance-log:" lines - each frame of
// a balance trick its values (Balance::tick_frame) and each wobble set (RiderTeeterMoves::set_wobble), in every mode,
// to check a career's balance against its game's formulas. Logging only: nothing it reads or changes is the sim's.
[[nodiscard]] bool balance_log_on();

} // namespace skater::career_physics
