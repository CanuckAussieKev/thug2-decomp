#pragma once

// NOT ORIGINAL (round T4GOALS3) - exceptions kept on the object, as THPS4's member functions kept them: Obj_SetException
// Ex=<event> Scr=<script> [params={...}], Obj_ClearException <event> and Obj_ClearExceptions were members of THPS4's
// moving objects (its member dispatch 0x004A4620) writing the object's own exception table (+0x348; the skater's
// events go to it - 0x004A9EC0 marks the entry pending there). THUG2's Obj_SetException / Obj_ClearException /
// Obj_ClearExceptions are scripts (events.qb: SetException / ClearEventHandler... on the CALLING script's handler
// table), so a THPS4 statement on another object - `<trigger_obj_id>:Obj_ClearExceptions` in goal_start,
// `<trigger_obj_id>:Obj_ClearException SkaterLanded` in the combo letters' fail - cleared its caller's handlers and left
// the object's alone (a retried combo goal lost at once: the letters' SkaterLanded handler, never cleared, fired at the
// skater's reset), and one in a script spawned on an object set the handler on that script, not the object.
// So THPS4's statements are ported as these members (the converter's renames), on every object: the handler table is
// the object's own script's (made if it has none - THUG2's objects take events through it: Entity::pass_event_to_script).
//   Obj_SetObjectException Ex=<event> Scr=<script> [params={...}]   an exception handler (the Default group)
//   Obj_ClearObjectException <event>                                that event's handlers gone, and its OnExceptionRun
//   Obj_ClearObjectExceptions                                       the Default group's handlers gone, and OnExceptionRun
// (the clears as THUG2's ClearException / ClearExceptions scripts do on their own script)

#include <cstdint>

namespace script {
class Script;
class Struct;
} // namespace script

namespace objects {

class Entity;

namespace object_exceptions {

// The member function `name` on `object`, if it is one of these: 1 done; 2 when it isn't one of them.
int run_member(Entity* object, uint32_t name, script::Struct* params, script::Script* script);
// Their names as script symbols (member functions by name) - once at start-up, before the scripts load.
void register_script_functions();

} // namespace object_exceptions

} // namespace objects
