// NOT ORIGINAL - Vulkan's render::GpuContext (gpu_vulkan.h; docs/design/vulkan.md, V5e / V6): the instance, the
// physical and logical device and the swapchain for the game's window (vulkan_context.h), the present parameters kept
// as settings, the capabilities from the device's features and limits. The device is opened with the instance (the
// sample counts and the depth formats are the physical device's), the swapchain and the device's surfaces at
// create_device; a reset is the swapchain made again.

#include "gpu_vulkan/gpu_vulkan.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <volk.h>

#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_context.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_pipeline_count.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_framegen.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "platform/run_log.h"
#include "platform/sdl_window.h"

namespace render::vulkan {

namespace {

// The driver's version as its vendor numbers it (NVIDIA's and Intel's Windows drivers pack it their own way; the rest
// use Vulkan's major.minor.patch).
std::string driver_version_text(const VkPhysicalDeviceProperties& properties)
{
    constexpr uint32_t kVendorNvidia = 0x10DE;
    constexpr uint32_t kVendorIntel = 0x8086;
    constexpr uint32_t kNvidiaMajorShift = 22;
    constexpr uint32_t kNvidiaMinorShift = 14;
    constexpr uint32_t kNvidiaMinorMask = 0xFF;
    constexpr uint32_t kIntelMajorShift = 14;
    constexpr uint32_t kIntelMinorMask = 0x3FFF;
    const uint32_t version = properties.driverVersion;
    if (properties.vendorID == kVendorNvidia) {
        return text::format("%u.%u", version >> kNvidiaMajorShift, (version >> kNvidiaMinorShift) & kNvidiaMinorMask);
    }
    if (properties.vendorID == kVendorIntel) {
        return text::format("%u.%u", version >> kIntelMajorShift, version & kIntelMinorMask);
    }
    return text::format("%u.%u.%u", VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version),
                        VK_API_VERSION_PATCH(version));
}

// NOT ORIGINAL - the present mode the settings ask for ([Graphics] present_mode: 0 vsync - FIFO -, 1 mailbox, 2
// immediate; the context falls back to FIFO where the surface doesn't offer it).
VkPresentModeKHR wanted_present_mode(const GpuSettings& settings)
{
    if (settings.vsync) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    return settings.present_mode == 2 ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
}

VkPhysicalDeviceProperties device_properties(const Backend& state)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    return properties;
}

class VulkanContext final : public GpuContext {
public:
    VulkanContext() = default;
    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;
    VulkanContext(VulkanContext&&) = delete;
    VulkanContext& operator=(VulkanContext&&) = delete;
    ~VulkanContext() = default;

