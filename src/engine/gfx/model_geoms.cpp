// The engine's model: made and destroyed, its geoms added (from a model file, the asset manager or as they are) and
// removed, drawn, tested against bone volumes, their textures replaced and their colours set from a script. See
// model.h (the simpler members: model.cpp).

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <array>
#include <iterator>
#include <utility>

#include "engine/assets/resource_entry.h"
#include "engine/assets/resource_registry.h"
#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "base/core/str.h"
#include "engine/gfx/bone_volumes.h"
#include "engine/gfx/debug_lines.h"
#include "engine/gfx/engine.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/engine_glue.h"
#include "engine/gfx/model.h"
#include "engine/gfx/model_internal.h"
#include "engine/gfx/particle_system.h"
#include "engine/gfx/hsv_colour.h"
#include "engine/gfx/engine_texture.h"
#include "engine/gfx/rig.h"
#include "engine/gfx/texture_dict.h"
#include "base/maths/vec4.h"
#include "engine/objects/pager_message.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/gfx/engine_mesh.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/render_device.h"
#include "base/core/checked_index.h"
#include "base/maths/maths.h"

namespace render {

constexpr double kByteMaxDouble = 255.0;
constexpr float kHalfFloat = 0.5F;
constexpr int kByte1Shift = 8;
constexpr int kByte2Shift = 16;
constexpr uint32_t kOpaqueAlphaBits = 0xFF000000U;
constexpr int kDisplayModeFlat = 6; // the display mode the geometry falls back to
constexpr std::size_t kRestBytes = 0x42;
constexpr std::size_t kTexNameBytes = 0xF0;
constexpr int kSkinFlagBit = 5;
constexpr float kDebugCubeHalfSize = 10.0F;
constexpr uint32_t kDebugCubeColour = 0xFF0000C8;
constexpr float kNearestStart = 0.01F;
constexpr std::size_t kPathBytes = 0x200;
constexpr uint32_t kNeutralColour = 0x80808080;

using namespace model_geoms;

namespace {

// Checksums: "none" (a new model's file name), the names a geom gets when it's the first, the debug switch read
// when no texture was replaced, the script parameters.
constexpr uint32_t kNone = 0x6607DD3E;
constexpr uint32_t kFirstAssetGeom = 0x7DE76579;
constexpr uint32_t kFirstAddedGeom = 0x9FACC1A5;
constexpr uint32_t kTextureReplaceDebug = 0x2A648514;
constexpr uint32_t kName = 0xB6F08F39;
constexpr uint32_t kMaterials = 0x64E8E94A;
constexpr uint32_t kMaterial = 0x83418A6A;
constexpr uint32_t kPass = 0x318F2BDB;
constexpr uint32_t kSkinColor = 0xA435752C; // the profile's skin colour structure
constexpr uint32_t kFaceImage = 0xB00B0DC0; // the face texture's name in the dictionary

// A geom list node (std::list<SModelGeom*>, the game's): one inserted before `where` (0x004964A0), a range erased
// (0x004ECC30; the result iterator out).
void insert_geom(RenderModel* model, ModelGeomNode* where, ModelGeom** entry)
{
    model->geom_ring().insert(where, *entry);
}
void erase_geoms(RenderModel* model, ModelGeomNode* first, ModelGeomNode* last) { model->geom_ring().erase(first, last); }

// A node's memory: from the default heap, or the current one (0x00658555: whether to assert when out of it).
ModelGeom* new_entry(bool default_heap)
{
    if (default_heap) {
        return static_cast<ModelGeom*>(memory::alloc(sizeof(ModelGeom)));
    }
    return static_cast<ModelGeom*>(memory::Hub::get_pull()->carve(sizeof(ModelGeom), kAllocAssertFlag, nullptr));
}

// A geom's own mesh deleted with its textures.
void delete_own_scene(gsl::owner<SubMesh*> mesh)
{
    TextureSet* textures = mesh->textures();
    discard_mesh(mesh);
    unload_textures(textures);
}

// The engine (not rewritten yet): a model file's textures (0x0049F180) and scene (0x0048C3D0) loaded; bone volumes
// let go (0x0048B400); a line tested against bone volumes (0x0048B580) and a bone's volume (0x0048BC40); a skeleton
// drawn (0x004A31E0).
TextureSet* load_textures(const char* file_name, int tex_dict_offset, bool force_tex_dict)
{
    return load_model_textures(file_name, tex_dict_offset, static_cast<uint32_t>(force_tex_dict));
}
gsl::owner<SubMesh*> load_scene(const char* file_name, TextureSet* textures, int tex_dict_offset, bool shadow_volume)
{
    return engine::load_model_file(file_name, textures, tex_dict_offset, shadow_volume);
}

// The texture dictionary (0x00700F1C): a texture by checksum (0x0049F540), one taken out (0x0049F500), a texture
// made from an image (0x0049FA20) or loaded (0x0049F9B0); a texture's own replaced in a dictionary by name (0x0049FB20)
// or by a texture (0x0049F800).

void* find_texture(uint32_t checksum) { return engine_parts().game_texture_dict()->fetch_skin(checksum); }
void detach_texture(void* texture)
{
    engine_parts().game_texture_dict()->unload_texture(static_cast<BitmapTexture*>(texture));
}

// The texture's checksum (+4, the folded getter 0x005480C0).
uint32_t texture_hash(void* texture) { return static_cast<BitmapTexture*>(texture)->checksum(); }

// A colour channel (0-1) as a byte: x * 255 + 0.5, truncated (the original's x87 and _ftol).
uint32_t color_byte(float value)
{
    return static_cast<uint8_t>(maths::round_non_negative<int64_t>(static_cast<double>(value) * kByteMaxDouble));
}
// NOT ORIGINAL - (round T3CAS3) the colour byte that leaves a texture as it is, in the Create-a-Skater set in use: a
// ported career's set may say its game's (`cas_colour_unchanged`: THPS3's 255 - RenderWare's material colour, THPS3.exe
// 0x004FAF80 the HSV colour x 255 modulating the texture), THUG2's is 0x80 (PcGeom::change_tint's neutral). A colour is
// scaled so that its game's "as it is" is THUG2's: v x 0x80 / that (HSV's channels are all v's multiples).
constexpr uint32_t kThug2Unchanged = 0x80;
float v_in_thug2_scale(float v)
{
    const int unchanged = script::fetch_int_value(checksums::hash_from_text("cas_colour_unchanged"));
    if (unchanged <= 0 || std::cmp_equal(unchanged, kThug2Unchanged)) {
        return v;
    }
    return static_cast<float>(static_cast<double>(v) * kThug2Unchanged / unchanged);
}

uint32_t rgba_from_hsv(float hue, float saturation, float v)
{
    std::array<float, 3> rgb{};
    hsv_to_rgb({{hue, saturation, v_in_thug2_scale(v)}}, &rgb);
    return color_byte(core::at(rgb, 0)) | (color_byte(core::at(rgb, 1)) << kByte1Shift) | (color_byte(core::at(rgb, 2)) << kByte2Shift) |
           kOpaqueAlphaBits;
}

// Strings copied and appended (no length limit, as the original's).
void copy_string(char* into, const char* from) { std::memcpy(into, from, std::strlen(from) + 1); }
void append_string(char* into, const char* from) { copy_string(std::next(into, static_cast<std::ptrdiff_t>(std::strlen(into))), from); }

// A texture name made lower case with ".png" on the end (unless it has it).
void get_png_name(char* into, const char* name)
{
    copy_string(into, name);
    text::to_lower_text(into);
    if (!std::strstr(into, ".png")) {
        append_string(into, ".png");
    }
}

} // namespace

// 0x00494C40
RenderModel::RenderModel()
{
    // The list's head: a node linked to itself (none when out of memory).
    auto* head = static_cast<ModelGeomNode*>(memory::alloc(sizeof(ModelGeomNode)));
    if (head) {
        head->next = head->prev = head;
    }
    geom_ring_.set_head(head);
    bone_total_ = 0;
    skin_palette_ = nullptr;
    if (display_mode_ != kDisplayModeFlat && allows_display_mode(kDisplayModeFlat)) {
        display_mode_ = kDisplayModeFlat;
    }
    geom_total_ = 0;
    source_path_ = kNone;
    flag_bits_ = static_cast<uint8_t>((flag_bits_ & ~kModelHidden) | kModelEnabledBit);
    size_factor_ = {.x = 1.0F, .y = 1.0F, .z = 1.0F, .w = 1.0F};
    flag_bits_ &= ~(kModelSphereValid | kModelScaled | kModelShadow | kModelShadowVolume);
    lights_ptr_ = nullptr;
}

// 0x00494D00
RenderModel::~RenderModel()
{
    if (lights_ptr_) {
        memory::destroy_then_clear(lights_ptr_);
    }
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        if (const gfx::BoneVolumes* volumes = table_row(node)->bone_volumes_) {
            gfx::release_bone_volumes(volumes->num()); // (the table keeps them by their bone count)
        }
    }
    drop_geoms();
    erase_geoms(this, get_first(this), geom_ring_.head());
    memory::Hub::dealloc(geom_ring_.head());
}

