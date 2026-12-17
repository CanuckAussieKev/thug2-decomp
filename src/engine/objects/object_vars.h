#pragma once

// NOT ORIGINAL (round NODROP) - object variables: the member functions THPS3's and THPS4's scripts keep numbers on an
// object with (Obj_VarSet Var=<n> value=<v>, Obj_VarGet Var=<n> name=<param>, Obj_VarInc / Obj_VarDec / Obj_VarNeg
// Var=<n>, Obj_VarAdd / Obj_VarSub Var=<n> value=<v>, the conditions Obj_VarEQ / Obj_VarNE / Obj_VarGT / Obj_VarGE /
// Obj_VarLT / Obj_VarLE / Obj_VarAND Var=<n> value=<v>, and
// Obj_VarPrint). THUG2 dropped them; the ported levels' scripts use them (THPS4 San Francisco's Muska beats counter,
// THPS3's and THPS4's goal objects' counts...), so every object has them again, as THPS4's moving objects had: a
// small array of integers per object, all 0 when it is made (THPS4's CMovingObject member function 0x00424690, the
// array at +0x6C). The scripts of the source games use variables 0 to 2; an index outside the array is a script
// error (logged) and does nothing / is false.
// Every object answers them (Entity::invoke_method_by_name, after its components), so no component or node flag is
// needed; the values live beside the objects (an object's are dropped when it is deleted).

#include <cstdint>

namespace script {
class Script;
class Struct;
} // namespace script

namespace objects {

class Entity;

namespace object_vars {

// The variables an object has.
constexpr int kCount = 8;

// The member function `name` on `object`, if it is one of these: 1 true, 0 false; 2 when it isn't one of them.
int run_member(Entity* object, uint32_t name, script::Struct* params, script::Script* script);
// The object is going: its variables are dropped.
void forget(const Entity* object);
// Their names as script symbols (member functions by name) - once at start-up, before the scripts load.
void register_script_functions();

} // namespace object_vars

} // namespace objects
