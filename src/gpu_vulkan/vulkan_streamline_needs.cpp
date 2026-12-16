// NOT ORIGINAL - what Streamline's features ask of the instance and device, kept between runs
// (vulkan_streamline_needs.h).
#include "gpu_vulkan/vulkan_streamline_needs.h"

#ifdef THUG2_DLSS
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <sstream>
#include <string_view>

#include "base/core/checked_index.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"

namespace render::vulkan {
namespace {

constexpr const char* kFile = "thug2-decomp-vulkan-streamline.txt";
constexpr const char* kHeader = "streamline-needs 1";
// Streamline's plugins and NGX's features: a change in any of them may change what they ask.
constexpr std::array kFiles{"sl.interposer.dll", "sl.common.dll", "sl.dlss.dll",   "sl.dlss_d.dll",   "sl.dlss_g.dll",
                            "sl.reflex.dll",     "sl.pcl.dll",    "nvngx_dlss.dll", "nvngx_dlssd.dll", "nvngx_dlssg.dll"};

// A feature structure's flags: the VkBool32s after its header.
template <typename Features> constexpr std::size_t kFirstFlag = offsetof(Features, pNext) + sizeof(void*);
template <typename Features> constexpr std::size_t kFlags = (sizeof(Features) - kFirstFlag<Features>) / sizeof(VkBool32);

template <typename Features> void or_into(const Features& from, std::vector<uint32_t>* flags)
{
    std::array<std::byte, sizeof(Features)> bytes{};
    std::memcpy(bytes.data(), &from, sizeof(Features));
    flags->resize(kFlags<Features>, 0);
    for (std::size_t at = 0; at < flags->size(); ++at) {
        uint32_t flag = 0;
        std::memcpy(&flag, std::span(bytes).subspan(kFirstFlag<Features> + (at * sizeof(flag)), sizeof(flag)).data(), sizeof(flag));
        core::at(*flags, at) |= flag;
    }
}

template <typename Features> void or_onto(const std::vector<uint32_t>& flags, Features* into)
{
    std::array<std::byte, sizeof(Features)> bytes{};
    std::memcpy(bytes.data(), into, sizeof(Features));
    for (std::size_t at = 0; at < std::min(flags.size(), kFlags<Features>); ++at) {
        const std::span<std::byte> place = std::span(bytes).subspan(kFirstFlag<Features> + (at * sizeof(uint32_t)), sizeof(uint32_t));
        uint32_t flag = 0;
        std::memcpy(&flag, place.data(), sizeof(flag));
        flag |= core::at(flags, at);
        std::memcpy(place.data(), &flag, sizeof(flag));
    }
    std::memcpy(into, bytes.data(), sizeof(Features));
}

void add_name(std::vector<std::string>* names, std::string_view name)
{
    if (std::ranges::find(*names, name) == names->end()) {
        names->emplace_back(name);
    }
}

bool has_all(const std::vector<std::string>& names, const std::vector<std::string>& wanted)
{
    return std::ranges::all_of(wanted, [&names](const std::string& name) { return std::ranges::find(names, name) != names.end(); });
}

bool has_flags(const std::vector<uint32_t>& flags, const std::vector<uint32_t>& wanted)
{
    for (std::size_t at = 0; at < wanted.size(); ++at) {
        if (core::at(wanted, at) != 0 && (at >= flags.size() || core::at(flags, at) == 0)) {
            return false;
        }
    }
    return true;
}

} // namespace

void StreamlineNeeds::add_features(VkPhysicalDeviceVulkan12Features* into12, VkPhysicalDeviceVulkan13Features* into13) const
{
    or_onto(features12, into12);
    or_onto(features13, into13);
}

bool StreamlineNeeds::cover(const StreamlineNeeds& other) const
{
    return has_all(instance_extensions, other.instance_extensions) && has_all(device_extensions, other.device_extensions) &&
           has_flags(features12, other.features12) && has_flags(features13, other.features13) &&
           graphics_queues == other.graphics_queues && compute_queues == other.compute_queues;
}

StreamlineNeeds gather_streamline_needs(const SlFunctions& calls, std::span<const sl::Feature> features)
{
    StreamlineNeeds all;
    uint32_t added_graphics = 0;
    uint32_t added_compute = 0;
    for (const sl::Feature feature : features) {
        sl::FeatureRequirements needs{};
        if (calls.requirements(feature, needs) != sl::Result::eOk) {
            continue;
        }
        for (const char* name : std::span<const char*>(needs.vkInstanceExtensions, needs.vkNumInstanceExtensions)) {
            add_name(&all.instance_extensions, name);
        }
        // (buffer device addresses are Vulkan 1.2's - asked for as its feature below: the extensions that once
        // gave them would clash with it)
        for (const char* name : std::span<const char*>(needs.vkDeviceExtensions, needs.vkNumDeviceExtensions)) {
            const std::string_view extension(name);
            if (extension != "VK_EXT_buffer_device_address" && extension != "VK_KHR_buffer_device_address") {
                add_name(&all.device_extensions, extension);
            }
            // (added by frame generation) Reflex's VK_NV_low_latency2 needs VK_KHR_present_id, which its list
            // leaves out
            if (extension == VK_NV_LOW_LATENCY_2_EXTENSION_NAME) {
                add_name(&all.device_extensions, VK_KHR_PRESENT_ID_EXTENSION_NAME);
            }
        }
        or_into(sl::getVkPhysicalDeviceVulkan12Features(needs.vkNumFeatures12, needs.vkFeatures12), &all.features12);
        or_into(sl::getVkPhysicalDeviceVulkan13Features(needs.vkNumFeatures13, needs.vkFeatures13), &all.features13);
        // (DLSS's two share their queues, as they always did here; frame generation's features each add theirs,
        // as Streamline's own device creation counts them)
        if (feature == sl::kFeatureDLSS || feature == sl::kFeatureDLSS_RR) {
            all.graphics_queues = std::max(all.graphics_queues, needs.vkNumGraphicsQueuesRequired);
            all.compute_queues = std::max(all.compute_queues, needs.vkNumComputeQueuesRequired);
        } else {
            added_graphics += needs.vkNumGraphicsQueuesRequired;
            added_compute += needs.vkNumComputeQueuesRequired;
        }
    }
    all.graphics_queues += added_graphics;
    all.compute_queues += added_compute;
    return all;
}

StreamlineNeedsFile streamline_needs_file(const std::string& cache_folder, const std::string& folder,
                                          std::span<const sl::Feature> features)
{
    StreamlineNeedsFile file;
    if (cache_folder.empty()) {
        return file;
    }
    file.path = cache_folder + kFile;
    std::ostringstream key;
    key << "for sdk " << sl::kSDKVersion << " features";
    for (const sl::Feature feature : features) {
        key << ' ' << static_cast<uint32_t>(feature);
    }
    key << " files";
    for (const char* name : kFiles) {
        fs::FileStat stat;
        if (fs::disk().stat((folder + name).c_str(), &stat)) {
            key << ' ' << stat.size << ':' << stat.write_time;
        } else {
            key << " -";
        }
    }
    file.key = key.str();
    return file;
}

bool read_streamline_needs(const StreamlineNeedsFile& file, StreamlineNeeds* needs, StreamlineNeedsDevice* device)
{
    std::string text;
    if (file.path.empty() || !fs::read_text(file.path, &text)) {
        return false;
    }
    std::istringstream lines(text);
    std::string line;
    if (!std::getline(lines, line) || line != kHeader || !std::getline(lines, line) || line != file.key) {
        return false;
    }
    bool ended = false;
    while (!ended && std::getline(lines, line)) {
        std::istringstream words(line);
        std::string what;
        words >> what;
        const auto numbers = [&words](std::vector<uint32_t>* into) {
            for (uint32_t flag = 0; words >> flag;) {
                into->push_back(flag);
            }
        };
        const auto name = [&words](std::vector<std::string>* into) {
            std::string extension;
            if (words >> extension) {
                into->push_back(extension);
            }
        };
        if (what == "device") {
            words >> device->device >> device->driver;
        } else if (what == "instance_extension") {
            name(&needs->instance_extensions);
        } else if (what == "device_extension") {
            name(&needs->device_extensions);
        } else if (what == "features12") {
            numbers(&needs->features12);
        } else if (what == "features13") {
            numbers(&needs->features13);
        } else if (what == "queues") {
            words >> needs->graphics_queues >> needs->compute_queues;
        } else {
            ended = what == "end";
        }
    }
    return ended; // (a file cut short isn't used)
}

void write_streamline_needs(const StreamlineNeedsFile& file, const StreamlineNeeds& needs, const StreamlineNeedsDevice& device)
{
    if (file.path.empty()) {
        return;
    }
    std::ostringstream text;
    text << kHeader << '\n' << file.key << '\n' << "device " << device.device << ' ' << device.driver << '\n';
    for (const std::string& name : needs.instance_extensions) {
        text << "instance_extension " << name << '\n';
    }
    for (const std::string& name : needs.device_extensions) {
        text << "device_extension " << name << '\n';
    }
    const auto flags = [&text](const char* what, const std::vector<uint32_t>& values) {
        text << what;
        for (const uint32_t flag : values) {
            text << ' ' << flag;
        }
        text << '\n';
    };
    flags("features12", needs.features12);
    flags("features13", needs.features13);
    text << "queues " << needs.graphics_queues << ' ' << needs.compute_queues << "\nend\n";
    fs::write_text(file.path, text.str());
}

} // namespace render::vulkan
#endif
