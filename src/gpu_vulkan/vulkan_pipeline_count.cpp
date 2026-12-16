// NOT ORIGINAL - the device's pipelines counted (vulkan_pipeline_count.h).
#include "gpu_vulkan/vulkan_pipeline_count.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <volk.h>

namespace render::vulkan {

namespace {

// NOT ORIGINAL grouping - the count and the device's own creation calls (volk's, as volkLoadDevice set them).
struct PipelineCount {
    std::atomic<uint64_t> made{0};
    std::atomic<int64_t> graphics_ns{0}; // (round QUITNET) their time - graphics and ray tracing
    std::atomic<int64_t> compute_ns{0};
    PFN_vkCreateGraphicsPipelines graphics = nullptr;
    PFN_vkCreateComputePipelines compute = nullptr;
    PFN_vkCreateRayTracingPipelinesKHR ray_tracing = nullptr;
};

PipelineCount& pipeline_count()
{
    static PipelineCount count;
    return count;
}

// (round QUITNET) a creation call's time added to a total
class Timed {
public:
    explicit Timed(std::atomic<int64_t>* total) : total_(total), start_(std::chrono::steady_clock::now()) {}
    ~Timed()
    {
        total_->fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start_).count(),
                          std::memory_order_relaxed);
    }
    Timed(const Timed&) = delete;
    Timed& operator=(const Timed&) = delete;
    Timed(Timed&&) = delete;
    Timed& operator=(Timed&&) = delete;

private:
    std::atomic<int64_t>* total_;
    std::chrono::steady_clock::time_point start_;
};

VKAPI_ATTR VkResult VKAPI_CALL counted_graphics(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                const VkGraphicsPipelineCreateInfo* infos,
                                                const VkAllocationCallbacks* allocator, VkPipeline* pipelines)
{
    pipeline_count().made.fetch_add(count, std::memory_order_relaxed);
    const Timed timed(&pipeline_count().graphics_ns);
    return pipeline_count().graphics(device, cache, count, infos, allocator, pipelines);
}

VKAPI_ATTR VkResult VKAPI_CALL counted_compute(VkDevice device, VkPipelineCache cache, uint32_t count,
                                               const VkComputePipelineCreateInfo* infos,
                                               const VkAllocationCallbacks* allocator, VkPipeline* pipelines)
{
    pipeline_count().made.fetch_add(count, std::memory_order_relaxed);
    const Timed timed(&pipeline_count().compute_ns);
    return pipeline_count().compute(device, cache, count, infos, allocator, pipelines);
}

VKAPI_ATTR VkResult VKAPI_CALL counted_ray_tracing(VkDevice device, VkDeferredOperationKHR deferred,
                                                   VkPipelineCache cache, uint32_t count,
                                                   const VkRayTracingPipelineCreateInfoKHR* infos,
                                                   const VkAllocationCallbacks* allocator, VkPipeline* pipelines)
{
    pipeline_count().made.fetch_add(count, std::memory_order_relaxed);
    const Timed timed(&pipeline_count().graphics_ns);
    return pipeline_count().ray_tracing(device, deferred, cache, count, infos, allocator, pipelines);
}

} // namespace

void count_pipeline_creation()
{
    PipelineCount& count = pipeline_count();
    // (volkLoadDevice has just set them: the device's own - never one of ours, which it would loop through)
    if (vkCreateGraphicsPipelines != nullptr && vkCreateGraphicsPipelines != &counted_graphics) {
        count.graphics = vkCreateGraphicsPipelines;
        vkCreateGraphicsPipelines = &counted_graphics;
    }
    if (vkCreateComputePipelines != nullptr && vkCreateComputePipelines != &counted_compute) {
        count.compute = vkCreateComputePipelines;
        vkCreateComputePipelines = &counted_compute;
    }
    if (vkCreateRayTracingPipelinesKHR != nullptr && vkCreateRayTracingPipelinesKHR != &counted_ray_tracing) {
        count.ray_tracing = vkCreateRayTracingPipelinesKHR;
        vkCreateRayTracingPipelinesKHR = &counted_ray_tracing;
    }
}

uint64_t pipelines_made() { return pipeline_count().made.load(std::memory_order_relaxed); }

double pipeline_seconds(bool compute)
{
    constexpr double kNsPerSecond = 1e9;
    const std::atomic<int64_t>& total = compute ? pipeline_count().compute_ns : pipeline_count().graphics_ns;
    return static_cast<double>(total.load(std::memory_order_relaxed)) / kNsPerSecond;
}

} // namespace render::vulkan
