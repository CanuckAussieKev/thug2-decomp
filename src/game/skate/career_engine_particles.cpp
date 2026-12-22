// NOT ORIGINAL (round T3PARTICLES) - a ported career's engine-made skater particles: THPS3's (see
// career_engine_particles.h).

#include "game/skate/career_engine_particles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/gfx/engine.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/flexible_particle_manager.h"
#include "engine/gfx/particle_system.h"
#include "engine/gfx/texture_dict.h"
#include "engine/objects/entity.h"
#include "engine/objects/skeleton_component.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "game/rider/core_fields.h"
#include "game/rider/core_physics.h"
#include "game/rider/skater_state.h"
#include "platform/crt.h"

namespace career_particles {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

constexpr uint32_t kSkaterCorePhysics = 0x5BD63B29; // SkaterCorePhysics (the component type)
constexpr uint32_t kSkeleton = 0x222756D5;          // Skeleton (the component type)
constexpr uint32_t kNewFlat = 0xDEDFC057;           // newflat (THUG2's camera-facing quads)
constexpr uint32_t kDiffuse = 0x515E298E;           // THUG2's blend modes by name (render_pc/simple_material.cpp)
constexpr uint32_t kAdd = 0x02E58C18;
constexpr uint32_t kFixAdd = 0xA86285A1;
constexpr uint32_t kSubtract = 0xDEA7E576;
constexpr uint32_t kFixSubtract = 0x0EEA99FF;
constexpr uint32_t kBlend = 0x54628ED7;
constexpr uint32_t kFixBlend = 0x18B98905;
constexpr uint32_t kModulate = 0x40F44B8A;
constexpr uint32_t kFixModulate = 0x90B93703;
constexpr uint32_t kBrighten = 0x68E77F40;
constexpr uint32_t kFixBrighten = 0xB8AA03C9;

const uint32_t kBone = name_hash("bone");
const uint32_t kBones = name_hash("bones");
const uint32_t kTextures = name_hash("textures");
const uint32_t kGame = name_hash("game");
const uint32_t kName = name_hash("name");
const uint32_t kStartCol = name_hash("start_col");
const uint32_t kEndCol = name_hash("end_col");
const uint32_t kNum = name_hash("num");
const uint32_t kBlendMode = name_hash("blend_mode");
const uint32_t kFixedAlpha = name_hash("fixed_alpha");
const uint32_t kEmitW = name_hash("emit_w");
const uint32_t kEmitH = name_hash("emit_h");
const uint32_t kSize = name_hash("size");
const uint32_t kGrowth = name_hash("growth");
const uint32_t kTime = name_hash("time");
const uint32_t kAngle = name_hash("angle");
const uint32_t kSpeed = name_hash("speed");
const uint32_t kLife = name_hash("life");
const uint32_t kGrav = name_hash("grav");

constexpr double kDegrees = 3.14159265358979323846 / 180.0;
constexpr double kRandomScale = 1.0 / 32767.0; // (THPS3.exe 0x0058F85C)

// --- THPS3's sparks (0x0048FFA0) ---
constexpr int kSparkMax = 100;              // 0x004FFF60(100)
constexpr int kSparksAnUpdate = 2;          // +0xC4 = 1: the emission loop runs to it inclusive
constexpr double kSparkSpreadX = 110.0;     // 0x005002E0(110, 30): the cone, degrees across x and y
constexpr double kSparkSpreadY = 30.0;
constexpr double kSparkSpeed = 512.0;       // 0x005003C0(512, 100): 512 plus up to 100
constexpr double kSparkSpeedRange = 100.0;
constexpr double kSparkLife = 0.1;          // 0x00500420(0.1, 0.05)
constexpr double kSparkLifeRange = 0.05;
constexpr double kSparkTailBack = 0.75;     // 0x00490180 (0x0058E0E8)
constexpr float kSparkTailOffset = 0.75F;   // (the third corner's offset on each axis)
constexpr uint32_t kSparkHeadColour = 0xFFB0F0F0; // 0x00490110: (240, 240, 176, 255), RGBA words, red the low byte
constexpr uint32_t kSparkTailColour = 0x10103040; // (64, 48, 16, 16)
constexpr int kSparkBlendCode = 0x44;

// --- THPS3's RenderWare particle systems (BloodParticlesOn, 0x004B098C's defaults) ---
constexpr uint32_t kDefaultColour = 0xFF808080; // (0x80, 0x80, 0x80, 0xFF) - 0x004904D0's start colour
constexpr uint32_t kDefaultEndColour = 0x00808080;
constexpr int kDefaultNum = 100;
constexpr int kDefaultBlendCode = 0x44;
constexpr double kAngleUnit = 1.0 / 90.0; // 0x005002E0: angle x pi/180 x 2/pi
constexpr float kQuarter = 0.25F;         // 0x005259A0: the camera's axes halved, times half the size

struct Spark {
    std::array<float, 3> pos{};
    std::array<float, 3> vel{};
    float life_total = 0.0F;
    float life_left = 0.0F;
    bool alive = false;
};

// A particle's constants (0x005248F0): its start on the emitter, its velocity and its phase.
struct Fountain {
    std::array<float, 3> start{};
    std::array<float, 3> vel{};
    float phase = 0.0F;
};

struct BoneSystem {
    uint32_t name = 0; // the flexible system's
    float time_left = 0.0F;
    float clock = 0.0F;
    float life = 1.0F;
    float size = 1.0F;
    float growth = 1.0F;
    float half_gravity = 0.0F;
    std::vector<Fountain> particles;
};

struct SkaterParticles {
    bool sparks_on = false;
    uint32_t sparks_name = 0;
    std::array<Spark, kSparkMax> sparks{};
    std::map<uint32_t, BoneSystem> bones; // by the skeleton's bone
};

std::map<uint32_t, SkaterParticles>& skaters()
{
    static std::map<uint32_t, SkaterParticles> all;
    return all;
}

float unit_random() { return static_cast<float>(crt::get_rand() * kRandomScale); }

uint32_t system_name(const objects::GameEntity* skater, const char* what, uint32_t bone)
{
    const std::string text = std::string("career_engine_particles_") + what + "_" + std::to_string(skater->ident()) +
                             "_" + std::to_string(bone);
    return name_hash(text.c_str());
}

// THPS3's blend code: the PS2's alpha register (A - B) x C + D, two bits each from the bottom (A, B, D: 0 the source,
// 1 the destination, 2 zero; C: 0 the source's alpha, 1 the destination's, 2 the fixed alpha) as THUG2's blend mode of
// that formula - the reading the THPS3 level converter gives its particle systems' codes (round LEFTOUT34: 0x44 blend,
// 0x48 add).
uint32_t blend_of(int code)
{
    const int a = code & 3;
    const int b = (code >> 2) & 3;
    const int c = (code >> 4) & 3;
    const int d = (code >> 6) & 3;
    const bool fixed = c == 2;
    if (a == b) {
        return d == 0 ? kDiffuse : kBlend;
    }
    if (a == 0 && b == 1 && d == 1) {
        return fixed ? kFixBlend : kBlend;
    }
    if (a == 0 && b == 2 && (d == 1 || d == 0)) {
        return fixed ? kFixAdd : kAdd;
    }
    if (a == 2 && b == 0 && d == 1) {
        return fixed ? kFixSubtract : kSubtract;
    }
    if (a == 1 && b == 2 && d == 2) {
        return fixed ? kFixModulate : kModulate;
    }
    if (a == 1 && b == 2 && d == 1) {
        return fixed ? kFixBrighten : kBrighten;
    }
    return d == 0 ? kDiffuse : kBlend;
}

// A THPS3 colour (Direct3D's: 255 = 1) as THUG2's particle quads take it (128 = 1): each byte halved.
uint32_t halved(uint32_t colour) { return (colour >> 1U) & 0x7F7F7F7FU; }

render::FlexibleParticleManager* manager() { return render::flexible_particle_manager(); }

render::EmitterInstance* made_system(uint32_t name, uint32_t type, int cap, uint32_t texture, uint32_t blend,
                                     int fixed_alpha)
{
    render::FlexibleParticleManager* particles = manager();
    if (particles == nullptr) {
        return nullptr;
    }
    particles->destroy_system_now(name);
    render::EmitterInstance* system =
        particles->start_subsystem(name, type, cap, 0, texture, blend, fixed_alpha, 0, 0.0F, 0, false, false, nullptr);
    if (system != nullptr) {
        system->set_emit_rate(0.0F);
        system->set_emitter_independent(true); // (the positions written are the world's)
        system->set_particle_count(0);
    }
    return system;
}

void destroy(uint32_t name)
{
    if (render::FlexibleParticleManager* particles = manager()) {
        particles->destroy_system_now(name);
    }
}

// A system written this frame is drawn (as a component's update marks it).
void mark_drawn(render::EmitterInstance* system, const maths::Vec4& at)
{
    system->set_at_point(at);
    system->flag_bits() |= 1U;
    system->set_unknown12f(true);
    system->set_unknown130(true);
}

maths::Vec4 transformed(const maths::Mat4& frame, const maths::Vec4& origin, std::span<const float, 3> local)
{
    const maths::Vec4& right = core::at(frame.row, 0);
    const maths::Vec4& up = core::at(frame.row, 1);
    const maths::Vec4& at = core::at(frame.row, 2);
    const float x = core::at(local, 0);
    const float y = core::at(local, 1);
    const float z = core::at(local, 2);
    return {.x = origin.x + (x * right.x) + (y * up.x) + (z * at.x),
            .y = origin.y + (x * right.y) + (y * up.y) + (z * at.y),
            .z = origin.z + (x * right.z) + (y * up.z) + (z * at.z),
            .w = 1.0F};
}

skater::SkaterPhysicsModule* physics_of(objects::GameEntity* skater)
{
    objects::ObjectModule* module = skater->fetch_module(kSkaterCorePhysics);
    return module == nullptr ? nullptr : core::down_cast<skater::SkaterPhysicsModule>(module);
}

// --- the sparks ---

// 0x005008B0 on THPS3's spark system: each spark aged and moved (no force), then up to two new ones at the origin.
void step_sparks(SkaterParticles& self, float dt)
{
    for (Spark& spark : self.sparks) {
        if (!spark.alive) {
            continue;
        }
        spark.life_left -= dt;
        if (spark.life_left < 0.0F) {
            spark.alive = false;
            continue;
        }
        for (int k = 0; k < 3; ++k) {
            core::at(spark.pos, k) += dt * core::at(spark.vel, k);
        }
    }
    const double spread_x = kSparkSpreadX * kDegrees;
    const double spread_y = kSparkSpreadY * kDegrees;
    int emitted = 0;
    for (Spark& spark : self.sparks) {
        if (emitted >= kSparksAnUpdate) {
            break;
        }
        if (spark.alive) {
            continue;
        }
        const double across = (spread_x * -0.5) + (unit_random() * spread_x);
        const double rise = (spread_y * -0.5) + (unit_random() * spread_y);
        maths::Vec4 dir{.x = static_cast<float>(std::sin(across)),
                        .y = static_cast<float>(std::sin(rise)),
                        .z = static_cast<float>(std::cos(across)),
                        .w = 0.0F};
        dir.make_unit();
        const auto speed = static_cast<float>(kSparkSpeed + (unit_random() * kSparkSpeedRange));
        const auto life = static_cast<float>(kSparkLife + (unit_random() * kSparkLifeRange));
        spark = Spark{.pos = {0.0F, 0.0F, 0.0F},
                      .vel = {dir.x * speed, dir.y * speed, dir.z * speed},
                      .life_total = life,
                      .life_left = life,
                      .alive = true};
        ++emitted;
    }
}

// 0x004B2270: the system's frame - the skater's position and axes, its right and forward turned round unless it runs
// backwards along the rail.
maths::Mat4 sparks_frame(objects::GameEntity* skater, skater::SkaterPhysicsModule* physics)
{
    maths::Mat4 frame = skater->basis_frame();
    if (physics == nullptr || physics->rail_backwards() == 0U) {
        for (int r : {0, 2}) {
            maths::Vec4& row = core::at(frame.row, r);
            row = maths::Vec4{.x = -row.x, .y = -row.y, .z = -row.z, .w = row.w};
        }
    }
    return frame;
}

// The sparks written into their triangle system (0x00490180: head, tail, tail + (0.75, 0.75, 0.75) - in the frame).
void draw_sparks(SkaterParticles& self, objects::GameEntity* skater, skater::SkaterPhysicsModule* physics)
{
    render::FlexibleParticleManager* particles = manager();
    render::EmitterInstance* system = particles == nullptr ? nullptr : particles->find_system(self.sparks_name);
    if (system == nullptr) {
        system = made_system(self.sparks_name, render::kTriangleParticles, kSparkMax, 0, blend_of(kSparkBlendCode), 0);
        if (system == nullptr) {
            return;
        }
        for (std::span<uint32_t>* colours : {&system->start_colour(), &system->end_colour()}) {
            core::at(*colours, 0) = kSparkHeadColour;
            core::at(*colours, 1) = kSparkTailColour;
            core::at(*colours, 2) = kSparkTailColour;
        }
    }
    const maths::Mat4 frame = sparks_frame(skater, physics);
    const maths::Vec4& origin = skater->at_point();
    std::span<render::FlexibleParticle> list = system->particle_list();
    std::span<float> positions = system->position_array();
    const int cap = system->max_particles();
    int count = 0;
    for (const Spark& spark : self.sparks) {
        if (!spark.alive || count >= cap) {
            continue;
        }
        const auto back = static_cast<float>((spark.life_total - spark.life_left) * kSparkTailBack);
        const std::array<float, 3> head = spark.pos;
        const std::array<float, 3> tail = {core::at(spark.pos, 0) - (back * core::at(spark.vel, 0)),
                                           core::at(spark.pos, 1) - (back * core::at(spark.vel, 1)),
                                           core::at(spark.pos, 2) - (back * core::at(spark.vel, 2))};
        const std::array<float, 3> side = {core::at(tail, 0) + kSparkTailOffset, core::at(tail, 1) + kSparkTailOffset,
                                           core::at(tail, 2) + kSparkTailOffset};
        int step = 0;
        for (const std::array<float, 3>* local : {&head, &tail, &side}) {
            const maths::Vec4 world = transformed(frame, origin, *local);
            const std::span<float, 3> place = render::place_at(positions, cap, step++, count);
            core::at(place, 0) = world.x;
            core::at(place, 1) = world.y;
            core::at(place, 2) = world.z;
        }
        render::FlexibleParticle& particle = core::at(list, static_cast<size_t>(count));
        particle.age = 0.0F;
        particle.lifetime = 1.0F; // (one colour each corner, the whole life)
        ++count;
    }
    system->set_particle_count(count);
    mark_drawn(system, origin);
}

void sparks_off(SkaterParticles& self)
{
    self.sparks_on = false;
    for (Spark& spark : self.sparks) {
        spark.alive = false;
    }
    destroy(self.sparks_name);
}

// --- the bones' systems ---

// 0x00490240 with 0x005248F0's particles: `num` of them, each its own start, velocity and phase.
void make_fountain(BoneSystem& system, int num, float emit_w, float emit_h, float angle, float speed, float speed_range)
{
    const auto spread = static_cast<float>(angle * kAngleUnit);
    // 0x00523F90(speed, speed + range, 0): the mean and the half range; 0x005248F0: mean - half/2 + random x half
    const float mean = speed + (speed_range * 0.5F);
    const float half = speed_range * 0.5F;
    system.particles.resize(static_cast<size_t>(std::max(num, 0)));
    for (Fountain& p : system.particles) {
        p.start = {(unit_random() * emit_w) - (emit_w * 0.5F), (unit_random() * emit_h) - (emit_h * 0.5F), 0.0F};
        const float dx = ((2.0F * unit_random()) - 1.0F) * spread;
        const float dy = ((2.0F * unit_random()) - 1.0F) * spread;
        const float dz = 1.0F - ((dx * dx) + (dy * dy));
        const float s = (unit_random() * half) + mean - (half * 0.5F);
        p.vel = {dx * s, dy * s, dz * s};
        p.phase = unit_random() * system.life;
    }
}

// The bone's frame (0x00490240): its axes fixed - x across, the system's y down the world's z, its z the world's up.
maths::Vec4 fountain_world(const maths::Vec4& bone, const std::array<float, 3>& local)
{
    return {.x = bone.x + core::at(local, 0),
            .y = bone.y + core::at(local, 2),
            .z = bone.z - core::at(local, 1),
            .w = 1.0F};
}

// FountainParametric (0x005252E0) for every particle, into the newflat system.
void draw_fountain(BoneSystem& self, render::EmitterInstance* system, const maths::Vec4& bone)
{
    std::span<render::FlexibleParticle> list = system->particle_list();
    std::span<float> positions = system->position_array();
    const int count = std::min(static_cast<int>(self.particles.size()), system->max_particles());
    const float across = self.size * kQuarter;
    for (int i = 0; i < count; ++i) {
        const Fountain& p = core::at(self.particles, static_cast<size_t>(i));
        float t = p.phase + self.clock;
        if (t > self.life) {
            t -= self.life;
        }
        const std::array<float, 3> local = {core::at(p.start, 0) + (t * core::at(p.vel, 0)),
                                            core::at(p.start, 1) + (t * core::at(p.vel, 1)),
                                            core::at(p.start, 2) + (t * core::at(p.vel, 2)) + (t * t * self.half_gravity)};
        const maths::Vec4 world = fountain_world(bone, local);
        const std::span<float, 3> place = render::place_at(positions, system->max_particles(), 0, i);
        core::at(place, 0) = world.x;
        core::at(place, 1) = world.y;
        core::at(place, 2) = world.z;
        render::FlexibleParticle& particle = core::at(list, static_cast<size_t>(i));
        particle.age = t;
        particle.lifetime = self.life;
        particle.start_size_ = {across, across};
        particle.end_size_ = {across * self.growth, across * self.growth};
    }
    system->set_particle_count(count);
    mark_drawn(system, bone);
}

// The bone named by `params` (bone=, by the skeleton's name for it through `bones`), or 0 without one.
uint32_t bone_of(script::Struct* params)
{
    const char* text = nullptr;
    if (!params->fetch_text(kBone, &text, 0) || text == nullptr) {
        return 0;
    }
    uint32_t bone = name_hash(text);
    script::Struct* bones = nullptr;
    if (params->read_sub_struct(kBones, &bones, 0) && bones != nullptr) {
        uint32_t own = 0;
        if (bones->read_hash_value(bone, &own, 0)) {
            bone = own;
        }
    }
    return bone;
}

// The particle texture `name` (its checksum), loaded from images\<textures>\<name> when the dictionary hasn't it.
// (round REACH-T4NODES2, D-151) With `game`, the source game's own texture: `<game>_<name>`, the name the content
// pipeline writes it under (the converters' rule, core level_port/particle_textures.ts) - the dictionary keys a
// texture by its file's name, so a THUG2 texture of the source's name never stands in for it.
uint32_t texture_of(script::Struct* params)
{
    const char* name = nullptr;
    if (!params->fetch_text(kName, &name, 0) || name == nullptr) {
        return 0;
    }
    std::string own(name);
    const char* game = nullptr;
    if (params->fetch_text(kGame, &game, 0) && game != nullptr && *game != '\0') {
        own = std::string(game) + "_" + own;
    }
    const uint32_t texture = name_hash(own.c_str());
    render::TextureSet* dictionary = render::engine_parts().particle_texture_dict();
    const char* folder = nullptr;
    if (dictionary != nullptr && dictionary->fetch_skin(texture) == nullptr &&
        params->fetch_text(kTextures, &folder, 0) && folder != nullptr) {
        const std::string file = std::string(folder) + "/" + own;
        dictionary->ingest_skin(file.c_str(), 1, 1, true);
    }
    return texture;
}

void bone_off(SkaterParticles& self, uint32_t bone)
{
    auto found = self.bones.find(bone);
    if (found == self.bones.end()) {
        return;
    }
    destroy(found->second.name);
    self.bones.erase(found);
}

objects::GameEntity* skater_of(script::Context context)
{
    if (!context) {
        return nullptr;
    }
    objects::Entity* object = context.entity().get_pull();
    if (object == nullptr) {
        return nullptr;
    }
    auto* entity = core::down_cast<objects::GameEntity>(object);
    return physics_of(entity) != nullptr ? entity : nullptr;
}

} // namespace