// 0x00494BA0
void RenderModel::drop_geoms()
{
    const ModelGeomNode* head = geom_ring_.head();
    for (const ModelGeomNode* node = get_first(this); node != head; node = node->next) {
        ModelGeom* entry = table_row(node);
        delete_geom_object(memory::owned_element(entry->geom));
        if (entry->scene) {
            delete_own_scene(memory::owned_element(entry->scene));
        }
        memory::Hub::dealloc(entry);
    }
    erase_geoms(this, get_first(this), geom_ring_.head());
    geom_total_ = 0;
    ++geom_changes_; // (not original)
    num_file_geoms_ = 0;
    num_asset_geoms_ = 0;
}

// 0x00494730
void RenderModel::detach_geom(uint32_t name)
{
    ModelGeomNode* node = get_first(this);
    while (node != geom_ring_.head() && table_row(node)->name != name) {
        node = node->next;
    }
    if (node == geom_ring_.head()) {
        return;
    }
    debug::printf("Uninitializing geometry named %s\n", script::find_checksum_name_or_unknown(name));
    ModelGeom* entry = table_row(node);
    delete_geom_object(memory::owned_element(entry->geom));
    if (entry->scene) {
        delete_own_scene(memory::owned_element(entry->scene));
    }
    if (entry->scene) {
        --num_file_geoms_;
    } else {
        --num_asset_geoms_;
    }
    --geom_total_;
    ++geom_changes_; // (not original)
    memory::Hub::dealloc(entry);
    if (node != geom_ring_.head()) {
        node->prev->next = node->next;
        node->next->prev = node->prev;
        memory::Hub::dealloc(node);
        --geom_ring_.size();
    }
}

