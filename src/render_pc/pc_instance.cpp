// The PC instances (sSingleton, geom.h): constructed, destroyed, drawn on their own and all together; and two small
// material helpers (the UV wibble's constructor, the texture animation's restart).

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>

#include "engine/gfx/mesh_records.h"
#include "engine/memory/manager.h"
#include "base/maths/vec4.h"
#include "render_pc/pc_instance.h"
#include "render_pc/geom.h"
#include "render_pc/sub_mesh.h"
#include "engine/gfx/surface_material.h"
#include "render_pc/mesh_list.h"
#include "engine/gfx/occlusion.h"
#include "render_pc/pc_billboards.h"
#include "render_pc/pc_lights.h"
#include "engine/gfx/render_camera.h"
#include "render_pc/render_state.h"
#include "render_pc/scene_render.h"
#include "base/maths/mat4.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "platform/crt.h"
#include "base/core/checked_index.h"
#include "engine/gfx/model.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/light_sets.h"
#include "engine/gfx/rt_light_census.h"
#include "engine/gfx/snow.h"
#include "engine/gfx/surface_trail.h"
#include "render_pc/mesh_pass.h"
#include "render_pc/rt_record.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/view_frame.h"
#include "engine/gfx/view_veil.h"
#include "base/core/down_cast.h"