bool cfunc_career_sparks_on(script::Struct* /*params*/, script::Context context)
{
    objects::GameEntity* skater = skater_of(context);
    if (skater == nullptr) {
        return true;
    }
    SkaterParticles& self = skaters()[skater->ident()];
    if (!self.sparks_on) {
        self.sparks_on = true;
        self.sparks_name = system_name(skater, "sparks", 0);
    }
    return true;
}

bool cfunc_career_sparks_off(script::Struct* /*params*/, script::Context context)
{
    objects::GameEntity* skater = skater_of(context);
    if (skater == nullptr) {
        return true;
    }
    auto found = skaters().find(skater->ident());
    if (found != skaters().end()) {
        sparks_off(found->second);
    }
    return true;
}

bool cfunc_career_blood_particles_on(script::Struct* params, script::Context context)
{
    objects::GameEntity* skater = skater_of(context);
    const uint32_t bone = bone_of(params);
    if (skater == nullptr || bone == 0U) {
        return false;
    }
    SkaterParticles& self = skaters()[skater->ident()];
    if (self.bones.contains(bone)) {
        return true; // (0x004B2400: a bone that has one keeps it)
    }
    int start = static_cast<int>(kDefaultColour);
    int end = static_cast<int>(kDefaultEndColour);
    int num = kDefaultNum;
    int blend_code = kDefaultBlendCode;
    int fixed_alpha = 0;
    float emit_w = 1.0F;
    float emit_h = 1.0F;
    float size = 1.0F;
    float growth = 0.0F;
    float time = 0.0F;
    float angle = 0.0F;
    float speed = 0.0F;
    float life = 1.0F;
    float grav = 0.0F;
    params->fetch_int_value(kStartCol, &start, 0);
    params->fetch_int_value(kEndCol, &end, 0);
    params->fetch_int_value(kNum, &num, 0);
    params->fetch_int_value(kBlendMode, &blend_code, 0);
    params->fetch_int_value(kFixedAlpha, &fixed_alpha, 0);
    params->fetch_float(kEmitW, &emit_w, 0);
    params->fetch_float(kEmitH, &emit_h, 0);
    params->fetch_float(kSize, &size, 0);
    params->fetch_float(kGrowth, &growth, 0);
    params->fetch_float(kTime, &time, 0);
    params->fetch_float(kAngle, &angle, 0);
    params->fetch_float(kSpeed, &speed, 0);
    params->fetch_float(kLife, &life, 0);
    params->fetch_float(kGrav, &grav, 0);

    BoneSystem made;
    made.name = system_name(skater, "bone", bone);
    made.time_left = time;
    made.life = life > 0.0F ? life : 1.0F;
    made.size = size;
    made.growth = growth;
    made.half_gravity = grav * 0.5F; // 0x00500460: the force halved into the plugin
    make_fountain(made, num, emit_w, emit_h, angle, speed, 0.0F); // (BloodParticlesOn gives no speed range)
    render::EmitterInstance* system =
        made_system(made.name, kNewFlat, std::max(num, 1), texture_of(params), blend_of(blend_code), fixed_alpha);
    if (system == nullptr) {
        return true;
    }
    core::at(system->start_colour(), 0) = halved(static_cast<uint32_t>(start));
    core::at(system->end_colour(), 0) = halved(static_cast<uint32_t>(end));
    self.bones.emplace(bone, std::move(made));
    return true;
}