// 0x004934A0
bool RenderModel::add_asset_geom(GeomNames geom_names, bool multicolor, bool default_heap)
{
    const auto asset_name = geom_names.asset_name_;
    const auto name = geom_names.name;
    flag_bits_ &= ~kModelSphereValid;
    auto* scene = static_cast<SubMesh*>(assets::asset_manager()->get_asset_data(asset_name, 0));
    ModelGeom* entry = new_entry(default_heap);
    if (!default_heap && !entry) {
        return false;
    }
    entry->asset_name_ = asset_name;
    ++num_asset_geoms_;
    entry->scene = nullptr;
    gsl::owner<Geom*> geom = device().create_geom(); // (the model's list frees it)
    entry->geom = geom;
    if (!default_heap && !entry->geom) {
        return false; // (the node isn't freed)
    }
    load_geom(entry->geom, scene, this, multicolor);
    entry->textures = scene->textures();
    set_geom_shadow(entry->geom, (flag_bits_ >> 4) & 1);
    entry->name = name;
    visible_geoms_ |= geom_bit(geom_total_);
    if (lights_ptr_) {
        set_geom_lights(entry->geom, lights_ptr_.get());
    }
    ++geom_total_;
    ++geom_changes_; // (not original)
    if (display_mode_ != 0 && allows_display_mode(0)) {
        display_mode_ = 0;
    }
    entry->bone_volumes_ = nullptr;
    insert_geom(this, geom_ring_.head(), &entry);
    if (geom_total_ == 1) {
        source_path_ = kFirstAssetGeom;
    }
    return true;
}

