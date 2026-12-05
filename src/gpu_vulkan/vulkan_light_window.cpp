// NOT ORIGINAL - round W2: the light the sheets are lit by (vulkan_light_window.h).
#include "gpu_vulkan/vulkan_light_window.h"

#include <array>
#include <string>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_daylight.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_samplers.h"

namespace render::vulkan {

namespace {

std::array<float, 4> four(float x, float y, float z, float w) { return {x, y, z, w}; }

} // namespace

rt::ProbeL1 fallback_probe(const std::array<float, 3>& /*camera*/)
{
    // (an open sky of light S: S (1 + n.y) / 2 - the lit world's sky in the frame's unit, else the clock's, else the
    // reference day's light, 1 on a level surface)
    rt::ProbeL1 out;
    const rt::CelWorld world = rt::cel_world();
    const rt::DayLight day = rt::day_light();
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float sky = world.relit ? core::at(world.sky, ch) * rt::frame_pre_exposure()
                          : day.on    ? core::at(day.sky_light, ch)
                                      : 1.0F;
        core::at(out.c0, ch) = 0.5F * sky;
        core::at(out.c1, ch) = {0.0F, 0.5F * sky, 0.0F};
    }
    return out;
}

SheetLighting update_light_window(Backend& state, const std::array<float, 3>& camera)
{
    SheetLighting out;
    // the direct light: the lit world's (the lighting state's sun or moon, in the frame's unit), else the clock's
    const rt::CelWorld world = rt::cel_world();
    if (world.relit) {
        const float exposure = rt::frame_pre_exposure();
        out.toward = four(world.toward[0], world.toward[1], world.toward[2], 1.0F);
        out.sun = four(world.sun[0] * exposure, world.sun[1] * exposure, world.sun[2] * exposure, 0.0F);
    } else if (const rt::DayLight day = rt::day_light(); day.on) {
        out.toward = four(core::at(day.light, 0), core::at(day.light, 1), core::at(day.light, 2), 1.0F);
        out.sun = four(core::at(day.sun_light, 0), core::at(day.sun_light, 1), core::at(day.sun_light, 2), 0.0F);
    } else {
        out.toward = four(0.0F, 1.0F, 0.0F, 0.0F);
    }
    const rt::ProbeL1 fallback = fallback_probe(camera);
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const rt::FieldPoint& c1 = core::at(fallback.c1, ch);
        core::at(out.fallback, ch) = four(core::at(fallback.c0, ch), c1[0], c1[1], c1[2]);
    }
    SamplerKey key;
    key.address_u = gpu_value::kAddressClamp;
    key.address_v = gpu_value::kAddressClamp;
    key.address_w = gpu_value::kAddressClamp;
    key.mag_filter = gpu_value::kFilterLinear;
    key.min_filter = gpu_value::kFilterLinear;
    out.window = false;
    out.image = {.sampler = state.samplers.sampler(key),
                 .imageView = state.blank.view,
                 .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    return out;
}

std::string light_window_glsl(const char* /*sampler*/, const char* block)
{
    const std::string b = block;
    return "\n// (gpu_vulkan/vulkan_light_window.h: the open sky's probe - per channel (c0, c1))\n"
           "void window_probe(vec3 world, out vec4 r, out vec4 g, out vec4 b)\n{\n"
           "    r = " + b + ".light_fallback[0];\n    g = " + b + ".light_fallback[1];\n    b = " + b +
           ".light_fallback[2];\n}\n"
           "vec3 probe_light(vec4 r, vec4 g, vec4 b, vec3 n)\n{\n"
           "    return max(vec3(r.x + dot(r.yzw, n), g.x + dot(g.yzw, n), b.x + dot(b.yzw, n)), vec3(0.0));\n}\n";
}

bool light_window_on() { return false; }

void release_light_window(Backend& /*state*/) {}

} // namespace render::vulkan