    bool create_instance() override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.opened) {
            return true;
        }
        if (state.window == nullptr) {
            state.window = sys::sdl_window();
        }
        // NOT ORIGINAL - the upscaler's Streamline (DLSS) is set up before the instance (vulkan_upscale.h)
        if (state.options.additions == nullptr) {
            state.options.additions = upscale_context_additions();
        }
        state.opened = state.window != nullptr && state.context.open(state.window, state.options);
        if (!state.opened) {
            state.context.destroy();
        }
        return state.opened;
    }

    bool adapter_ready() override
    {
        const std::scoped_lock lock(backend().mutex);
        return backend().opened;
    }

    // 1 (Vulkan has no quality levels) for every sample count both the colour and the depth attachments can have.
    uint32_t sample_quality_levels(const GpuSampleQuery& query) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.opened) {
            return 0;
        }
        if (query.samples <= 1) {
            return 1;
        }
        // NOT ORIGINAL - the upscaler (vulkan_upscale.h) needs a single-sampled world: no multisampling while it is on
        if (upscale_settings_locked().upscaler != Upscaler::kOff) {
            return 0;
        }
        const VkPhysicalDeviceLimits limits = device_properties(state).limits;
        const VkSampleCountFlags both = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        return (both & query.samples) != 0U && std::has_single_bit(query.samples) ? 1U : 0U;
    }

    void configure(const GpuSettings& settings) override
    {
        const std::scoped_lock lock(backend().mutex);
        backend().settings = settings;
        backend().context.set_wanted_present_mode(wanted_present_mode(settings)); // (not original: present_mode)
    }

    long create_device(const GpuDeviceRequest& request) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.opened || state.device_made) {
            return gpu_value::kResultInvalidCall;
        }
        state.settings.width = request.width;
        state.settings.height = request.height;
        state.settings.samples = request.samples;
        state.settings.sample_quality = request.sample_quality;
        // (the upscaler's back buffer is single-sampled: msaa and AntiAliasing are out of effect while upscaling - the
        // settings model's rule, engine/config/settings_model.cpp - so no samples are asked for then)
        // NOT ORIGINAL - frame generation (vulkan_framegen.h): its provider chosen before the swapchain (FSR's makes it)
        prepare_frame_generation(state);
        if (!state.context.make_swapchain()) {
            return gpu_value::kResultInvalidCall;
        }
        const long made = create_device_objects(state);
        if (made != gpu_value::kResultOk) {
            release_device_objects(state);
            return made;
        }
        // the adapter, asked after the device as the original did
        const VkPhysicalDeviceProperties properties = device_properties(state);
        state.adapter = {};
        const std::string_view name(std::data(properties.deviceName));
        std::ranges::copy(name.substr(0, state.adapter.description.size() - 1), state.adapter.description.begin());
        state.adapter.vendor_id = properties.vendorID;
        state.adapter.device_id = properties.deviceID;
        const std::string driver = driver_version_text(properties);
        std::ranges::copy(std::string_view(driver).substr(0, state.adapter.driver.size() - 1), state.adapter.driver.begin());
        state.device_made = true;
        return gpu_value::kResultOk;
    }

    [[nodiscard]] GpuSettings settings() const override
    {
        const std::scoped_lock lock(backend().mutex);
        return backend().settings;
    }

    [[nodiscard]] const GpuAdapterInfo& adapter() const override { return backend().adapter; }

    // The depth / stencil format the device has (D24S8, else D32S8) can also be sampled.
    bool depth_textures_supported() override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.device_made || state.formats.depth_stencil == VK_FORMAT_UNDEFINED) {
            return false;
        }
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(state.context.physical_device(), state.formats.depth_stencil, &properties);
        return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    }

    // The renderer's six questions: pixel shaders (made from V3's keys), stream offsets (vkCmdBindVertexBuffers'),
    // border addressing and blend factors (core Vulkan) always; anisotropy where the device has it.
    GpuCaps caps() override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        const bool anisotropy = state.opened && state.context.enabled_features().samplerAnisotropy == VK_TRUE;
        const uint32_t max_anisotropy =
            anisotropy ? static_cast<uint32_t>(device_properties(state).limits.maxSamplerAnisotropy) : 1U;
        return {.pixel_shaders_1_1 = true,
                .stream_offset = true,
                .max_anisotropy = max_anisotropy,
                .min_filter_anisotropic = anisotropy,
                .border_addressing = true,
                .blend_factor = true};
    }

    [[nodiscard]] bool device_made() const override
    {
        const std::scoped_lock lock(backend().mutex);
        return backend().device_made;
    }

    void mark_ready() override
    {
        const std::scoped_lock lock(backend().mutex);
        backend().ready = backend().device_made;
    }

    [[nodiscard]] bool ready() const override
    {
        const std::scoped_lock lock(backend().mutex);
        return backend().ready;
    }

    // Nothing is lost in Vulkan as Direct3D 9's device is: the swapchain is made again at the window's size and the
    // device's bindings put back as Direct3D 9's Reset leaves them - the back buffer made again when the settings' size
    // changed (the PC layer releases and makes again only its back buffer's targets around this: the buffers live on -
    // loses_device_objects).
    bool reset() override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.device_made || !finish_work(state)) {
            return false;
        }
        release_unused_upscaler(state); // (round CS: the upscaler turned off while the game runs)
        // (round STILL) a setting changed while the game runs leaves the renderer as a fresh start would: what the
        // frames before kept - histories, reservoirs, caches - started again (vulkan_rt_scene.h)
        restart_temporal_state_locked(state);
        return state.context.remake() && reset_device_bindings(state);
    }

    // (the buffers and textures live on through a focus change and a reset: GpuContext::loses_device_objects)
    [[nodiscard]] bool loses_device_objects() const override { return false; }

    // (the back buffer made again at it by the next reset: reset_device_bindings)
    void set_back_buffer_size(const GpuBackBufferSize& size) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        state.settings.width = size.width;
        state.settings.height = size.height;
    }

    // (round CS: the back buffer and its depth made again with them by the next reset - reset_device_bindings)
    void set_multisample(uint32_t samples, uint32_t quality) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        state.settings.samples = samples;
        state.settings.sample_quality = quality;
    }

    // (the window's own mode is SDL's: the swap chain follows its size)
    void set_windowed(bool windowed) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        state.settings.windowed = windowed;
    }

    // NOT ORIGINAL - [Graphics] present_mode while the game runs: the swap chain made again with it before the next frame.
    bool set_present_mode(uint32_t mode) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        state.settings.present_mode = mode;
        state.settings.vsync = mode == 0;
        state.context.set_wanted_present_mode(wanted_present_mode(state.settings));
        state.context.window_resized();
        return true;
    }

    // NOT ORIGINAL - frame generation and Reflex (vulkan_framegen.h): the frame's markers (Reflex's wait at the
    // simulation's start - not under the backend's lock: nothing else is touched), the frames shown.
    void latency_marker(LatencyMarker marker) override { frame_generation_marker(backend(), marker); }
    [[nodiscard]] uint64_t frames_shown() const override
    {
        const std::scoped_lock lock(backend().mutex);
        return frame_generation_frames_shown();
    }

    void shutdown() override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        release_device_objects(state);
        shutdown_frame_generation(state); // (NOT ORIGINAL - frame generation's provider, before Streamline shuts down)
        state.context.destroy();
        state.context.set_swapchain_owner(nullptr); // (NOT ORIGINAL - FSR's, its swapchain gone)
        state.opened = false;
        state.device_made = false;
        state.ready = false;
    }
};

} // namespace

