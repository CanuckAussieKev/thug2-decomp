// NOT ORIGINAL (round SKATERUI2) - THPS4's particle commands for a ported career's scripts (see career_particles.h).

#include "game/skate/career_particles.h"
#include "game/skate/career_engine_particles.h"

#include <array>
#include <cstdint>

#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/objects/entity_hub.h"
#include "engine/gfx/particle_system.h"
#include "engine/objects/flexible_particle.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include <gsl/pointers>

namespace career_particles {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kName = name_hash("name");
const uint32_t kComponent = name_hash("component");
const uint32_t kFlexibleParticle = name_hash("flexibleparticle");
const uint32_t kParams = name_hash("params");
const uint32_t kEmitScript = name_hash("emitscript");
const uint32_t kUpdateScript = name_hash("updatescript");
const uint32_t kIfEmpty = name_hash("IfEmpty");
// (round REACH-T4NODES) a ParticleEmitter node's: its script, its parameters, and the name its script's system is made
// under (THPS4.exe 0x0049B5D0)
const uint32_t kTriggerScript = name_hash("TriggerScript");
const uint32_t kNodeParams = name_hash("Params");
const uint32_t kParticleUnnamed = name_hash("Particle_UnNamed"); // 0x502335A1

// THPS4's CreateParticleSystem parameters and their defaults (0x005105A0) - the flexible particle component takes the
// same names (FlexibleParticleComponent::configure_from_data: its system's arguments in the same order).
const uint32_t kMax = name_hash("max");
const uint32_t kTexture = name_hash("texture");
const uint32_t kBlendMode = name_hash("blendmode");
const uint32_t kType = name_hash("type");
const uint32_t kFix = name_hash("fix");
const uint32_t kSegments = name_hash("segments");
const uint32_t kSplit = name_hash("split");
const uint32_t kHistory = name_hash("history");
const uint32_t kPerm = name_hash("perm");
const uint32_t kMaxStreams = name_hash("MaxStreams"); // (THUG1's: its CreateParticleSystem reads it, 2 without - 0x00521290)
constexpr int kDefaultMax = 0x100;
constexpr uint32_t kDefaultBlendMode = 0x515E298E;
constexpr uint32_t kDefaultType = 0xAAB555BB; // flat
constexpr uint32_t kNewFlatType = 0xDEDFC057;  // newflat

// (round ENGINEPARTICLES, D-155) A source type as THUG2's engine makes it: the source games' flat class - THPS4's flat,
// THUG1's flat and newflat - has the one colour setColor sets, as THUG2's newflat has (which any type of THUG2's but its own
// makes; it counted none here until round PARTONE): those are the NOT ORIGINAL sourceflat type (engine/gfx/particle_system.h kSourceFlatParticles, its
// facts). Every other type's class counts the colours THUG2's of the type does.
uint32_t engine_type(uint32_t source_type)
{
    return source_type == kDefaultType || source_type == kNewFlatType ? render::kSourceFlatParticles : source_type;
}
constexpr int kDefaultSegments = 8;
constexpr float kDefaultSplit = 0.5F;

// The system named `name`: its object's flexible particle component (null when there's none, or it is dying).
objects::FlexibleParticleComponent* system_named(uint32_t name)
{
    objects::Entity* found = objects::EntityHub::look_up_entity(name);
    if (found == nullptr || (found->object_flags() & objects::kObjectFlagDead) != 0U) {
        return nullptr;
    }
    objects::ObjectModule* component =
        core::down_cast<objects::GameEntity>(found)->fetch_module(objects::FlexibleParticleComponent::kType);
    if (component == nullptr) {
        return nullptr;
    }
    auto* particles = core::down_cast<objects::FlexibleParticleComponent>(component);
    return particles->has_system() ? particles : nullptr;
}

objects::FlexibleParticleComponent* system_of(script::Struct* params)
{
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 0);
    return system_named(name);
}

// The scripts given (each only when given), with `params` - the component's SetEmitScript, which takes these names.
void set_scripts(objects::FlexibleParticleComponent* system, script::Struct* params)
{
    script::StructPtr given = script::make_struct();
    script::Struct* script_params = nullptr;
    if (params->read_sub_struct(kParams, &script_params, 0)) {
        given->put_sub_struct(kParams, script_params);
    }
    uint32_t script = 0;
    if (params->read_hash_value(kEmitScript, &script, 0)) {
        given->put_name_key(checksums::Name{kEmitScript}, script);
    }
    if (params->read_hash_value(kUpdateScript, &script, 0)) {
        given->put_name_key(checksums::Name{kUpdateScript}, script);
    }
    system->set_scripts(0, given.get(), nullptr);
}

} // namespace