// 0x004935E0
bool RenderModel::add_file_geom(const char* file_name, uint32_t name, bool via_resource_store, int tex_dict_offset,
                                bool force_tex_dict, bool multicolor, bool default_heap, bool by_name)
{
    flag_bits_ &= ~kModelSphereValid;
    assets::ResourceRegistry* assets = assets::asset_manager();
    ModelGeom* entry = new_entry(default_heap);
    if (!default_heap && !entry) {
        return false;
    }
    SubMesh* scene = nullptr;
    if (via_resource_store) {
        // The textures first ("<file without its .skin / .mdl>.tex"), then the file itself: the texture
        // dictionary's parameters (only these fields set - the rest as the stack left it in the original).
        struct TexDictParams {
            uint8_t flag0;
            std::array<uint8_t, 3> pad01;
            int tex_dict_offset_;
            uint8_t has_skinning_;
            uint8_t force_tex_dict_;
            std::array<uint8_t, kRestBytes> rest;
        } tex_params{};
        std::memset(&tex_params, 0, sizeof(tex_params));
        std::array<char, kTexNameBytes> tex_name{};
        tex_params.flag0 = 0;
        tex_params.tex_dict_offset_ = tex_dict_offset;
        tex_params.force_tex_dict_ = static_cast<uint8_t>(force_tex_dict);
        tex_params.has_skinning_ = static_cast<uint8_t>(engine::split_skin_name(file_name, tex_name));
        append_string(tex_name.data(), ".tex");
        if (by_name) {
            assets->get_asset_data_by_name(tex_name.data(), 1);
        } else {
            assets->fetch_or_load_resource(tex_name.data(), assets::ResourceKind::kNone, 0, 0, false, false, assets->get_permanent_by_default(),
                                           &tex_params, nullptr);
        }
        assets::SkinParams skin_params{};
        get_clear(skin_params);
        skin_params.flag0 = (flag_bits_ >> kSkinFlagBit) & 1;
        skin_params.value = tex_dict_offset;
        if (by_name) {
            scene = static_cast<SubMesh*>(assets->get_asset_data_by_name(file_name, 1));
        } else {
            scene = static_cast<SubMesh*>(
                assets->fetch_or_load_resource(file_name, assets::ResourceKind::kNone, 0, checksums::hash_from_text(tex_name.data()), false, false,
                                               assets->get_permanent_by_default(), &skin_params, nullptr));
        }
        if (!scene) {
            // NOT ORIGINAL (round BATCH11) - the file or its textures not loaded (the asset manager logged why): the
            // model has no geom of it. The original read through the null scene (a crash in PreloadModels).
            if (entry) {
                memory::Hub::dealloc(entry);
            }
            return false;
        }
        entry->asset_name_ = checksums::hash_from_text(file_name);
        ++num_asset_geoms_;
        entry->scene = nullptr;
    } else {
        memory::push_mem_profile(file_name);
        TextureSet* textures = load_textures(file_name, tex_dict_offset, force_tex_dict);
        gsl::owner<SubMesh*> own_scene =
            load_scene(file_name, textures, tex_dict_offset, ((flag_bits_ >> kSkinFlagBit) & 1) != 0);
        scene = own_scene; // (the geom's own: delete_own_scene frees it)
        memory::pop_mem_profile();
        entry->scene = scene;
        ++num_file_geoms_;
        entry->asset_name_ = 0;
    }
    gsl::owner<Geom*> geom = device().create_geom(); // (the model's list frees it)
    entry->geom = geom;
    if (!default_heap && !entry->geom) {
        return false; // (the node isn't freed)
    }
    load_geom(entry->geom, scene, this, multicolor);
    entry->textures = scene->textures();
    set_geom_shadow(entry->geom, (flag_bits_ >> 4) & 1);
    entry->name = name;
    visible_geoms_ |= geom_bit(geom_total_);
    if (lights_ptr_) {
        set_geom_lights(entry->geom, lights_ptr_.get());
    }
    ++geom_total_;
    ++geom_changes_; // (not original)
    if (display_mode_ != 0 && allows_display_mode(0)) {
        display_mode_ = 0;
    }
    entry->bone_volumes_ = nullptr;
    insert_geom(this, geom_ring_.head(), &entry);
    if (geom_total_ == 1) {
        source_path_ = checksums::hash_from_text(file_name);
    }
    return true;
}

