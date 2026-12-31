// NOT ORIGINAL - per-pixel lighting and material kinds on the Vulkan Gpu (vulkan_surface.h).
#include "gpu_vulkan/vulkan_surface.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/material_kinds.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_material_table.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr std::size_t kViewSlot = 1;
constexpr std::size_t kRows = 4;
constexpr uint32_t kFvfNormalBit = 0x010U;
constexpr float kMillimetresPerUnit = 25.4F; // (round M: the game's world unit is an inch)

// A character model's shading for its kind (round M: the material decides - no strengths): skin's diffusion, cloth's and
// denim's sheen, hair's fibres. A garment whose atlas holds skin texels is shaded as its cloth throughout.
uint8_t character_bits(rt::MaterialKind kind)
{
    switch (kind) {
    case rt::MaterialKind::kSkin:
        return kMaterialSkin;
    case rt::MaterialKind::kCloth:
    case rt::MaterialKind::kDenim:
        return kMaterialCloth;
    case rt::MaterialKind::kHair:
        return kMaterialHair;
    default:
        return 0;
    }
}

// The relit world's sun as the draws use it (looked up once a frame: rt_cel's getter takes a lock).
struct FrameSun {
    uint64_t serial = 0;
    bool known = false;
    rt::CelWorld world{};
};

struct SurfaceState {
    std::mutex mutex;
    RtPbrSettings settings; // (set_rt_pbr_settings: at start-up and on a live change - the Options screen, game thread)
    RtPbrSettings draw_settings; // (the draw thread's: set with settings, read without the lock)
    FrameSun sun;
    std::unordered_map<const Texture*, surface::TextureKind> kinds;
    std::atomic<uint64_t> attached{0};
};

SurfaceState& surface_state()
{
    static SurfaceState state;
    return state;
}

class Registry final : public surface::MaterialKinds {
public:
    void attach(GpuTexture* colour, const surface::TextureKind& kind) override
    {
        if (colour == nullptr) {
            return;
        }
        SurfaceState& state = surface_state();
        {
            const std::scoped_lock lock(state.mutex);
            state.kinds.insert_or_assign(object(colour), kind);
        }
        state.attached.fetch_add(1, std::memory_order_relaxed);
    }
};

Registry& registry()
{
    static Registry kinds;
    return kinds;
}

// A direction (row vector) through the view's 3 x 3: world into camera space.
Float4 to_camera(const std::array<float, kMatrixFloats>& view, const std::array<float, 3>& direction, float w)
{
    Float4 out{};
    for (std::size_t column = 0; column < 3; ++column) {
        float sum = 0.0F;
        for (std::size_t row = 0; row < 3; ++row) {
            sum += core::at(direction, row) * core::at(view, (row * kRows) + column);
        }
        core::at(out, column) = sum;
    }
    const float length = std::sqrt((core::at(out, 0) * core::at(out, 0)) + (core::at(out, 1) * core::at(out, 1)) + (core::at(out, 2) * core::at(out, 2)));
    if (length > 0.0F) {
        out = {core::at(out, 0) / length, core::at(out, 1) / length, core::at(out, 2) / length, w};
    } else {
        out = {};
    }
    return out;
}

} // namespace

void set_rt_pbr_settings(const RtPbrSettings& settings)
{
    SurfaceState& state = surface_state();
    {
        const std::scoped_lock lock(state.mutex);
        state.settings = settings;
        state.draw_settings = settings;
        state.sun = {};
    }
    surface::set_material_kinds(settings.on ? &registry() : nullptr);
    if (settings.on) {
        get_log("rt_pbr: per-pixel lighting on - the light model and the material table%s", settings.objects ? ", objects too" : "");
    }
}

RtPbrSettings rt_pbr_settings()
{
    SurfaceState& state = surface_state();
    const std::scoped_lock lock(state.mutex);
    return state.settings;
}

