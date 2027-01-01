// The suspend component and its task (engine/objects/suspend_component.h).

#include "engine/objects/suspend_component.h"
#include "engine/objects/dormancy.h"

#include "base/maths/x87.h"

#include <cstdint>
#include <memory>
#include <span>

#include "engine/memory/mem.h"
#include "engine/memory/task_list.h"
#include "engine/gfx/engine.h"
#include "engine/net/session_query.h"
#include "engine/gfx/model.h"
#include "base/maths/vec4.h"
#include "base/maths/x87.h"
#include "engine/objects/compositemgr.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/assets/resource_registry.h"
#include "engine/objects/game_hooks.h"
#include "engine/gfx/viewport.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/entity.h"
#include "engine/script/fwd.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/sys/mlp.h"
#include "engine/objects/model_component.h"
#include "engine/objects/object_proximity.h"
#include "engine/objects/shadow_component.h"
#include "engine/objects/sound_component.h"
#include "engine/objects/display_matrix_component.h"
#include <gsl/pointers>
#include <array>
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "base/maths/maths.h"
#include <bit>

namespace objects {

using maths::X87;
namespace {
constexpr float kNearLodDistance = 50.0F;
constexpr uint32_t kObjResetNoSuspendCount = 0xA0B7E09B; // Obj_ResetNoSuspendCount
constexpr uint32_t kSuspend = 0xCE0CA665; // Suspend
constexpr uint32_t kLOD0DistanceMultiplier = 0xD3D072F9; // LOD0DistanceMultiplier
constexpr uint32_t kLOD1DistanceMultiplier = 0x0432F2A1; // LOD1DistanceMultiplier
} // namespace

std::array<script::MemberFunctionEntry, 2>& suspend_component_member_functions()
{
    static std::array<script::MemberFunctionEntry, 2> suspend_component_member_functions{{
        {.callsign_ = kObjResetNoSuspendCount, .owner_kind_ = kSuspend}, {.callsign_ = 0, .owner_kind_ = kSuspend}}};
    return suspend_component_member_functions;
}

namespace {
// NOT ORIGINAL grouping - suspend_component.cpp's state (the original's globals). Made on first use, never destroyed
// (suspend_component_state()).
struct SuspendComponentState {
    int suspend_frame_count_{};
    int suspend_interleave2_count_{};
    int suspend_interleave4_count_{};
    memory::HeapUnique<SuspendTaskHolder> suspend_task_holder_;
};

SuspendComponentState& suspend_component_state()
{
    static core::NoDestroy<SuspendComponentState> state;
    return state.get();
}

constexpr int kTaskPriority = -1100;

constexpr uint32_t kModel = 0x286A8D26;
constexpr uint32_t kDefaultSuspendDistance = 0xAD501995;                           // DefaultMovingObjectSuspendDistance
constexpr uint32_t kSuspendDistance = 0xE4279BA2;                                  // SuspendDistance
constexpr uint32_t kNeverSuspend = 0xCB839DC1;                                     // NeverSuspend
constexpr uint32_t kNoLod = 0x95EDC6F6;                                            // NoLOD
constexpr std::array<uint32_t, 4> kLodDist = {{0x4EEDFAE7, 0xD7E4AB5D, 0xA0E39BCB, 0x3E870E68}}; // lod_dist1-4

constexpr float kLod2Beyond1 = 75.0F; // 0x006465FC
constexpr uint32_t kClass = 0x12B4E660;      // Class
constexpr uint32_t kPedestrian = 0xA0DFAC98; // Pedestrian
constexpr uint32_t kSourceSuspension = 0x5852C82C; // SourceSuspension (NOT ORIGINAL: the THPS4 converter's)
constexpr float kSourceMinimumDistance = 0.001F; // (set_suspend_as_source: THPS4.exe's 0x00589844)
bool g_suspend_as_source = false;              // (set_suspend_as_source)
constexpr int kCheckFrames = DormancyModule::kCheckFrames;
// The distances that mean no LOD (1000000 - 1000003): lod_dist3 at its no-LOD value means the model is always drawn.
const std::array<uint32_t, 4> kNoLodBits = {{0x49742400, 0x49742410, 0x49742420, 0x49742430}};

// NOT ORIGINAL (round TWINTH20) - what of a far object THPS4.exe still ran (set_suspend_as_source): its moving objects'
// updates (0x00496A60, 0x004981A0, 0x004AE2C8...) call only the base update 0x004A1840 with 0 when 0x004A16E0 says far -
// no script (0x00412B90), no motion (+0x2B4's path, rotation, hover - 0x004A1AD5 on), no animation. It still runs the
// radii (0x004A92A0 at 0x004A1895: SkaterInRadius / SkaterOutOfRadius flagged), the exception step (vtable +0x50 at
// 0x004A189E - ours: GameEntity::tick_frame's, which a held object runs too), the object's sound slots (0x00424280 at
// 0x004A18A3: their volume / pitch slides, a positional sound started in range), the model's drawing (0x004A2030), its
// shadow (+0x614 slots +0x10 / +0x14) and drawn matrix (0x004A2260 at 0x004A1A2A). Ours: those components left running.
bool runs_while_far_as_source(uint32_t kind)
{
    return kind == ObjectProximityComponent::kType || kind == AudioEmitterModule::kType ||
           kind == MeshInstanceModule::kType || kind == GroundShadowModule::kType || kind == FaceHeadingModule::kType;
}

int& frame_count() { return suspend_component_state().suspend_frame_count_; }
int& interleave2_count() { return suspend_component_state().suspend_interleave2_count_; }
int& interleave4_count() { return suspend_component_state().suspend_interleave4_count_; }

void set_no_lod(float* distances)
{
    const std::span<float, 4> run(distances, 4);
    for (int i = 0; i < 4; ++i) {
        core::at(run, i) = std::bit_cast<float>(core::at(kNoLodBits, i)); // (the bit patterns, as the original stored them)
    }
}

// The model component's model (+0x208) and what it's asked (not rewritten yet): drawn or not (0x00493C60), its
// bounding sphere (0x00492F30: centre, radius in w), and whether it wants to be drawn regardless (+0x234).
render::RenderModel* model_of(ObjectModule* component)
{
    return core::down_cast<objects::MeshInstanceModule>(component)->mesh_instance().get();
}
void change_model_enabled(render::RenderModel* model, bool active) { model->change_live(static_cast<uint8_t>(active)); }

} // namespace

// 0x00434290
gsl::owner<ObjectModule*> DormancyModule::fabricate() { return new DormancyModule; }

// 0x00434610
void DormancyModule::publish_method_table()
{
    script::register_member_function_table(suspend_component_member_functions());
    create_suspend_task();
}

// 0x00433F50
DormancyModule::DormancyModule()
{
    set_kind_tag(kType);
    const X87 distance = X87(script::fetch_float(kDefaultSuspendDistance)) * maths::kInchesPerFoot;
    suspend_distance_ = static_cast<float>(distance);
    suspend_distance_squared_ = static_cast<float>(distance * distance);
}

// 0x00433E10 (0x00433FD0 the deleting one)
DormancyModule::~DormancyModule() = default;

// 0x00433E50
void DormancyModule::tick_frame() { ObjectModule::hold_off(true); }

// NOT ORIGINAL (round TWINTH19) - set_suspend_as_source's set-up: THPS4.exe's moving object (0x004A01D1-0x004A0358) from
// the node's SourceSuspension (its THPS4 node's Class, SuspendDistance, lod_dist1 and NeverSuspend - the THPS4
// converter's; none: an object THPS4 hadn't, never suspended): the default distance (DefaultMovingObjectSuspendDistance
// feet), never suspended unless a Pedestrian or given a SuspendDistance (feet), NeverSuspend; a distance of 0 the
// object's lod_dist1 (feet, 50 without one - 0x0049FFA4; 1000000 with the script integer NoLOD, which also keeps it from
// ever being suspended).
void DormancyModule::configure_as_source(script::Struct* params)
{
    never_suspend_ = true;
    script::Struct* source = nullptr;
    if (!params->read_sub_struct(kSourceSuspension, &source, 0) || !source) {
        return;
    }
    const bool no_lod = script::fetch_int_value(kNoLod) != 0;
    float lod = kNearLodDistance;
    source->fetch_float(core::at(kLodDist, 0), &lod, 0);
    const float lod_distance = no_lod ? std::bit_cast<float>(core::at(kNoLodBits, 0))
                                      : static_cast<float>(lod * maths::X87(maths::kInchesPerFoot));
    float distance = static_cast<float>(script::fetch_float(kDefaultSuspendDistance) * maths::X87(maths::kInchesPerFoot));
    uint32_t node_class = 0;
    source->read_hash_value(kClass, &node_class, 0);
    never_suspend_ = node_class != kPedestrian;
    float given = 0.0F;
    if (source->fetch_float(kSuspendDistance, &given, 0)) {
        distance = static_cast<float>(given * maths::X87(maths::kInchesPerFoot));
        never_suspend_ = false;
    }
    if (source->has_bare_flag(kNeverSuspend)) {
        never_suspend_ = true;
    }
    if (!(distance > kSourceMinimumDistance)) {
        distance = lod_distance;
    }
    if (no_lod) {
        never_suspend_ = true;
    }
    suspend_distance_ = distance;
    suspend_distance_squared_ = static_cast<float>(maths::X87(distance) * distance);
}

namespace {
// (round TWINTH25) GameEntity::set_own_far_test's test under set_suspend_as_source
void own_far_test(GameEntity* object, bool base_update)
{
    if (dormancy_by_distance()) {
        return; // (a net game's suspension: the suspend task's)
    }
    if (ObjectModule* found = object->fetch_module(DormancyModule::kType)) {
        core::down_cast<DormancyModule>(found)->test_far_as_source(base_update);
    }
}
} // namespace

void DormancyModule::test_far_as_source(bool base_update)
{
    // THPS4.exe 0x004A16E0: no viewer (the skate module's +0x8D8), NeverSuspend (+0x2A0), the counter (+0x2A4) or more
    // than one player (0x00470220) - not far; else (x, z, then y) at the game thread's 24 bits, against the squared
    // distance (+0x2AC)
    const maths::Vec4* viewer = game_hooks().suspend_viewer();
    bool far = false;
    if (viewer != nullptr && !never_suspend_ && source_counter_ == 0) {
        const maths::Vec4& pos = entity()->at_point();
        const maths::X87 dx = maths::X87(pos.x) - viewer->x;
        const maths::X87 dy = maths::X87(pos.y) - viewer->y;
        const maths::X87 dz = maths::X87(pos.z) - viewer->z;
        const maths::X87 distance_squared = ((dx * dx) + (dz * dz)) + (dy * dy);
        far = distance_squared > maths::X87(suspend_distance_squared_);
    }
    GameEntity* object = entity();
    const bool suspended = (object->composite_flags() & kCompositeFlagSuspended) != 0;
    if (far && !suspended) {
        object->hold_off_keeping(true, &runs_while_far_as_source);
    } else if (!far && suspended) {
        object->hold_off(false);
    }
    far_ = far;
    if (!far && base_update && counts_by_itself_) {
        count_base_update();
    }
}

void DormancyModule::count_base_update()
{
    if (source_counter_ > 0) {
        --source_counter_;
    }
}

void set_suspend_as_source(bool on)
{
    g_suspend_as_source = on;
    // (round TWINTH25: the far test the object's own, before it moves - THPS4's)
    GameEntity::set_own_far_test(on ? &own_far_test : nullptr);
}

bool suspend_as_source() { return g_suspend_as_source; }

int source_far_counter(GameEntity* object)
{
    const auto* dormancy = static_cast<const DormancyModule*>(object->fetch_module(DormancyModule::kType));
    return dormancy != nullptr ? dormancy->source_counter() : -1;
}

// 0x00434000
void DormancyModule::configure_from_data(script::Struct* params)
{
    // NOT ORIGINAL (round TWINTH19): the career's game's suspension (set_suspend_as_source); the LOD distances below
    // stay THUG2's - with them the drawing, which never culls by distance outside a net game (dormancy.h)
    if (g_suspend_as_source) {
        configure_as_source(params);
    } else if (params->fetch_float(kSuspendDistance, &suspend_distance_, 0)) {
        if (suspend_distance_ == 0.0F && !params->fetch_float(core::at(kLodDist, 0), &suspend_distance_, 0)) {
            suspend_distance_ = script::fetch_float(kDefaultSuspendDistance);
        }
        never_suspend_ = false;
        const X87 distance = X87(suspend_distance_) * maths::kInchesPerFoot;
        suspend_distance_ = static_cast<float>(distance);
        suspend_distance_squared_ = static_cast<float>(distance * distance);
    }
    if (!g_suspend_as_source && params->has_bare_flag(kNeverSuspend)) {
        never_suspend_ = true;
    }
    if (script::fetch_int_value(kNoLod) != 0) {
        set_no_lod(lod_distances_.data());
        return;
    }
    auto& lod = lod_distances_;
    core::at(lod, 0) = kNearLodDistance;
    core::at(lod, 2) = std::bit_cast<float>(core::at(kNoLodBits, 1));
    core::at(lod, 3) = std::bit_cast<float>(core::at(kNoLodBits, 2));
    params->fetch_float(core::at(kLodDist, 0), &core::at(lod, 0), 0);
    core::at(lod, 1) = core::at(lod, 0) + kLod2Beyond1;
    params->fetch_float(core::at(kLodDist, 1), &core::at(lod, 1), 0);
    params->fetch_float(core::at(kLodDist, 2), &core::at(lod, 2), 0);
    params->fetch_float(core::at(kLodDist, 3), &core::at(lod, 3), 0);
    const X87 first = X87(core::at(lod, 0)) * maths::kInchesPerFoot;
    const X87 second = X87(core::at(lod, 1)) * maths::kInchesPerFoot;
    core::at(lod, 0) = static_cast<float>(first);
    core::at(lod, 1) = static_cast<float>(second);
    core::at(lod, 2) = core::at(lod, 2) * maths::kInchesPerFoot;
    core::at(lod, 3) = core::at(lod, 3) * maths::kInchesPerFoot;
    // Distances out of order are reported (compiled out of this build).
    if (!(first < second)) {
        script::dump_to_log(params, 0);
    }
    if (!(core::at(lod, 1) < core::at(lod, 2))) {
        script::dump_to_log(params, 0);
    }
    if (!(core::at(lod, 2) < core::at(lod, 3))) {
        script::dump_to_log(params, 0);
    }
    core::at(lod, 0) = script::fetch_float(kLOD0DistanceMultiplier) * core::at(lod, 0); // LOD0DistanceMultiplier
    core::at(lod, 1) = script::fetch_float(kLOD1DistanceMultiplier) * core::at(lod, 1); // LOD1DistanceMultiplier
    // (NOT ORIGINAL - the [Graphics] lod_distance_scale that scaled these is retired: the simulation keeps the level's
    // distances, and the drawing culls nothing by distance - dormancy.h.)
}

// 0x004341C0
void DormancyModule::seal() { mesh_instance_ = entity()->fetch_module(kModel); }

// 0x00433E60
void DormancyModule::reset_counts()
{
    frames_before_lod_ = kCheckFrames;
    frames_before_check_ = kCheckFrames;
}

// 0x00433E70
void DormancyModule::disable_lod() { set_no_lod(lod_distances_.data()); }

// 0x00433E90
bool DormancyModule::is_far() const { return far_; }

// 0x00433EA0
bool DormancyModule::wants_animating(float* distance_squared)
{
    const float distance = distance_squared_;
    if (distance_squared) {
        *distance_squared = distance;
    }
    bool animate = true;
    const X87 lod = core::at(lod_distances_, 0);
    if (distance > lod * lod) { // (not a number: as within)
        animate = false;
    } else {
        const float skip_every2 = script::fetch_float(0xDB120FB5);  // AnimLODInterleave2
        const X87 skip_every4 = script::fetch_float(0x3271AA80); // AnimLODInterleave4
        auto within2 = static_cast<float>(X87(skip_every2) * skip_every2);
        if (distance > skip_every4 * skip_every4) {
            animate = (++interleave4_count() & 3) == 0;
        } else if (distance > within2) {
            animate = (++interleave2_count() & 1) == 0;
        }
    }
    return frames_before_lod_ != 0 ? true : animate;
}

// 0x004342F0
void DormancyModule::refresh_shown_state()
{
    if (!mesh_instance_ || !model_of(mesh_instance_)) {
        return;
    }
    bool visible = false;
    if ((entity()->object_flags() & kEntityHiddenBit) == 0U) {
        render::RenderModel* model = model_of(mesh_instance_);
        // NOT ORIGINAL - outside a net game the model is always on (not hidden): what is drawn is the drawing's choice
        // (its view only - no distance: dormancy.h), so nothing the simulation keeps depends on the camera.
        // Original behaviour: the rest of this condition only.
        if (!dormancy_by_distance() ||
            std::bit_cast<uint32_t>(core::at(lod_distances_, 2)) == core::at(kNoLodBits, 2) || modules::viewport_count() > 1 ||
            core::down_cast<MeshInstanceModule>(mesh_instance_)->level_object()) {
            visible = true;
        } else {
            const X87 lod = core::at(lod_distances_, 1);
            if (distance_squared_ < lod * lod) {
                // In view: its bounding sphere where the object is.
                maths::Vec4 sphere{};
                model->fetch_bound_sphere(
                    &sphere);
                maths::Vec4 centre = {.x = sphere[0], .y = sphere[1], .z = sphere[2], .w = 1.0F};
                centre.multiply_by(entity()->basis_frame());
                centre += entity()->at_point();
                visible = render::engine::sphere_visible_in_one_viewport(&centre, sphere[3]) == 0;
            }
        }
    }
    const uint8_t flags = model_of(mesh_instance_)->flag_bits();
    const bool shown = ((flags & 0x2) != 0) && ((flags & 0x4) == 0);
    change_model_enabled(model_of(mesh_instance_), visible);
    if (visible && !shown) {
        mesh_instance_->tick_frame();
    }
}

// 0x004341E0
bool DormancyModule::obj_reset_no_suspend_count(script::Struct* /*params*/, script::Script* /*script*/)
{
    frames_before_lod_ = kCheckFrames;
    frames_before_check_ = kCheckFrames;
    entity()->hold_off(false);
    return true;
}

namespace {
bool& net_dormancy_flag()
{
    static bool forced = false;
    return forced;
}
} // namespace

void force_net_dormancy(bool on) { net_dormancy_flag() = on; }

bool net_dormancy_forced() { return net_dormancy_flag(); }

bool dormancy_by_distance() { return net::in_net_game() || net_dormancy_flag(); }

std::array<int, 3> suspend_counters() { return {frame_count(), interleave2_count(), interleave4_count()}; }

// 0x00433E20
void next_suspend_frame()
{
    const int previous = frame_count();
    const int frame = previous + 1;
    frame_count() = frame;
    interleave2_count() = frame;
    interleave4_count() = (((previous >> 1) & 1) + 1) ^ frame;
}

// 0x00434520
SuspendTaskHolder::SuspendTaskHolder()
{
    auto* task = memory::make_owned<tasks::Task<SuspendTaskHolder>>(&suspend_task, this, kTaskPriority);
    job_handle_ = task;
    (&assets::get_main_loop_manager()->logic_tasks())->queue_job(task); // the logic tasks
}

// 0x004345B0
void create_suspend_task()
{
    void* memory = memory::alloc_zeroed(sizeof(SuspendTaskHolder));
    suspend_component_state().suspend_task_holder_ = memory::HeapUnique<SuspendTaskHolder>(memory ? memory::construct_in<SuspendTaskHolder>(memory) : nullptr);
}

// 0x00434420
void suspend_task(tasks::Task<SuspendTaskHolder>* /*task*/)
{
    // The camera the distances are measured from: the skate module's viewer position, none when it has no camera (the
    // original reads its flag for each component; nothing in the loop changes it).
    const maths::Vec4* viewer = game_hooks().suspend_viewer();
    // (NOT ORIGINAL - round TWINTH19: or the career's game's suspension - set_suspend_as_source)
    const bool as_source = g_suspend_as_source && !dormancy_by_distance();
    const bool by_distance = dormancy_by_distance() || as_source;
    auto* component = core::down_cast<DormancyModule>(object_hub_slot()->find_first_module_of_kind(DormancyModule::kType));
    while (component) {
        if (as_source) {
            // (round TWINTH25: the far test is the object's own - test_far_as_source; the model's LOD only here)
            if (component->mesh_instance() != nullptr) {
                component->refresh_shown_state();
            }
            component = core::down_cast<DormancyModule>(component->next_of_type());
            continue;
        }
        component->set_distance_squared(0.0F);
        component->set_far(false);
        if (component->frames_before_check() != 0) {
            // (the original goes round again with the same component: its frames all counted down at once)
            --component->frames_before_check();
            continue;
        }
        if (viewer && !component->never_suspend()) {
            if (component->frames_before_lod() != 0) {
                --component->frames_before_lod();
            } else if (by_distance) { // (not original: only in a net game - dormancy_by_distance)
                const maths::Vec4& pos = component->entity()->at_point();
                const maths::Vec4& at = *viewer;
                if (as_source) {
                    // THPS4.exe 0x004A16E0: (x, z, then y) at the game thread's 24 bits, against the squared distance;
                    // the distance kept for the suspension only (the animation isn't thinned by it - THPS4's far
                    // object skips its animation with the rest of its update, 0x004A1945-0x004A19B4)
                    const maths::X87 dx = maths::X87(pos.x) - at.x;
                    const maths::X87 dy = maths::X87(pos.y) - at.y;
                    const maths::X87 dz = maths::X87(pos.z) - at.z;
                    const maths::X87 distance_squared = ((dx * dx) + (dz * dz)) + (dy * dy);
                    component->set_far(distance_squared > maths::X87(component->suspend_distance_squared()));
                } else {
                    const X87 dx = X87(pos.x) - at.x;
                    const X87 dy = X87(pos.y) - at.y;
                    const X87 dz = X87(pos.z) - at.z;
                    const X87 distance_squared = ((dz * dz) + (dy * dy)) + (dx * dx);
                    component->set_distance_squared(static_cast<float>(distance_squared));
                    component->set_far(distance_squared > component->suspend_distance_squared());
                }
            }
        }
        GameEntity* object = component->entity();
        const bool suspended = (object->composite_flags() & kCompositeFlagSuspended) != 0;
        if (component->far() && !suspended) {
            if (as_source) {
                object->hold_off_keeping(true, &runs_while_far_as_source);
            } else {
                object->hold_off(true);
            }
        } else if (!component->far() && suspended) {
            object->hold_off(false);
        }
        if (ObjectModule* model = component->mesh_instance()) {
            if (component->frames_before_lod() != 0) {
                if (model_of(model)) {
                    change_model_enabled(model_of(model), true);
                }
            } else {
                component->refresh_shown_state();
            }
        }
        component = core::down_cast<DormancyModule>(component->next_of_type());
    }
}

} // namespace objects