// 0x004938E0
bool RenderModel::add_geom(Geom* geom, uint32_t name, bool default_heap)
{
    flag_bits_ &= ~kModelSphereValid;
    ModelGeom* entry = new_entry(default_heap);
    if (!default_heap && !entry) {
        return false;
    }
    entry->geom = geom;
    set_geom_shadow(geom, (flag_bits_ >> 4) & 1);
    entry->name = name;
    visible_geoms_ |= geom_bit(geom_total_);
    entry->textures = nullptr;
    if (lights_ptr_) {
        set_geom_lights(entry->geom, lights_ptr_.get());
    }
    entry->bone_volumes_ = nullptr;
    entry->scene = nullptr;
    entry->asset_name_ = 0;
    insert_geom(this, geom_ring_.head(), &entry);
    ++geom_total_;
    ++geom_changes_; // (not original)
    if (display_mode_ != 0 && allows_display_mode(0)) {
        display_mode_ = 0;
    }
    if (geom_total_ == 1) {
        source_path_ = kFirstAddedGeom;
    }
    return true;
}

// 0x00493090
bool RenderModel::render(maths::Mat4* matrix, bool no_bones, gfx::Rig* skeleton)
{
    const bool normal = display_mode_ == 0;
    int index = 0;
    for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next, ++index) {
        const bool active =
            normal && ((flag_bits_ & kModelEnabledBit) != 0) && ((visible_geoms_ & geom_bit(index)) != 0U);
        set_geom_active(get_geom(node), static_cast<uint8_t>(active));
    }
    if ((flag_bits_ & kModelScaled) != 0) {
        for (int row = 0; row < 3; ++row) {
            const float factor = size_factor_[row];
            for (int i = 0; i < 4; ++i) {
                (*matrix)[row][i] *= factor;
            }
        }
    }
    switch (display_mode_) {
    case 0:
        (*matrix)[0][3] = 0.0F;
        (*matrix)[1][3] = 0.0F;
        (*matrix)[2][3] = 0.0F;
        (*matrix)[3][3] = 1.0F;
        if (!skeleton || no_bones) {
            for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
                set_geom_bone_matrices(get_geom(node), matrix, nullptr, 0, 0, 0);
            }
        } else {
            const maths::Mat4* bones = skeleton_bones(skeleton);
            const int count = skeleton_bone_count(skeleton);
            const int flag = get_bone_flag(count);
            int geom = 0;
            for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next, ++geom) {
                set_geom_bone_matrices(get_geom(node), matrix, bones, count, flag, geom);
            }
        }
        break;
    case 1:
        if (skeleton) {
            // (the original passes the floats 0.5, 0.5 and 1 as its colours and frame count: their bits)
            skeleton->blit(matrix, std::bit_cast<uint32_t>(kHalfFloat), std::bit_cast<uint32_t>(kHalfFloat),
                           std::bit_cast<int>(1.0F));
        }
        break;
    case 2:
    case 3:
    case 4:
    case kDisplayModeFlat:
        break;
    default: {
        // A box about the position (compiled out).
        maths::Mat4 orientation = *matrix;
        const maths::Vec4 position = (*matrix)[3];
        orientation[3] = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        std::array<maths::Vec4, 2> box = {
            {{.x = kDebugCubeHalfSize, .y = kDebugCubeHalfSize, .z = kDebugCubeHalfSize, .w = 1.0F},
             {.x = -kDebugCubeHalfSize, .y = -kDebugCubeHalfSize, .z = -kDebugCubeHalfSize, .w = 1.0F}}};
        gfx::draw_debug_cube(&orientation, &position, box.data(), 0, 1, 0, kDebugCubeColour);
        break;
    }
    }
    return true;
}

// 0x004939E0
int RenderModel::test_bone_volumes(const maths::Seg* line, gfx::Rig* skeleton, const maths::Mat4* world,
                                   const BoneLineTest& test)
{
    int hit = 0;
    float hit_extra = 0.0F;
    float nearest = kNearestStart;
    float extra = test.scale; // (the original's argument slot: each test's extra result lands there, kept between geoms)
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        gfx::BoneVolumes* volumes = table_row(node)->bone_volumes_;
        if (!volumes) {
            continue;
        }
        gfx::BoneVolumes::BoneHit bone_hit{.distance = nearest, .t = extra};
        const int result = static_cast<int>(volumes->segment_hits_bone(line, skeleton, world, checksums::Name{test.bone},
                                                                       {.scale = test.scale, .extra_radius_ = test.extra_radius_},
                                                                       &bone_hit));
        const float distance = bone_hit.distance;
        extra = bone_hit.t;
        if ((hit == 0) || distance < nearest) {
            nearest = distance;
            hit_extra = extra;
            hit = result;
        }
    }
    if (test.hit_t_) {
        *test.hit_t_ = hit_extra;
    }
    return hit;
}

