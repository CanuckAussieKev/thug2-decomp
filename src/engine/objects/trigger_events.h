#pragma once
#include <array>

// The event lists the trigger component's probe_touches_zone / get_trigger_node are given (const tables of three ints: an event,
// a sub-event, 0), in the exe's read-only data. Defined in trigger_component.cpp.
extern const std::array<int, 3> kWheelLeavesEvents;      // vehicle wheel leaving the ground
extern const std::array<int, 3> kWheelLandsEvents;       // vehicle wheel landing
extern const std::array<int, 3> kCrossingEvents;         // a vehicle or wheel crossing a trigger
extern const std::array<int, 3> kPullUpEvents;           // pulling up from a hang
extern const std::array<int, 3> kHangEvents;             // hanging
extern const std::array<int, 3> kExitHangEvents;         // leaving a hang
extern const std::array<int, 3> kLadderOffBottomEvents;  // leaving a ladder at the bottom
extern const std::array<int, 3> kLadderOffTopEvents;     // leaving a ladder at the top
extern const std::array<int, 3> kOntoLadderEvents;       // getting onto a ladder
extern const std::array<int, 3> kExitLadderEvents;       // leaving a ladder
extern const std::array<int, 3> kProjectileTouchEvents;  // a projectile touching something
extern const std::array<int, 3> kOtherFeelerLeaveEvents; // the other feeler leaving
extern const std::array<int, 3> kJumpTriggerEvents;      // jumping from the ground (the other feeler)
extern const std::array<int, 3> kSkaterEvents0064bB98;
extern const std::array<int, 3> kKickEvents; // kicked off a point rail
extern const std::array<int, 3> kSkaterEvents0064bBb0;
extern const std::array<int, 3> kBonkEvents;   // hitting a wall
extern const std::array<int, 3> kLipEvents;    // a lip trick
extern const std::array<int, 3> kOffLipEvents; // off a lip
extern const std::array<int, 3> kLipOffEvents; // getting off a lip
extern const std::array<int, 3> kSkaterEvents0064bBec;
extern const std::array<int, 3> kWallplantEvents; // leaving a wallplant
extern const std::array<int, 3> kSpinEvents;      // a point rail spin
extern const std::array<int, 3> kJumpEvents;      // jumping off a rail
extern const std::array<int, 3> kGrindOffEvents;  // getting off a rail
extern const std::array<int, 3> kGrindEvents;     // getting onto a rail
// NOT ORIGINAL (round T4GOALS): a rail's events with a third that says which way - landed onto it from off the rail
// (15), on to its next segment (16), off its end (17). THUG2's own scripts never test these numbers (its levels'
// TriggerType arrays come from skutils.qb's GetTriggerArray: 1-14) and the first two are the original's (grind
// onto / off), so they see what they saw; a ported THPS4 rail script tells THPS4's TRIGGER_LAND_ON (landed
// on the rail: THPS4.exe 0x004C1D50 pushes 3), TRIGGER_SKATE_ONTO (the next segment: 0x004C2670 pushes 5) and
// TRIGGER_SKATE_OFF_EDGE (off its end, the ground gone: 1) apart, as its own game did (the level converters'
// script_port railTriggers). Original behaviour: kGrindEvents for the first two, kGrindOffEvents for the third.
extern const std::array<int, 3> kGrindLandEvents;    // landed onto a rail
extern const std::array<int, 3> kGrindNextEvents;    // on to a rail's next segment
extern const std::array<int, 3> kGrindOffEdgeEvents; // off a rail's end
extern const std::array<int, 3> kTaggingEvents;   // the tagging component's trigger
extern const std::array<int, 3> kWalkEvents0064c630;
extern const std::array<int, 3> kWalkEvents0064c63c;
extern const std::array<int, 3> kWalkEvents0064c648;
extern const std::array<int, 3> kWalkEvents0064c654;
extern const std::array<int, 3> kWalkEvents0064c660;
