#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <volk.h>

#include "gpu_vulkan/vulkan_memory.h"

// NOT ORIGINAL - round REGROUP: a ray pass whose threads the device regroups by what their rays met (shader execution
// reordering: VK_NV_ray_tracing_invocation_reorder). The rays of a bounced-light pass land on surfaces of every kind in
// no order, so neighbouring threads read different geometry, textures and materials and run different branches; regrouped
// after the hit, the threads of a group do like work. Only a ray generation shader may regroup, so such a pass is its
// compute shader's own text built as one - the same ray queries, numbers and light, no hit shaders - over the same
// descriptors. A device without it runs the compute shader.
//
// The text calls REGROUP(hint, bits) where its threads should be regrouped (the low `bits` of `hint` say what is alike)
// and reads its place in the dispatch from the compute built-ins, 8 x 8 a work group: regroup_glsl() makes REGROUP
// nothing in the compute shader, regroup_source() turns the text into the ray generation shader's. A pass over a queue
// takes its place from QUEUE_SLOT: 64 a work group of a dispatch (groups, 1, 1), or a launch of (groups, 64, 1) threads.
namespace render::vulkan {

struct Backend;

// One pass's ray generation pipeline and the one record of its shader binding table.
struct RegroupedPass {
    VkPipeline pipeline = VK_NULL_HANDLE;
    DeviceBuffer table;
    VkStridedDeviceAddressRegionKHR record{};
};

// REGROUP and QUEUE_SLOT for the compute shaders (after #version and the extensions).
[[nodiscard]] std::string_view regroup_glsl();
// The compute shader `source` (it begins with its #version line) as a ray generation shader that regroups.
[[nodiscard]] std::string regroup_source(std::string source);

// The pass made from the compute shader `source`; its layout's descriptors visible to VK_SHADER_STAGE_RAYGEN_BIT_KHR.
// False: not made, `error` why. Only where VulkanContext::ray_regrouping_enabled(). The caller holds the lock.
bool make_regrouped(Backend& state, VkPipelineLayout layout, const std::string& source, RegroupedPass* out, std::string* error);
// Released (the device idle).
void release_regrouped(Backend& state, RegroupedPass* pass);

// The pass recorded, its descriptors bound at VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR by the caller: over width x height
// threads, or a size read from a buffer's device address (three words: the threads across, down, 1). What compute shaders
// and transfers wrote before is visible to it, what it writes to the compute shaders and indirect dispatches after it.
void trace_regrouped(VkCommandBuffer commands, const RegroupedPass& pass, uint32_t width, uint32_t height);
void trace_regrouped_indirect(VkCommandBuffer commands, const RegroupedPass& pass, VkDeviceAddress size);

} // namespace render::vulkan