// 0x00493AB0
float RenderModel::get_bone_volume(gfx::Rig* skeleton, const maths::Mat4* world, uint32_t bone)
{
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        gfx::BoneVolumes* volumes = table_row(node)->bone_volumes_;
        if (!volumes) {
            continue;
        }
        float value = 0.0F;
        if (volumes->get_bone_volume(skeleton, world, bone, &value)) {
            return value;
        }
    }
    return 0.0F;
}

// 0x00493D10
bool RenderModel::swap_texture(uint32_t name, const char* source, const char* dest)
{
    const bool all = name == kAllGeoms;
    bool replaced = false;
    begin_texture_swap();
    std::array<char, kPathBytes> from{};
    get_png_name(from.data(), source);
    std::array<char, kPathBytes> to{};
    copy_string(to.data(), dest);
    text::to_lower_text(to.data());
    if (char* extension = std::strstr(to.data(), ".png")) {
        *extension = 0;
    }
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        const ModelGeom* entry = table_row(node);
        if ((name == entry->name || all || entry->name == 0) && entry->textures &&
            (entry->textures)->replace_texture_from_file({.name = from.data(), .file = to.data()})) {
            replaced = true;
        }
    }
    if (!replaced) {
        script::fetch_int_value(kTextureReplaceDebug);
    }
    end_texture_swap();
    return replaced;
}

// NOT ORIGINAL - (round T3CAS3) swap_texture in the geoms `take` accepts by name.
bool RenderModel::swap_texture_where(const std::function<bool(uint32_t)>& take, const char* source, const char* dest)
{
    bool replaced = false;
    begin_texture_swap();
    std::array<char, kPathBytes> from{};
    get_png_name(from.data(), source);
    std::array<char, kPathBytes> to{};
    copy_string(to.data(), dest);
    text::to_lower_text(to.data());
    if (char* extension = std::strstr(to.data(), ".png")) {
        *extension = 0;
    }
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        const ModelGeom* entry = table_row(node);
        if (take(entry->name) && entry->textures &&
            (entry->textures)->replace_texture_from_file({.name = from.data(), .file = to.data()})) {
            replaced = true;
        }
    }
    end_texture_swap();
    return replaced;
}

// 0x00493E80
bool RenderModel::replace_texture_with(uint32_t name, const char* source, uint32_t dest)
{
    const bool all = name == kAllGeoms;
    bool replaced = false;
    begin_texture_swap();
    std::array<char, kPathBytes> from{};
    get_png_name(from.data(), source);
    void* texture = find_texture(dest);
    for (const ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        const ModelGeom* entry = table_row(node);
        if ((name == entry->name || all) && entry->textures &&
            (entry->textures)->swap_texture(from.data(), static_cast<BitmapTexture*>(texture))) {
            replaced = true;
        }
    }
    if (!replaced) {
        script::fetch_int_value(kTextureReplaceDebug);
    }
    end_texture_swap();
    return replaced;
}

// 0x00494010
bool RenderModel::set_geom_color_hsv(checksums::Name geom, float hue, float saturation, float v)
{
    const uint32_t name = geom.value();
    const bool all = name == kAllGeoms;
    bool any = false;
    for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        if ((name == table_row(node)->name || all) && !is_geom_multicolor(get_geom(node))) {
            set_geom_color(get_geom(node), rgba_from_hsv(hue, saturation, v));
            any = true;
        }
    }
    return any;
}

// 0x00494200
bool RenderModel::set_color_from_script(script::Struct* params, float hue, float saturation, float v)
{
    bool any = false;
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 1);
    const uint32_t rgba = rgba_from_hsv(hue, saturation, v);
    const bool all = name == kAllGeoms;
    uint32_t material = 0; // (uninitialised in the original; kept from one geom and pass to the next)
    for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        Geom* geom = get_geom(node);
        int pass = 0;
        if (!is_geom_multicolor(geom)) {
            if (name == table_row(node)->name || all) {
                set_geom_color(geom, rgba);
                any = true;
            }
            continue;
        }
        // A multicolour geom: its material passes.
        script::Array* materials = nullptr;
        if (params->fetch_list(kMaterials, &materials, 0)) {
            for (uint32_t i = 0; i < materials->extent(); ++i) {
                auto* entry = materials->struct_at(i);
                entry->read_hash_value(0U, &material, 1);
                entry->fetch_int_value(0U, &pass, 1);
                any |= set_geom_material_color(geom, material, pass, rgba);
            }
        } else if (params->read_hash_value(kMaterial, &material, 0)) {
            script::Array* passes = nullptr;
            if (params->fetch_list(kPass, &passes, 0)) {
                for (uint32_t i = 0; i < passes->extent(); ++i) {
                    any |= set_geom_material_color(geom, material, static_cast<int>(passes->fetch_part(i)), rgba);
                }
            } else if (params->fetch_int_value(kPass, &pass, 1)) {
                any |= set_geom_material_color(geom, material, pass, rgba);
            }
        }
    }
    return any;
}

