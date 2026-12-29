// NOT ORIGINAL - round REGROUP: ray passes whose threads the device regroups by what they met (vulkan_ray_regroup.h).
#include "gpu_vulkan/vulkan_ray_regroup.h"

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"

namespace render::vulkan {

namespace {

constexpr std::string_view kNoRegroup =
    "#define REGROUP(hint, bits)\n#define QUEUE_SLOT (gl_WorkGroupID.x * 64u + gl_LocalInvocationIndex)\n";
constexpr std::string_view kRegroup =
    "#define REGROUP(hint, bits) reorderThreadNV(hint, bits)\n#define QUEUE_SLOT (gl_LaunchIDEXT.x * 64u + gl_LaunchIDEXT.y)\n";

// A work group of 8 x 8 threads' built-ins from the launch's: thread (x, y) of the launch is the one a dispatch of the
// same size has there.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kBuiltIns{{
    {"gl_WorkGroupID", "(gl_LaunchIDEXT / 8u)"},
    {"gl_LocalInvocationIndex", "((gl_LaunchIDEXT.y % 8u) * 8u + gl_LaunchIDEXT.x % 8u)"},
    {"gl_LocalInvocationID", "(gl_LaunchIDEXT % 8u)"},
    {"gl_GlobalInvocationID", "gl_LaunchIDEXT"},
}};

void replace_all(std::string* text, std::string_view from, std::string_view to)
{
    for (std::size_t at = text->find(from); at != std::string::npos; at = text->find(from, at + to.size())) {
        text->replace(at, from.size(), to);
    }
}

constexpr VkPipelineStageFlags kReaders =
    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
constexpr VkAccessFlags kReads = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                 VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;

void barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags writes)
{
    const VkMemoryBarrier memory{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = writes, .dstAccessMask = kReads};
    vkCmdPipelineBarrier(commands, from, kReaders, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

void begin(VkCommandBuffer commands, const RegroupedPass& pass)
{
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pass.pipeline);
}

void end(VkCommandBuffer commands)
{
    barrier(commands, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_SHADER_WRITE_BIT);
}

VkPipeline make_pipeline(VkDevice device, VkPipelineLayout layout, const std::vector<uint32_t>& spirv, bool micromaps)
{
    const VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                               .pNext = nullptr,
                                               .flags = 0,
                                               .codeSize = spirv.size() * sizeof(uint32_t),
                                               .pCode = spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &module_info, nullptr, &module) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    const VkPipelineShaderStageCreateInfo stage{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .pNext = nullptr,
                                                .flags = 0,
                                                .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                                .module = module,
                                                .pName = "main",
                                                .pSpecializationInfo = nullptr};
    const VkRayTracingShaderGroupCreateInfoKHR group{.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                                                     .pNext = nullptr,
                                                     .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
                                                     .generalShader = 0,
                                                     .closestHitShader = VK_SHADER_UNUSED_KHR,
                                                     .anyHitShader = VK_SHADER_UNUSED_KHR,
                                                     .intersectionShader = VK_SHADER_UNUSED_KHR,
                                                     .pShaderGroupCaptureReplayHandle = nullptr};
    VkRayTracingPipelineCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
    // (the scene's structures may hold opacity micromaps - vulkan_rt_micromaps.h)
    info.flags = micromaps ? VK_PIPELINE_CREATE_RAY_TRACING_OPACITY_MICROMAP_BIT_EXT : 0;
    info.stageCount = 1;
    info.pStages = &stage;
    info.groupCount = 1;
    info.pGroups = &group;
    info.maxPipelineRayRecursionDepth = 1;
    info.layout = layout;
    info.basePipelineIndex = -1;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult made =
        vkCreateRayTracingPipelinesKHR(device, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    return made == VK_SUCCESS ? pipeline : VK_NULL_HANDLE;
}

} // namespace

std::string_view regroup_glsl() { return kNoRegroup; }

std::string regroup_source(std::string source)
{
    replace_all(&source, kNoRegroup, kRegroup);
    replace_all(&source, "layout(local_size_x = 8, local_size_y = 8) in;\n", "");
    for (const auto& [compute, launch] : kBuiltIns) {
        replace_all(&source, compute, launch);
    }
    source.insert(source.find('\n') + 1,
                  "#extension GL_EXT_ray_tracing : require\n#extension GL_NV_shader_invocation_reorder : require\n");
    return source;
}

bool make_regrouped(Backend& state, VkPipelineLayout layout, const std::string& source, RegroupedPass* out, std::string* error)
{
    const CompiledShader compiled = compile_rt_glsl(RtShaderStage::kRayGen, regroup_source(source));
    if (!compiled.ok) {
        *error = compiled.log;
        return false;
    }
    const VkDevice device = state.context.device();
    out->pipeline = make_pipeline(device, layout, compiled.spirv, state.context.opacity_micromaps_enabled());
    if (out->pipeline == VK_NULL_HANDLE) {
        *error = "a ray generation pipeline couldn't be made";
        return false;
    }
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR limits{};
    limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 asked{};
    asked.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    asked.pNext = &limits;
    vkGetPhysicalDeviceProperties2(state.context.physical_device(), &asked);
    // (the record at the first aligned address of a buffer twice its size)
    const VkDeviceSize size =
        (VkDeviceSize{limits.shaderGroupHandleSize} + limits.shaderGroupBaseAlignment - 1) /
        limits.shaderGroupBaseAlignment * limits.shaderGroupBaseAlignment;
    if (!state.memory.create_buffer(size * 2,
                                    VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kUpload, &out->table) ||
        out->table.mapped == nullptr || out->table.address == 0) {
        release_regrouped(state, out);
        *error = "the shader binding table's buffer couldn't be made";
        return false;
    }
    const VkDeviceAddress at = (out->table.address + limits.shaderGroupBaseAlignment - 1) /
                               limits.shaderGroupBaseAlignment * limits.shaderGroupBaseAlignment;
    const std::span<std::byte> bytes(static_cast<std::byte*>(out->table.mapped), static_cast<std::size_t>(size * 2));
    const std::span<std::byte> record =
        bytes.subspan(static_cast<std::size_t>(at - out->table.address), limits.shaderGroupHandleSize);
    if (vkGetRayTracingShaderGroupHandlesKHR(device, out->pipeline, 0, 1, record.size(), record.data()) != VK_SUCCESS) {
        release_regrouped(state, out);
        *error = "vkGetRayTracingShaderGroupHandlesKHR failed";
        return false;
    }
    state.memory.flush(out->table, 0, size * 2);
    out->record = {.deviceAddress = at, .stride = size, .size = size};
    return true;
}

void release_regrouped(Backend& state, RegroupedPass* pass)
{
    if (pass->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(state.context.device(), pass->pipeline, nullptr);
    }
    if (pass->table.buffer != VK_NULL_HANDLE) {
        state.memory.destroy_buffer(&pass->table);
    }
    *pass = RegroupedPass{};
}

void trace_regrouped(VkCommandBuffer commands, const RegroupedPass& pass, uint32_t width, uint32_t height)
{
    begin(commands, pass);
    const VkStridedDeviceAddressRegionKHR none{};
    vkCmdTraceRaysKHR(commands, &pass.record, &none, &none, &none, width, height, 1);
    end(commands);
}

void trace_regrouped_indirect(VkCommandBuffer commands, const RegroupedPass& pass, VkDeviceAddress size)
{
    begin(commands, pass);
    const VkStridedDeviceAddressRegionKHR none{};
    vkCmdTraceRaysIndirectKHR(commands, &pass.record, &none, &none, &none, size);
    end(commands);
}

} // namespace render::vulkan