bool cfunc_create_particle_system(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 0);
    int max = kDefaultMax;
    params->fetch_int_value(kMax, &max, 0);
    uint32_t texture = 0;
    params->read_hash_value(kTexture, &texture, 0);
    uint32_t blend_mode = kDefaultBlendMode;
    params->read_hash_value(kBlendMode, &blend_mode, 0);
    uint32_t type = kDefaultType;
    params->read_hash_value(kType, &type, 0);
    int fix = 0;
    params->fetch_int_value(kFix, &fix, 0);
    int segments = kDefaultSegments;
    params->fetch_int_value(kSegments, &segments, 0);
    float split = kDefaultSplit;
    params->fetch_float(kSplit, &split, 0);
    int history = 1;
    params->fetch_int_value(kHistory, &history, 0);
    int perm = 0;
    params->fetch_int_value(kPerm, &perm, 0);
    int max_streams = 2;
    params->fetch_int_value(kMaxStreams, &max_streams, 0);

    // (the object's own data: its name; the component's: the system's arguments, without the scripts - given once the
    // component is made, as THPS4 gave them after making the system)
    script::StructPtr data = script::make_struct();
    data->put_name_key(checksums::Name{kName}, name);
    data->push_float(checksums::Name{kMax}, static_cast<float>(max));
    data->put_name_key(checksums::Name{kTexture}, texture);
    data->put_name_key(checksums::Name{kBlendMode}, blend_mode);
    data->put_name_key(checksums::Name{kType}, engine_type(type));
    data->put_int(checksums::Name{kFix}, fix);
    data->put_int(checksums::Name{kSegments}, segments);
    data->push_float(checksums::Name{kSplit}, split);
    data->put_int(checksums::Name{kHistory}, history);
    data->put_int(checksums::Name{kPerm}, perm);
    data->put_int(checksums::Name{kMaxStreams}, max_streams);
    script::StructPtr component = script::make_struct();
    component->put_name_key(checksums::Name{kComponent}, kFlexibleParticle);

    gsl::owner<objects::GameEntity*> made = objects::object_hub_slot()->create_composite_object();
    objects::GameEntity* object = made; // (the manager's lists hold it)
    object->configure_from_data(data.get());
    object->create_component_from_structure(component.get(), data.get());
    object->seal();
    auto* particles = core::down_cast<objects::FlexibleParticleComponent>(
        object->fetch_module(objects::FlexibleParticleComponent::kType));
    if (particles == nullptr || !particles->has_system()) {
        return true;
    }
    particles->place_by_scripts();
    set_scripts(particles, params);
    return true;
}

bool cfunc_set_script(script::Struct* params, script::Context /*context*/)
{
    if (objects::FlexibleParticleComponent* system = system_of(params)) {
        set_scripts(system, params);
    }
    return true;
}

bool cfunc_destroy_particle_system(script::Struct* params, script::Context /*context*/)
{
    objects::FlexibleParticleComponent* system = system_of(params);
    if (system == nullptr) {
        return true;
    }
    int if_empty = 0;
    params->fetch_int_value(kIfEmpty, &if_empty, 0);
    if (if_empty != 0) {
        script::StructPtr given = script::make_struct();
        given->put_int(checksums::Name{kIfEmpty}, 1);
        system->destroy_system(0, given.get(), nullptr); // (the object dies with its system)
    } else {
        system->destroy_particles(0, nullptr, nullptr);
    }
    return true;
}

bool cfunc_empty_particle_system(script::Struct* params, script::Context /*context*/)
{
    if (objects::FlexibleParticleComponent* system = system_of(params)) {
        system->empty_system(0, nullptr, nullptr);
    }
    return true;
}

bool cfunc_particle_exists(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    if (!params->read_hash_value(kName, &name, 0)) {
        params->read_hash_value(0U, &name, 0); // (THPS4's: the name, or the first unnamed name)
    }
    return system_named(name) != nullptr;
}

bool cfunc_should_emit_particles(script::Struct* params, script::Context /*context*/)
{
    objects::FlexibleParticleComponent* system = system_of(params);
    return system != nullptr && system->should_emit(0, nullptr, nullptr) != 0;
}

bool cfunc_particles_on(script::Struct* params, script::Context /*context*/)
{
    objects::FlexibleParticleComponent* system = system_of(params);
    if (system != nullptr) {
        system->emit_on(0, nullptr, nullptr);
    }
    return system != nullptr;
}

bool cfunc_particles_off(script::Struct* params, script::Context /*context*/)
{
    objects::FlexibleParticleComponent* system = system_of(params);
    if (system != nullptr) {
        system->emit_off(0, nullptr, nullptr);
    }
    return system != nullptr;
}

bool create_from_emitter_node(script::Struct* node)
{
    uint32_t script = 0;
    if (!node->read_hash_value(kTriggerScript, &script, 0)) {
        return true;
    }
    uint32_t name = 0;
    node->read_hash_value(kName, &name, 0);
    script::Struct* script_params = nullptr;
    node->read_sub_struct(kNodeParams, &script_params, 0);
    script::launch_script(script, script_params, nullptr, false, nullptr); // (THPS4's RunScript 0x00413090: to the end, now)
    // (the system the script made, under THPS4's unnamed name - 0x0049B5D0 takes the table's entry of 0x502335A1 off and
    // adds it again under the node's name)
    objects::FlexibleParticleComponent* made = system_named(kParticleUnnamed);
    if (made != nullptr && name != 0U) {
        made->entity()->change_serial(name);
    }
    return true;
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "CreateParticleSystem", .function = &cfunc_create_particle_system},
        {.name = "SetScript", .function = &cfunc_set_script},
        {.name = "DestroyParticleSystem", .function = &cfunc_destroy_particle_system},
        {.name = "EmptyParticleSystem", .function = &cfunc_empty_particle_system},
        {.name = "ParticleExists", .function = &cfunc_particle_exists},
        {.name = "ShouldEmitParticles", .function = &cfunc_should_emit_particles},
        {.name = "ParticlesOn", .function = &cfunc_particles_on},
        {.name = "ParticlesOff", .function = &cfunc_particles_off},
    });
    script::install_script_functions(kFunctions);
    register_engine_particle_functions(); // (round T3PARTICLES: THPS3's skater particles - career_engine_particles.h)
}

} // namespace career_particles