// 0x00494450
bool RenderModel::clear_color_from_script(script::Struct* params)
{
    constexpr uint32_t kGray = 0x80808080;
    bool any = false;
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 1);
    const bool all = name == kAllGeoms;
    uint32_t material = 0; // (as set_color_from_script)
    for (ModelGeomNode* node = get_first(this); node != geom_ring_.head(); node = node->next) {
        Geom* geom = get_geom(node);
        int pass = 0;
        if (!is_geom_multicolor(geom)) {
            if (name == table_row(node)->name || all) {
                model_geoms::clear_geom_color(geom);
                any = true;
            }
            continue;
        }
        script::Array* materials = nullptr;
        if (params->fetch_list(kMaterials, &materials, 0)) {
            for (uint32_t i = 0; i < materials->extent(); ++i) {
                auto* entry = materials->struct_at(i);
                entry->read_hash_value(0U, &material, 1);
                entry->fetch_int_value(0U, &pass, 1);
                any |= set_geom_material_color(geom, material, pass, kGray);
            }
        } else if (params->read_hash_value(kMaterial, &material, 0)) {
            script::Array* passes = nullptr;
            if (params->fetch_list(kPass, &passes, 0)) {
                for (uint32_t i = 0; i < passes->extent(); ++i) {
                    any |= set_geom_material_color(geom, material, static_cast<int>(passes->fetch_part(i)), kGray);
                }
            } else if (params->fetch_int_value(kPass, &pass, 1)) {
                any |= set_geom_material_color(geom, material, pass, kGray);
            }
        }
    }
    return any;
}

// 0x00494A00
bool RenderModel::replace_face_texture(void* face, const char* source, uint32_t name)
{
    // The face texture: its image's size (0x00487540) and data (0x00487530), its overlay's file name (0x004875B0),
    // its colour parameters (0x00487550, into a buffer).
    auto* face_texture = static_cast<gfx::FaceSkin*>(face);
    memory::Hub* manager = memory::Hub::get_pull();
    manager->enter_heap_scope(manager->top_down_heap());
    const int size = gfx::FaceSkin::fetch_skin_resolution();
    const void* data = face_texture->get_image();
    void* image = engine_parts().game_texture_dict()->read_texture_buffer(static_cast<const uint8_t*>(data), size,
                                                                          kFaceImage, 1, 1, false, 1);
    void* overlay = engine_parts().game_texture_dict()->ingest_skin(face_texture->get_overlay_name(), 1, 1, true);
    memory::Hub::get_pull()->leave_heap_scope();
    // The profile's skin colour (0x004869D0 reads it, 0x004869A0 makes it current) and the overlay (0x004869C0)
    // applied to the image (0x00486F70) with the face's colour parameters.
    gfx::FaceAnchors color{};
    gfx::read_face_points(&color, script::read_sub_struct(kSkinColor));
    gfx::change_face_anchors(&color);
    gfx::set_face_overlay(static_cast<BitmapTexture*>(overlay));
    gfx::FaceAnchors parameters{}; // (the face's points read twice, as the original)
    const uint8_t generate_palette = face_texture->get_points(&parameters)->has_hsv_ ? 1 : 0;
    // NOT ORIGINAL: a face image that didn't load (damaged - or not made, the heap full) replaces nothing (the
    // original massaged and drew it through null)
    const bool massaged = image && gfx::massage_face_texture(static_cast<BitmapTexture*>(image),
                                                              face_texture->get_points(&parameters), generate_palette,
                                                              false, kNeutralColour);
    const bool replaced = massaged && replace_texture_with(name, source, texture_hash(image));
    detach_texture(image);
    detach_texture(overlay);
    return replaced;
}

} // namespace render
