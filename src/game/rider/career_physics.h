#pragma once

#include "base/maths/mat4.h"
#include "base/maths/x87.h"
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
//     name): fetch_float / fetch_int / fetch_struct below - the profile's value, else the global (round T1PHYS: every
//     such read of a physics.qb tuning value in the skater's code - the wallplant's, the point rail's, the wall push's...;
//     not the net game's other skaters, the vehicles, nor values scripts change while playing, uber_frig_current_height);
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
[[nodiscard]] maths::X87 scaled(objects::GameEntity* skater, uint32_t name);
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
    // In the air the spin before the lean (THPS3.exe 0x004A25A0: 0x0049C4C0 then 0x0049CB60; THPS4.exe 0x004C0B70:
    // 0x004B80E0 then 0x004B8B90) - THUG2 leans first.
    kAirSpinBeforeLean,
    // Pushing off a vert wall (up held) leaves the upward speed as it is - no physics_break_air_up_scale (THPS3.exe
    // 0x0049D3F0).
    kBreakVertKeepsUpSpeed,
    // Following a vert wall through the air: no search lower down (10 feelers 3 apart) when the wall isn't found,
    // and the height taken from where the feeler hit (THPS3.exe 0x004A25A0) - THUG2 never goes below the height so far.
    kVertWallNoLowering,
    // Following a vert wall through the air: any face the feeler finds is the wall - no test that its normal lies
    // along the wall's (THPS3.exe 0x004A25A0, THPS4.exe 0x004C0B70).
    kVertWallAnyNormal,
    // Stepping up onto a ledge from the air (Physics_Air_Snap_Up): only while rising more than 0.1 this frame, the feeler
    // down from the skater's height only, the check across ending above the skater, onto the hit point itself; and a hit
    // that stepped up is never landed on (THPS3.exe 0x004A0640, its caller 0x004A25A0). The down feeler is the skater's
    // own: when it hits while the skater isn't rising, it is left as the landing's (0x004A076D skips the restore), so
    // the landing is on the ground straight below the skater's new position, not where its move crossed the ground.
    // (The rest: round PHYS7.)
    kAirStepUpWhenRising,
    // No side feelers (Skater_side_collide_length) in the air - only on the ground (THPS3.exe 0x004A1520 called from the
    // ground update 0x004A2130 only, not from the air update 0x004A25A0).
    kNoAirSideCollision,
    // Slid along a ceiling into something: the skater put on the hit point itself, no 0.001 nudge off it (THPS3.exe
    // 0x004A0F20).
    kCeilingOntoHit,
    // Slid along a ceiling into something: the skater put a whole unit off the hit along its normal, not 0.001
    // (THPS4.exe 0x004BEB80).
    kCeilingUnitOffHit,
    // A bonk in the air (not vert) turns the facing along the wall at once (its height kept) and puts the skater back at
    // the hit, Skater_Min_Distance_To_Wall off it (THPS3.exe 0x004A08A0, THPS4.exe 0x004BE050; round T1BONK: THUG.exe
    // 0x005666A0 too - its position the hit less the raise at 0x00566ED0, plus the normal x the distance at 0x00566EF5)
    // - THUG2 leaves both to a late wallplant.
    kBonkBacksOffWall,
    // No snapping up onto a ledge from the air when rising upright against a flat-topped wall (THPS3.exe 0x004A08A0 has
    // none).
    kNoAirLedgeSnap,
    // A wall ride tried from the air whatever the skater is doing - mid-trick or bailing too; THUG2 tries it (and its
    // wallplant) only out of a trick and not bailing (THPS3.exe 0x004A08A0, THPS4.exe 0x004BE050 / 0x004BF240: no such
    // test before the wall ride).
    kWallrideWhileTricking,
    // Leaning against a wall with left and right both held: the push timed from right's press, not left's (THPS3.exe
    // 0x004A1160, THPS4.exe 0x004BEDC0).
    kWallLeanPushRightTime,
    // The script-set side feelers (side_.reach / push) probe every side each frame - no 500 ms test of the opposite
    // side's last hit (THPS3.exe 0x004A1900).
    kSideFeelersEverySide,
    // Riding into a skatable face that isn't flat to the ground: the skater put on the hit itself, not 0.1 off it along
    // its normal (THPS3.exe 0x004A03D0).
    kWallAheadOntoHit,
    // A wall bounce on the ground flails (FlailLeft / FlailRight) at any speed - no Wall_Bounce_Dont_Flail_Speed
    // (THPS3.exe 0x0049FF00).
    kWallBounceAlwaysFlails,
    // Off the end of a rail: straight off it, no other rail looked for - the source game moved onto the next rail only in
    // a custom park (THPS3.exe 0x004A4610: IsCustomPark, +0x60 of its park manager). Acts in a normal level, where THUG2
    // looks for the next rail (round T3DIFFS1: it had been tested the other way round).
    kNoRailCornerTransfer,
    // Grinding into something on the rail's last segment: off the rail at any face, those flagged 0x1000 too
    // (THPS3.exe 0x004A4A60). (round T3DIFFS1) Acts in a park only: in a normal level THUG2 leaves at any face too.
    kRailLeavesAtAnyFace,
    // Grinding on towards the next segment: no feeler ahead at all - the source game looked ahead on a rail going on only
    // in a custom park (THPS3.exe 0x004A4A60). (round T3DIFFS1) Acts in a park only: THUG2 looks ahead so only in a park.
    kNoRailFeelerGoingOn,
    // Onto a rail's next segment: what went past the last segment's end carried on along it even when this segment is
    // shorter (THPS3.exe 0x004A4A60, THPS4.exe 0x004C4030).
    kRailOvershootAlwaysCarried,
    // Soon after leaving a rail (within the rerail wait): another rail taken at any angle - the source game asked for
    // one lining up within Rail_Corner_Leave_Angle only in a custom park (THPS3.exe 0x004A60F0). (round T3DIFFS1) Acts in
    // a park only: THUG2 asks so only in a park too.
    kRegrindAnyAlignment,
    // Another rail is a new rail (no rerail wait) whatever its ends - the source game asked them all to be more than 6
    // from the last rail's only in a custom park (THPS3.exe 0x004A60F0). (round T3DIFFS1) Acts in a park only: THUG2
    // asks so only in a park too.
    kNoRailEndDistanceCheck,
    // A lip trick only facing up by more than LipAllowAngle (THUG2: any way up), and no LipAllowAngle_Override for nodes
    // flagged 1 (THPS3.exe 0x004A60F0).
    kLipFacingUpByAllowAngle,
    // Onto a rail fast (over 10 across): the velocity not turned level first - the speed along the rail and the height
    // speed kept from the air velocity as it is (THPS3.exe 0x004A60F0).
    kRailVelocityNotLevelled,
    // Falling straight down onto a rail (no move across): the rail counted as not lining up at all - reached only within
    // half Rail_Max_Snap (THPS3.exe 0x004965D0); THUG2 counts it as lining up.
    kRailSnapStraightDownUnaligned,
    // (round BALREPEAT) A grind on the rail of the last grind - any node linked to it either way, not just the same
    // node - counts as the same rail (Same_Grind_Add_Time, the cheese kept): THPS3.exe 0x00496D70 / THPS4.exe
    // 0x004B0DF0 walk the rail's next links, then its previous ones, from the node ground; THUG2's 0x0057C200 compares
    // the node alone.
    kSameGrindWholeRail,
    // (round BALREPEAT) DoBalanceTrick starts a balance whenever the balance kind changes: a manual and a nose manual
    // are two kinds, and its IsATap, ClearCheese and balance args aren't read (THPS3.exe 0x004B052E, THPS4.exe
    // 0x004D2BB3: Tweak, ButtonA, ButtonB, Type and the flip / backwards flags only).
    kBalanceStartByKindOnly,
    // (round BALREPEAT) AdjustBalance changes the manual's balance whatever the balance trick is (THPS3.exe 0x004B0220:
    // the skater's +0x46C balance always) - THUG2 the balance in use.
    kAdjustBalanceManualOnly,
    // (round BALREPEAT) The skater's reset (KillSkater, a restart) clears every balance - lean, its speed, the time, the
    // cheese, the last rail (THPS3.exe 0x004ACFE0 from 0x004AD380, THPS4.exe 0x004CEA60); THUG2 clears them only on
    // landing and bailing.
    kBalanceClearedAtReset,
    // (round CAREERSKATER2) An exception taken by the skater (SetException's Ex fired: Ollied, GroundGone, OffMeterTop...)
    // ends its balance trick - no balance kind, not started, the meter off - unless it is the one
    // SetExceptionThatPreservesBalanceTrick named (their SkaterInit: MadeOtherSkaterBail). THPS3.exe 0x0049A550 (the
    // skater's exceptions run each frame: +0x464 / +0x468 cleared unless the exception is +0x654), THPS4.exe 0x004B5CF0
    // (+0x2730 / +0x2734 unless +0x3394). Their Ollie scripts don't StopBalanceTrick as THUG2's do: a manual ended by
    // the Ollied exception lets the jump read Up / Down again for the next manual.
    kExceptionEndsBalance,
    // (round PHYS3) A bonk in the air: no push from a moving object hit - its velocity neither added to the skater's
    // nor carried into its position (THPS3.exe 0x004A08A0 has no such step; THPS4.exe 0x004BE050 has it, as THUG2).
    kBonkNoObjectPush,
    // (round PHYS3) The ground turn's rate kept as a float (the 600 ms ramp's too), and the velocity turned by
    // rate x frame unrounded - THUG2 turns it by the angle rounded to a float (THPS3.exe 0x0049C130, THPS4.exe
    // 0x004B7DA0: the rate a float local, the velocity's sine and cosine of the x87 product, the matrices by the
    // rounded product). (round T4DIFFS1) The sine stored as a float before it is used, the cosine left in the register
    // (THPS3.exe 0x0049C2FB-0x0049C333, THPS4.exe 0x004B7F0D-0x004B7F3A).
    kGroundTurnFloatRate,
    // (round PHYS3) Kept to the ground: acos of the turn between the ground's and the hit's planes taken unclamped -
    // past 1 (or -1) by rounding the source game's reach was NaN, every comparison with it false, so the skater stayed
    // on the ground whatever the distance (THPS3.exe 0x0049ED30's _CIacos at 0x0049F1DC). Ported without the NaN: out
    // of [-1, 1] the distance test is skipped. THUG2 clamps to 1: the reach the Physics_Ground_Snap_Down minimum.
    // (round TWINTH20) THPS4's too, as its vanilla exe: 0x004BBD40 calls the static CRT acos 0x00574AD0 at 0x004BC32B
    // unclamped (past 1 the indefinite; _matherr 0x005697E7 returns 0). TWINTH16's "tan 0" (sf2 K 3242) was PartyMod's
    // replacement of that call, a clamp whose fcom branches without fnstsw / sahf and so always gives 1 - a PartyMod
    // bug, not ported (THUG1's precedent). The twin, whose THPS4 runs PartyMod, can't check this path.
    kGroundSnapAcosUnclamped,
    // (round PHYS3) Kept upright in the air while the display turns about its x or z axis (a script's Rotate) too -
    // only vert air stops it (THPS3.exe 0x004A25A0 calls 0x0049CE20 unless in vert air; THPS4.exe 0x004C0B70 also
    // skips it while its turns run, as THUG2). (round T3DIFFS1) Not THPS3's after all: its upright 0x0049CE20 itself
    // returns at once while a Rotate x / z turn runs (+0x3DD / +0x3FC, 0x0049CE2A-0x0049CE40), and THUG1's air step
    // (0x0056BB81-0x0056BBA7) tests the turns as THUG2 - no career has it now (career_physics.ts ENGINE_FACTS_WITHDRAWN).
    kUprightWhileRotating,
    // (round BATCH14) A spine transfer leans the skater over at a constant rate - about the horizontal axis across the
    // way from its own flattened up to the target's flattened normal, by Physics_Spine_Lean_stat x frame each frame
    // while its up's y is above -0.05 - in place of THUG2's eased slerp to the target's orientation (THPS4.exe
    // 0x004B8B90 while its spine flag +0x347C is set; the axis +0xD0 set by 0x004B93A0). spine_lean.h.
    // (round PHYS4) And the rest of that game's spine transfer (0x004B93A0): its search while the hip transfer is
    // refused (THPS4 had none; HIP TRANSFERS on, THUG2's search, which finds hips) - find_source_spine: no lift, any
    // vert face facing against the wall, no second look along the wall, the wall feeler vert faces only -, and for
    // every spine its stepped flight time (source_spine_time) and speed test, no retry flag when the way is blocked,
    // and its landing (the velocity flattened onto the ground, no heading of the transfer's). Its gravity (the vert hang, Physics_Vert_hang_Stat, while the spine flag is set - 0x004C07E0) and
    // its steering at the target (0x004C0B70: the flight's horizontal velocity added, cut to 0.1 falling below the
    // target's height) are THUG2's already.
    kSpineLean,
    // (round BATCH14) A script's Rotate turns (the rotate component's) stepped right after the state's update, before
    // the grind test - THUG2 steps them in the rotate component's own update, after the core physics' whole update
    // (THPS3.exe 0x004A8620: the state, 0x004A5C20, then try_grind 0x004A60F0; THPS4.exe 0x004C8ED0: the state,
    // 0x004C5970, then 0x004C6270).
    kTurnsBeforeGrind,
    // (round PHYS4) A script's Rotate over time turns by a fixed step each frame - (degrees / duration) x frame, in
    // radians - for as many frames as its time lasts (the frames' time counted up to the duration), the last step as
    // big as the others: no last step cut to end on the angle (THPS3.exe 0x004A5C20, THPS4.exe 0x004C5970; the turn's
    // degrees and duration kept as Rotate read them - THPS4.exe 0x004D08E0). rotate_component.cpp.
    kTurnFixedRate,
    // (round PHYS5) The skater's pose mirrored by its flip as it is now, every frame - the animation playing included:
    // a flip (Flip, FlipAndRotate, the turn round when rolling backwards...) mirrors the skater at once, and a blend into
    // the next animation runs between two mirrored poses. THPS3.exe 0x00504080 (the model's flip +0x264 set) mirrors the
    // built bone matrices at once (0x00502D00) and its pose builder 0x00504B10 reads the flip each frame; THPS4.exe's
    // pose builder 0x00478C50 reads the channel's flip bit (+0x20000000, set by 0x00479570) each frame. THUG2 mirrors
    // each animation by the flip it was played with (its FlipRotate controller's `flipped`): a flip leaves the running
    // animation unmirrored until the next one - a flip with no new animation turns the body round with the board
    // (the skater facing backwards on it), and the next animation's blend swings it back. engine/objects/flip_rotate.cpp.
    kFlipMirrorsPose,
    // (round CAREERFIX) The cheats that time the skater (cheat_frame_length below): in the air (state 1) its frame times
    // Matrix_speed while the CheatMatrix global is set or CHEAT_MATRIX is on, and times Sim_speed while CHEAT_SIM is on
    // (THPS3.exe 0x004A8A21-0x004A8AAE, THPS4.exe 0x004C99A0-0x004C9A5D, each frame of the skater's update right after
    // its frame length is read). THUG2's engine reads neither flag.
    kCheatFrameTime,
    // (round CAREERFIX) CHEAT_SLOMO: while it is on the whole game runs in slow motion at slomo_speed, and when it is off
    // a slow motion still at slomo_speed goes back to 1 (THPS4.exe 0x004C98CE-0x004C996A: SetSlomo 0x00543DA0, then the
    // skater's frame length 0x00543D70 - the frame times the slow motion). THUG2's engine reads no such flag.
    kCheatSlomo,
    // (round PHYSFIX) The skater's script runs after its trick checks (extra, queued, manual and extra grind tricks) and
    // before the bash count and the physics: a trick its buttons queue this frame is started by the script's
    // DoNextTrick that same frame (a manual's balance in place before the ground step brakes or pushes). THPS3.exe
    // 0x004A8620: 0x0049B160 / 0x0049ACA0 / 0x0049AF40 / 0x0049B7E0, the script 0x00427940, the bash 0x004B4800, the
    // state's step; THPS4.exe 0x004C8ED0: 0x004B6B70 / 0x004B66E0 / 0x004B6950 / 0x004B72E0, the script 0x00412B90, the
    // bash 0x004D8210, the step. THUG2 runs the object's script first (GameEntity::tick_frame, 0x0045D920), then its
    // components - Trick, then SkaterCorePhysics -, so such a trick starts a frame late. objects::MoveExecutor::tick_frame
    // runs it (GameEntity::tick_script_late).
    kScriptAfterTricks,
    // (round PHYSFIX) A script's timed wait (Wait n seconds / frames - frames as n x 16.666666 ms, truncated) ends once
    // the clock has run its length in whole ms since the wait began: at 60 Hz "Wait n frames" goes on n Updates later.
    // THPS3.exe 0x00413830 (Wait) -> 0x00428000 (the start, 0x00409AE0: the wall clock in ms), checked by 0x00427940
    // case 2. THUG2 counts float seconds down from the Update that set it (0x00473050): n - 1 Updates for most n.
    // cscript.h TimedWaitRule::kSinceStart.
    kWaitSinceStart,
    // (round PHYSFIX) A script's timed wait counts down whole ms, each Update taking its frame time truncated to whole ms
    // (16 at 60 Hz) - otherwise THUG2's count: "Wait 15 frames" (249 ms) goes on 15 Updates later, not 14. THPS4.exe
    // 0x00507340 (Wait) -> 0x00412F70, checked by 0x00411B60 case 2 (0x00543D70 x 1000, ftol). (Round T1BAIL: THUG.exe
    // the same - 0x0051F050 (Wait) -> 0x0040DBB0, checked by 0x0040D820 case 2: 0x00582D70 x 1000.0, ftol.)
    // cscript.h TimedWaitRule::kWholeMs.
    kWaitWholeMs,
    // (round PHYS7) The ground update goes on to its end on the frame the ground ends under the skater: the turn, the
    // velocity along the facing, the side collisions, the lean off a wall, the turn round and the jump test still run
    // after the move left it in the air (THPS3.exe 0x004A2130: no state test after its move loop - 0x0049C130,
    // 0x0049E5E0, 0x004A1520, 0x004A1160, 0x0049D740, 0x0049F330). THUG2 (0x0050EE70) and THPS4 (0x004BFE30: +0x3520)
    // return there: the skater leaves the edge with the velocity the ground's plane gave it, off its facing.
    kGroundStepRunsOn,
    // (round PHYS7) The collision's line-triangle maths RenderWare's: a line meets a face up to 1e-5 of its size past
    // its edges (on a seam both faces, the nearer the hit), worked in floats (its x87 at Direct3D's 24 bits), and the
    // face's normal made unit by RenderWare's table inverse square root - unit only to about 6e-5, the skater's up taken
    // from the ground's normal as it is (THPS3.exe 0x0051D690 -> 0x00558BB0; the table 0x00558D00; the hit point
    // 0x004126C0). render::CollisionMaths::kRenderWare (engine/render/collision_state.h).
    kRenderWareCollision,
    // (round PHYS8) The end of the skater's frame (the adjust-physics component's ground feeler) puts a skater more
    // than 0.001 under the ground on the ground's hit itself (THPS3.exe 0x004A7120: 0x004A7395-0x004A73B7, under
    // -0.001 at 0x0058EA24 -> y = the hit's). THUG2 (0x004F8420) and THPS4 (0x004C7D00) keep it 0.001 over the hit
    // once it's under that: on the ground, a THPS3 skater stays where the ground snap put it.
    kGroundKeptAtContact,
    // (round PHYS8) With no ground at all under the skater at the end of its frame, back exactly where the frame began
    // going exactly the other way (THPS3.exe 0x004A7120: 0x004A76CF-0x004A76EE - the old position, the velocity negated
    // by 0x004A7750) - but never on a rail in a normal level (0x004A76BB: state 4, the park flag +0x60 clear). THUG2
    // (0x004F8420) and THPS4 (0x004C7D00) step off the frame's start by one of five offsets a try, nudge the reversed
    // velocity by (0.101, 0.101, 0.1001) and skip it on a rail or lip in a normal level (the park editor's state off).
    kUberFrigStraightBack,
    // (round PHYS10) Rolling backwards on the ground (the velocity, made unit, against the facing) after the ground step's
    // turn: the physics and display matrices put back to the display matrix the skater's update began with - the frame's
    // turn undone -, then the velocity along that facing (THPS3.exe 0x0049E5E0 at 0x0049E6A8-0x0049E70F, from the ground
    // step 0x004A2130 only; the matrix saved at 0x004A8816, before the trick checks and the script). THUG2 (0x004FF590)
    // and THPS4 (0x004BB780) only turn the velocity along the facing, keeping the turn.
    kGroundBackwardsUndoesTurn,
    // (round PHYS11) The turn from one direction to another about an axis taken by acos unclamped: when the unit vectors'
    // dot product came out past 1 by rounding the angle was NaN - and every turn built on it (the side collisions'
    // turn along a wall, the turn down a slope, the turn to face along a vert ramp) took its whole rate for the frame,
    // the way positive (each caller's sign test and its "the angle is smaller than the step" test false with NaN).
    // THPS3.exe 0x0040FFB0 (_CIacos at 0x004100F9; callers 0x004A1A00 at 0x004A1DEC, 0x0049DA80 at 0x0049DB4D,
    // 0x0049C4C0 at 0x0049C895), THPS4.exe 0x00405730 (0x00574AD0 at 0x004058CF). THUG2 (0x00406630) clamps the cosine
    // to [-1, 1]: the angle 0, the step 0. turn_around_axis below.
    kTurnAngleAcosUnclamped,
    // (round PHYS12) An animation played moved on one frame at once: the play (THPS3.exe 0x005043F0, PlayAnim's
    // 0x0048D570 -> 0x00482110) ends by running the animation's frame step (0x005291B0 with 0x00502EE0 at 0x005045AE)
    // - the time on by the frame's length x speed, the blends out faded - and the skater update's end steps it again
    // (0x004A8E10 -> 0x004A9060 -> 0x00503D40): a new animation is 2 frames in after its first frame, THUG2's 1, and
    // its WaitAnim / AnimFinished come a frame sooner. Every animated object (the step is in the animation's own
    // play). gfx::set_play_steps_at_once. (Round PHYS10's wait_anim_after_advance - THPS3's WaitAnim checked after the
    // time moved - was this frame seen from the wait: THPS3 checks the skater's WaitAnim (0x004A8894-0x004A891F, after
    // the script, before the update's step) against the last frame's time as THUG2 does (0x0047E030, before the
    // timelines move), and its WaitAnimFinished (skutils.qb: AnimFinished polled by the script) as THUG2's wait type 6
    // asked at the script's Update (0x00419980).)
    kPlayAnimStepsAtOnce,
    // (round PHYS14) The bash (button mashing) sets the animation's speed every frame it is on: 1 + the presses within
    // BashPeriod x BashSpeedupFactor (at most BashMaxPercentSpeedup %), whenever that is 0.05 or more off the speed
    // (THPS3.exe 0x004B4800 from the skater update (0x004A888F) while +0x5FB9 is set, -> 0x00482BD0; THPS4.exe 0x004D8210
    // from 0x004C93FD while +0x77C is set, -> 0x004963C0), and the skater's reset turns it on (THPS3.exe 0x004ACFE0 at
    // 0x004AD1F3, THPS4.exe 0x004CEA60 at 0x004CED1F) until a script's BashOff. THUG2 (0x005230E0) changes the speed
    // only once the mashing passes 1.5 (or in its RunOut animations), sets 2 in the air, and starts its TantrumOff /
    // quick get-up scripts instead; its reset turns the bash off. objects::MoveExecutor::update_bash / get_reset.
    kBashSetsSpeed,
    // (round PHYS15) The turn from one direction to another about an axis worked on the vectors it was given: the axis
    // normalised, both directions flattened onto the plane across it and normalised - in place, so the skater's own
    // rows passed to it came back so (its up row unit length, its forward row flattened across it). THPS3.exe
    // 0x0040FFB0 (the side collisions' turn along a wall 0x004A1A00 at 0x004A1DEC with the forward (+0x374) and up
    // (+0x364) rows, the turn down a slope 0x0049DA80 at 0x0049DB4D with the up row, the turn to face along a vert ramp
    // 0x0049C4C0 at 0x0049C895 with the forward and up rows and the ramp's facing (+0x878C)); THPS4.exe 0x00405730 the
    // same (0x004BFD55, 0x004BA72D, 0x004B85F1). THUG2 (0x00406630) works on copies. Seen by a write watch on THPS3's
    // up row at user_foundry's frame 206 (0x0040FFF3 from 0x004A1DF1). turn_around_axis below.
    kTurnAngleInPlace,
    // (round PHYS16) The air step's gravity (the hang time stat's) taken after the frame's spin, lean and keeping
    // upright, not before them as THUG2 (0x0050CA00) - a spin that fills the special meter on that frame (the score's
    // 0x00436300 from the spin 0x0049C4C0 at 0x0049CB43) already gives the special's stats to the frame's fall.
    // THPS3.exe 0x004A25A0: 0x0049C4C0 / 0x0049CB60 / 0x0049CE20 at 0x004A25D1..0x004A25E9, the gravity (0x0049F670
    // with the hang stat) from 0x004A25DD on. THPS4.exe 0x004C0B70 takes it first, as THUG2. SkaterPhysicsModule::
    // do_air_physics.
    kGravityAfterSpin,
    // (round PHYS17) The skater's collision meets only the level's static world: no moving object is solid to it.
    // THPS3.exe's skater feeler 0x0049FC80 (-> 0x0049FB60 -> 0x004129B0 -> 0x00412910) asks RenderWare's world
    // intersection 0x0051D190 of the skater's world (0x0052DB40) - the world's sectors only, never a clump; its moving
    // objects are clumps (drawn, not collided with), its vehicles meet the skater by their own box test (0x00484C00 ->
    // 0x0048AB90, objects::CarContactModule). Every collision query of THPS3's (0x004129B0, 0x00412990) ends in that
    // world intersection - the skater's steps, its ceiling (0x004A0F20) and end-of-frame ground (0x004A7120) feelers
    // among them. THUG2 (0x005003A0 -> ProbeRay::get_hit_shape(movables)) and THPS4 (a bonk pushed by a moving object,
    // 0x004BE050) collide with movables too. Seen at user_foundry's frame 1380: falling into Foundry's cooling vat, ours' ceiling feeler hit the underside
    // of the bucket (Obj_Bucket, a GameObject the port makes solid - thps3_levels PC-THPS3-15) and turned the fall
    // round; THPS3 fell on. SkaterPhysicsModule::Feelers::probe_touches_zone, the adjust-physics ground feeler and
    // check_inside_moving_object.
    kStaticWorldOnly,
    // (round PHYS17) An exception an event reaches waits for its object's exception step: THPS3.exe's event post
    // (0x0048F930 -> 0x0048F8C0) only marks the object's exception record (+0x10); the object's exception step
    // (0x0048F820 -> 0x0048F650, a virtual the skater's update calls at 0x004A8B22 - after its state's step and its rail
    // and lip test 0x004A60F0 -, other objects' at 0x0048B661) runs the marked ones. A ClearExceptions in between
    // (0x0048F430 -> 0x0048F380) drops the mark. THUG2 (0x00460470) and THPS4 replace the script as the event arrives.
    // Seen at user_foundry's frame 1912: the jump button let go in the air step posts Ollied (0x0049F330) on the frame
    // the skater reaches a lip; THPS3's lip (0x004A60F0 binds LipTrick and runs it at once: ClearExceptions) dropped
    // the waiting Ollie, ours had run it in the air step - its ClearEventBuffer took the right press the lip trick
    // would have used (FS Noseblunt for THPS3's BS Footplant). The skater's: objects::set_exception_wait_rule and
    // SignalRouteTable::run_triggered after the rail test (core_update.cpp). (round PHYS18) Every other object's too: THPS3's
    // moving objects run their step in their update (0x0048B630 at 0x0048B661, after their script and their radius test)
    // - ours at the end of the object's frame (GameEntity::set_exception_step).
    kExceptionsAtObjectStep,
    // (round PHYS19, port decision D-104) Only the game's own code draws from its random streams: THPS3.exe's generator
    // (0x0040E470 / 0x0040E4C0, THUG2's - random.cpp) is drawn by THPS3's skater (its balance 0x00489E70), its scripts'
    // random choices and its people's / cars' path code (0x00488910, 0x00483A50); THPS3 had no ped AI of THUG2's. The
    // port's stand-ins for people THPS3 ran no script of their own for (thps3_levels pedestrian(): THUG2's PedLogic
    // component, Ped_InitAI) drew from the game's streams between the skater's draws - the balance's shake (rnd(2),
    // rnd(Lean_Rnd_Speed)) came out other than THPS3's. With it, every draw made for an object with the PedLogic
    // component - its frame (GameEntity::ticking) or a script running on it - comes from streams of their own
    // (maths::set_stream_router); THPS3's own people (NoPedLogic: their own THPS3 scripts) draw from the game's.
    kPedAiOwnStreams,
    // (round PHYS19) The Jump member adds its speed before the take-off (THPS3.exe 0x0049F850, THPS4.exe 0x004BCAF0):
    // the speed - pushed off along the drawn normal in vert air going down -, then the state's take-off: from the
    // ground the jump trigger (taken over: the speed stays added) and the vert air start (THPS3 0x0049D1B0, THPS4
    // 0x004B9170), which turns the velocity up the ramp again. THUG2 (0x00509450) takes off first: from the ground on
    // a vert face the vert air start sets the flag the push tests. Seen at t3_lipseq's frame 301: the jump let go the
    // frame after landing on a quarter pipe going down - THPS3 pushed, then its vert air start turned the push's
    // velocity straight up the ramp (vel.z back to 0); ours pushed off the ramp after its vert air start.
    kJumpSpeedBeforeTakeOff,
    // (round PHYS20, port decision D-106) A terrain sound is chosen without a draw: THPS3.exe's terrain sound
    // (0x00412F40, its table entry found by 0x00412E30) and THPS4.exe's (0x00506550 / 0x005064E0) look up the one sound
    // SetTerrainSfxProperties gave the terrain for the table (THPS3 0x00412CA0, THPS4 0x00506430) - neither calls
    // anything that draws from the game's streams (their whole call trees: no 0x0040E470 / 0x0040E4C0, no 0x00402BF0 /
    // 0x00402C40). THUG2's (0x00444760, surface_kind::pick_sound_action) draws rnd(total chance) from the game's first
    // stream when a terrain's action has a soundAction array - the port's careers play THUG2's terrain tables, so it
    // drew between the skater's draws (10 draws in user_foundry, the jump's sound). With it, that choice draws from
    // streams of its own (surface_kind::set_choice_streams): the game's streams see no terrain sound draw, as its game.
    kTerrainSoundOwnStreams,
    // (round PHYS21) A skippable camera animation is skipped by the skater's pad, not the front end's: THPS4.exe's
    // skater pad handler (0x004B34F0) ends the skippable ones (0x0049D2C0 with 1 - the movies' +0x61, read in by
    // 0x0049EB20 from `skippable`) on an X press only while the skater's input is on - neither DisablePlayerInput's
    // +0x97A (set 0x004D26EA, cleared by EnablePlayerInput 0x004D21DA) nor NetDisablePlayerInput's +0x97B; nothing else
    // in it ends one by a button. THUG2's (0x00587A50) takes the front end's X whatever the skater's input. Seen at
    // t4c_goal7's 335: a goal intro's skippable camera (goal_play_cam_anim, its pad off by DisablePlayerInput) was ended
    // by the first X press in ours; THPS4 kept it till the press after TemporarilyDisableInput gave the input back (401).
    kCamAnimSkipBySkaterInput,
    // (round T3SHOP2, port decision D-121) Both random streams seeded again at every run's start, from the game clock:
    // THPS3.exe's ReplayInit (0x004196D0, gameflow.qb GameFlow_StartRun - every run, its front end's too) puts the
    // replay in record mode (0x00408520(1): not in a net or split-screen game, not in free skate, not in the park
    // editor, not playing a replay back - always so in a career) and stores INITIAL_RAND (0x00408450 -> 0x00408490):
    // seed_random (0x0040E430) with the frames counted since the last run's start (0x00851030 - one a frame, 0x00409970;
    // cleared there by 0x00409B50). THPS4.exe seeds once, at start-up (0x00530220 -> 0x00402BB0 with 0x06680BF3, as
    // THUG2), and in its Randomize command (0x005077E0), which none of its scripts runs. run_started below.
    kRandomSeedAtRunStart,
    // (round PHYS25) A WaitAnim the skater's script no longer waits on is forgotten, nothing else: the skater update
    // checks it only while the script is blocked (THPS4.exe 0x004C9402-0x004C947A: +0x3217 set, the script's wait type
    // (+0x3EC) not 3 (0x00410BB0) - the flag cleared, the script untouched; THPS3.exe 0x004A8894-0x004A891F the same:
    // +0x628, wait type +0x394 not 4). THUG2 (0x0047E030) lets the script go whatever it waits on (0x004728F0): an
    // exception that took the script out of a WaitAnim into a script that then waits on something else had that wait
    // cut short on the next frame. Seen at t4c_goal9's 1503: landing in a GrabTrick's WaitAnim, the Runout bail's
    // GeneralBail - SetRollingFriction 100, "Wait 3 frames", SetRollingFriction 13 - had its wait ended after one
    // frame in ours (the 100 for one frame, not three). gfx::set_anim_wait_keeps_other_waits, every object (THPS3's /
    // THPS4's skater is the only object with such a wait - their other objects' WaitAnim is asked by the waiting
    // script itself).
    kAnimWaitKeepsOtherWaits,
    // (round PHYS26) The end of the skater's frame (the adjust-physics component's ground feeler) looks for the ground
    // along a nearly plumb line: from the position 0.001 along the skater's up and 8 above to 4800 below it (THPS4.exe
    // 0x004C7D00: 0x00589844, 0x00589850, 0x0058AFDC; THPS3.exe 0x004A7120 the same: 0x0058DB70, 0x0058EA2C,
    // 0x0058EA28). THUG2 (0x004F8420) starts it 0.01 along the up and ends it uber_frig_current_height x 12 below: on a
    // slope the line meets the ground off to the side of the skater. Seen at t4c_goal9's 1550-1700 (THPS4, standing
    // in a bail on a slope): THPS4's feeler met the ground right under the skater, so the 0.001 lift after each ground
    // snap (THUG2's and THPS4's alike) lifted it straight up and the next snap, along the up, took it back a little up
    // the slope - one float step a frame; ours met the ground 0.001 lower off to the side and stayed put.
    kFrameEndFeelerPlumb,
    // (round PHYS27) The stance friction (crouched / standing, the speed cap's heavy friction) and the rolling friction
    // worked as THUG2's (0x004FE1F0, 0x004FE730) but in doubles, with the speed's square root taken as floats and the
    // velocity's w set to 0 (core_physics_ground.cpp). THPS4.exe's own stance friction 0x004BB200 scales the velocity by
    // its y over its length (the x87 value left on top at 0x004BB295 / 0x004BB309 is y, not the squared length): no
    // friction on the flat - PartyMod for THPS4 ("Fixed broken skater friction when autokick was enabled", on unless
    // DisablePhysicsFixes) puts its own C++ functions in at both calls (0x004C0131, 0x004C0138), compiled to SSE2
    // doubles. THPS4 as played and recorded is THPS4 with PartyMod. Seen at t4c_goal9's 1914 (rolling on the flat): the
    // 24-bit roundings left vel.z one float step off, which TurnToFaceVelocity and two landings carried into the facing
    // and the wall bounce at 2139 (an acos of a dot product near -1) turned into 3.5% more turn.
    kFrictionInDoubles,
    // Sparks end when the skater isn't grinding, unless the script that turned them on said RailNotRequired: the engine's
    // rule at the end of each skater update, as the grind scripts only turn them on (THPS3.exe 0x004A9060, THPS4.exe
    // 0x004CA03C) - THUG2's engine has none, its own scripts turn them off (Rider::end_sparks_off_the_rail).
    kSparksEndOffTheRail,
    // (round SEALEND) The goals updated after the objects and the skater each frame, not before them: THPS4.exe has every
    // object's update and the skate module's (0x004F7BB0 -> 0x004F9280, Game_Update) in one task list, all at priority 0,
    // the newest first (0x00405DF0) - the level's objects, then the skater, then the goals. So what a script did to the
    // skater in the frame of a goal's last step has happened before the win pauses the skater. THUG2 updates its goals
    // at priority 0 and its objects at -900 (modules::Skate::late_goals_tick).
    kGoalsAfterObjects,
    // (round COMPTIMER) A goal's time limit runs whatever the run clock does: THPS4.exe's goal update (0x004E69A0) takes
    // the frame's time (0x00543D70) off the goal's own clock (+0x40) and adds it to its elapsed time (+0x64) unless the
    // goal itself is paused - it never reads the skate module's run clock pause (+0x3C, set by PauseClock / PauseSkaters
    // and cleared by UnPauseClock / UnPauseSkaters through 0x005033E0), which stops only the skate module's own clock
    // (+0x34, the game's time limit). So goals::run_clock_paused leaves the goals' timers alone (goals::goal_timers_paused).
    // THPS3 has no goal manager: its run clock is the only clock, the one the goals' timers stand in for.
    kGoalTimersOffRunClock,
    // (round ROOFGAP) A gap that ground cancels lives through the frame the skater lands from the air: THPS4.exe's gap
    // check (0x004D6330, called at 0x004C9B2F in the skater update 0x004C8ED0, after the state's step) counts the
    // ground as ground only when the update's landed mark (+0x36D7 - cleared at 0x004C919D as the update begins, set at
    // 0x004C9AF4 when the air step 0x004C0B70 ends on the ground, and at 0x004B4FD9) is clear (read at 0x004D636D); the
    // trigger faces the skater passed through are felt after it (0x004C9B9D-0x004C9BC3: a feeler from where it was to
    // where it is, require 0x50). So a non-collidable trigger plane crossed in the landing frame still ends the gap.
    // THUG2's (0x00511C80) has no such test, and its trigger component updates after the gap component: the gap is gone
    // before its EndGap runs. Seen at Shipyard's "Bust tricks across the rooftop gap" (Goal_Jnk_Tetris_A / _B: StartGap
    // flags = PURE_AIR, the far roof's EndGap on ProSet1_Lnch_01's invisible trigger plane 2 units above it) - only
    // landings on the kicker counted. RiderGapTracker::fetch_gap_condition_masks.
    kLandingFrameKeepsGroundGaps,
    // (round SPECIALGAP) A lip trick on a moving object keeps where the lip began riding with the object: THPS4.exe's
    // lip step (0x004C56E0) adds the ride's move of the frame (the ride tracker's carried move, 0x00505A80 after its
    // update 0x005057D0) to the skater's position and to the lip's start (+0x36E8, kept by the lip's start at
    // 0x004C7635 from the position before the lip); leaving the lip state puts the skater back at that start
    // (0x004BC960, 0x004BC98E-0x004BC9E7). THUG2 (0x0050BF50) sets the lip's start (+0x258) to the contact point - the
    // skater's own place on the object's rail - every frame, so a lip-out on a moving object began on the rail, not
    // where the skater came up (on Shipyard's crane container, over the coping's flat top instead of in front of the
    // bowl's wall: the fall landed on the flat sideways, a bail). SkaterPhysicsModule::step_coping_move.
    kLipStartRidesObject,
    // (round LIONS2) ObjectExists with no id= looks up id 0 - the local skater, so it's true while one exists: THPS4.exe's
    // ObjectExists (0x00428170) looks up whatever its id resolver (0x00475010: id= as a structure, a name or a number)
    // gave back, 0 when there was none. THUG2's (0x00462340) is false then. Its skutils.qb ped_speech_accept begins `if
    // NOT ObjectExists <ped_id> return` (the id unnamed): with THUG2's rule no ped's speech ever started - Zoo's
    // Elephant Trainer said "to talk" and pressing it closed the prompt. objects::set_object_exists_reads_id_zero.
    kObjectExistsReadsIdZero,
    // (round SOUNDDROP) An object's sound starts from its WAVE's range, not the call's `dropoff=`: THPS3's (0x004C5A90 ->
    // 0x004C5580 with the sound-table entry's dropoff) and THPS4's (0x00437B00 -> 0x004376F0 with the entry's +0x10;
    // Obj_Playsound 0x00424130 only hands its dropoff on to the playing sound's record, which a looping / positional sound's
    // frame update reads) did. THUG2's (and THUG1's, 0x0042F070) works the start out from the call's dropoff when it gives
    // one. A one-shot with dropoff=5 (Stompy's steps) is heard from the wave's range (the default 85 ft) there, from 5 ft
    // here. AudioMixer::set_object_sound_range_from_wave.
    kObjectSoundRangeFromWave,
    // (round T1BRAKE) The balance (Balance::tick_frame) as THUG1.exe's 0x0050B9C0 works it. A push against the lean
    // inside BalanceSafeButtonPeriod (1000 ms in THUG1's physics.qb) ramps in with the time since the balance began:
    // elapsed / period as a float (0x0050BC10-0x0050BC30) - THUG2's (0x00579EC2) is an integer division, 0 there: no
    // push at all for the first second. And its sums in THUG1's order and roundings: the lean's growth
    // ((lean * gravity * instable) * frame * 60 + lean) + 60 * (frame * (instable * lean speed)), each part stored as a
    // float (0x0050BB0F-0x0050BB7F; THUG2 groups it ((frame * instable * gravity * 60) + 1) * lean + ...); a push
    // (acc * frame * 60) * ramp (0x0050BC34-0x0050BC62); the shake's rnd(50) / 100.0 (a double, 0x0050BD97 - THUG2's
    // * 0.01F). A manual's first second - down held from the start of a manual, the meter pushed up - parted the twin
    // session's balance at once (its OffMeterTop came at frame 195 in THUG1, never in ours: no ManualLand, so the
    // skater stayed in the manual and never braked).
    kBalanceRampedSafePush,
    // (round T1BAIL) The stat tracker's bail reset (AttributeTracker::get_reset, from ClearPanel_Bailed: the script
    // stats_message_bail, the stats goals not stood on cleared, the air / jump counts) runs for every skater in every
    // mode - THUG.exe's 0x0044FC80 has no test; THUG2's 0x0051CA00 runs it only when the tracker is operative
    // (0x0051C950: a career, its goals activated, not the main menu, a custom skater).
    kStatsBailResetUngated,
    // (round T1BAIL) Wait n frames is n x 1000.0 / 60.0 ms, truncated (THUG.exe's Wait 0x0051F050: 0x0051F14F-0x0051F18D,
    // the doubles 0x0066A460 / 0x0062EEA8) - THUG2's n x 16.666666F (0x0044A0D0) is a ms short whenever n is a
    // multiple of 3: "Wait 3 frames" 49 ms, not 50. With THUG1's whole-ms countdown (kWaitWholeMs) its 50 ms take a
    // fourth Update: GeneralBail's SetRollingFriction <HeavyFriction> / Wait 3 frames / SetRollingFriction <Friction>
    // held the heavy friction a frame longer in THUG1 (the twin session's bail at frame 321). cscript.h
    // WaitFramesRule::kSixtieths.
    kWaitFramesInSixtieths,
    // (round T1DIFFS1) Wait 999 frames is a frame sync: THPS4.exe 0x00507340 waits 999 frames by 0x0050740E, one off a
    // count of the vblanks its frame loop waited for this frame (0x00429180, 0x004293AD-0x004293C8), 16 ms only when
    // none is left - script_cfuncs.cpp frame_sync_wait. (Round PHYS6 keyed it on kWaitWholeMs; THUG.exe's Wait
    // 0x0051F050, also whole ms, has no 999 case - its frames are only the count x 1000.0 / 60.0 - so it is a fact of
    // its own.)
    kWaitFrameSync,
    // (round T1DIFFS1) The turn about an axis in place (kTurnAngleInPlace) as THUG.exe's 0x00406150 works it: the unit
    // (0x00403820: (y y + x x) + z z, its square root and 1 / it stored as floats) and the flattening (0x00405AD0: the
    // dot product x, y, z, stored) in place, then the dot product of the two directions summed x, y, z and stored as a
    // float, clamped to [-1, 1] (0x004061F0-0x00406224), acos stored as a float (0x0040622C-0x00406239), the side
    // (cross . b) summed x, y, z - THPS3's 0x0040FFB0 sums x, z, y and takes acos of the dot unclamped.
    kTurnAngleSumsXyz,
    // (round T1DIFFS1) With kBashSetsSpeed: the skater's reset leaves the bash as it is - only the trick component's
    // construction turns it on (THUG.exe 0x00452080, +0x1330 = 1, called only from the component's constructor
    // 0x00454850; no other reference, the vtable included), as THUG2's reset leaves it. THPS3's / THPS4's reset turns
    // it on (kBashSetsSpeed). THUG1's SkaterInit, OnGroundExceptions and InAirExceptions turn it off at once (BashOff).
    kBashKeptAtReset,
    // (round T3DIFFS1) The wall ride's start without THUG2's "rising with no wall above the hit" refusal (THPS3.exe's
    // 0x004A32C0: no feeler between Wall_Ride_Delay's test and the angles' - wall_above_hit is THUG2's).
    kWallrideNoWallAboveTest,
    // (round T3DIFFS1) The wall ride's start at any speed along the wall: THPS3.exe's 0x004A32C0 reads no
    // Wall_Ride_Min_Speed (nor has its exe or physics.qb the name: the career would read THUG2's 75).
    kWallrideNoMinSpeed,
    // (round T3DIFFS1) No ceiling test in the wall ride's step: THPS3.exe's 0x004A38C0 makes two collision calls only
    // (ahead 0x004A3EE6, down 0x004A4091), THPS4.exe's 0x004C2670 never calls its ceiling test 0x004BEB80 (the only
    // reader of Skater_default_head_height). THUG2's keep_off_ceiling_at_wall (and THUG1's 0x00563860) ends the ride
    // when something overhead is within the skater's height.
    kWallrideNoCeiling,
    // (round T3DIFFS1) Off a wall ride's edge (no wall ahead, none beneath) the skater straightens up and goes into the
    // air where it is: THPS3.exe's 0x004A38C0 and THPS4.exe's (no 18.0 anywhere in its exe) push it no further. THUG2
    // (0x0050F830) and THUG1 (0x0056E8C0: 18.0 three times) move it 18 out from the wall first. off_wall_edge.
    kWallrideLeftInPlace,
    // (round T3DIFFS1) No "free revert": the special friction's index (SetSpecialFriction) only climbs until a combo's
    // landing / bail clears it - THPS3.exe's index +0x8820 zeroed only at 0x004AF0A7 / 0x004B0E02 and the reset
    // 0x004AD338, no Physics_Time_Before_Free_Revert in its exe or scripts. THUG2's Friction::update_free_revert takes
    // one off each such wait.
    kNoFreeRevert,
    // (round T3DIFFS1) A manual leaves the braking flag as it was: THPS3.exe's ground step clears +0x84C5 only in its
    // no-balance branch (0x004A22D2); the manual's branch (0x004A2283-0x004A22BE) leaves it. THUG2 clears it every manual
    // frame - the turn round (0x0049D740 reads it) then runs for a manual begun while braking.
    kManualKeepsBraking,
    // (round T3DIFFS1) Landing with the velocity straight down (x and z 0) and down held stops the skater whatever the
    // air was: THPS3.exe's landing (0x004A3047-0x004A3073) has no landed-from-vert test; THUG2 not after vert air.
    kStraightDownStopAnyAir,
    // (round T3DIFFS1) The balance trick's own two buttons left out of the trick events by the balance as it is when the
    // pad is read: THPS3.exe's input task (0x00498EA0 -> 0x004B49D0, before the skater's update) filters by +0x464's
    // kind as the last update left it. THUG2 filters by the list taken at the previous update's start (update_buttons,
    // then get_buttons) - one update late.
    kBalanceButtonsCurrent,
    // (round T3DIFFS1) A grind started with the velocity exactly across the rail goes forward: THPS3.exe's 0x004A60F0
    // takes the rail's way when the dot is >= 0, no draw. THUG2 tosses a coin (rnd(2)). THPS4.exe's grind start 0x004C6750 the same (forwards when 0 <= the direction . velocity,
    // no call of the generator). SkaterPhysicsModule::grind_along_rail.
    kGrindStartNoCoinToss,
    // (round T3DIFFS1) An air bonk plays its sound whatever the wall's slant: THPS3.exe's 0x004A08A0 calls 0x004AAFF0 at
    // every bonk not taken over by a trigger (0x004A0D43-0x004A0D5F). THUG2 only off a face whose normal's y < 0.05.
    kBonkSoundEveryBonk,
    // (round T3DIFFS1) A wall deflect (the wall bounce, the ground's side collision) turns the physics matrix and copies
    // it whole into the display matrix (THPS3.exe 0x0049FCB0, 0x0049FE73-0x0049FEE8). THUG2 yaws each by the angle.
    kDeflectCopiesDisplay,
    // (round T3DIFFS1) The rail step's feeler ahead points along the frame's whole move - the position less the object's
    // old position, where the frame began (THPS3.exe 0x004A4A60 at 0x004A5910-0x004A591D). THUG2 (0x0050DDF0) takes the
    // move from a copy made after a corner's segment change.
    kRailFeelerMoveFromFrameStart,
    // (round T3DIFFS1) The wall bounce's second (corner) feeler starts one lift above the position (THPS3.exe 0x0049FF00
    // at 0x004A0267-0x004A027C). THUG2 starts it two lifts up. THPS4.exe's 0x004BD370 (0x004BD82B-0x004BD88E) the same.
    // SkaterPhysicsModule::check_wall_ahead.
    kCornerFeelerOneLift,
    // (round T4DIFFS1) Skitching and settled at the tow point (not drawn to a new one), the ground check runs - the
    // skater kept to the ground under him with Physics_Ground_Snap_Up_SKITCHING / Physics_Ground_Snap_Down_Skitching,
    // the skitched object left out of its feeler, its triggers fired, GroundGone and the air when there's none: THPS4.exe
    // ground step 0x004C0594-0x004C05BB (the skitch flag +0x348C, the drawn-in flag +0x2868), ground check 0x004BBD40
    // (0x004BBDD5 / 0x004BC35B: the two values; 0x004BBE4C: the skitched object's collision object +0x60C ignored by the
    // movables' walk 0x0041D7AB). THUG2's (0x0050EE70) only feels the terrain under the skater, 36 above to 200 below:
    // he stays at the tow point over a kerb or a gap. While drawn to a new point neither runs (THPS4).
    // SkaterPhysicsModule::move_on_ground.
    kSkitchKeepsToGround,
    // (round T4DIFFS1) A wall ride onto another object fires the left one's SKATE_OFF and the new one's SKATE_ONTO
    // (THPS4.exe wall ride step 0x004C2670 pushes 4 then 5 at 0x004C32EC-0x004C3308, as its ground check does): kKickEvents
    // {1,4} then {1,3}. THUG2's (0x0050F830) fires {1,5} (off the edge) then {1,3}. SkaterPhysicsModule::wall_ride_step.
    kWallrideObjectChangeSkateOff,
    // (round T4DIFFS1) A landing after a step-up waits only while the skater rises faster than 10 or the face is steep
    // (THPS4.exe air step 0x004C0B70: 0x004BDDF0's step-up, then vel.y <= 10 and normal.y >= 0.1 land) - THUG2 adds
    // "and more than 500 ms since the ride on a moving object stopped". SkaterPhysicsModule::land_on_hit.
    kLandingStepUpNoRideTimer,
    // (round T4DIFFS1) The vert wall followed in the air while riding an object too (THPS4.exe air step 0x004C0B70: the
    // follow tests only the vert wall and vert air flags +0x340C / +0x3404); THUG2's skips it while riding.
    // SkaterPhysicsModule::do_air_physics.
    kVertWallFollowWhileRiding,
    // (round T4DIFFS1) The recover in the air leaves early only while riding an object, rising or on a spine transfer
    // (THPS4.exe 0x004B8870: 0x004B8895-0x004B88C7 - not (vel.y <= 0 or not riding) and (no spine or not riding)). THUG2's
    // (0x00504B40) leaves whenever the spine (acid drop) flag is on, so a spine transfer held over flat ground keeps its
    // lean; THPS4's clears vert air and turns the skater upright. SkaterPhysicsModule::recover_in_air.
    kRecoverDuringSpine,
    // (round T4DIFFS1) The skater's WaitAnim waits for the time asked even past the animation's end (THPS4.exe's WaitAnim
    // member, in the dispatcher 0x004CF1E0, case 0x74CF5C94: no limit). THUG2's (0x0047FDCE) waits at most to the end.
    // gfx::set_anim_wait_unclamped, the local skater's only (THPS4's only WaitAnim is the skater's).
    kAnimWaitUnclamped,
    // (round T4DIFFS1) A lip trick's start scans no gaps (THPS4.exe's lip start, in 0x004C6750, goes from the matrix to
    // trigger 7 and LipTrick: its gaps only by the per-frame check 0x004D6330 after the state's step). THUG2's lip start
    // scans them before LipTrick. SkaterPhysicsModule::start_lip_trick.
    kLipStartNoGapScan,
    // (round T4DIFFS1) The balance's frame-scaled terms as THPS4.exe's 0x0049CBF0 works them: each term rounded to a float
    // first and then scaled by the frame (0x004B3F10: x frame x 60, left unrounded) - the cheese's rate, the lean's two
    // growth parts (instable stored as a float; instable x lean x gravity, then instable x lean speed, each added and
    // stored in turn), the push (Lean_Acc, then x frame x 60 x the safe period's ramp). THUG2 (0x00579EC2) groups them
    // unrounded; THUG1 (balance_ramped_safe_push) stores the scaled terms too. Balance::tick_frame.
    kBalanceFrameScaleLast,
    // (round T1DIFFS2) The air wallplant's press test is its last: after the speed, the approach angle and the wall
    // above, the Wallplant_Trick press looked for among the presses no trick has used yet (mask all bits) and marked
    // used (1) when found, its window not stretched by the slow motion - THUG.exe 0x005657B0 calls its trigger check
    // 0x004526F0(trick, 1, -1) at 0x00565B60-0x00565B65, after the approach (0x0056594x) and the wall above
    // (0x00565AEx); THUG2 0x00507500 tests the press first, any press (0x0051FDA0(trick, 0, 0, 1) at 0x00507696), and
    // marks nothing - a jump press an air trick already used plants in ours, not in THUG1.
    kWallplantPressTestedLast,
    // (round T1DIFFS2) The air wallplant tried at a bonk whatever the skater is doing - mid-trick or bailing too (THUG.exe
    // 0x005666A0 calls 0x005657B0 at 0x00566CB6 with no trick or bail test; THUG2 0x0050A2C0 tests +0xE0 / +0x70). With
    // kWallrideWhileTricking the wall ride is tried after it.
    kWallplantWhileTricking,
    // (round T1DIFFS2) No late wallplant: a plant only in the frame of the hit - no Physics_late_wallplant_frames window,
    // no 24 back-off along the move, no facing put along the wall when the window ends (THUG.exe 0x005657B0 returns
    // false on no press, 0x00565B76; its air step 0x0056BAD0 has no countdown; THUG2 0x00507500 / 0x0050CA00 have).
    kNoLateWallplant,
    // (round T1DIFFS2) A wall ride may start straight after a wallplant: only Wall_Ride_Delay since the last wall ride's
    // start is tested (THUG.exe 0x00565F40: +0x360 only); THUG2 0x00508140 also waits it after the last plant's end.
    kWallrideRightAfterWallplant,
    // (round T1DIFFS2) Rolling backwards turned round (no turnaround scripts: career_moves turnaround refused) negates the
    // facing and the right rows of the skater's and the display matrices only - the flip left as it was (THUG.exe
    // 0x0055EE80: four negations, no call; the flip 0x005704F0 is called only from 0x00570560 / 0x005705F0); THPS3 /
    // THPS4 toggle the flip as well (0x0049D6D0 / +0x33FC).
    kTurnRoundKeepsFlip,
    // (round T1DIFFS2) A shoulder button held spins at once - no skater_xbox_shoulder_turn_no_rotate_time wait
    // (THUG.exe's spin 0x0055F050: +0xA0 / +0x100 held, the other up -> the spin speed, no time test; THPS4.exe 0x004B80E0:
    // +0x810 / +0x858 at 0x004B8253-0x004B82A7 / 0x004B830B-0x004B835F; THPS3.exe 0x0049C4C0: +0x8540 / +0x8578 at
    // 0x0049C5D0 / 0x0049C64B); THUG2 0x00504060 waits it unless PartyMod's PS2 controls are on.
    kNoShoulderSpinDelay,
    // (round T1DIFFS2) The two shoulder spin buttons read each on its own: both held, the second's (right's) spin wins;
    // a tap queues its half turn whatever the other button is doing (THPS3.exe 0x0049C4C0: the taps +0x8550 / +0x8588 at
    // 0x0049C4F6-0x0049C535 with no test of the other; held +0x8540 then +0x8578, each setting the speed, 0x0049C5D0 /
    // 0x0049C64B). THUG2 0x00504060 (and THUG.exe 0x0055F050, THPS4.exe 0x004B80E0) spin on one only while the other is
    // up, tap or held.
    kSpinButtonsIndependent,
    // (round T1DIFFS2) The vert target search's feeler starts at the probe point's own height, not 400 above it (THUG.exe
    // 0x0055DF90: the start the point itself, 0x0055E1AE-0x0055E1CE, the end 4000 below; THUG2 0x004FEE10 lifts the
    // start by 0x00646288) - only targets below the point are found.
    kVertTargetFeelerFromPoint,
    // (round T1DIFFS2) DoBalanceTrick carries the balance on only for the same type - a manual and a nose manual are two,
    // and IsATap is not read (THUG.exe 0x0055C370: Type compared with +0x18 at 0x0055C73B, then the start); the balance
    // args and ClearCheese are read (not kBalanceStartByKindOnly).
    kBalanceSameTypeOnly,
    // (round T1WALK) Walking on the ground keeps one speed along the facing (THUG.exe's ground control 0x00465380, its
    // caller 0x00469C50: speed = |velocity|, then velocity = facing x speed): far off the push and slow
    // (max_rotate_in_place_speed / _angle, or min_skid_speed and nearly reversed) the facing turns in place
    // (rotate_in_place_rate; x walk_rotate_factor walking, blocked or with a wall ahead), RotateLeft / RotateRight, the
    // speed left; reversed past max_reverse_angle above min_skid_speed: skid_accel off it, Skid; else the facing eased
    // to the push (worse_turn_factor .. worse_worse_turn_factor, dpad_* on the d-pad, toward best_turn_factor below
    // max_pop_speed) and the speed eased to the target - Skid kept above walk_speed or stop_skidding_speed; the slope
    // measured along the facing (0x00462870); the skid timer counted while the push is full. The forward lock scales
    // the push by how far it points along the facing (0x004649C0's end); the walk speed clamp keeps a RotateLeft /
    // RotateRight too (0x00464F80). THUG2 (0x00528950) steers a velocity apart from the facing.
    kWalkGroundControlScalar,
    // (round T1WALK) The walking acid drop tried on every ground frame (THUG.exe's walk tick 0x00469FED-0x00469FF5) -
    // THUG2 (0x0052D4B0) only once 500 ms have passed since the ground state began.
    kWalkAcidDropAtOnce,
    // (round T1WALK) Getting off the board tilted (up.y <= 0.999), the turn upright over rotate_upright_duration
    // (THUG.exe 0x00467270: axis (-up.z, 0, up.x), angle acos(up.y); upside down (up.y <= -0.999) the right row, pi; below
    // the horizontal the skater 6 along its up and into the air) - its vert air boost then applies. THUG2 (0x0052AF40)
    // never starts it.
    kWalkRotateUprightOnDismount,
    // (round T1WALK) The ground below a walker felt from 1 above to 4800 below (THUG.exe 0x00463340) and the model shaded
    // by that hit; with nothing there: back to the frame's start, the velocity zero, on the ground, Land - THUG2
    // (0x00527080) feels uber_frig_current_height x 12 down, shades by a second feeler and turns the walker round.
    kWalkUberFrigStops,
    // (round T1TURNMS) The sharp turn's ramp (below a speed of 10, the first 600 ms) as held x rate / 600.0 (a double),
    // the rate stored as a float before it is multiplied by the frame (THUG.exe 0x0055E790: 0x0055E865-0x0055E873) -
    // THUG2 (0x00503560: 0x00503634-0x0050365D) multiplies by 0.0016666667F and keeps the rate in the register.
    kGroundTurnRampDivides,
    // (round T1VERTOFF) The walker's air steering keeps the speed along the jump whenever it is faster than the push
    // asks - with no push too (the target 0) - and eases the side to the push's side always (THUG.exe 0x00462CF0;
    // get_begin 0x00467270 sets no unsteered flag): getting off in vert air keeps the ramp's speed and the boost.
    // THUG2 (0x00526850) stops the speed along the jump at once with no push unless the jump was unsteered (begun
    // off the ground outside vert air, +0x1958), whose side it zeroes. FootMovement::steer_jump_source.
    kWalkAirSteerKeepsSpeed,
    // (round TWIN6CAM) The cameras' per-frame blend (THUG.exe 0x00435F10, every caller of it the camera THUG2 calls
    // 0x004E4340 from: the skater camera 0x0044B550 / 0x0044BED0, the walk camera 0x004615D0 / 0x00461440): the frame's
    // seconds x 60.0 (a double, 0x0062EEA8) stored as a float first, the result stored as a float - THUG2 (0x004E4340)
    // keeps both in the register. camera_blend.
    kCameraBlendRoundsFrame,
    // (round TWIN6CAM) The walk camera stops turning only when each row of where it should look is within
    // 0.99989998 (the double 0x0062FEF0; about 0.81 degrees) of its own - each dot product stored as a float (THUG.exe
    // 0x004615D0: 0x00461A71-0x00461AEB; the third through 0x00402110) - THUG2 (0x005251D0: 0x00525687-0x00525703) stops
    // within 0.99 (0x00645450, about 8.1 degrees), the dots unrounded: THUG2's camera sits still behind a walker turned
    // up to 8 degrees, THUG1's keeps following.
    kWalkCameraSettlesCloser,
    // (round TWIN6CAM) The walk camera's swing to the walker's facing and its right-stick turn with THUG.exe 0x004615D0's
    // roundings: the facings' dot and the lock angle's cosine stored as floats (the angle x the double 0x0062D610, stored,
    // 0x00461703-0x0046174E), the walker's flat speed stored before and after its square root (0x004617A3-0x004617D6), the
    // lerp by speed all in floats (0x004610A0), the stick's turn with its cosine stored too (0x0042F6D0) - THUG2
    // (0x005251D0, 0x00524D70, 0x00525468) keeps those in the register.
    kWalkCameraSwingRounded,
    // (round TWIN7PHYS) A jump off a rail or a lip runs the node's TriggerScript once, with the jump's event
    // (THUG.exe: the rail 0x0056CE20 pushes TRIGGER_JUMP_OFF 2 to 0x00567140 at 0x0056CFD9, the lip 0x0056B010
    // TRIGGER_LIP_JUMP 9 at 0x0056B20A; THPS4.exe 0x004C4878 (2) / 0x004C590F (9) to 0x004C60A0; THPS3.exe 0x004A4C0F
    // (2) / 0x004A5BCC (9) to 0x004A5FF0) - THUG2 runs it twice, with the jump's events and then the getting-off ones
    // (0x0050DFD3 / 0x0050DFDF: {2,4} then {13,4}, the lip's {7,2} then {7,4}): a source script that tests no
    // TriggerType (its gaps) ran twice.
    kRailJumpTriggersOnce,
    // (round TWIN7PHYS) WaitAnim's and the frame-passed test's time worked out by division in doubles, stored as a
    // float: frames / 60.0 (0x0062EEA8), milliseconds / 1000.0 (0x0066A460), a percentage's range x n / 100.0
    // (0x0062EA00) (THUG.exe 0x004329E0: 0x00432D10-0x00432D64, 0x00432F57-0x00432F61) - THUG2 (0x0047FDCE,
    // 0x004800D3) multiplies by 1/60F, 0.001F, 0.01F: 13 frames come out a bit above thirteen 1/60 s steps of the
    // animation's clock, and the wait ends a frame later than THUG1's. gfx::set_anim_times_divide.
    kWaitAnimTimeDivides,
    // (round TWIN13) Following a vert wall through the air, the face the feeler finds is the wall only when its normal
    // turns towards the wall's: the square root of the dot of the two (x, z) taken as it is - a face turned away gives
    // no root (NaN), not above the tolerance, and the wall is lost; the dot and the root stored as floats (THUG.exe
    // 0x0056BAD0: 0x0056C2DC-0x0056C316, the root 0x005F8400 with no fabs) - THUG2 (0x0050D288-0x0050D2B1) takes the
    // root of the dot's absolute value: a face turned away from the wall (the far side of a thin wall, a back face)
    // is the new wall, the skater put on it and pushed off along its normal.
    kVertWallTurnedFaceLost,
    // (round TWIN14) The collision's line-triangle test THUG2's in all but its order of operations (THUG.exe 0x00415C70,
    // which THUG1's world, object and instance line tests call): p, the offset and q stored as floats, the
    // determinant and the barycentric coordinates each summed x, y, then z, the distance's dot y, x, then z (0x00402110),
    // 1.00001 a double (0x0062E2F8). THUG2's 0x0040B420 sums the determinant z, x, y, u z, y, x, v z, x, y and the
    // distance's dot z, y, x. At the 24-bit precision both ran at the sums' last bits differ: a ground feeler's hit
    // (and the skater snapped onto it) a float step apart, drifting frame by frame (the twin's 20261224-122207 from
    // frame 12). render::CollisionMaths::kThug1 (engine/render/collision_state.h).
    kLineTriangleSumsInAxisOrder,
    // (round TWIN14) The matrix square-up (THUG.exe 0x00404C60, every caller's - the skater's finish of each frame
    // 0x00511080's counterpart among them) sums its two dot products y, x, then z, each stored as a float; THUG2's
    // 0x00405170 z, y, x. They choose which row is rebuilt first: near-equal, the other row, and the facing a float
    // step apart (the twin's 20261224-170303 from frame 21). maths::SquareUpSums::kYxz (base/maths/mat4.h).
    kSquareUpDotsSumYXZ,
    // (round TWIN15) The vector library's flatten onto a plane (THUG.exe 0x00405AD0 - the ground step's gravity and the
    // velocity aligned to the floor, 0x00405B50, among its callers), projection (0x00405CA0), change of heading
    // (0x00405C10) and angle between two vectors (0x00405F50) sum their dot products and squared lengths x, y, then
    // z (and its set_length 0x00434480 stores its length and scale as floats, its yaw 0x0042F6D0 - which THUG1's ground
    // turn, 0x0055ED10's turn and the wall bounce call where THUG2 turns the velocity inline - its sine and cosine); THUG2's (0x00406080, 0x00406200, 0x004061A0, 0x00406460) sum x, z, y or z, y, x. At the 24-bit precision both
    // ran at, the last bits differ on a sloped normal: the velocity a float step apart, and the position after the
    // frame's move (the twin's 20261224-170303 from frame 206, 20261224-122207 from 147). maths::VectorSums::kXyz
    // (base/maths/vec4.h). (Round TWIN16) The same library's matrix-vector products sum each component's terms row 0,
    // 1, 2, then 3: 0x00402140 (a point times the matrix - the skitch's hook point 0x0044E330 through the car's
    // matrix among its callers), 0x00415900 (the rotation part), 0x00438450 / 0x00451360 (a vector times a matrix),
    // 0x00476A60 (a local offset), 0x004866B0 (the orthonormal inverse); THUG2's 0x0040AF60, 0x0040B090,
    // 0x0041F470, 0x00434200, 0x0048A260, 0x00416DF0 sum 3, 1, 2, 0 and other orders (the skitching skater's
    // position a float step apart: the twin's 20261224-122207 at frame 495). maths::rows_summed_in_order (mat4.h).
    kVectorSumsXyz,
    // (round TWIN15) The ground's friction (THUG.exe 0x0055D100) and rolling friction (0x0055D860) multiply the
    // friction's rate by 60.0 and the frame first - the slowing (rate x 60 x frame) x the squared length, the rolling
    // scale (rate x 60 x frame) / the length - and sum their squared lengths x, y, z, each stored as a float. THUG2's
    // (0x004FE1F0, 0x004FE730) take ((squared length x frame) x rate) x 60 and (frame / length) x rate x 60, the
    // rolling length summed z, y, x. At the 24-bit precision both ran at, the speed after friction a float step apart
    // every frame it rolls (the twin's 20261224-170303: the velocity's z at frame 206, the position after the next
    // move). skater::apply_friction / apply_wheel_drag (core_physics_ground.cpp).
    kFrictionRateFirst,
    // (round TWIN17) The C runtime's acos (THUG.exe 0x005F88D0 - every acos of its engine: the wall deflection
    // 0x0055ED10, the path follower's arc 0x0050FAB0, the ground check 0x00568C80, the turn about an axis 0x00406150...)
    // takes its SSE2 path (0x00602A70) whenever the exceptions are masked, the x87's precision bits not tested
    // (0x005F88F8): the acos of a double. THUG2's (0x00623630) works sqrt((1 + x)(1 - x)) on the x87, each step rounded
    // by the 24-bit precision both games ran at, then FPATAN: the angle a float step or more apart (the twin's
    // 20261224-170303 at frame 376: the deflection off a side wall, the facing's z). maths::set_acos_in_double
    // (base/maths/x87.h) - every X87 acos.
    kAcosInDouble,
    // (round TWIN19) A script's float RandomRange (THUG.exe 0x0040ACA0, its only use of the steps: 0x0040AE30) divides
    // the span x the pick by the double 32760.0; THUG2's (0x0046FBD0, 0x0046FD40) multiplies it by the float 1/32760
    // (0x38000801): the value a float step apart now and then (found reading the car scripts' random speeds; the twin's
    // 20261224-122207 split at frame 862 was GetRandomValue's and the mph below). script::set_random_range_divides
    // (engine/script/token_reader.h) - every RandomRange, both random streams.
    kRandomRangeDivides,
    // (round TWIN19) A script's miles an hour made inches a second as THUG.exe does it: x 5280 x 12 / 3600 in doubles
    // (0x0043AFF0 Obj_SetPathVelocity and its acceleration, 0x0043CEF0 Obj_MoveToNode's speed and acceleration,
    // 0x00457580 a wheel's three grip velocities) and back in its engine sound (0x0045FC40: / 12 / 5280 x 60 x 60) -
    // THUG2's x the float 63360 x the float 1/3600 (0x004269F0, 0x00434F20) and x 1/17.6 (0x0043C690); every one of
    // their 7 / 5 sites. maths::set_mph_in_steps (base/maths/speed_units.h). The twin's 20261224-122207 at frame 862: a
    // car's path speed a float step apart.
    kMphInSteps,
    // (round TWIN19) The rotation about any axis (THUG2 0x00404C60 - the skater's recover in the air, Mat4::spin_by's
    // every caller) as THUG.exe's 0x004048C0 builds it: the axis normalized summed x, y, z, the C runtime's cosine
    // stored as a float before 1 - cos. maths::set_axis_angle_from_stored_cosine (base/maths/mat4.h) - every use of the
    // builder. The twin's 20261224-170303 at frame 847: recovering in vert air, the matrix a float step apart.
    kAxisAngleFromStoredCosine,
    // (round TWIN19) The acid drop's (and spine transfer's) turn eased as THUG.exe 0x0055F810 multiplies it:
    // ((-2 x t) x t) x (t - 1.5) (0x0055F86C-0x0055F885) - THUG2's 0x00504A60 ((t - 1.5) x t) x t x -2; its only
    // site. The twin's 20261224-170303 at frame 854: in vert air, the skater's matrix a float step apart.
    kAcidDropEaseScaleFirst,
    // (round TWINTH9) An object's first update in the frame it was made, also when it was made after the frame's object
    // walk - a level's objects made by its load (the front end's spawned scripts), a Create from a spawned script: each
    // of THPS3.exe's / THPS4.exe's objects had a task of its own (THPS4.exe 0x004AE290, THPS3.exe 0x00472A00), and a task
    // added while the list ran ran in that pass, the list starting again from the front after the task that added it
    // (THPS4.exe 0x00405DF0 / 0x00405C40, THPS3.exe 0x004107E0 / 0x004106F0). THUG2 updates every object in one walk
    // (-900, 0x0045F4A0) before the front end's spawned scripts (-2000, 0x0054F380): an object they make first updates in
    // the next frame - a level's car generator one pick behind the source game's from the start
    // (objects::set_new_objects_update_same_frame, compositemgr.h).
    kNewObjectsUpdateSameFrame,
    // (round TWINTH12) An object's own collision where its model's frame was drawn: two of the object's updates late.
    // THPS4.exe's moving object writes its model frame's local transform from its old position (its position before
    // the update's move, the object's +0x50; the model's frame: object +0x60C -> +0x50, its local +0x70..), and the
    // frame's world transform (+0xF0.., what the collision reads) is made from the local only by the render's scene
    // sync (0x005037D0 -> 0x00474A20 at 0x005039F7 -> 0x004729E0: world = local x the parent's world,
    // 0x00472EBB-0x00472F51): the skater's checks in frame k meet a car where it was at the start of frame k - 2 (the
    // twin's sch run: the wall-ahead check at K 1738 hit TRG_Car_Random_South05's front face at z -959.249 - its
    // position of frame 1736 less the model's 136.94; ours met it at its position of frame 1737, a frame earlier).
    // THUG2 places the collision after each update (0x0041C980). objects::set_collision_two_updates_late
    // (collision_component.h) - every object's collision component.
    kCollisionTwoUpdatesLate,
    // (round TWINTH13) The ground's friction and rolling friction slow the velocity along its direction (the friction
    // never brings it to rest). THPS3.exe's friction (0x0049E150 - the speed cap's heavy air friction and the stance friction) takes
    // the velocity times (its squared length, summed x, y, z, over its length, summed z, x, y), times (friction x frame) x
    // 60, off - no test that the change is longer than the velocity; its rolling friction (0x0049E410, from 0x0049E550
    // with the frame x 60) takes the velocity made unit times rolling friction x that off, unless any of the change's
    // components is larger than the velocity's - then, and at or below 0.0001, it brings it to rest (0, 0, 0, 1 at
    // 0x0049E533; round TWINTH14 - the twin's foun K 1856: 12.8 to rest where ours had kept it). THUG2's (0x004FE1F0,
    // 0x004FE730) take ((the squared length x frame) x friction) x 60 by set_length, and (frame / length) x rolling x 60
    // times the velocity, each to rest (w 1) when the change is longer. The twin's foun run at K 214: the heavy air
    // friction's y a float step apart (411.276337 / 411.276367), every air frame after. skater::apply_friction /
    // apply_wheel_drag (core_physics_ground.cpp).
    kFrictionAlongDirection,
    // (round TWINTH13) The vector align onto a plane (the velocity onto the floor in the ground step, the facing onto the
    // hit's and the ground's planes in the ground check...) sums its dot product y, z, then x: THPS4.exe's 0x004050D0
    // works its flatten inline ((n.y v.y + n.z v.z) + n.x v.x, stored) where THUG2's 0x004060F0 calls its flatten
    // 0x00406080 (x, z, y). At the 24-bit precision both ran at, the aligned vector a float step apart on a sloped
    // normal. maths::set_align_dot_yzx (base/maths/vec4.h) - every Vec4::align_to_plane.
    kAlignDotSumsYzx,
    // (round TWINTH13) The ground step turns the velocity into the floor's plane at any speed: THPS3.exe's 0x004A21AE
    // and THPS4.exe's 0x004BFE87 call their align with no test before; THUG2's ground step only above 0.001
    // (0x006461D8). Slower than that, the velocity's last bits (a zero's sign at a standstill, the twin's THPS3 K 2:
    // 80000000,00000000,80000000) differ. SkaterPhysicsModule's ground step (core_ground.cpp).
    kAlignVelocityAtAnySpeed,
    // (round TWINTH13) A wall's deflection turns the velocity with its sine stored as a float and its cosine left in the
    // register, as those games' ground turn (kGroundTurnFloatRate): THPS4.exe 0x004BD1F0-0x004BD21B (in 0x004BD120),
    // THPS3.exe 0x0049FD83-0x0049FDBD; THUG2's 0x005039F0 turns by both unrounded (turn_about_y). The twin's THPS4 sch
    // K 471: x 3ff12be6 (THPS4, the float sine) / 3ff12be8. SkaterPhysicsModule::deflect_from_wall.
    kWallDeflectFloatSine,
    // (round TWINTH13) The drawn normal's blend steps by Normal_Lerp_Speed x (frame length x 60): THPS3.exe
    // 0x0049EBB1-0x0049EBC2, THPS4.exe 0x004BBB96-0x004BBBA4; THUG2's 0x004FEA50 by (speed x frame length) x 60 - a
    // float step apart (0.1: 0.10000000149 / 0.10000000894). The twin's THPS3 foun: the drawn normal an ulp apart from
    // K 41, THPS3's break_vert (which pushes off along it) K 338. SkaterPhysicsModule::update_ground_normal.
    kNormalBlendFramesFirst,
    // (round TWINTH14) A turn's last step - the angle left, smaller than the turn's step - goes through the rate: the
    // angle over the frame stored as a float, times the frame. THPS3.exe's side feelers' turn along a wall
    // (0x004A1E32-0x004A1E44) and slope turn (0x0049DBA8-0x0049DBBA), THPS4.exe's (0x004BFDA5-0x004BFDB7,
    // 0x004BA792-0x004BA7A4); THUG2's (0x005059A3, 0x00501C3B) take the angle itself - an ulp apart now and then.
    // last_turn_step (below): SkaterPhysicsModule::check_side_feelers / turn_down_slope.
    kTurnLastStepThroughRate,
    // (round TWINTH14) The turn about an axis sums its acos's dot product of the two unit directions x, y, z: THPS4.exe
    // 0x00405730 (0x004058B7-0x004058C9); THPS3.exe's 0x0040FFB0 (0x004100E5-0x004100F7) and THUG2's x, z, y. The
    // directions nearly the same (a skater facing along the wall it slides on), the acos turns a float step of the dot
    // into a much larger one of the angle (the twin's THPS4 sch K 10399: the facing after the side feelers' turn).
    // turn_around_axis (below), with kTurnAngleInPlace.
    kTurnAngleDotXyz,
    // (round TWINTH14) The side collision works as on the ground whatever the skater's state: THPS3.exe's 0x004A15E0
    // (from the lateral hits 0x004A1520) tests no state - no return in a wall ride, no extra air reach, no wall ride
    // tried and no push out of the wall in the air; THUG2's 0x0050A2C0 has those tests. The ground step runs on after
    // the skater goes into the air (kGroundStepRunsOn), so THPS3's side collision then still takes the ground's way
    // (a face more than 0.25 up: nothing), where ours pushed the skater out by a tenth of the overlap (the twin's foun
    // K 3172: off the walkway's edge, x 0.47 apart). SkaterPhysicsModule::check_side_collision.
    kSideCollisionAnyState,
    // (round TWINTH15) The side collision's push out of a wall in the air measures how far the hit is from the feeler's
    // start with its squares summed x, y, z: THPS4.exe's 0x004BF240 calls its squared length 0x00403940 (0x004BF4BB);
    // THUG2's 0x0050A2C0 sums them inline z, y, x (0x0050A504-0x0050A51E). At the 24-bit precision both ran at, the
    // overlap - and the push, a tenth of it - a float step apart now and then. Everything else in THPS4's side
    // collision is THUG2's (the wall ride return, the air reach, the push's set_length and its 0.1, the ground's 0.25
    // test, the deflection, the feeler onto the wall). SkaterPhysicsModule::check_side_collision.
    kSidePushDistanceXyz,
    // (round TWINTH16) The path follower (a car's, a tram's, any object on Obj_FollowPathLinked) measures its lengths
    // with the vector library's squared length, summed x, y, z: THPS4.exe's 0x004AB2F0-0x004AC91D calls 0x00403940 for
    // the segment and the distance along it where its tick 0x004ABF60 and corner 0x004ABD20 start a segment, and for the
    // arc's four lengths (0x004AB450: short of the node, the segment, the half chord, the bisector), and sums the
    // distance left to the node in its corner test z, x, y (0x004AB930: 0x004AB9F7-0x004ABA05). THUG2's 0x00469B00-
    // 0x0046AA9F sums them inline z, y, x (or x, z, y). At the 24-bit precision both ran at, the arc's centre and
    // radius a float step apart: a car on its corner an ulp off now and then (the twin's sch: O 292, car 0xdcc05677,
    // and every car's arcs after). objects::set_path_lengths_by_helper (path_follower.h).
    kPathLengthsXyz,
    // (round TWINTH16) The path follower's arc radius as (short of the node / the bisector) x the half chord: THPS4.exe
    // 0x004AB450 at 0x004AB718-0x004AB71C (FDIVR short of, FMUL half chord); THUG2's 0x00469B80 (half chord /
    // bisector) x short of. objects::set_path_radius_short_first (path_follower.h).
    kPathArcRadiusShortFirst,
    // (round TWINTH16) The skater put at a node (a restart, a level's start) turned by the node's Angles about z, then
    // x, then y: THPS3.exe's 0x0049BCC0 (the skater's matrix +0x354: 0x0040F090 z, 0x0040EFE0 x, 0x0040F030 y, each
    // times 0x0040F7A0) - its moving objects' 0x0048A7B0 and cars' 0x00485E60 compose them so too; THUG2's 0x0041A730
    // x, y, z (THPS4.exe's 0x00403740 too). A node turned about all three gives a matrix some float steps apart: the
    // twin's can at K 1 - its restart TRG_Restart_Parking_Lot04 (0.741766, -1.570794, -0.000002), the up row
    // bf2cf388,3f3cbe29,3670549b in THPS3 against bf2cf36f,3f3cbe40,35d439bc (each simulated exactly by its order).
    // Rider::glide_to_node. (round TWINTH18) Every node-angle site through maths::Mat4::init_from_node_angles
    // (maths::set_node_angles_zxy): the skater (Rider::glide_to_node), moving objects (KinematicsModule::face_node - THPS3's
    // 0x0048A7B0 zero test z, y, z: an object whose Angles set only x is left unturned, 34 GameObject nodes in THPS3's
    // levels) and cars (DrivableModule::glide_to_node).
    kNodeAnglesZxy,
    // (round TWINTH18) Obj_Hover's period spread a fixed 100 ms either way: THPS4.exe's Obj_Hover (the motion member
    // functions' case at 0x004A776A) takes the period 1000 / Freq (0x004A77A4-0x004A77AE), then adds Rnd(201) - 100
    // (0x004A77B3-0x004A77CC, 0x00402BF0) - THUG2's (0x004238D0) period - period / 10 + Rnd(period / 5). The bob itself
    // (0x004A1C60-0x004A1CA9) is THUG2's 0x00423740. Seen in the twin's sch at O 0: every cash icon (Init_Cash_Icon's
    // Obj_Hover Amp=10 Freq=1) drew Rnd(201) in THPS4, Rnd(2000) in ours - each bobbed at another period, and the draw
    // left the game's stream elsewhere for every draw after. objects::set_hover_spread_fixed (motion.h).
    kHoverSpreadFixed,
    // (round TWINTH19) PreselectRandomPedestrians as THPS4.exe's (0x00517DA0): a part is a candidate unless no_random
    // or level_specific without this level (no exclude_from_levels test); the pedestrian nodes' own parts are taken
    // and left out of the draw (allowed_to_pick 0); then num parts drawn as Rnd(the list's size), drawing again while
    // the part drawn isn't allowed_to_pick (0x00518089-0x005180B5) - no light / tan / dark first, no random_index; at
    // the end allowed_to_pick and preselected are taken off every part. THUG2's 0x005AB690 draws among the matching
    // parts first, then the rest. The twin's sch: PreSelectRandomPedMHeads drew Rnd(23) 17 times in THPS4, ours
    // Rnd(3), Rnd(2), Rnd(3). commands::set_preselect_by_redraw (preload_cfuncs.h).
    kPreselectByRedraw,
    // (round TWINTH19) PausePhysics leaves the frame-end square-up running: THPS4.exe's skater update 0x004C8ED0 tests
    // its paused flag (+0x3258, set by PausePhysics 0x004CF8E2, cleared by UnPausePhysics 0x004CF40E) at 0x004C9481
    // and, paused, only updates the camera (0x004C948F-0x004C958D) before going on to the update's end, where both
    // physics matrices ([+0x634]+0x40 and +0x80) are squared up about up (0x00403370 at 0x004C9EB6 / 0x004C9EC9) every
    // frame. THUG2's PausePhysics (0x00517A80) holds the finalize component too, which squares them up (0x00511080). The
    // twin's alc at K 4133 / 5514 / 6894 (agt_WaterKill03Script -> SK3_KillSkater_Water's PausePhysics): THPS4's
    // facing went on alternating 3eaaa865 / 3eaaa866 while paused, ours stood still. objects::set_square_up_while_paused
    // (finalize_physics.h).
    kSquareUpWhilePaused,
    // (round TWINTH19, the user's decision) Moving objects' and peds' updates suspended by distance as THPS4 did:
    // THPS4.exe's moving-object set-up 0x004A01D1-0x004A0358 - the distance DefaultMovingObjectSuspendDistance x 12
    // (+0x2A8, its square +0x2AC), never suspended (+0x2A0) unless a Pedestrian or given a SuspendDistance (x 12),
    // NeverSuspend / the NoLOD integer never, a distance of at most 0.001 the object's lod_dist1 x 12 (+0x5D8, 50 by
    // default - 0x0049FFA4); its test 0x004A16E0 - not with no viewer (the skate module's +0x8D8: more than one
    // skater, or a camera of the skater's camera list in use - 0x004F9280), nor in the object's first frames (+0x2A4),
    // nor with more than one viewport; the camera's distance squared (x, z, y) past the square. A far ped / car / object
    // runs only the moving object's base update (0x004A1840 with 0: no script, no motion, no animation - its callers
    // 0x004981A0, 0x00499326, 0x0049B2E3, 0x004AE2D6). THUG2's suspension (the suspend component 0x00434000 /
    // 0x00434420) runs only in a net game here (dormancy.h). THPS3.exe has none: no SuspendDistance,
    // DefaultMovingObjectSuspendDistance or NeverSuspend name or checksum.
    // objects::set_suspend_as_source (dormancy.h); the THPS4 node's own values: the converter's SourceSuspension.
    // (round TWINTH25) The test is the object's own, first thing in its task - a far object doesn't move that frame -
    // and refused while the object's first-frames counter (+0x2A4) isn't 0: 3 from 0x0049F721, 3 and one off at once
    // from vtable +0x4C (0x004A2240 -> 0x004A2260(1)), one off per update proper (0x004A2260 at 0x004A2469, from the base
    // update 0x004A1840 at 0x004A1ACA). THUG2's suspend task decides after the updates, a frame later, after 3 LOD
    // frames. DormancyModule::test_far_as_source (GameEntity::set_own_far_test).
    kSuspendAsSource,
    // (round TWINTH20) A random pedestrian's randomized part drawn as THPS4.exe's 0x0045E130 (called at its appearance's
    // randomized_desc_id slots, 0x0045FDBA / 0x0045FE78): no random_set filter; when no part of the list is allowed and
    // not already_selected, every part's already_selected cleared; then Rnd(the list's size) (0x00402BF0) drawn again
    // until the part drawn is allow_random and not already_selected. THUG2's 0x00485E20 gathers the allowed parts (by
    // random_set) and draws Rnd(the fresh ones). objects::set_random_part_by_redraw (cas_options.h).
    kRandomPartByRedraw,
    // (round TWINTH22) The level reset at every run's start: THPS3.exe's gameflow.qb GameFlow_StartRun runs ResetLevel
    // (its CFunction 0x0043A690 -> 0x004397A0) right after ReplayInit in every mode but the park editor - the clean-up
    // keeping the skaters (0x00438880(1): each skater reset - 0x004AC970 / 0x004ACA10 -, every other object deleted,
    // the spawned scripts killed - 0x00428270), the node array parsed again (0x00419870(0, 0): the node objects made
    // again at their nodes, their scripts from the start), the run not over (+0xF2), the skaters' graffiti (0x004BFB00).
    // THUG2's GameFlow_StartRun runs none (its ResetLevel, 0x00566900, only at a net game's launch and by script).
    // PortedCareer_RunStarted (THPS3's ReplayInit) then runs modules::Skate::reset_level_objects.
    kLevelResetAtRunStart,
    // (round TWINTH22) A moving object stuck to the ground put AT the ground's point at once: THPS4.exe's 0x004A8600
    // (every moving object class's vtable +0x54 - Obj_StickToGround calls it at 0x004A7237, the path follower each
    // frame at 0x004A0D3F): the right row up x at, a line from |DistAbove| x 12 over to |DistBelow| x 12 under, the
    // cached triangle first (0x0041CFA0) else the world (0x005061B0), the position the hit. THUG2's 0x00425F40 keeps
    // the height to make up as a ground offset that Update closes at 384 in/s^2 (and turns cars on three feelers). Seen
    // at sch's peds: SK4_PedScript's `Obj_StickToGround distAbove=3 distBelow=6` then `off` at a ped's creation put
    // TRG_Ped_Gen_03 20.09 under its node by THPS4's frame 0; ours' stayed at the node. objects::
    // set_stick_to_ground_at_once (motion.h).
    kStickToGroundAtOnce,
    // (round TWINTH23) A goal's time limit is the game's run clock: THPS3.exe has no goal manager - its run's 2:00 is the
    // game mode's clock (default_time_limit), ResetClock (0x0041EBB0: the clock module's +0x60 ms zeroed, 0x00449CE0)
    // and UnpauseClock in GameFlow_StartRun; the clock module's task (0x0044A1A0 -> 0x0044A2C0) adds ftol(frame x
    // 1000) at 0x0044A38F before the spawned scripts' update (0x00428360) - and ShouldEndRun (0x00422040 ->
    // 0x00433D40) ends the run once the clock's whole seconds reach the limit, exactly (no 20 ms over: THUG2's
    // 0x00553EA0). The time left beeps from the skate module's task (0x00436920 -> 0x00437D10, ahead of the clock's:
    // the time left before the frame's step), as the game mode's beeps (0x00437C80: start 10 s, rate 10 - each beep the
    // next a tenth sooner, at least 0.2 s), timer_beeps' gate, with the time left the limit - the clock's ms x 0.001F
    // (in doubles). THUG2's goals beep once a second under 10 s. The classic run goal stands in for THPS3's clock
    // (goals::Objective::reset_timer / tick_frame).
    kGoalClockIsRunClock,
    // (round TWINTH23) An object's first update by its class: THPS3.exe gives each of its node objects a task of its own
    // whose first un-suspended call is short - a game object's (Class 0x395585FC, made by 0x004847A0 -> 0x00483320; its
    // task 0x00484790 - round TWINTH27: that is THPS3's bouncy object, now game/world/bouncy_object.h's; THPS3's game
    // object, Class GameObject, is made by 0x00489470 -> 0x00489230, its task 0x00489460 -> 0x00489410, and does the
    // same with its mark at +0x3CC) runs its script (0x00427940) and only marks +0x41E (0 -> 1), skipping the base update 0x0048B630
    // (the last position kept, the motion at vtable +0x2C, the model) - so a Create's teleport shows at once and its move
    // starts a frame later; a pedestrian's (0x00494FA0 -> 0x00494480, task 0x00494ED0) runs neither the script nor the
    // update, marking +0x428 (and +0x42A = 0); a vehicle's (0x00485760 -> 0x004849E0, task 0x00485020 -> 0x00484DB0)
    // runs no script, marking +0x3CC, but its motion 0x00484C00. The marks are zeroed by the constructors only. Their
    // tasks join the running list (0x004107E0), so the first call comes in the pass that made them (TWINTH9:
    // kNewObjectsUpdateSameFrame). THUG2's GameEntity::tick_frame runs the script and every component from the first
    // update. objects::set_first_update_by_class (compositemgr.h).
    kFirstUpdateByClass,
    // (round TWINTH24) Obj_Hover's bob phased by the ms clock: THPS4.exe's moving object update (0x004A1C60-0x004A1CA9)
    // takes the bob's phase from 0x00543E40 - the vblank count 0x00B1F368 x 1000 / 60, the stopwatch's get_time -
    // modulo the period; THUG2's 0x00423740 from the game clock (0x0044ECE0 + the offset 0x00696D60), which pauses, runs
    // at the slow motion and counted on from another start. Seen in the twin's sch: every cash icon's bob a quarter
    // period apart from frame 0 (TRG_CASH_ICON_01 at y -100.30 in THPS4, -88.38 in ours at frame 1).
    // objects::set_hover_on_ms_clock (motion.h).
    kHoverOnMsClock,
    // (round TWINTH25, port decision D-29) ProfileEquals asks the profile as THPS3.exe's (0x00421440): without a skater
    // object, in a game of one player (0x0043A060) or with the game mode's is_frontend (0x004342A0), the profile 0
    // (0x004385D0(0)), else false - THUG2's 0x005AEF60 is false in a game of one player and asks the first skater in
    // one of more -, and its description test 0x004AD590 knows trickstyle=<style> (the
    // profile's +0x594, its info's trickstyle) where THUG2's 0x0057FED0 has none (it ignores the key: true for every
    // style). The career's goal_scripts.qb SetUpSkaterDefaults runs from GameFlow_StartRun with no skater: with THUG2's
    // ProfileEquals every skater took no set, so the career copy had decided the custom skater's. Ours:
    // career_cfuncs.cpp cfunc_profile_equals.
    kProfileEqualsAsSource,
    // (round TWINTH27) The skater updated before the level's node objects: THPS3.exe gives each object a task of its
    // own, all at priority 0 (0x00410520's argument), and its task list puts a new task in front of the ones of its
    // priority (0x004107E0: before the first whose priority is not above it) - the newest runs first. The skater's task
    // (0x00472A00, made at 0x00475D23) is made after the level's node objects', so the skater moves before them in each
    // frame: a bouncy object (0x004843D0) or a vehicle (0x00484C00) tests the skater where he is this frame. Seen in the
    // twin's foun: Foundry's Barrel_01 knocked in THPS3's frame 1851, ours in 1852 - the skater bit-identical in both.
    // THUG2's object list is walked by priority, newest first in each (lists::append_vertex), but its skater has priority
    // -500 (the skater's constructor) - after every object of priority 0. Ours: the skater put at priority 0 once the
    // level's node objects are made (ParseNodeArray). objects::set_skater_after_level_nodes (compositemgr.h).
    kSkaterAfterLevelNodes,
    // (round TWINTH28) A moving object's path step divided by the dot of the path's direction and the object's heading:
    // THPS3.exe's path tick 0x00493EA0 (called by every moving object's path step 0x0048B200 with the heading +0x374
    // unless Obj_PathHeading is off) takes distance / dot (0x00493EC2-0x00493EF6), 1 when the dot is 0 or unordered;
    // THUG2's 0x0046A640 (0x0046A66B-0x0046A6A1) and THPS4.exe's 0x004ABF60 (0x004ABF8D-0x004ABFC2) multiply. An object
    // facing across its path when it starts leaps along it in its first step: seen in the twin's foun, the valve peds
    // TRG_Ped_Valve_A_Freed / _B_Freed step 0.3347 in THPS3's frame 2 (their heading 1.5708 across a path along z),
    // ours 0.0004. objects::set_path_step_divides (path_follower.h).
    kPathStepDividesByHeading,
    // (round TWINTH28) THPS3's path corners keep their overshoot: past an arc's end (THPS3.exe 0x00493EA0 case 2,
    // 0x004940C4-0x004940DC) and a blend's (case 3, 0x00494389-0x004943A7: along less twice the length) the distance
    // left is added to the next straight's along by 0x00493220; THUG2's 0x0046A640 and THPS4's 0x004ABF60 zero it -
    // Foundry's valve peds leaving a corner (objects::set_path_corner_carry).
    kPathCornerCarry,
    // (round PORTGAP 6) THPS4's part of kFirstUpdateByClass: a game object's (Class GameObject / LevelObject, made by the
    // inits 0x0049AF12 / 0x0049B2C5) first un-suspended update - its task 0x0049B3C0 -> 0x0049B2E0 - runs its script
    // (0x00412B90) and only marks +0x6A8 (0 -> 1), skipping the base update 0x004A1840(1); a pedestrian's (0x004AE290) and
    // a vehicle's (0x004981A0) are whole. The far test's counter (+0x2A4) is taken off in that base update: 2 on the
    // game objects and 1 on the peds, cars and pros at School's frame 0, so the cash icons are held off a frame later.
    // objects::set_first_update_by_class (compositemgr.h), FirstUpdateRule::kGameObjects.
    kGameObjectScriptFirst,
    // (round THPS4DRIFT) THPS4's chase camera kept clear of the world by one probe: 0x004DA190 (0x004DBB16-0x004DBCDB) looks
    // from the point `distance` in front of the camera back to it (0x005061B0, movables too; the faces THPS4's camera
    // collides with, 0x80 - a converted face's passes flag is its inverse -, not collidable ones with them) and puts the
    // camera at 0.9 of the hit's fraction, no nearer than 11.9 - nothing else. THUG2's 0x004E4360 looks 2 past the camera,
    // stops 2 short of the hit, at least 13.9 out, then pushes the camera 8 off walls at its sides and turns it back
    // to the skater. And its zoom by a script's look-around factor is put at once (0x004DC0A7: factor x the state's zoom),
    // where THUG2 eases it. The far objects are measured from this camera (kSuspendAsSource): School's cash icons 05,
    // 19 and 20 were held off and let go 1-2 frames away from THPS4's. skater_camera_update.cpp, get_zoomed_offsets.
    kChaseCameraOneProbe,
    // (round THPS4DRIFT) THPS4's chase camera turns with the skater's drawn matrix of the frame before: the skater's update
    // 0x004C8ED0 moves the camera (0x004C9DA5 -> 0x004C86C0 -> 0x004DA190, which reads +0x32F4) before it renews that
    // matrix at its end (0x004CA030 -> 0x004C5DC0, from +0x594). THUG2's camera object is updated after the whole skater.
    // So the frame after a take-off still looks along the ramp's up: skater_camera_update.cpp seen_matrix.
    kChaseCameraLastDrawnMatrix,
    // (round THPS4DRIFT) Where the far objects are measured from (Skate::viewer_pos) noted after the objects and the
    // skater, before the goals: THPS4's skate module copies the camera's place (0x004F92D8) in its own update, the last
    // of the task list (kGoalsAfterObjects), and then runs its goals - so the frame a goal moves the skater and its
    // camera, the objects are still measured from the old place. Skate::late_goals_tick.
    kViewerNotedAfterObjects,
    kCount,
};
// NOT ORIGINAL (round CAREERFIX) - the skater's frame length `length` (THUG2's: the slow-motion frame) as the career's
// game timed it by its cheats (kCheatSlomo, kCheatFrameTime; `in_air`: the skater in the air state). `length` itself
// with neither difference, so THUG2's skater is timed as the original.
[[nodiscard]] float cheat_frame_length(float length, bool in_air);
// NOT ORIGINAL (round TWIN6CAM) - the cameras' per-frame blend of `rate` for a frame of `seconds` as the career's game
// worked it out: objects::frame_blend (0x004E4340), or THUG.exe 0x00435F10's with kCameraBlendRoundsFrame.
[[nodiscard]] maths::X87 camera_blend(float rate, float seconds);
// NOT ORIGINAL (round T3CHEATS2) - the cheats of a career's game whose effects THUG2's engine never had, each on when
// the career's own flag of it is (career_cheats::cheat_on: never outside such a career). THPS3's (THPS3.exe pushes the
// name's checksum and reads its flag, 0x004B5310 - or its debug global CheatSnowBoard / CheatFirstPerson, which no
// script of the game sets):
//   kSnowboard (CHEAT_SNOWBOARD): the ground turn times Snowboard_turn_multiplier and the velocity not turned by it
//     (0x0049C130), the skater turned round above 500 instead of Skater_Flip_Speed (0x0049D740), the velocity on the
//     ground drawn toward the facing by SnowBoard_Friction instead of put along it (0x0049E5E0), YawBetween always
//     false (0x004AEAE0 - a landing never "sideways");
//   kGiant / kKid (CHEAT_GIANT / CHEAT_KID): the skater drawn twice / 0.3 times its size (0x004A7930 - outside the front
//     end; Giant first);
//   kFirstPerson (CHEAT_FIRST_PERSON): the skater camera at the skater's head (0x004A7CF0).
enum class SourceCheat : uint8_t { kSnowboard, kGiant, kKid, kFirstPerson };
[[nodiscard]] bool source_cheat_on(SourceCheat cheat);
// THPS3's snowboard turnaround speed (0x0049D740: 500.0 in place of Skater_Flip_Speed)
inline constexpr float kSnowboardFlipSpeed = 500.0F;
// The skater's draw scale its game's size cheats give (1: none) - 0x004A7930: Giant 2, Kid 0.3 (0x0058EA30).
[[nodiscard]] float source_cheat_draw_scale();
// NOT ORIGINAL (round PHYSFIX) - GameEntity's late script test while a profile is in use: the local skater of a career
// whose game had kScriptAfterTricks, with a Trick component that runs (it calls tick_script_late).
[[nodiscard]] bool skater_script_after_tricks(objects::GameEntity* object);
// (round PHYS17) kExceptionsAtObjectStep: the skater's exception step (SignalRouteTable::run_triggered on its script).
void run_skater_exception_step(objects::GameEntity* skater);
// NOT ORIGINAL (round PHYS10) - kGroundBackwardsUndoesTurn's matrix: the local skater's display matrix as its update
// began (noted by its Trick component's update, before the trick checks and the script - where THPS3.exe 0x004A8816
// saved it).
void note_update_start_display(const maths::Mat4& display);
[[nodiscard]] const maths::Mat4& update_start_display();
// NOT ORIGINAL (round T3SHOP2) - a run started (gameflow.qb GameFlow_StartRun, the script command
// PortedCareer_RunStarted): with kRandomSeedAtRunStart both random streams seeded with the vblanks (THUG2's game clock,
// 60 a second as THPS3's frames) since the last run's start - since start-up for the first, as THPS3's count -, unless a
// recorded run is playing back (keep_recorded_streams: its streams are the recording's, as THPS3's replay playback
// seeded with the stored seed, 0x004084F0). Without it nothing.
void run_started();
// NOT ORIGINAL (round T3SHOP2) - while set, run_started leaves the streams as they are: a recorded run (devtools/physrec.h)
// puts the recording's own.
void keep_recorded_streams(bool keep);
// Whether the career in use's game had `difference` (false with no profile in use).
[[nodiscard]] bool differs(EngineDifference difference);
// NOT ORIGINAL (round PHYS11) - the skater's turn from `a` to `b` about `axis` (maths::get_turn_around_axis), unclamped
// (NaN past the cosine's range) in a career whose game had kTurnAngleAcosUnclamped.
// (round PHYS15: in a career whose game had kTurnAngleInPlace, `axis` normalised and `a` / `b` flattened across it and
// normalised, in place - THPS3.exe 0x0040FFB0's arithmetic.)
[[nodiscard]] maths::X87 turn_around_axis(maths::Vec4& a, maths::Vec4& b, maths::Vec4& axis);
// NOT ORIGINAL (round TWINTH14) - a turn's last step: `angle` itself (THUG2's), or in a career whose game had
// kTurnLastStepThroughRate (angle / frame) stored as a float, times `frame`, stored.
[[nodiscard]] float last_turn_step(float angle, float frame);
// The profile's `engine` flag names, in EngineDifference's order (for the pipeline / logs).
[[nodiscard]] const char* difference_name(EngineDifference difference);

// NOT ORIGINAL (round PHYSDIFF) - [debug] balance_log (thug2-decomp.ini, default 0): "balance-log:" lines - each frame of
// a balance trick its values (Balance::tick_frame) and each wobble set (RiderTeeterMoves::set_wobble), in every mode,
// to check a career's balance against its game's formulas. Logging only: nothing it reads or changes is the sim's.
[[nodiscard]] bool balance_log_on();

} // namespace skater::career_physics
