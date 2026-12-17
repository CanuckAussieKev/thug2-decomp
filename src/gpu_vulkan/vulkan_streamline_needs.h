#pragma once

// NOT ORIGINAL - (round FASTBOOT) what Streamline's features ask of the Vulkan instance and device
// (slGetFeatureRequirements), kept between runs. Only slInit's plugins know it, and their start is ~1.3 s: with the
// last run's answer the instance and device are made at once while Streamline starts on a thread
// (vulkan_upscale_dlss.cpp), and its own answer is compared with what was used before Streamline gets the device.
#ifdef THUG2_DLSS
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan_core.h>

#include "gpu_vulkan/vulkan_streamline.h"

namespace render::vulkan {

struct StreamlineNeeds {
    std::vector<std::string> instance_extensions;
    std::vector<std::string> device_extensions;
    std::vector<uint32_t> features12; // Vulkan 1.2's and 1.3's feature flags, in their structures' order
    std::vector<uint32_t> features13;
    uint32_t graphics_queues = 0; // beside the context's own queue
    uint32_t compute_queues = 0;

    // The flags put on top of those asked for already.
    void add_features(VkPhysicalDeviceVulkan12Features* into12, VkPhysicalDeviceVulkan13Features* into13) const;
    // Whether an instance and device made from these also serve `other`.
    [[nodiscard]] bool cover(const StreamlineNeeds& other) const;
};

// What the features ask (after slInit).
[[nodiscard]] StreamlineNeeds gather_streamline_needs(const SlFunctions& calls, std::span<const sl::Feature> features);

// The file that keeps them (beside the renderer's other caches): for these features and these files of Streamline's and
// NGX's in `folder`, on one device and driver.
struct StreamlineNeedsFile {
    std::string path; // (empty: not kept)
    std::string key;  // the features and the files
};
struct StreamlineNeedsDevice {
    uint32_t device = 0;
    uint32_t driver = 0;
    bool operator==(const StreamlineNeedsDevice&) const = default;
};
[[nodiscard]] StreamlineNeedsFile streamline_needs_file(const std::string& cache_folder, const std::string& folder,
                                                        std::span<const sl::Feature> features);
bool read_streamline_needs(const StreamlineNeedsFile& file, StreamlineNeeds* needs, StreamlineNeedsDevice* device);
void write_streamline_needs(const StreamlineNeedsFile& file, const StreamlineNeeds& needs, const StreamlineNeedsDevice& device);

} // namespace render::vulkan
#endif
