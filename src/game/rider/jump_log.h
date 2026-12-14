#pragma once

// NOT ORIGINAL - [debug] jump_log (thug2-decomp.ini, default 0), the skater's half (the engine's: engine/objects/jump_log.h).
// Lines "jump-log: f=<frame> ..." that follow the jump button to the ollie, to find where a press that crouches the
// skater is not followed by the jump on its release. What each line is:
//   "jump button pressed/released as the pad sees it ..."  the pad's event for the button and whether it was posted to the
//        skater (the gates: input_events, disabled, net_disabled), or not read at all (the button locked)
//   "skater <stage>: ..."   the skater's state at the button's press / release / the crouch ending: state (ground, air,
//        wall, lip, rail, wallplant), physics mode (skating / walking), crouched (and for how long), the button as the
//        skater's input holds it, the pose flags that are on, the skater's script, the input gates, the event handlers
//        set for the jump events (the "exceptions")
//   "release check: ..."    each time the skater's code asks whether the jump was let go (jump_released): crouched,
//        button held, and the answer - with "taken" it posts Ollied
//   "Jump member: ..."      the script command Jump (core physics): what it did and the check that refused it
//   "Walk_Jump: ..."        the walking jump's script command and the walking jump itself
//   "event ... reaches the handler ..." / "NO handler"  the event (the button's, Ollied) finding the script that
//        should start the ollie; "exception" replaces the running script, "interrupt" runs on top of it
//   "script started ..." / "command ..."  for 90 frames after a release, the scripts started on the skater and the commands
//        its scripts run - what took over from the ollie.
//   (round PHYS5) "watching ... (landed)", then "orientation ..." each frame of the window: a landing's scripts and
//        commands, and per frame the object's facing, the display matrices' headings, the velocity's, the flip; "turned
//        round ..." when rolling backwards turned the skater round.

#include <cstdint>

namespace skater {
class SkaterPhysicsModule;
} // namespace skater
namespace objects {
class FootMovement;
} // namespace objects

namespace skater::jump_log {

// Once a frame, at the end of the skater's update: the switch followed, the button / crouch / state changes noted.
void end_frame(SkaterPhysicsModule* skater);
// jump_released() ran: whether the skater was crouched, whether the button was down, and what it answered.
void release_check(SkaterPhysicsModule* skater, bool crouched, bool button_down, bool taken);
// The Jump member was called (core physics): `refused` names the check that stopped it (null: it jumped).
void jump_member(SkaterPhysicsModule* skater, const char* refused, int charge_ms, float speed);
// (round PHYS5) The skater was turned round for rolling backwards (turn_round_if_backwards); `how` names the path.
void turned_round(SkaterPhysicsModule* skater, const char* how);
// The walking jump: `factor` the jump's height factor, `refused` null when it jumped.
void walk_jump(const objects::FootMovement* walker, const char* where, const char* refused, float factor);

} // namespace skater::jump_log