GpuContext& gpu_context()
{
    static core::NoDestroy<VulkanContext> context;
    return context.get();
}

namespace {
void log_message(const std::string& text) { get_log("vulkan: %s", text.c_str()); }
} // namespace

Usable usable(int device_index)
{
    DeviceProbe probe = probe_device(device_index);
    return {.usable = probe.usable,
            .device = std::move(probe.device),
            .problem = std::move(probe.problem),
            .vendor_id = probe.vendor_id,
            .ray_queries = probe.ray_queries,
            .device_id = probe.device_id,
            .integrated = probe.integrated,
            .memory_mb = probe.memory_mb};
}

void configure(const Choices& choices)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    state.options.device_index = choices.device_index;
    state.options.validation = choices.validation;
    state.options.ray_tracing = choices.ray_tracing;
    state.options.opacity_micromaps = choices.opacity_micromaps;
    state.options.crash_markers = choices.crash_markers ? CrashMarkerChoice::kBest : CrashMarkerChoice::kOff;
    state.options.on_message = log_message;
    state.cache_folder = choices.cache_folder;
    set_cold_shaders(choices.cold_shaders);
    state.pipelines.set_background_tracing(choices.background_pipelines);
    set_upscalers_ready(choices.upscalers, choices.dlss);
}

bool finish_streamline_set_up()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    if (!state.device_made || !dlss_device_pending()) {
        return false;
    }
    finish_work(state);
    if (!state.context.switch_to_additions(true)) {
        return false;
    }
    streamline_taken(state);
    return true;
}

void set_context_options(const ContextOptions& options, SDL_Window* window)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    state.options = options;
    state.window = window;
}

} // namespace render::vulkan