namespace render {

constexpr int kLowByteMask = 0xFF;
constexpr float kByteMaxFloat = 255.0F;
// Indexes into the light constants: the two lamps' diffuse colours and directions.
constexpr int kLampADiffuseR = 8;
constexpr int kLampADiffuseG = 9;
constexpr int kLampADiffuseB = 10;
constexpr int kLampADirectionY = 5;
constexpr int kLampADirectionZ = 6;
constexpr int kLampBDiffuseR = 16;
constexpr int kLampBDiffuseG = 17;
constexpr int kLampBDiffuseB = 18;
constexpr int kLampBDirectionX = 12;
constexpr int kLampBDirectionY = 13;
constexpr int kLampBDirectionZ = 14;
constexpr uint32_t kOpaqueAlphaBits = 0xFF000000U;
constexpr int kByte1Shift = 8;
constexpr int kByte2Shift = 16;
constexpr unsigned kSkippedPassBit = 8U;
constexpr int kRenderFlagUnculled = 8;
constexpr float kSkinnedMinRadius = 72.0F;
constexpr int kRenderFlagSkinA = 0x80;
constexpr int kRenderFlagSkinB = 0x100;

namespace {
// NOT ORIGINAL grouping - pc_instance.cpp's state (the original's globals). Made on first use, never destroyed
// (pc_instance_state()).
struct PcInstanceState {
    GpuLight device_light1_{.type = gpu_value::kLightDirectional, .diffuse = {0.0F, 0.0F, 0.0F, 1.0F}};
    GpuLight device_light0_{.type = gpu_value::kLightDirectional,
                            .diffuse = {0.0F, 0.0F, 0.0F, 1.0F},
                            .specular = {1.0F, 1.0F, 1.0F, 0.0F}};
    maths::Mat4* palette_base_{};
    int bone_count_{};
};

PcInstanceState& pc_instance_state()
{
    static core::NoDestroy<PcInstanceState> state;
    return state.get();
}

} // namespace
std::span<maths::Mat4> bone_palette()
{
    return {pc_instance_state().palette_base_, static_cast<std::size_t>(pc_instance_state().bone_count_)};
}

namespace {

const maths::Mat4*& stored_last_bones()
{
    static const maths::Mat4* last_bones{};
    return last_bones;
}

} // namespace

const maths::Mat4* last_bones() { return stored_last_bones(); }
void set_last_bones(const maths::Mat4* value) { stored_last_bones() = value; }

namespace {
// NOT ORIGINAL grouping - the instances' table (the original's globals). Made on first use, never destroyed
// (instance_table()).
struct InstanceTable {
    Singleton* instances_{};
    // draw_instance_batch' list. Not original (round NOCULL): as long as the instances in view - the original's was 4096
    // entries, unchecked; with nothing culled by distance any more, every instance of the level can be in view at once.
    std::vector<Singleton*> visible_instances_;
};

InstanceTable& instance_table()
{
    static core::NoDestroy<InstanceTable> state;
    return state.get();
}

Singleton*& instances() { return instance_table().instances_; }
std::vector<Singleton*>& get_visible() { return instance_table().visible_instances_; }

const float* get_view_world()
{
    return renderer().world_matrix().data();
} // the world transform to put back

constexpr uint32_t kMeshLit = 0x10;       // a mesh's +0x38: it asks for lighting
constexpr uint32_t kMeshNotLit = 0x20000; // a mesh's flags
constexpr uint32_t kMeshShown = 0x40;     // a mesh's flags
constexpr int kMaxBones = 0x3A;
constexpr RenderStateId kStateLighting = RenderStateId::kLighting; // change_phase's

int bones_on_device(const SceneRef* scene) { return static_cast<int>(scene->unknown78()); }
// Its bones drawn by the vertex shader: it has bones, and its scene doesn't skin them on the CPU (+0x78).
bool skinned_by_shader(const Singleton* instance)
{
    return (instance->bones() != nullptr) && bones_on_device(instance->scene()) <= 0;
}
// The scene's first byte's top bit: drawn unlit.
bool scene_unlit(const SceneRef* scene) { return static_cast<int8_t>(scene->flags() & kLowByteMask) < 0; }

uint32_t mesh_traits(const MeshRef* mesh) { return mesh->flags(); }
uint32_t& mesh_flags_ref(MeshRef* mesh) { return mesh->flags(); }

const maths::Vec4* get_position(const Singleton* instance)
{
    return &core::at(instance->transform().row, 3);
}

// A colour channel (0-1) as a byte, as the original's _ftol (truncated through 64 bits).
uint32_t get_channel(float value)
{
    return static_cast<uint32_t>(static_cast<int64_t>(static_cast<double>(value) * kByteMaxFloat)) & kLowByteMask;
}

// The model's lights for the instance's position (the model's +0x2C: plat_apply_scene_lights, with its radius), or the
// scene's.
void refresh_instance_lighting(Singleton* instance)
{
    ModelLights* lights = instance->model() ? instance->model()->lights_ptr().get() : nullptr;
    if (!lights) {
        reset_lights();
        apply_one_light(get_position(instance)); // (not original: round O - pc_lights.h)
        return;
    }
    lights->plat_apply_scene_lights(get_position(instance), lights->dynamic_radius());
}

// The renderer's light constants into the device's lights 0 and 1 (direction, diffuse colour) and its ambient
// colour.
void send_lights()
{
    GpuLight& lamp_a = pc_instance_state().device_light0_;
    core::at(lamp_a.diffuse, 0) = core::at(light_sets().light_constants(), kLampADiffuseR);
    core::at(lamp_a.diffuse, 1) = core::at(light_sets().light_constants(), kLampADiffuseG);
    core::at(lamp_a.diffuse, 2) = core::at(light_sets().light_constants(), kLampADiffuseB);
    core::at(lamp_a.direction, 0) = core::at(light_sets().light_constants(), 4);
    core::at(lamp_a.direction, 1) = core::at(light_sets().light_constants(), kLampADirectionY);
    core::at(lamp_a.direction, 2) = core::at(light_sets().light_constants(), kLampADirectionZ);
    gpu().set_light(0, lamp_a);
    GpuLight& lamp_b = pc_instance_state().device_light1_;
    core::at(lamp_b.diffuse, 0) = core::at(light_sets().light_constants(), kLampBDiffuseR);
    core::at(lamp_b.diffuse, 1) = core::at(light_sets().light_constants(), kLampBDiffuseG);
    core::at(lamp_b.diffuse, 2) = core::at(light_sets().light_constants(), kLampBDiffuseB);
    core::at(lamp_b.direction, 0) = core::at(light_sets().light_constants(), kLampBDirectionX);
    core::at(lamp_b.direction, 1) = core::at(light_sets().light_constants(), kLampBDirectionY);
    core::at(lamp_b.direction, 2) = core::at(light_sets().light_constants(), kLampBDirectionZ);
    lamp_b.ambient = {}; // (not original: round O's one light may have set it)
    gpu().set_light(1, lamp_b);
    const uint32_t red = get_channel(core::at(light_sets().light_constants(), 0));
    const uint32_t green = get_channel(core::at(light_sets().light_constants(), 1));
    const uint32_t blue = get_channel(core::at(light_sets().light_constants(), 2));
    gpu().set_render_state(GpuRenderState::kAmbient,
                           kOpaqueAlphaBits | red << kByte2Shift | green << kByte1Shift | blue);
    // NOT ORIGINAL - round O (pc_lights.h OneLightSent): while the level is relit, the light store's light where the
    // instance stands in place of the game's - linear light, summed as such by the draws (kLinearLights); the back of
    // the indirect light's probe as light kOneLightBackIndex; off after the instances are drawn
    const OneLightSent& one = one_light_sent();
    if (one.on) {
        lamp_a.diffuse = {core::at(one.key, 0), core::at(one.key, 1), core::at(one.key, 2), 1.0F};
        lamp_a.direction = one.key_direction;
        gpu().set_light(0, lamp_a);
        lamp_b.diffuse = {core::at(one.fill, 0), core::at(one.fill, 1), core::at(one.fill, 2), 1.0F};
        lamp_b.ambient = {core::at(one.ambient, 0), core::at(one.ambient, 1), core::at(one.ambient, 2), 1.0F};
        lamp_b.direction = one.fill_direction;
        gpu().set_light(1, lamp_b);
        GpuLight back{.type = gpu_value::kLightDirectional};
        back.diffuse = {core::at(one.back, 0), core::at(one.back, 1), core::at(one.back, 2), 1.0F};
        back.direction = one.back_direction;
        gpu().set_light(kOneLightBackIndex, back);
        gpu().set_render_state(GpuRenderState::kAmbient, kOpaqueAlphaBits);
    }
    gpu().enable_light(kOneLightBackIndex, one.on);
    gpu().set_render_state(GpuRenderState::kLinearLights, one.on ? 1U : 0U);
}

// NOT ORIGINAL - the one lighting path (the objects' shadows - engine/gfx/rt_scene.h ObjectLight): the lights
// send_lights sent, for ray tracing's record (rt_record::object_lit): the ambient as the device takes it, the key and
// fill lights, the level's lamps' local light when it is on.
rt::ObjectLight lights_sent()
{
    // (round O) the one light, as sent - linear light in the global unit
    const OneLightSent& one = one_light_sent();
    if (one.on) {
        return {.ambient = one.ambient,
                .key = one.key,
                .key_direction = one.key_direction,
                .fill = one.fill,
                .fill_direction = one.fill_direction,
                .local = one.back,
                .local_direction = one.back_direction,
                .linear = true};
    }
    const auto& constants = light_sets().light_constants();
    const GpuLight& key = pc_instance_state().device_light0_;
    const GpuLight& fill = pc_instance_state().device_light1_;
    rt::ObjectLight out;
    for (std::size_t channel = 0; channel < out.ambient.size(); ++channel) {
        core::at(out.ambient, channel) = std::clamp(core::at(constants, channel), 0.0F, 1.0F);
        core::at(out.key, channel) = core::at(key.diffuse, channel);
        core::at(out.key_direction, channel) = core::at(key.direction, channel);
        core::at(out.fill, channel) = core::at(fill.diffuse, channel);
        core::at(out.fill_direction, channel) = core::at(fill.direction, channel);
    }
    return out;
}


} // namespace

Singleton* first_instance() { return instances(); }

bool instance_drawn(const Singleton* instance)
{
    if (!instance->active()) {
        return false;
    }
    // (the veiled geometries' instances, looked up again when they are handed over - a few, a frame)
    struct Veiled {
        std::vector<const Singleton*> instances;
        unsigned serial = ~0U;
    };
    static core::NoDestroy<Veiled> veiled_store;
    Veiled& veiled = veiled_store.get();
    if (veiled.serial != view_veil::serial()) {
        veiled.serial = view_veil::serial();
        veiled.instances.clear();
        for (const Geom* geom : view_veil::geoms()) {
            if (geom != nullptr && geom->kind() == GeomKind::kPc) {
                if (const Singleton* owned = core::down_cast<const PcGeom>(geom)->instance()) {
                    veiled.instances.push_back(owned);
                }
            }
        }
    }
    return std::ranges::find(veiled.instances, instance) == veiled.instances.end();
}

namespace {

// NOT ORIGINAL - (round CASSETTE3) The width / height of the view's centred frame `instance` is cut at (engine/gfx/
// view_frame.h); 0: not cut.
float instance_frame_aspect(const Singleton* instance)
{
    struct Framed {
        std::vector<const Singleton*> instances;
        unsigned serial = ~0U;
    };
    static core::NoDestroy<Framed> framed_store;
    Framed& framed = framed_store.get();
    if (framed.serial != view_frame::serial()) {
        framed.serial = view_frame::serial();
        framed.instances.clear();
        for (const Geom* geom : view_frame::geoms()) {
            if (geom != nullptr && geom->kind() == GeomKind::kPc) {
                if (const Singleton* owned = core::down_cast<const PcGeom>(geom)->instance()) {
                    framed.instances.push_back(owned);
                }
            }
        }
    }
    return std::ranges::find(framed.instances, instance) == framed.instances.end() ? 0.0F : view_frame::aspect();
}

// (round CASSETTE3) An instance's view-pass draw: cut at its frame (instance_frame_aspect) while it is drawn.
void render_in_view(Singleton* instance, uint32_t flags)
{
    const float aspect = instance_frame_aspect(instance);
    if (aspect <= 0.0F) {
        instance->render(flags);
        return;
    }
    gpu().set_frame_aspect(aspect);
    instance->render(flags);
    gpu().set_frame_aspect(0.0F);
}

} // namespace

bool instance_drawn_lit(const Singleton* instance)
{
    // (Singleton::render's two ways: skinned by the vertex shader - lit unless its scene is unlit -, else lit when the
    // constructor found every mesh asking for light (2) and its scene isn't unlit)
    if (instance == nullptr || instance->scene() == nullptr || scene_unlit(instance->scene())) {
        return false;
    }
    return skinned_by_shader(instance) || (instance->flags_ & 2) != 0U;
}

// 0x004D1030
Singleton::Singleton(SceneRef* list, const maths::Mat4* matrix, int count, maths::Mat4* bone_matrices)
    : InstanceData({.transform = matrix, .bones = bone_matrices, .bone_count = count}), scene_(list), next_(instances())
{
    instances() = this;
    if (bones_ && bones_on_device(scene_) <= 0) {
        return;
    }
    for (const MeshRef* mesh : scene_->mesh_run()) {
        if (((mesh->fvf() & kMeshLit) == 0U) || ((mesh_traits(mesh) & kMeshNotLit) != 0U)) {
            return;
        }
    }
    flags_ |= 2;
}

// 0x004D10C0
Singleton::~Singleton()
{
    if ((flags_ & 1) != 0U) {
        if (SceneRef* list = scene_) {
            list->destroy_body();
            memory::Hub::dealloc(list);
            scene_ = nullptr;
        }
        if (bones_) {
            memory::Hub::dealloc(bones_);
            bones_ = nullptr;
        }
    }
    for (Singleton** link = &instances(); *link; link = &(*link)->next_) {
        if (*link == this) {
            *link = next_;
            return;
        }
    }
}

// 0x004D1130
void Singleton::render(uint32_t draw_bits)
{
    // NOT ORIGINAL - snow (engine/gfx/snow.h): a character's meshes (a skeleton's instance, drawn skinned or a mesh a bone)
    // keep their own colours - the snow's cover is the world's and the scene objects'; cleared on every way out
    struct Character {
        Character(const Character&) = delete;
        Character& operator=(const Character&) = delete;
        Character(Character&&) = delete;
        Character& operator=(Character&&) = delete;
        explicit Character(bool on) { surface_trail::set_current_character(on); }
        ~Character() { surface_trail::set_current_character(false); }
    };
    const Character character(bones_ != nullptr && bone_count_ >= surface_trail::kSkeletonBones);
    // NOT ORIGINAL - (round VCOLOUR) its meshes drawn as an object's (MeshPass::drawing_object - an object's vertex colour
    // its material's colour where the rule says, rt_record::own_colour); cleared on every way out
    struct ObjectDrawn {
        ObjectDrawn(const ObjectDrawn&) = delete;
        ObjectDrawn& operator=(const ObjectDrawn&) = delete;
        ObjectDrawn(ObjectDrawn&&) = delete;
        ObjectDrawn& operator=(ObjectDrawn&&) = delete;
        ObjectDrawn() { mesh_pass().set_drawing_object(true); }
        ~ObjectDrawn() { mesh_pass().set_drawing_object(false); }
    };
    const ObjectDrawn object_drawn;
    if (skinned_by_shader(this)) {
        set_world_transform(transform_.data());
        if (last_bones() != bones_) {
            if (scene_unlit(scene_)) {
                gpu().set_render_state(GpuRenderState::kLighting, 0);
            } else {
                refresh_instance_lighting(this);
                gpu().set_render_state(GpuRenderState::kLighting, 1);
                send_lights();
            }
            set_last_bones(bones_);
        }
        // (not original: the objects' shadows) the lights it is drawn with - sent above, or for the instance before
        // that shares its bones (a character's parts: one skeleton, lit once)
        if (!scene_unlit(scene_)) {
            rt_record::object_lit(this, lights_sent());
        }
        gpu().set_transform(GpuTransform::kWorld, transform_.data());
        pc_instance_state().palette_base_ = bones_;
        pc_instance_state().bone_count_ = bone_count_;
        mesh_pass().set_current_instance(this);
        if (scene_unlit(scene_)) {
            draw_scene(scene_, {.flags = draw_bits | kRenderNoCulling, .viewport = 0});
        } else {
            if ((flags_ & 4) != 0U) {
                renderer().set_instance_colour_on(1); // the instance's colour on
                renderer().set_instance_colour(color_);
            }
            draw_scene(scene_, {.flags = draw_bits | kRenderNoCulling, .viewport = 0});
            if ((flags_ & 4) != 0U) {
                renderer().set_instance_colour_on(0);
            }
        }
        renderer().set_skipped_passes(renderer().skipped_passes() & ~kSkippedPassBit);
        renderer().set_vertex_format_locked(0);
        renderer().set_pixel_shader_locked(nullptr);
        renderer().set_submit_locked(0);
        set_texture(3, nullptr);
        pc_instance_state().palette_base_ = nullptr;
        pc_instance_state().bone_count_ = 0;
        mesh_pass().set_current_instance(nullptr);
        return;
    }

    set_last_bones(nullptr);
    if (((flags_ & 2) != 0U) && !scene_unlit(scene_)) {
        refresh_instance_lighting(this);
        change_phase(kStateLighting, 1);
        send_lights();
        rt_record::object_lit(this, lights_sent()); // (not original: the objects' shadows)
        render::rt::note_light_path(one_light_sent().on ? render::rt::LightPath::kObjectLit
                                                        : render::rt::LightPath::kObjectLitOwn);
    } else {
        change_phase(kStateLighting, 0);
        // (the light energy audit's census; round LD2: an unlit object keeps its own colours - nothing of a light field
        // over them; lit per pixel by the light inputs where its view is)
        render::rt::note_light_path(renderer().instance_colour_on() != 0U ? render::rt::LightPath::kObjectUnlitGameColour
                                                                           : render::rt::LightPath::kObjectUnlitOwn);
    }
    if (bones_on_device(scene_) != 0) {
        const int count = bone_count_ < kMaxBones ? bone_count_ : kMaxBones;
        if (count > 0) {
            const std::span<const maths::Mat4> bone_run(bones_, static_cast<std::size_t>(bone_count_));
            for (int bone = 0; bone < count; ++bone) {
                maths::Mat4 world = transform_;
                maths::matrix_multiply(&world, &core::at(bone_run, bone), &world);
                set_world_transform(world.data());
                gpu().set_transform(GpuTransform::kWorld, world.data());
                for (MeshRef* mesh : scene_->mesh_run()) {
                    if (static_cast<int8_t>(mesh->bone()) == bone) { // (its bone)
                        mesh_flags_ref(mesh) |= kMeshShown;
                    } else {
                        mesh_flags_ref(mesh) &= ~kMeshShown;
                    }
                }
                draw_scene(scene_, {.flags = draw_bits | kRenderNoCulling, .viewport = 0});
            }
            return;
        }
    }
    set_world_transform(transform_.data());
    gpu().set_transform(GpuTransform::kWorld, transform_.data());
    draw_scene(scene_, {.flags = draw_bits | kRenderNoCulling, .viewport = 0});
}

// 0x004D16B0
void draw_one_instance(Singleton* instance, uint32_t flags)
{
    set_last_bones(nullptr);
    if (!instance_drawn(instance)) { // (not original: veiled ones too - the original tested active)
        return;
    }
    set_world_transform((instance->transform()).data());
    const maths::Vec4 sphere = sphere_of(instance->scene()->centre(), instance->scene()->radius());
    const maths::Vec4* centre = &sphere;
    if (((flags & kRenderFlagUnculled) != 0U) ||
        (sphere_in_view(centre, instance->scene()->radius()) &&
         !sphere_occluded(centre, {.radius = instance->scene()->radius(), .weight = 1}))) {
        if (instance->bones()) {
            set_flag_786e_b4();
            instance->render(kRenderOpaque | kRenderTransparent);
            clear_flag_786e_b4();
        } else {
            instance->render(kRenderOpaque | kRenderTransparent);
        }
    }
    gpu().enable_light(kOneLightBackIndex, false); // (not original: round O's one light - send_lights)
    gpu().set_render_state(GpuRenderState::kLinearLights, 0U);
    gpu().set_transform(GpuTransform::kWorld, get_view_world());
    set_world_transform(nullptr);
}

// 0x004D1760
void draw_instance_batch(BatchPass batch_pass)
{
    const auto flags = batch_pass.flags;
    const auto viewport = batch_pass.viewport;
    const uint32_t mask = 1U << (viewport & 0x1F);
    std::array<float, maths::kMatrixFloats> culling = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; // the identity at each one's position
    std::vector<Singleton*>& visible = get_visible();
    visible.clear(); // (its room kept: no allocation once the level's instances have been in view)
    set_last_bones(nullptr);
    if (instances()) {
        for (Singleton* instance = instances(); instance; instance = instance->next()) {
            // (not original: instance_drawn - veiled ones too; the original tested active)
            if (!instance_drawn(instance) || ((instance->viewports() & mask) == 0U)) {
                continue;
            }
            const SceneRef* list = instance->scene();
            if (!(((flags & kRenderOpaque) != 0U) && list->mesh_count() > list->transparent_count()) &&
                !(((flags & kRenderTransparent) != 0U) && list->transparent_count() > 0)) {
                continue;
            }
            const maths::Vec4& position = *get_position(instance);
            for (int k = 0; k < 4; ++k) {
                core::at(culling, maths::kMatTx + k) = position[k];
            }
            set_world_transform(culling.data());
            float radius = instance->scene()->radius();
            if (instance->bones() && bones_on_device(instance->scene()) == 0 && radius < kSkinnedMinRadius) {
                radius = kSkinnedMinRadius; // (a skinned model's sphere at least this big)
            }
            const maths::Vec4 sphere = sphere_of(instance->scene()->centre(), instance->scene()->radius());
            if (!sphere_occluded(&sphere, {.radius = radius, .weight = 1})) {
                visible.push_back(instance);
            }
        }
        const int count = static_cast<int>(visible.size());
        if (count > 0) {
            crt::get_qsort(static_cast<void*>(visible.data()), static_cast<uint32_t>(count), sizeof(Singleton*),
                           compare_instances); // (the C runtime's qsort; 4 bytes an instance on x86)
            change_phase(kStateLighting, 1);
            gpu().set_render_state(GpuRenderState::kColourVertex, 1);
            gpu().enable_light(0, true);
            gpu().enable_light(1, true);
            set_flag_786e_b4();
            int index = 0;
            for (; index < count; ++index) {
                Singleton* instance = core::at(visible, index);
                if (!skinned_by_shader(instance)) {
                    break;
                }
                if (((flags & kRenderOpaque) != 0U) ||
                    (((flags & kRenderTransparent) != 0U) && ((flags & kRenderFlagSkinA) != 0U))) {
                    render_in_view(instance, flags); // (not original: its frame's cut - round CASSETTE3)
                }
            }
            clear_flag_786e_b4();
            const std::array<float, 3> camera = {{core::at(renderer().render_camera().position, 0), core::at(renderer().render_camera().position, 1), core::at(renderer().render_camera().position, 2)}};
            const double near_distance = static_cast<double>(script::fetch_float(0x4E7DC608U)) * 12.0F;
            auto near_squared = static_cast<float>(near_distance * near_distance);
            for (; index < count; ++index) {
                Singleton* instance = core::at(visible, index);
                const maths::Vec4& position = *get_position(instance);
                const double dx = static_cast<double>(position.x) - core::at(camera, 0);
                const double dy = static_cast<double>(position.y) - core::at(camera, 1);
                const double dz = static_cast<double>(position.z) - core::at(camera, 2);
                renderer().set_near_camera(!((dz * dz) + (dy * dy) + (dx * dx) > near_squared)); // near the camera
                if (((flags & kRenderOpaque) != 0U) ||
                    (((flags & kRenderTransparent) != 0U) && ((flags & kRenderFlagSkinB) != 0U))) {
                    render_in_view(instance, flags); // (not original: its frame's cut - round CASSETTE3)
                }
            }
            renderer().set_near_camera(true);
            change_phase(kStateLighting, 0);
            gpu().set_render_state(GpuRenderState::kColourVertex, 0);
            gpu().enable_light(0, false);
            gpu().enable_light(1, false);
            gpu().enable_light(kOneLightBackIndex, false); // (not original: round O's one light - send_lights)
    gpu().set_render_state(GpuRenderState::kLinearLights, 0U);
        }
    }
    gpu().set_transform(GpuTransform::kWorld, get_view_world());
    set_world_transform(nullptr);
}

// 0x004D0F40
int compare_instances(const void* a, const void* b)
{
    const Singleton* first = *static_cast<Singleton* const*>(a);
    const Singleton* second = *static_cast<Singleton* const*>(b);
    if (skinned_by_shader(first)) {
        if (!skinned_by_shader(second)) {
            return -1;
        }
        if (first->bones() != second->bones()) {
            return second->bones() < first->bones() ? 1 : -1;
        }
        const int x = first->scene()->transparent_count();
        const int y = second->scene()->transparent_count();
        if (x == y) {
            return 0;
        }
        return x > y ? 1 : -1;
    }
    if (skinned_by_shader(second)) {
        return 1;
    }
    const int x = first->scene()->transparent_count();
    const int y = second->scene()->transparent_count();
    if (x != y) {
        return x > y ? 1 : -1;
    }
    if (x <= 0) {
        return 0;
    }
    const MaterialRef* m1 = core::at(first->scene()->mesh_run(), first->scene()->first_transparent())->material();
    const MaterialRef* m2 = core::at(second->scene()->mesh_run(), second->scene()->first_transparent())->material();
    if (!m1 || !m2) {
        return 0;
    }
    const float k1 = m1->sort_key();
    const float k2 = m2->sort_key();
    if (k1 > k2) {
        return 1;
    }
    return k1 < k2 ? -1 : 0;
}

// 0x004D1A60
UvOscillator::UvOscillator()
{
    core::at(velocity_, 0) = core::at(velocity_, 1) = 0;
    core::at(frequency_, 0) = core::at(frequency_, 1) = 0;
    core::at(amplitude_, 0) = core::at(amplitude_, 1) = 0;
    core::at(phase_, 0) = core::at(phase_, 1) = 0;
    core::at(matrix_, 0) = 1.0F;
    core::at(matrix_, 1) = 0;
    core::at(offset_, 0) = core::at(offset_, 1) = 0;
}

// 0x004D1A80
void relaunch(TextureAnim& anim)
{
    anim.start_time_ = frame_clock::get_time();
}

} // namespace render