bool cfunc_career_blood_particles_off(script::Struct* params, script::Context context)
{
    objects::GameEntity* skater = skater_of(context);
    const uint32_t bone = bone_of(params);
    if (skater == nullptr || bone == 0U) {
        return false;
    }
    auto found = skaters().find(skater->ident());
    if (found != skaters().end()) {
        bone_off(found->second, bone);
    }
    return true;
}

void skater_frame(objects::GameEntity* skater)
{
    auto found = skaters().find(skater->ident());
    if (found == skaters().end()) {
        return;
    }
    SkaterParticles& self = found->second;
    const auto dt = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    skater::SkaterPhysicsModule* physics = physics_of(skater);

    // (0x004A9060's other half, sparks that need the rail ended off it: Rider::end_sparks_off_the_rail, before this)
    if (self.sparks_on) {
        step_sparks(self, dt);
        draw_sparks(self, skater, physics);
    }

    // 0x004B27C0: each bone's time counted down (then off), its system at the bone; 0x00524130: its clock round its life
    objects::ObjectModule* skeleton = skater->fetch_module(kSkeleton);
    render::FlexibleParticleManager* particles = manager();
    for (auto it = self.bones.begin(); it != self.bones.end();) {
        BoneSystem& bone = it->second;
        bone.time_left -= dt;
        render::EmitterInstance* system = particles == nullptr ? nullptr : particles->find_system(bone.name);
        if (bone.time_left <= 0.0F || system == nullptr) {
            destroy(bone.name);
            it = self.bones.erase(it);
            continue;
        }
        bone.clock += dt;
        while (bone.clock > bone.life) {
            bone.clock -= bone.life;
        }
        maths::Vec4 at = skater->at_point();
        if (skeleton != nullptr) {
            core::down_cast<objects::BoneRigModule>(skeleton)->get_bone_position(it->first, &at);
        }
        draw_fountain(bone, system, at);
        ++it;
    }
    if (!self.sparks_on && self.bones.empty()) {
        skaters().erase(found);
    }
}

void skater_reset(objects::GameEntity* skater)
{
    auto found = skaters().find(skater->ident());
    if (found == skaters().end()) {
        return;
    }
    sparks_off(found->second);
    for (auto& [bone, system] : found->second.bones) {
        destroy(system.name);
    }
    skaters().erase(found);
}

void register_engine_particle_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "CareerSparksOn", .function = &cfunc_career_sparks_on},
        {.name = "CareerSparksOff", .function = &cfunc_career_sparks_off},
        {.name = "CareerBloodParticlesOn", .function = &cfunc_career_blood_particles_on},
        {.name = "CareerBloodParticlesOff", .function = &cfunc_career_blood_particles_off},
    });
    script::install_script_functions(kFunctions);
}

} // namespace career_particles
