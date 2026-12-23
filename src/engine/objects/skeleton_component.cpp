// The skeleton component (engine/objects/skeleton_component.h).

#include "engine/objects/skeleton_component.h"

#include <cstddef>
#include <cmath>
#include <cstdint>
#include <gsl/pointers>
#include <array>

#include "base/core/layout_32bit.h"
#include "engine/assets/resource_registry.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/gfx/engine_effects.h"
#include "engine/gfx/rig.h"
#include "engine/gfx/texture_dict.h"
#include "base/maths/mat4.h"
#include "base/maths/quat_rotation.h"
#include "engine/objects/compositemgr.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "base/maths/fwd.h"
#include "engine/script/fwd.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/entity.h"
#include "engine/objects/model_component.h"
#include "engine/objects/camera_lookaround.h"
#include "platform/crt.h"
#include "platform/run_log.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "engine/gfx/engine_parts.h"
#include "base/core/checksums.h"
#include "base/maths/vec4.h"
#include "base/maths/trig.h"
#include "base/maths/maths.h"
#include <utility>

namespace objects {
namespace {
constexpr std::size_t kBoneBlockBytes = 0x1C; // (the original's allocation: sizeof on x64)
static_assert(core::layout_32bit(sizeof(gfx::Rig) == kBoneBlockBytes), "the original allocates this many bytes");
constexpr uint32_t kFlagBoneRigHidden = 0x8000000;
constexpr float kDropLifetime = 5.0F;
constexpr float kDropdownLengthDefault = 3.0F;
constexpr float kDropAngle = 180.0F;
constexpr uint32_t kObjSetBoneActive = 0x20F7B992; // Obj_SetBoneActive
constexpr uint32_t kSkeleton2 = 0x222756D5; // Skeleton
constexpr uint32_t kObjSetBoneScale = 0x613831F2; // Obj_SetBoneScale
constexpr uint32_t kObjGetBonePosition = 0xBE1C58CA; // Obj_GetBonePosition
constexpr uint32_t kTextureSplat = 0xB244C9CF; // TextureSplat
constexpr uint32_t kSkeletonSpawnCompositeObject = 0xF99F9FAF; // Skeleton_SpawnCompositeObject
constexpr uint32_t kPos = 0x7F261953; // Pos
constexpr uint32_t kOrientation = 0xC97F3AA9; // Orientation
constexpr uint32_t kVel = 0x0C4C809E; // Vel
constexpr uint32_t kRotVel = 0xFB1A83B2; // RotVel
constexpr uint32_t kActive = 0xB4E103FD; // Active
constexpr uint32_t kScale = 0x13B9DA7B; // Scale
constexpr uint32_t kForceUpdate = 0x734AD918; // force_update
constexpr uint32_t kX = 0x7323E97C; // x
constexpr uint32_t kY = 0x0424D9EA; // y
constexpr uint32_t kZ = 0x9D2D8850; // z
constexpr uint32_t kSize = 0x083FDB95; // Size
constexpr uint32_t kStartSize = 0x3786B657; // start_size (letter case unknown)
constexpr uint32_t kRadius = 0xC48391A5; // Radius
constexpr uint32_t kLifeTime = 0xC218CF77; // LifeTime
constexpr uint32_t kDropdownLength = 0x12C62572; // dropdown_length
constexpr uint32_t kSpinDegrees = 0x78AAF97F; // text unknown (the spin in degrees (default 180))
constexpr uint32_t kBlend = 0x54628ED7; // Blend
constexpr uint32_t kBlendMode = 0xDD6BB3D5; // BlendMode
constexpr uint32_t kName = 0xA1DC81F9U;     // Name
constexpr uint32_t kTexture = 0x7D99F28DU;  // Texture
constexpr uint32_t kForward = 0x186ED079; // Forward
constexpr uint32_t kEndPos = 0x09A7DC2E; // end_pos
constexpr uint32_t kAlignForward = 0x744E673F; // align_forward (letter case unknown)
constexpr uint32_t kOffset = 0xA6F5352F; // Offset
constexpr uint32_t kComponents = 0x11B70A02; // Components
constexpr uint32_t kParams = 0x7031F10C; // Params
constexpr uint32_t kObjectVelFactor = 0x8C6A6E08; // object_vel_factor
} // namespace

std::array<script::MemberFunctionEntry, kSkeletonComponentMemberFunctionCount>& skeleton_component_member_functions()
{
    static std::array<script::MemberFunctionEntry, kSkeletonComponentMemberFunctionCount> skeleton_component_member_functions{{
        {.callsign_ = kObjSetBoneActive, .owner_kind_ = kSkeleton2}, {.callsign_ = kObjSetBoneScale, .owner_kind_ = kSkeleton2}, {.callsign_ = kObjGetBonePosition, .owner_kind_ = kSkeleton2}, {.callsign_ = kTextureSplat, .owner_kind_ = kSkeleton2},
        {.callsign_ = kSkeletonSpawnCompositeObject, .owner_kind_ = kSkeleton2}, {.callsign_ = 0, .owner_kind_ = kSkeleton2}}};
    return skeleton_component_member_functions;
}

namespace {

constexpr uint32_t kBone = 0xCAB94088;             // bone
constexpr uint32_t kCopySkeletonFrom = 0xA81F615C; // CopySkeletonFrom
constexpr uint32_t kSkeletonName = 0x09794932;     // skeletonName
constexpr uint32_t kMaxBoneSkipLod = 0xD3982061;   // max_bone_skip_lod

constexpr float kOneOverRandMax = 3.0518509447574615e-05F; // 0x00646510 (1 / 32767)
constexpr float kRadiansPerDegree = 0.01745329238474369F;  // 0x00645464

// The renderer's skeleton (0x1C bytes; not rewritten yet): +0x00 flags, +0x08 its skeleton data (+0x04 the bone
// count, +0x08 the bones' names), +0x10 the bone-skipping level of detail.
bool skeleton_bone_position(gfx::Rig* skeleton, uint32_t bone, maths::Vec4* out)
{
    return skeleton->get_bone_position(bone, out);
}
bool skeleton_bone_matrix(gfx::Rig* skeleton, uint32_t bone, maths::Mat4* out)
{
    return skeleton->read_joint_matrix(bone, out);
}

// The texture dictionary's texture by name / checksum (0x0049F560 / 0x0049F540).
render::BitmapTexture* texture_named(const char* name) { return render::engine_parts().particle_texture_dict()->get_texture_by_name(name); }
render::BitmapTexture* texture_by_checksum(uint32_t checksum) { return render::engine_parts().particle_texture_dict()->fetch_skin(checksum); }

// The game's C runtime rand().
int get_rand() { return crt::get_rand(); }

script::VectorValue to_value(const maths::Vec4& v) { return {.x = v.x, .y = v.y, .z = v.z, .w = v.w}; }

} // namespace

// 0x00431F60
gsl::owner<ObjectModule*> BoneRigModule::fabricate() { return new BoneRigModule; }

// (the constructor: inlined in fabricate in the original)
BoneRigModule::BoneRigModule() { set_kind_tag(kType); }

// 0x00431BE0
void BoneRigModule::publish_method_table()
{
    script::register_member_function_table(skeleton_component_member_functions());
}

// 0x00431FE0 (0x00432790 the deleting one)
BoneRigModule::~BoneRigModule()
{
    if (gfx::Rig* skeleton = bone_rig_) {
        skeleton->~Rig();
        memory::Hub::dealloc(skeleton);
    }
}

// 0x00431C70
void BoneRigModule::prepare_rig(uint32_t name)
{
    void* asset = assets::asset_manager()->get_asset_data(name, 0);
    // NOT ORIGINAL: a skeleton that isn't loaded (a level's data naming a rig it never loads) leaves the object without
    // one - logged - where the original made a rig of no data and crashed (gfx::Rig::Rig). Whoever makes the object
    // refuses it (spawn_pedestrian).
    if (asset == nullptr) {
        get_log("ERROR - skeleton %08x is not loaded: the object %08x gets none", name, entity()->ident());
        bone_rig_ = nullptr;
        return;
    }
    void* memory = memory::alloc(sizeof(gfx::Rig));
    bone_rig_ = memory ? memory::construct_in<gfx::Rig>(memory, static_cast<gfx::RigData*>(asset)) : nullptr;
}

// NOT ORIGINAL - (round T4CAS3)
bool BoneRigModule::change_rig(uint32_t name)
{
    if (assets::asset_manager()->get_asset_data(name, 0) == nullptr) {
        get_log("ERROR - skeleton %08x is not loaded: the object %08x keeps its own", name, entity()->ident());
        return false;
    }
    gfx::Rig* old = bone_rig_;
    prepare_rig(name);
    if (bone_rig_ == nullptr) {
        bone_rig_ = old;
        return false;
    }
    // The object's model moves onto the new rig before the old one goes: nothing may keep its matrices (round
    // SHADOWCRASH - the model drew into them after they were freed, breaking the heap they came from).
    if (auto* model = core::down_cast<MeshInstanceModule>(entity()->fetch_module(MeshInstanceModule::kType))) {
        model->follow_rig();
    }
    if (old != nullptr) {
        bone_rig_->set_max_lod(old->max_lod());
        old->~Rig();
        memory::Hub::dealloc(old);
    }
    return true;
}

bool BoneRigModule::uses_rig(uint32_t name) const
{
    void* asset = assets::asset_manager()->get_asset_data(name, 0);
    return bone_rig_ != nullptr && asset != nullptr && static_cast<void*>(bone_rig_->payload()) == asset;
}

// 0x00431CF0
void BoneRigModule::configure_from_data(script::Struct* params)
{
    uint32_t from = 0;
    if (params->read_hash_value(kCopySkeletonFrom, &from, 0)) {
        auto* other = core::down_cast<GameEntity>(objects::EntityHub::look_up_entity(from));
        auto* other_skeleton = core::down_cast<BoneRigModule>(other->fetch_module(kType));
        void* memory = memory::alloc(sizeof(gfx::Rig));
        bone_rig_ = memory ? static_cast<gfx::Rig*>(memory)->construct_copy(other_skeleton->bone_rig_) : nullptr;
        return;
    }
    // (the name is read into the parameters' own argument slot: neither given leaves the pointer's value)
    uint32_t name = 0; // (missing: 0 - the original read an argument's stack slot, an address no name has)
    if (!params->read_hash_value(kType, &name, 0)) {
        params->read_hash_value(kSkeletonName, &name, 1);
    }
    prepare_rig(name);
    int skip = 0;
    if (params->fetch_int_value(kMaxBoneSkipLod, &skip, 0) && bone_rig_) {
        bone_rig_->set_max_lod(static_cast<uint32_t>(skip));
    }
}

// 0x00431C60
bool BoneRigModule::get_local_bone_position(uint32_t bone, maths::Vec4* out)
{
    return skeleton_bone_position(bone_rig_, bone, out);
}

// 0x00432050
bool BoneRigModule::get_bone_position(uint32_t bone, maths::Vec4* out)
{
    if (!skeleton_bone_position(bone_rig_, bone, out)) {
        *out = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    }
    maths::Mat4 placed = entity()->basis_frame();
    const maths::Vec4& pos = entity()->at_point();
    core::at(placed.row, 3) = {.x = pos.x, .y = pos.y, .z = pos.z, .w = 1.0F};
    maths::Vec4 world;
    placed.xform(world, *out);
    *out = world;
    return false;
}

// 0x004320F0
void BoneRigModule::place_decal_splat(const maths::Vec4* start, const maths::Vec4* end, uint32_t bone, const DecalShape& decal_shape, render::BitmapTexture* texture, uint32_t blend, bool follow, bool dropdown)
{
    const auto width = decal_shape.width;
    const auto height = decal_shape.height;
    const auto spin = decal_shape.spin;
    const auto turn = decal_shape.turn;
    const auto spread = decal_shape.spread;
    const auto lifetime = decal_shape.lifetime;
    const auto dropdown_length = decal_shape.dropdown_length_;
    maths::Vec4 from;
    if (bone == 0U) {
        from = *start;
    } else {
        get_bone_position(bone, &from);
    }
    const float length = dropdown_length * maths::kInchesPerFoot;
    const maths::Vec4& up = core::at(entity()->basis_frame().row, 1);
    maths::Vec4 to;
    bool raise = true;
    if (dropdown) {
        // Straight down (in the world) by the length.
        const float zero = length * 0.0F;
        to = {.x = from.x - zero, .y = from.y - length, .z = from.z - zero, .w = from.w - length};
    } else {
        const maths::Vec4& delta = *end;
        const double length_squared =
            ((static_cast<double>(delta.x) * delta.x) + (static_cast<double>(delta.y) * delta.y)) +
            (static_cast<double>(delta.z) * delta.z);
        if (length_squared > 0.0) {
            to = delta;
            raise = false;
        } else {
            // Down the object's up by the length (x's product unrounded, as the x87 leaves it).
            to = {.x = static_cast<float>(from.x - (static_cast<double>(length) * up.x)),
                  .y = from.y - (length * up.y),
                  .z = from.z - (length * up.z),
                  .w = from.w - (length * up.w)};
        }
    }
    if (raise) {
        // The start a foot up the object's up (x and y's products unrounded).
        from.x = static_cast<float>((static_cast<double>(up.x) * maths::kInchesPerFoot) + from.x);
        from.y = static_cast<float>((static_cast<double>(up.y) * maths::kInchesPerFoot) + from.y);
        from.z = (up.z * maths::kInchesPerFoot) + from.z;
        from.w = (up.w * maths::kInchesPerFoot) + from.w;
    }
    if (spread > 0.0F) {
        // Scattered along the object's right and at by up to the spread each (the second offset unrounded).
        const float twice = spread + spread;
        const auto across = static_cast<float>((static_cast<double>(get_rand()) * twice * kOneOverRandMax) - spread);
        const double along = (static_cast<double>(get_rand()) * twice * kOneOverRandMax) - spread;
        const maths::Vec4& right = core::at(entity()->basis_frame().row, 0);
        const maths::Vec4& at = core::at(entity()->basis_frame().row, 2);
        to.x = static_cast<float>(to.x + (static_cast<double>(across) * right.x));
        to.y = static_cast<float>(to.y + (static_cast<double>(across) * right.y));
        to.z = to.z + (across * right.z);
        to.w = to.w + (across * right.w);
        to.x = static_cast<float>(to.x + (along * at.x));
        to.y = to.y + static_cast<float>(along * at.y);
        to.z = to.z + static_cast<float>(along * at.z);
        to.w = to.w + static_cast<float>(along * at.w);
    }
    render::engine::create_texture_splat_at({.from = &from, .to = &to, .size = width, .depth = height, .angle = spin, .cone_angle_ = turn, .lifetime = lifetime, .image_label_ = nullptr, .unknown38 = blend, .follow = follow ? bone : 0, .unknown40 = 0, .texture = texture});
}

// 0x00432490
void BoneRigModule::spawn_composite_object_at_bone(uint32_t bone, script::Array* components, script::Struct* params,
                                                   float velocity_scale, SpawnVelocities velocities, maths::Vec4* offset)
{
    const auto* const velocity = velocities.velocity;
    const auto* const rotational_velocity = velocities.rotational_velocity_;
    auto* skeleton = core::down_cast<BoneRigModule>(entity()->fetch_module(kType));
    maths::Mat4 joint_mat;
    skeleton_bone_matrix(skeleton->bone_rig_, bone, &joint_mat);
    // The object's matrix at its position (the rows' w cleared).
    maths::Mat4 placed = entity()->basis_frame();
    core::at(placed.row, 3) = entity()->at_point();
    // The bone's matrix in the game's axes: y and z swapped, the new z turned round; moved by the offset.
    const maths::Vec4 up = core::at(joint_mat.row, 1);
    core::at(joint_mat.row, 1) = core::at(joint_mat.row, 2);
    core::at(joint_mat.row, 2) = {.x = -up.x, .y = -up.y, .z = -up.z, .w = -up.w};
    offset->w = 0.0F;
    core::at(joint_mat.row, 3).x = core::at(joint_mat.row, 3).x + offset->x;
    core::at(joint_mat.row, 3).y = core::at(joint_mat.row, 3).y + offset->y;
    core::at(joint_mat.row, 3).z = core::at(joint_mat.row, 3).z + offset->z;
    core::at(placed.row, 0).w = 0.0F;
    core::at(placed.row, 1).w = 0.0F;
    core::at(placed.row, 2).w = 0.0F;
    maths::matrix_multiply(&joint_mat, &joint_mat, &placed);

    params->put_vec3(checksums::Name{kPos}, to_value(core::at(joint_mat.row, 3))); // pos
    maths::QuatRotation rotation{};
    rotation.from_matrix(joint_mat);
    const maths::Vec4 quat = {.x = rotation.x, .y = rotation.y, .z = rotation.z, .w = rotation.w};
    if (quat.w > 0.0F) {
        params->put_vec3(checksums::Name{kOrientation}, to_value(quat)); // Orientation (w kept positive)
    } else {
        params->put_vec3(checksums::Name{kOrientation}, {.x = -quat.x, .y = -quat.y, .z = -quat.z, .w = -quat.w});
    }
    const maths::Vec4& object_vel = entity()->vel();
    const maths::Vec4 carried = {.x = velocity_scale * object_vel.x, .y = velocity_scale * object_vel.y,
                                 .z = velocity_scale * object_vel.z, .w = velocity_scale * object_vel.w};
    maths::Vec4 turned;
    entity()->basis_frame().rotate_vector(turned, *velocity);
    params->put_vec3(checksums::Name{kVel},
                     {.x = carried.x + turned.x, .y = carried.y + turned.y, .z = carried.z + turned.z, .w = carried.w + turned.w}); // vel
    entity()->basis_frame().rotate_vector(turned, *rotational_velocity);
    params->put_vec3(checksums::Name{kRotVel}, to_value(turned)); // rotvel
    object_hub_slot()->spawn_entity_from_node(components, params, true);
}

// 0x00431C00
bool BoneRigModule::obj_set_bone_active(script::Struct* params, script::Script* /*script*/)
{
    // (missing, the original's bone is the slot PUSH ECX made - the component's address, a name no bone has - and
    // `active` the parameters' address: never 0, on)
    uint32_t bone = 0;
    params->read_hash_value(kBone, &bone, 1);
    int active = 1;
    params->fetch_int_value(kActive, &active, 1); // active
    static_cast<void>(bone_rig_->enable_bone(bone, active != 0));
    return true;
}

// 0x00431E30
bool BoneRigModule::obj_set_bone_scale(script::Struct* params, script::Script* /*script*/)
{
    uint32_t bone = 0;
    params->read_hash_value(kBone, &bone, 1);
    float scale = 0.0F;
    params->fetch_float(kScale, &scale, 1); // scale
    const bool propagate = params->has_bare_flag(0x4CC196D1);
    const bool reverse = params->has_bare_flag(0xBA05E2DE); // propagate_reverse
    const maths::Vec4 scales = {.x = scale, .y = scale, .z = scale, .w = 0.0F};
    if (!reverse) {
        bone_rig_->change_bone_sizing(bone, &scales, !propagate);
        return true;
    }
    // Every bone but this one and those under it.
    gfx::RigData* data = bone_rig_->payload();
    const auto index = static_cast<uint32_t>(data->fetch_slot_no(bone));
    for (uint32_t i = 1; std::cmp_less(i, data->num()); ++i) {
        if (!data->is_descendant(i, index) && i != index) {
            bone_rig_->change_bone_sizing(core::at(data->names(), i), &scales, true);
        }
    }
    bone_rig_->flag_bits() |= kFlagBoneRigHidden;
    if (params->has_bare_flag(kForceUpdate)) { // force_update
        bone_rig_->collapse_zero_scaled_bones();
    }
    return true;
}

// 0x004327C0
bool BoneRigModule::obj_get_bone_position(script::Struct* params, script::Script* script)
{
    maths::Vec4 pos = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    // (missing, the original's bone is the parameters' address - a name no bone has)
    uint32_t bone = 0;
    params->read_hash_value(kBone, &bone, 1);
    const bool found = get_bone_position(bone, &pos);
    script->args()->push_float(checksums::Name{kX}, pos.x); // x
    script->args()->push_float(checksums::Name{kY}, pos.y); // y
    script->args()->push_float(checksums::Name{kZ}, pos.z); // z
    return found;
}

// 0x00432860
bool BoneRigModule::texture_splat(script::Struct* params, script::Script* /*script*/)
{
    const bool trail = params->has_bare_flag(0x4D977A70);             // trail
    const bool dropdown_vertical = params->has_bare_flag(0x7EE6C892); // dropdown_vertical
    // Not original: the size starts at 0 - the original's is left uninitialised (stack garbage) when not given.
    float size = 0.0F;
    params->fetch_float(kSize, &size, 0); // size
    float height = size;
    params->fetch_float(kStartSize, &height, 0);
    float radius = 0.0F;
    params->fetch_float(kRadius, &radius, 0); // radius
    float lifetime = kDropLifetime;
    params->fetch_float(kLifeTime, &lifetime, 0); // lifetime
    float dropdown_length = kDropdownLengthDefault;
    params->fetch_float(kDropdownLength, &dropdown_length, 0); // dropdown_length
    float angle = kDropAngle;
    params->fetch_float(kSpinDegrees, &angle, 0);
    uint32_t blend = kBlend;                    // blend
    params->read_hash_value(kBlendMode, &blend, 0); // blendmode
    angle = angle * kRadiansPerDegree;

    // The texture: by name or by checksum, from name= or texture=.
    render::BitmapTexture* texture = nullptr;
    const char* image_label = nullptr;
    uint32_t texture_checksum = 0; // (read into the parameters' own argument slot, cleared first)
    if (params->fetch_text(kName, &image_label, 0) || params->fetch_text(kTexture, &image_label, 0)) {
        texture = texture_named(image_label);
    } else if (params->read_hash_value(kName, &texture_checksum, 0) ||
               params->read_hash_value(kTexture, &texture_checksum, 0)) {
        texture = texture_by_checksum(texture_checksum);
    }
    if (texture == nullptr) {
        // NOT ORIGINAL (round SPLATGUARD) - a picture that isn't loaded: the original splats with the null texture and
        // crashes in create_texture_splat (0x004B9C30 reads its +8); ours logs it once and splats nothing.
        render::report_missing_particle_texture("TextureSplat", image_label, texture_checksum);
        return true;
    }

    // From the bone, or `forward` along the object's at (x's product unrounded).
    uint32_t bone = 0;
    // Not original: with neither, the original passes its uninitialised stack as the start; ours the object's position.
    maths::Vec4 start = entity()->at_point();
    if (!params->hash_from_name_or_text(kBone, &bone, 0)) {
        float forward = 0.0F;
        if (params->fetch_float(kForward, &forward, 0)) { // forward
            const maths::Vec4& pos = entity()->at_point();
            const maths::Vec4& at = core::at(entity()->basis_frame().row, 2);
            start = {.x = static_cast<float>((static_cast<double>(forward) * at.x) + pos.x),
                     .y = (forward * at.y) + pos.y,
                     .z = (forward * at.z) + pos.z,
                     .w = (forward * at.w) + pos.w};
        }
    }
    script::VectorValue end = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    params->fetch_vec(kEndPos, &end, 0); // end_pos
    auto spin = static_cast<float>(static_cast<double>(get_rand()) * maths::kTwoPi * kOneOverRandMax);
    if (params->has_bare_flag(kAlignForward)) {
        // The object's at's angle about z: acos of its z, on the side of its x (the C runtime's acos, 0x00623630).
        const maths::Vec4& at = core::at(entity()->basis_frame().row, 2);
        const float side = at.x < 0.0F ? -1.0F : 1.0F;
        spin = static_cast<float>(std::acos(static_cast<double>(at.z)) * side);
    }
    const maths::Vec4 end_vector = {.x = end.x, .y = end.y, .z = end.z, .w = end.w};
    place_decal_splat(&start, &end_vector, bone, {.width = size, .height = height, .spin = spin, .turn = angle, .spread = radius, .lifetime = lifetime, .dropdown_length_ = dropdown_length}, texture,
                      blend, trail, dropdown_vertical);
    return true;
}

// 0x00432B90
bool BoneRigModule::skeleton_spawn_composite_object(script::Struct* params, script::Script* /*script*/)
{
    uint32_t bone = 0;
    params->read_hash_value(kBone, &bone, 1);
    script::VectorValue offset = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    params->fetch_vec(kOffset, &offset, 0); // offset
    script::Array* components = nullptr;
    params->fetch_list(kComponents, &components, 1); // Components
    script::Struct* object_params = nullptr;
    params->read_sub_struct(kParams, &object_params, 1); // params
    script::VectorValue vel = {};
    params->fetch_vec(kVel, &vel, 1); // vel
    script::VectorValue rotvel = {};
    params->fetch_vec(kRotVel, &rotvel, 1);   // rotvel
    float factor = 1.0F;                      // (read into the parameters' own argument slot)
    params->fetch_float(kObjectVelFactor, &factor, 0); // object_vel_factor
    const maths::Vec4 velocity = {.x = vel.x, .y = vel.y, .z = vel.z, .w = vel.w};
    const maths::Vec4 rotation = {.x = rotvel.x, .y = rotvel.y, .z = rotvel.z, .w = rotvel.w};
    maths::Vec4 at = {.x = offset.x, .y = offset.y, .z = offset.z, .w = offset.w};
    spawn_composite_object_at_bone(bone, components, object_params, factor, {.velocity = &velocity, .rotational_velocity_ = &rotation}, &at);
    return true;
}

} // namespace objects
