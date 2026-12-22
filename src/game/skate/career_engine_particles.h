#pragma once

#include "engine/script/context.h"

namespace objects {
class GameEntity;
} // namespace objects
namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round T3PARTICLES, the user's decision D-103) - the skater particles a ported career's game made in its
// engine, not its scripts: THPS3's (THPS3.exe's particle manager - the Particle::Manager task 0x004FF5E0 and its two
// kinds of system), decompiled and driven as THPS3's skater drove them, drawn with THUG2's flexible particle systems.
//
// THPS3's skater members, and what its engine did (the member switch 0x004AEAE0):
// - SparksOn [RailNotRequired] (0x004B1CC7 -> 0x004B2070): the skater's sparks made when it has none (0x0048FFA0); the
//   member then sets "sparks need the rail" unless RailNotRequired is given. SparksOff (0x004AF90A -> 0x004B2170): the
//   system destroyed at once, every spark with it. Each skater update (0x004A9060, after the physics): sparks that need
//   the rail end when the skater isn't grinding (state 4), then the system is put at the skater (0x004B2270).
// - The sparks (0x0048FFA0; Neversoft's own simulated system, updated by 0x005008B0): up to 100, 2 emitted an update
//   from the system's origin, in a cone about its z axis (x within +-55 degrees, y within +-15: a direction
//   normalise(sin x, sin y, cos x)) at 512 - 612 units a second, living 0.1 - 0.15 s, no force; each drawn as a triangle
//   (0x00490180): its head, its tail 0.75 of the way back along its path, the tail moved (0.75, 0.75, 0.75); the head
//   (240, 240, 176, 255), the other corners (64, 48, 16, 16) (0x00490110); blended (0x44), no texture. The system's
//   frame is the skater's (0x004B2270): at its position, its up kept, its right and forward turned round unless the
//   skater runs backwards along the rail (its +0x575, which a turn round flips - THUG2's rail_backwards) - the sparks
//   fly out behind it.
// - BloodParticlesOn name= bone= [start_col end_col num blend_mode fixed_alpha emit_w emit_h size growth time angle
//   speed life grav] (0x004B098C -> 0x004B2400): a RenderWare particle system (0x00490240) at the bone unless the bone
//   has one; it lasts `time` seconds (0x004B27C0 counts it down each update, then BloodParticlesOff), following the
//   bone's position, its axes fixed (z up). BloodParticlesOff bone= (0x004AEEDA -> 0x004B24E0): the bone's destroyed.
//   A bone the skeleton hasn't is its first. Without `bone` neither does anything.
// - The RenderWare system (the particle plugin - 0x00523EE0..0x00524080 its setters, 0x005248F0 its particles, the
//   FountainParametric node 0x005252E0 and the Direct3D draw 0x005259A0): `num` particles, each with its own random
//   start on the w x h emitter, direction (dx, dy, 1 - dx^2 - dy^2) - dx, dy within +-angle/90 -, speed and phase; at
//   age t (its phase plus the system's clock, round its life) a particle is at start + t v + t^2 g/2 (g = grav, up),
//   its colour start -> end and its size size -> size x growth over its life: a camera-facing quad a quarter of its
//   size each way from its centre (aspect across). Textured from THPS3's dictionaries (the skater's, then the global
//   one - Models\Bits\bits.tdx: breath.png, Blood_1.png, Grass_1.png...).
// - At the skater's reset (KillSkater, a restart: 0x004AD380 -> 0x004AC970) its sparks and every bone's system end.
// - SetTerrainParticleProperties (0x00417E40, terrain.qb x8) only fills a table (0x008E2920) nothing in THPS3.exe reads:
//   THPS3 drew no terrain particles - nothing to answer.
//
// The commands below are what the career's skater layer runs for those members (the content pipeline's
// career_anims.ts SKATER_RIGS engineParticles: its scripts installed under THUG2's names for them while the career
// runs). THPS3's colours are Direct3D's (255 = 1); THUG2's particle shader doubles them (128 = 1), so the quads take
// them halved. Its random numbers are the game's (THPS3's RenderWare system drew its own sequence).
namespace career_particles {

// CareerSparksOn [RailNotRequired] / CareerSparksOff: the skater's sparks (see above). True.
bool cfunc_career_sparks_on(script::Struct* params, script::Context context);
bool cfunc_career_sparks_off(script::Struct* params, script::Context context);
// CareerBloodParticlesOn ... / CareerBloodParticlesOff bone=: a bone's system (see above). `bones` (a structure:
// <source bone name>=<the skeleton's bone>) names the skater's bones by its game's names; `textures` the folder under
// images\ its textures are loaded from when the particle dictionary hasn't them; `game` (round REACH-T4NODES2) names
// each as that game's own, `<game>_<name>`. False without a bone.
bool cfunc_career_blood_particles_on(script::Struct* params, script::Context context);
bool cfunc_career_blood_particles_off(script::Struct* params, script::Context context);

// Each skater update, after its physics: its systems moved on a frame (nothing when it has none).
void skater_frame(objects::GameEntity* skater);
// The skater's reset: its systems end.
void skater_reset(objects::GameEntity* skater);

// The commands above installed (from career_particles::register_script_functions).
void register_engine_particle_functions();

} // namespace career_particles
