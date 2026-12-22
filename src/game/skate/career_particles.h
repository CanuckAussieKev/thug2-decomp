#pragma once

#include "engine/script/context.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round SKATERUI2, the user's decision D-101) - THPS4's particle commands, for a ported career's scripts.
//
// THPS4 (THPS4.exe's script commands 0x005105A0-0x00510AF6) keeps its script-driven particle systems by name in a table
// (0x0046B5C0 adds one, 0x0046B550 finds one): CreateParticleSystem makes one and gives it an emit script and an update
// script, which run with the system as their object (its members SetPos ... Emit, the table at 0x005ADD20) and the
// `params` structure as their parameters; each update runs the update script (which places the system: its setpos),
// then - in view - the emit script (0x00469A60). THPS4's skater layer (skater_particlesys.qb) makes the skater's
// systems so - its sparks, blood and splash - and its skater scripts drive them (sparks_on, BloodParticlesOn,
// SkaterSplashOn, JumpJets...) with SetScript, ParticlesOn / ParticlesOff and EmptyParticleSystem; their emit scripts
// emit while ShouldEmitParticles.
//
// THUG2's engine has the same particle family - the flexible particle component's system (engine/objects/
// flexible_particle.h): emit / update scripts run on its object, the same members (setpos, setLife, setColor corner=,
// emit...) - but not THPS4's commands. Here each THPS4 system is a composite object named as the system with a
// flexible particle component (CreateParticleSystem's parameters given to it as THPS4 gave them to its system: max,
// texture, blendmode, type, fix, segments, split, history, perm), placed by its own scripts (FlexibleParticleComponent::
// place_by_scripts - its update script before its emit script, as THPS4's); the other commands find it by that name.
// Only the careers' scripts call them (THUG2's have none of these names): the content pipeline's career_tricks.ts
// CAREER_ENGINE_COMMANDS keeps their calls in a career's skater layer.
namespace career_particles {

// CreateParticleSystem name=<name> [max=256] [texture] [blendmode] [type] [fix] [segments=8] [split=0.5] [history=1]
// [perm] [MaxStreams=2] [params={...}] [emitscript] [updatescript] (0x005105A0; THUG1's 0x00521290 - the same, with MaxStreams): the system made (a second of a name: another object of
// the same name, as THPS4's table took a second entry). True.
bool cfunc_create_particle_system(script::Struct* params, script::Context context);
// SetScript name=<name> [params={...}] [emitscript] [updatescript] (0x00510760): the system's scripts replaced (each
// one given; THPS4 had no test for a missing system - here nothing happens). True.
bool cfunc_set_script(script::Struct* params, script::Context context);
// DestroyParticleSystem name=<name> [IfEmpty=1] (0x00510810): destroyed now, or once it has no particles. True.
bool cfunc_destroy_particle_system(script::Struct* params, script::Context context);
// EmptyParticleSystem name=<name> (0x00510880): its particles gone (THPS4: its count +0x638 cleared). True.
bool cfunc_empty_particle_system(script::Struct* params, script::Context context);
// ParticleExists [name=]<name> (0x005108C0): whether there is a system of the name.
bool cfunc_particle_exists(script::Struct* params, script::Context context);
// ShouldEmitParticles name=<name> (0x00510A50): whether it is on (THPS4's +0x69D); false without one.
bool cfunc_should_emit_particles(script::Struct* params, script::Context context);
// ParticlesOn / ParticlesOff name=<name> (0x00510A80 / 0x00510AC0): turned on / off; whether there is one.
bool cfunc_particles_on(script::Struct* params, script::Context context);
bool cfunc_particles_off(script::Struct* params, script::Context context);

// The commands above installed (from ported_career::register_script_functions).
void register_script_functions();

} // namespace career_particles