SurfaceDraw surface_draw(const GpuStateBlock& block, const ShaderKey& key)
{
    SurfaceDraw draw;
    SurfaceState& state = surface_state();
    if (!state.draw_settings.on) {
        return draw;
    }
    const FragmentKey& fragment = key.fragment;
    const bool program = fragment.program == PixelProgram::kMaterial || fragment.program == PixelProgram::kTextureVertexX4 ||
                         fragment.program == PixelProgram::kTextureConstantAlpha;
    if (!program || fragment.unlit != 0 || fvf_pre_transformed(key.vertex.fvf) || key.vertex.points ||
        (key.vertex.coord_mask & 1U) == 0U) {
        return draw;
    }
    const bool lit = key.vertex.lighting && key.vertex.light_count > 0 && (key.vertex.fvf & kFvfNormalBit) != 0U;
    GpuTexture* const first = block.textures.front();
    const std::scoped_lock lock(state.mutex);
    if (first != nullptr) {
        const auto found = state.kinds.find(object(first));
        if (found != state.kinds.end()) {
            const surface::TextureKind& known = found->second;
            draw.kind = known.kind;
            draw.strands_u = known.strands_u;
            draw.roughness = surface::roughness_of(known);
            draw.albedo_scale = rt::material_albedo_scale(draw.kind, known.mean_albedo); // (round MATALB)
            draw.flags = static_cast<uint8_t>(kSurfaceLighting | (lit && state.settings.objects ? kSurfaceLit : 0));
            if (known.model) {
                draw.material = (draw.flags & kSurfaceLit) != 0U ? character_bits(known.kind) : uint8_t{0};
                return draw;
            }
            // (round M: a world or object surface - the reflections pass may trace its environment; not a blended draw: the
            // pass sees only what the depth holds - opaque and cut-out surfaces - so a blended one keeps its own estimate)
            draw.traced = block.render_state(GpuRenderState::kAlphaBlendEnable) == 0;
            return draw;
        }
    }
    if (lit && state.settings.objects) {
        draw.flags = kSurfaceLighting | kSurfaceLit;
    }
    return draw;
}

void fill_surface_uniforms(const GpuStateBlock& block, const VertexUniforms& vertex, const SurfaceDraw& draw, uint64_t frame,
                           SurfaceUniforms* uniforms)
{
    SurfaceState& state = surface_state();
    *uniforms = {};
    for (std::size_t index = 0; index < kMaxLights; ++index) {
        const Float4& from = core::at(vertex.light_direction, index);
        const float length = std::sqrt((core::at(from, 0) * core::at(from, 0)) + (core::at(from, 1) * core::at(from, 1)) + (core::at(from, 2) * core::at(from, 2)));
        if (length > 0.0F) {
            core::at(uniforms->light_toward, index) = {-core::at(from, 0) / length, -core::at(from, 1) / length, -core::at(from, 2) / length, 0.0F};
            core::at(uniforms->light_colour, index) = core::at(vertex.light_diffuse, index);
        }
    }
    const std::array<float, kMatrixFloats>& view = core::at(block.transforms, kViewSlot);
    // (round M) the relit world's sun - the light store's - once a frame; none without the store (the bake keeps its
    // light whole: nothing separates a sun from it)
    FrameSun& sun = state.sun;
    if (!sun.known || sun.serial != frame) {
        sun = {.serial = frame, .known = true, .world = rt::cel_world()};
    }
    const rt::CelWorld& world = sun.world;
    uniforms->sun = world.relit ? to_camera(view, world.toward, 1.0F) : Float4{};
    // (round L: the relit world's sun is physical - x the frame's pre-exposure here, where it is drawn)
    const float exposure = rt::frame_pre_exposure();
    uniforms->sun_light = {std::get<0>(world.sun) * exposure, std::get<1>(world.sun) * exposure,
                           std::get<2>(world.sun) * exposure, kMillimetresPerUnit};
    // the material: the table's values for the draw's kind (rt_material_table.h)
    const rt::MaterialValues& material = rt::material_values(draw.kind);
    const rt::brdf::Rgb f0 = rt::material_f0(draw.kind);
    uniforms->scatter = {std::get<0>(material.scatter_mm), std::get<1>(material.scatter_mm), std::get<2>(material.scatter_mm),
                         draw.strands_u ? 1.0F : 0.0F};
    uniforms->params = {rt::material_is_metal(draw.kind) ? 1.0F : 0.0F, 0.0F, draw.roughness,
                        std::get<0>(f0)};
    uniforms->sheen = {std::get<0>(material.sheen), std::get<1>(material.sheen), std::get<2>(material.sheen),
                       material.sheen_roughness};
    // (round MATALB) the texture's colour to its kind's albedo (rt_material_table.h material_albedo_scale; 1: as painted)
    // (round SKIN) y, z: a shine mask's coat - its strength and its mask passes (GpuStateBlock::surface_coat); (round U2)
    // w: the coat's material (rt_surface_class.h in_place_material - every in-place class's)
    uniforms->albedo = {draw.albedo_scale, std::get<0>(block.surface_coat), std::get<1>(block.surface_coat),
                        std::get<2>(block.surface_coat)};
}

std::optional<surface::TextureKind> material_kind_of(const Texture* colour)
{
    SurfaceState& state = surface_state();
    const std::scoped_lock lock(state.mutex);
    const auto found = state.kinds.find(colour);
    if (!state.settings.on || found == state.kinds.end()) {
        return std::nullopt;
    }
    return found->second;
}

void forget_material_kind(const Texture* colour)
{
    SurfaceState& state = surface_state();
    const std::scoped_lock lock(state.mutex);
    state.kinds.erase(colour);
}

uint64_t material_kinds_attached() { return surface_state().attached.load(std::memory_order_relaxed); }

} // namespace render::vulkan
