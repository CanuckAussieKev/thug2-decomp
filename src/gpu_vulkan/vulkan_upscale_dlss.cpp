// NOT ORIGINAL - the DLSS provider of the upscaler (vulkan_upscale.h; docs/design/vulkan.md "Upscaling"): NVIDIA
// Streamline 2.14 (github.com/NVIDIA-RTX/Streamline, MIT; cmake/upscalers.cmake) in its manual-hooking mode - nothing
// of Vulkan goes through it but what the upscaler hands it: sl.interposer.dll is loaded from beside the exe (its
// signature checked), initialised before the instance is made (ContextAdditions: its instance and device extensions,
// features and queues added), told the device (slSetVulkanInfo), and given each frame's constants, tagged images and
// one evaluation. Super Resolution and DLAA are sl.dlss (nvngx_dlss.dll); Ray Reconstruction is sl.dlss_d
// (nvngx_dlssd.dll) - NVIDIA's RTX SDKs licence for those two (THIRD_PARTY_NOTICES.md).
#include "gpu_vulkan/vulkan_upscale.h"

#include <memory>
#include <string>

#ifdef THUG2_DLSS
#include <windows.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#include <vulkan/vulkan_win32.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <span>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <volk.h>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_dev.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_motion.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"

#include "gpu_vulkan/vulkan_framegen.h"
#include "gpu_vulkan/vulkan_streamline.h"
#include "gpu_vulkan/vulkan_streamline_needs.h"

// (Streamline's headers: C++, MIT - the rest through vulkan_streamline.h; its Windows signature check)
#include <sl_security.h>
#endif

namespace render::vulkan {

#ifdef THUG2_DLSS
namespace {

constexpr uint32_t kVendorNvidia = 0x10DE;
// The project's id for Streamline (a GUID of its own: no NVIDIA application id - "custom engine" integrations give
// one), and the engine's version.
constexpr const char* kProjectId = "6a0d2b41-6c1e-4f3e-9a52-7d1c8e3b5f20";
constexpr const char* kEngineVersion = "1.0";
constexpr uint32_t kViewport = 0;
// DLSS's jitter convention (UpscaleJitterTerms; measured by thug2_vulkan_upscale_check)
constexpr UpscaleJitterTerms kDlssTerms{.sign = {-1.0F, -1.0F}, .align = {-1.0F, -1.0F}};
constexpr sl::ResourceLifecycle kKept = sl::ResourceLifecycle::eValidUntilPresent;

template <typename Function> Function* function_of(SDL_SharedObject* library, const char* name)
{
    return same_address<Function*>(SDL_LoadFunction(library, name));
}

// Whether the upscaler may be DLSS (dlss, auto): DLSS's features loaded.
bool upscaler_wants_streamline()
{
    // (round CS: or the device made ready for DLSS whatever the setting - vulkan_upscale.h set_upscalers_ready)
    const Upscaler upscaler = upscale_settings_locked().upscaler;
    return upscaler == Upscaler::kDlss || upscaler == Upscaler::kAuto || dlss_ready_locked();
}

void on_log(sl::LogType type, const char* message)
{
    if (type != sl::LogType::eInfo && message != nullptr) {
        std::string text(message);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
            text.pop_back();
        }
        get_log("vulkan: upscaler: Streamline %s: %s", type == sl::LogType::eError ? "error" : "warning", text.c_str());
    }
}

std::wstring wide(const std::string& text) { return {text.begin(), text.end()}; }

// What Streamline is started with: read from the settings on the thread that makes the context (the backend's lock
// held), before Streamline's own threads.
struct Asked {
    std::vector<sl::Feature> features;
    bool dlss = false;       // the upscaler may be DLSS
    bool generation = false; // DLSS-G
    bool latency = false;    // Reflex and PCL
    Reflex reflex = Reflex::kOff;
    std::string folder; // the exe's
    std::string cache_folder;
};

// The features: DLSS's two when the upscaler may be DLSS; (added by frame generation) DLSS-G, Reflex and PCL when frame
// generation may be DLSS-G or Reflex is asked for (nothing of them otherwise).
Asked asked_now()
{
    Asked asked;
    asked.dlss = upscaler_wants_streamline();
    asked.generation = frame_generation_wants_dlss();
    asked.reflex = frame_generation_settings_locked().reflex;
    asked.latency = asked.generation || asked.reflex != Reflex::kOff;
    if (asked.dlss) {
        asked.features.insert(asked.features.end(), {sl::kFeatureDLSS, sl::kFeatureDLSS_RR});
    }
    if (asked.generation) {
        asked.features.push_back(sl::kFeatureDLSS_G);
    }
    if (asked.latency) {
        asked.features.insert(asked.features.end(), {sl::kFeatureReflex, sl::kFeaturePCL});
    }
    const char* const base = SDL_GetBasePath();
    asked.folder = base != nullptr ? base : "";
    asked.cache_folder = backend().cache_folder;
    return asked;
}

// Streamline started (on its thread): its functions, and what its features ask of the instance and device; not
// `state.initialised` with the reason in `state.problem`.
struct Started {
    SlState state;
    StreamlineNeeds needs;
};

// sl.interposer.dll loaded (signed by NVIDIA) and initialised for Vulkan with the features asked; false with the reason.
bool initialise(SlState* into, const Asked& asked, std::string* why)
{
    SlState& sl_state = *into;
    const std::string path = asked.folder + "sl.interposer.dll";
    const std::wstring wide_path = wide(path);
    startup_timeline::mark("the renderer: Streamline - the interposer's signature checked next");
    if (!sl::security::verifyEmbeddedSignature(wide_path.c_str())) {
        *why = "sl.interposer.dll isn't beside the exe, or isn't signed by NVIDIA";
        return false;
    }
    SlFunctions& calls = sl_state.functions;
    startup_timeline::mark("the renderer: Streamline - its signature checked, the interposer loaded next");
    calls.library = SDL_LoadObject(path.c_str());
    if (calls.library == nullptr) {
        *why = "sl.interposer.dll can't be loaded";
        return false;
    }
    calls.init = function_of<PFun_slInit>(calls.library, "slInit");
    calls.shutdown = function_of<PFun_slShutdown>(calls.library, "slShutdown");
    calls.supported = function_of<PFun_slIsFeatureSupported>(calls.library, "slIsFeatureSupported");
    calls.requirements = function_of<PFun_slGetFeatureRequirements>(calls.library, "slGetFeatureRequirements");
    calls.version = function_of<PFun_slGetFeatureVersion>(calls.library, "slGetFeatureVersion");
    calls.feature_function = function_of<PFun_slGetFeatureFunction>(calls.library, "slGetFeatureFunction");
    calls.frame_token = function_of<PFun_slGetNewFrameToken>(calls.library, "slGetNewFrameToken");
    calls.constants = function_of<PFun_slSetConstants>(calls.library, "slSetConstants");
    calls.tag = function_of<PFun_slSetTagForFrame>(calls.library, "slSetTagForFrame");
    calls.evaluate = function_of<PFun_slEvaluateFeature>(calls.library, "slEvaluateFeature");
    calls.free_resources = function_of<PFun_slFreeResources>(calls.library, "slFreeResources");
    calls.vulkan_info = function_of<PFun_slSetVulkanInfo>(calls.library, "slSetVulkanInfo");
    calls.set_loaded = function_of<PFun_slSetFeatureLoaded>(calls.library, "slSetFeatureLoaded");
    if (calls.init == nullptr || calls.shutdown == nullptr || calls.requirements == nullptr || calls.frame_token == nullptr ||
        calls.constants == nullptr || calls.tag == nullptr || calls.evaluate == nullptr || calls.vulkan_info == nullptr ||
        calls.feature_function == nullptr) {
        *why = "sl.interposer.dll lacks Streamline's functions";
        return false;
    }
    static const std::wstring kPluginFolder = wide(asked.folder);
    static std::array<const wchar_t*, 1> plugin_paths{kPluginFolder.c_str()}; // (Streamline takes them as non-const)
    sl::Preferences preferences{};
    preferences.showConsole = false;
    preferences.logLevel = sl::LogLevel::eDefault;
    preferences.pathsToPlugins = plugin_paths.data();
    preferences.numPathsToPlugins = 1;
    preferences.pathToLogsAndData = nullptr;
    preferences.logMessageCallback = on_log;
    // (manual hooking: Vulkan is the game's own; no updates fetched over the network)
    preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                        sl::PreferenceFlags::eDisableDebugText | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    preferences.featuresToLoad = asked.features.data();
    preferences.numFeaturesToLoad = static_cast<uint32_t>(asked.features.size());
    preferences.engine = sl::EngineType::eCustom;
    preferences.engineVersion = kEngineVersion;
    preferences.projectId = kProjectId;
    preferences.renderAPI = sl::RenderAPI::eVulkan;
    startup_timeline::mark("the renderer: Streamline - slInit next");
    const sl::Result result = calls.init(preferences, sl::kSDKVersion);
    startup_timeline::mark("the renderer: Streamline - slInit returned");
    if (result != sl::Result::eOk) {
        *why = "slInit returned " + std::to_string(static_cast<int>(result));
        return false;
    }
    sl_state.initialised = true;
    return true;
}

// `work` on a thread of its own, its result to come. (Not std::async: its threads come from Windows' pool, which starts
// another only every half second while those it has are busy - as they are then, with the first pipelines. Streamline's
// start waited that long for one.)
template <typename Work>
auto on_own_thread(Work work)
{
    std::packaged_task<std::invoke_result_t<Work>()> task(std::move(work));
    auto result = task.get_future();
    std::thread(std::move(task)).detach();
    return result;
}

Started start_streamline(const Asked& asked)
{
    Started started;
    started.state.generation_loaded = asked.generation;
    started.state.latency_loaded = asked.latency;
    std::string why;
    if (!initialise(&started.state, asked, &why)) {
        started.state.problem = why;
        get_log("vulkan: upscaler: Streamline isn't there (%s) - no DLSS", why.c_str());
        return started;
    }
    started.needs = gather_streamline_needs(started.state.functions, asked.features);
    return started;
}

// (round FASTBOOT) Streamline told the device (slSetVulkanInfo: NGX's start), then what the device supports of the
// features loaded and their functions, Reflex's mode - all into `sl_state` (a copy of the live state, on the device
// set-up's own thread: StreamlineAdditions::device_made).
void set_up_device(SlState* sl_state, const sl::VulkanInfo& info, VkPhysicalDevice physical, bool wants_dlss, Reflex reflex)
{
    if (sl_state->functions.vulkan_info(info) != sl::Result::eOk) {
        sl_state->problem = "slSetVulkanInfo failed";
        return;
    }
    sl_state->device_set = true;
    sl::AdapterInfo adapter{};
    adapter.vkPhysicalDevice = physical;
    SlFunctions& calls = sl_state->functions;
    sl_state->dlss = calls.supported != nullptr && calls.supported(sl::kFeatureDLSS, adapter) == sl::Result::eOk;
    sl_state->ray_reconstruction =
        calls.supported != nullptr && calls.supported(sl::kFeatureDLSS_RR, adapter) == sl::Result::eOk;
    void* options = nullptr;
    if (sl_state->dlss && calls.feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", options) == sl::Result::eOk) {
        calls.dlss_options = same_address<PFun_slDLSSSetOptions*>(options);
    }
    options = nullptr;
    if (sl_state->ray_reconstruction &&
        calls.feature_function(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", options) == sl::Result::eOk) {
        calls.dlssd_options = same_address<PFun_slDLSSDSetOptions*>(options);
    }
    sl::FeatureVersion version{};
    if (calls.version != nullptr &&
        calls.version(wants_dlss ? sl::kFeatureDLSS : sl::kFeatureDLSS_G, version) == sl::Result::eOk) {
        sl_state->version = "Streamline " + version.versionSL.toStr() + ", NGX " + version.versionNGX.toStr();
    }
    if (wants_dlss) {
        get_log("vulkan: upscaler: Streamline ready on the device (DLSS %s, Ray Reconstruction %s%s%s)",
                sl_state->dlss ? "supported" : "not supported", sl_state->ray_reconstruction ? "supported" : "not supported",
                sl_state->version.empty() ? "" : "; ", sl_state->version.c_str());
    }
    // (added by frame generation) DLSS-G, Reflex and PCL, where they were loaded (vulkan_framegen_dlss.cpp uses them)
    streamline_latency_device_made(sl_state, adapter, reflex);
}

// The instance and device additions Streamline's features ask for.
//
// (round FASTBOOT) Streamline starts on threads of its own, off the path to the first frame. slInit (~1.3 s: its plugins
// and NGX asked what they need) runs beside the instance's and device's creation when the last run's answer is known
// (vulkan_streamline_needs.h; with none, or another device or driver, they wait for it). Then slSetVulkanInfo (NGX's
// start, ~1.1 s), the features' support and functions and Reflex's mode, while the renderer draws its first frames
// without Streamline (no DLSS, no Reflex, no DLSS-G - the upscaler and frame generation wait for it:
// dlss_device_pending). The renderer switches over between two frames once it is done (take_device_set_up, through
// Context::switch_to_additions - the swapchain made again through Streamline's routes). The threads fill a state of
// their own; the live one is the drawing thread's and changes only as it takes theirs.
class StreamlineAdditions final : public ContextAdditions {
public:
    void instance_extensions(std::vector<const char*>* names) override
    {
        const Asked asked = asked_now();
        asked_ = asked;
        file_ = streamline_needs_file(asked.cache_folder, asked.folder, asked.features);
        needs_ = {};
        known_for_ = {};
        known_ = read_streamline_needs(file_, &needs_, &known_for_);
        if (!known_) {
            needs_ = {};
        }
        started_ = on_own_thread([asked] { return start_streamline(asked); }).share();
        SlState& sl_state = streamline();
        sl_state.generation_loaded = asked.generation;
        sl_state.latency_loaded = asked.latency;
        if (!known_) {
            take_start();
        }
        instance_given_ = needs_.instance_extensions;
        for (const std::string& name : instance_given_) {
            names->push_back(name.c_str());
        }
    }

    void device_extensions(VkPhysicalDevice physical, DeviceWants* wants) override
    {
        SlState& sl_state = streamline();
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        sl_state.nvidia = properties.vendorID == kVendorNvidia;
        device_id_ = {.device = properties.deviceID, .driver = properties.driverVersion};
        if (!sl_state.nvidia) {
            return;
        }
        if (known_ && known_for_ != device_id_) {
            take_start(); // (another device or driver since: what it asks now)
        }
        if (!known_ && !sl_state.initialised) {
            return;
        }
        for (const std::string& name : needs_.device_extensions) {
            wants->extensions.push_back(name.c_str());
        }
        needs_.add_features(&wants->features12, &wants->features13);
        wants->extra_queues = needs_.graphics_queues + needs_.compute_queues;
        // (Streamline keeps data on Vulkan objects: Vulkan 1.3's private data)
        wants->features13.privateData = VK_TRUE;
    }

    void device_made(const DeviceMade& made) override
    {
        SlState& sl_state = streamline();
        if (!sl_state.nvidia || (!known_ && !sl_state.initialised)) {
            return;
        }
        if (made.extra_queues < needs_.graphics_queues + needs_.compute_queues) {
            sl_state.problem = "the device has too few queues for Streamline";
            return;
        }
        sl::VulkanInfo info{};
        info.device = made.device;
        info.instance = made.instance;
        info.physicalDevice = made.physical;
        info.graphicsQueueFamily = made.family;
        info.graphicsQueueIndex = 1; // (after the context's own queue)
        info.computeQueueFamily = made.family;
        info.computeQueueIndex = 1 + needs_.graphics_queues;
        device_ = made.device;
        set_up_ = on_own_thread([this, info, physical = made.physical] {
            SlState state = finish_set_up(info, physical);
            startup_timeline::mark("the renderer: Streamline's device set-up done (on its thread)");
            return state;
        });
        startup_timeline::mark("the renderer: Streamline's device set-up begun on a thread");
    }

    [[nodiscard]] bool device_set_up() const override
    {
        return set_up_.valid() && set_up_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    [[nodiscard]] bool device_set_up_pending() const override { return set_up_.valid(); }

    bool take_device_set_up() override
    {
        if (!set_up_.valid()) {
            return false;
        }
        SlState& sl_state = streamline();
        // (the frame's token and its constants are the drawing thread's own: kept)
        const uint32_t frame_index = sl_state.frame_index;
        sl::FrameToken* const token = sl_state.token;
        const bool constants_given = sl_state.constants_given;
        sl_state = set_up_.get(); // (and no longer pending)
        sl_state.frame_index = frame_index;
        sl_state.token = token;
        sl_state.constants_given = constants_given;
        if (!sl_state.device_set) {
            return false;
        }
        route_through_streamline(device_);
        return true;
    }

    // (frame generation) DLSS-G finds the window of the swapchain it takes from the surface Streamline saw made: with
    // DLSS-G loaded, the window's surface is made through Streamline's vkCreateWin32SurfaceKHR (one of its mandatory
    // hooks) rather than SDL's - once Streamline has the device (round FASTBOOT: taken from its thread).
    bool create_surface(VkInstance instance, SDL_Window* window, VkSurfaceKHR* surface) override
    {
        const SlState& sl_state = streamline();
        if (!sl_state.initialised || !sl_state.generation_loaded || !sl_state.device_set) {
            return false;
        }
        auto* const proxy = function_of<std::remove_pointer_t<PFN_vkGetInstanceProcAddr>>(sl_state.functions.library,
                                                                                          "vkGetInstanceProcAddr");
        auto* const hwnd = static_cast<HWND>(
            SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (proxy == nullptr || hwnd == nullptr) {
            return false;
        }
        const auto create = same_address<PFN_vkCreateWin32SurfaceKHR>(proxy(instance, "vkCreateWin32SurfaceKHR"));
        if (create == nullptr) {
            return false;
        }
        const VkWin32SurfaceCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                               .pNext = nullptr,
                                               .flags = 0,
                                               .hinstance = GetModuleHandleW(nullptr),
                                               .hwnd = hwnd};
        return create(instance, &info, nullptr, surface) == VK_SUCCESS;
    }

    void before_destroy() override
    {
        SlState& sl_state = streamline();
        if (set_up_.valid()) { // (round FASTBOOT: its device set-up ended first - never taken)
            sl_state = set_up_.get();
        } else if (started_.valid() && !sl_state.initialised) { // (no device came of it)
            sl_state = started_.get().state;
        }
        started_ = {};
        restore_routes();
        if (sl_state.initialised) {
            sl_state.functions.shutdown();
            sl_state.initialised = false;
            sl_state.device_set = false;
        }
    }

private:
    // Streamline's mandatory hooks in manual hooking (sl_hooks.h: the present, the swapchain's calls, the device's
    // wait): volk's function pointers for them set to Streamline's proxies (they call the driver's after Streamline's
    // bookkeeping), the driver's put back before it shuts down.
    struct Routes {
        PFN_vkQueuePresentKHR present = nullptr;
        PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
        PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
        PFN_vkGetSwapchainImagesKHR swapchain_images = nullptr;
        PFN_vkAcquireNextImageKHR acquire = nullptr;
        PFN_vkDeviceWaitIdle wait_idle = nullptr;
    };
    static Routes current()
    {
        return {.present = vkQueuePresentKHR,
                .create_swapchain = vkCreateSwapchainKHR,
                .destroy_swapchain = vkDestroySwapchainKHR,
                .swapchain_images = vkGetSwapchainImagesKHR,
                .acquire = vkAcquireNextImageKHR,
                .wait_idle = vkDeviceWaitIdle};
    }
    static void install(const Routes& routes)
    {
        vkQueuePresentKHR = routes.present;
        vkCreateSwapchainKHR = routes.create_swapchain;
        vkDestroySwapchainKHR = routes.destroy_swapchain;
        vkGetSwapchainImagesKHR = routes.swapchain_images;
        vkAcquireNextImageKHR = routes.acquire;
        vkDeviceWaitIdle = routes.wait_idle;
    }
    void route_through_streamline(VkDevice device)
    {
        auto* const proxy = function_of<std::remove_pointer_t<PFN_vkGetDeviceProcAddr>>(
            streamline().functions.library, "vkGetDeviceProcAddr");
        if (proxy == nullptr) {
            return;
        }
        const auto get = [proxy, device]<typename Function>(const char* name, Function fallback) {
            const PFN_vkVoidFunction found = proxy(device, name);
            return found != nullptr ? same_address<Function>(found) : fallback;
        };
        const Routes driver = current();
        install({.present = get("vkQueuePresentKHR", driver.present),
                 .create_swapchain = get("vkCreateSwapchainKHR", driver.create_swapchain),
                 .destroy_swapchain = get("vkDestroySwapchainKHR", driver.destroy_swapchain),
                 .swapchain_images = get("vkGetSwapchainImagesKHR", driver.swapchain_images),
                 .acquire = get("vkAcquireNextImageKHR", driver.acquire),
                 .wait_idle = get("vkDeviceWaitIdle", driver.wait_idle)});
        driver_ = driver;
        routed_ = true;
    }
    void restore_routes()
    {
        if (routed_) {
            install(driver_);
            routed_ = false;
        }
    }

    Routes driver_;
    bool routed_ = false;

    // Streamline's start waited for: its state and what it asks used from here on (nothing known from before).
    void take_start()
    {
        const Started& started = started_.get();
        SlState& sl_state = streamline();
        const bool nvidia = sl_state.nvidia;
        sl_state = started.state;
        sl_state.nvidia = nvidia;
        needs_ = started.needs;
        known_ = false;
    }

    // (on its thread; needs_, instance_given_, file_, device_id_, asked_ and started_ stay as they are until it is done) Streamline's
    // start waited for, what it asks compared with what the instance and device were made with, then its device set-up.
    SlState finish_set_up(const sl::VulkanInfo& info, VkPhysicalDevice physical) const
    {
        const Started& started = started_.get();
        SlState state = started.state;
        state.nvidia = true;
        if (!state.initialised) {
            return state;
        }
        StreamlineNeeds given = needs_;
        given.instance_extensions = instance_given_;
        const bool same = given.cover(started.needs);
        if (!known_ || !same) {
            write_streamline_needs(file_, started.needs, device_id_);
        }
        if (!same) {
            state.problem = "Streamline asks for more of the device than it was made with - DLSS from the next start";
            get_log("vulkan: upscaler: %s", state.problem.c_str());
            return state;
        }
        set_up_device(&state, info, physical, asked_.dlss, asked_.reflex);
        return state;
    }

    Asked asked_;
    std::shared_future<Started> started_;
    std::future<SlState> set_up_;
    StreamlineNeedsFile file_;
    std::vector<std::string> instance_given_;
    StreamlineNeeds needs_;            // what the instance and device are made with
    StreamlineNeedsDevice known_for_;  // the device the kept needs were for
    StreamlineNeedsDevice device_id_;  // this one
    bool known_ = false;               // needs_ are the last run's (Streamline still starting)
    VkDevice device_ = VK_NULL_HANDLE;
};

StreamlineAdditions& additions()
{
    static StreamlineAdditions instance;
    return instance;
}

sl::float4x4 as_sl(const std::array<std::array<float, 4>, 4>& rows)
{
    sl::float4x4 matrix{};
    for (std::size_t row = 0; row < rows.size(); ++row) {
        const std::array<float, 4>& from = core::at(rows, row);
        core::at(matrix.row, row) = {core::at(from, 0), core::at(from, 1), core::at(from, 2), core::at(from, 3)};
    }
    return matrix;
}

sl::float4x4 as_sl(const Float4x4& values)
{
    std::array<std::array<float, 4>, 4> rows{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            core::at(core::at(rows, row), column) = core::at(values, (row * 4) + column);
        }
    }
    return as_sl(rows);
}

Float4x4 as_floats(const std::array<std::array<float, 4>, 4>& rows)
{
    Float4x4 values{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            core::at(values, (row * 4) + column) = core::at(core::at(rows, row), column);
        }
    }
    return values;
}

sl::DLSSMode mode_of(UpscaleQuality quality)
{
    switch (quality) {
    case UpscaleQuality::kNative:
        return sl::DLSSMode::eDLAA;
    case UpscaleQuality::kQuality:
        return sl::DLSSMode::eMaxQuality;
    case UpscaleQuality::kBalanced:
        return sl::DLSSMode::eBalanced;
    case UpscaleQuality::kPerformance:
        return sl::DLSSMode::eMaxPerformance;
    case UpscaleQuality::kUltra:
        return sl::DLSSMode::eUltraPerformance;
    }
    return sl::DLSSMode::eMaxQuality;
}

class DlssProvider final : public UpscaleProvider {
public:
    explicit DlssProvider(bool ray_reconstruction) : ray_reconstruction_(ray_reconstruction) {}
    DlssProvider(const DlssProvider&) = delete;
    DlssProvider& operator=(const DlssProvider&) = delete;
    DlssProvider(DlssProvider&&) = delete;
    DlssProvider& operator=(DlssProvider&&) = delete;
    ~DlssProvider() override = default;

    [[nodiscard]] const char* name() const override { return "DLSS"; }
    [[nodiscard]] std::string describe() const override
    {
        const SlState& sl_state = streamline();
        return std::string(ray_reconstruction_ ? "NVIDIA DLSS Ray Reconstruction" : "NVIDIA DLSS Super Resolution") +
               (sl_state.version.empty() ? "" : " (" + sl_state.version + ")");
    }

    bool evaluate(Backend& state, const UpscaleFrame& frame, std::string* error) override
    {
        const SlFunctions& calls = streamline().functions;
        if (calls.frame_token == nullptr || calls.constants == nullptr || calls.tag == nullptr || calls.evaluate == nullptr) {
            *error = "Streamline's functions are missing";
            return false;
        }
        // (added by frame generation) one token a frame, shared with DLSS-G's and Reflex's markers when they're loaded;
        // else the provider's own count, as before
        sl::FrameToken* token = nullptr;
        if (streamline_frames_shared()) {
            token = streamline_frame_token();
        } else {
            const uint32_t index = frame_index_++;
            if (calls.frame_token(token, &index) != sl::Result::eOk) {
                token = nullptr;
            }
        }
        if (token == nullptr) {
            *error = "slGetNewFrameToken failed";
            return false;
        }
        const sl::ViewportHandle viewport(kViewport);
        // the constants: the cameras without the jitter, the jitter apart
        const sl::Constants constants = streamline_constants(state, frame, frame.reset);
        if (calls.constants(constants, *token, viewport) != sl::Result::eOk) {
            *error = "slSetConstants failed";
            return false;
        }
        streamline().constants_given = true;
        const Float4x4 view = as_floats(frame.view);
        Float4x4 to_world{};
        motion_inverse(view, &to_world);
        // the options
        const UpscaleSettings& settings = upscale_settings_locked();
        sl::Result set = sl::Result::eErrorInvalidParameter;
        if (ray_reconstruction_ && calls.dlssd_options != nullptr) {
            sl::DLSSDOptions options{};
            options.mode = mode_of(settings.quality);
            options.outputWidth = frame.output_size.width;
            options.outputHeight = frame.output_size.height;
            // (round F: the colour is the frame's linear, scene-referred light - before the tone mapping; no exposure
            // given, its unit's white diffuser is 1)
            options.colorBuffersHDR = sl::Boolean::eTrue;
            options.preExposure = frame.pre_exposure; // (round S2: the frame's - its history taken at it)
            options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
            // (round RETHINK0) an experiment's preset for every mode (rt_dev.h; 0: the SDK's default)
            if (const uint32_t preset = rt::dev::count(rt::dev::Key::kRrPreset, 0); preset != 0) {
                const auto chosen = static_cast<sl::DLSSDPreset>(preset);
                options.dlaaPreset = chosen;
                options.qualityPreset = chosen;
                options.balancedPreset = chosen;
                options.performancePreset = chosen;
                options.ultraPerformancePreset = chosen;
                options.ultraQualityPreset = chosen;
            }
            options.worldToCameraView = as_sl(view);
            options.cameraViewToWorld = as_sl(to_world);
            set = calls.dlssd_options(viewport, options);
        } else if (calls.dlss_options != nullptr) {
            sl::DLSSOptions options{};
            options.mode = mode_of(settings.quality);
            options.outputWidth = frame.output_size.width;
            options.outputHeight = frame.output_size.height;
            options.colorBuffersHDR = sl::Boolean::eTrue; // (round F: linear light; exposure 1 - the unit's white is 1)
            options.preExposure = frame.pre_exposure;      // (round S2: the frame's - its history taken at it)
            set = calls.dlss_options(viewport, options);
        }
        if (set != sl::Result::eOk) {
            *error = "the DLSS options weren't taken (" + std::to_string(static_cast<int>(set)) + ")";
            return false;
        }
        // the images
        const sl::Extent render{.top = 0, .left = 0, .width = frame.render.width, .height = frame.render.height};
        const sl::Extent shown{.top = 0, .left = 0, .width = frame.output_size.width, .height = frame.output_size.height};
        sl::Resource colour = streamline_resource(*frame.colour);
        sl::Resource output = streamline_resource(*frame.output);
        sl::Resource depth = streamline_resource(*frame.depth);
        sl::Resource motion_vectors = streamline_resource(*frame.motion);
        sl::Resource reactive = streamline_resource(*frame.reactive);
        std::vector<sl::ResourceTag> tags{
            // (the images are the upscaler's own, unchanged until the next frame's preparation: valid until the present
            // - Streamline needn't copy them)
            sl::ResourceTag(&colour, sl::kBufferTypeScalingInputColor, kKept, &render),
            sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, kKept, &shown),
            sl::ResourceTag(&depth, sl::kBufferTypeDepth, kKept, &render),
            sl::ResourceTag(&motion_vectors, sl::kBufferTypeMotionVectors, kKept, &render),
            sl::ResourceTag(&reactive, sl::kBufferTypeBiasCurrentColorHint, kKept, &render),
        };
        sl::Resource albedo = frame.albedo != nullptr ? streamline_resource(*frame.albedo) : sl::Resource{};
        sl::Resource specular = frame.specular_albedo != nullptr ? streamline_resource(*frame.specular_albedo) : sl::Resource{};
        sl::Resource normals = frame.normal_roughness != nullptr ? streamline_resource(*frame.normal_roughness) : sl::Resource{};
        // (path tracing, stage 5) the specular rays' hit distance (ReSTIR GI's; world units, the view at its rect)
        sl::Resource specular_hit = frame.specular_hit != nullptr ? streamline_resource(*frame.specular_hit) : sl::Resource{};
        sl::Resource transparency = frame.transparency != nullptr ? streamline_resource(*frame.transparency) : sl::Resource{};
        if (ray_reconstruction_) {
            tags.emplace_back(&albedo, sl::kBufferTypeAlbedo, kKept, &render);
            tags.emplace_back(&specular, sl::kBufferTypeSpecularAlbedo, kKept, &render);
            tags.emplace_back(&normals, sl::kBufferTypeNormalRoughness, kKept, &render);
            if (frame.specular_hit != nullptr) {
                tags.emplace_back(&specular_hit, sl::kBufferTypeSpecularHitDistance, kKept, &render);
            }
            // (round RG) the transparency layer (NVIDIA's DLSS-RR Integration Guide 3.4.10): the transparencies kept out of
            // the colour, upscaled and laid over the denoised picture (zeros on a frame without one)
            // (round DD) only an image of exactly the drawn size: given a larger one tagged with the drawn sub-rectangle,
            // DLSS-RR lays it over its output twice - at its place, and its whole image over the output (the view shown
            // again at drawn / output of its place; thug2_vulkan_upscale_check)
            if (frame.transparency != nullptr && frame.transparency->extent.width == frame.render.width &&
                frame.transparency->extent.height == frame.render.height) {
                tags.emplace_back(&transparency, sl::kBufferTypeTransparencyLayer, kKept, &render);
            }
        }
        auto* commands = same_address<sl::CommandBuffer*>(frame.commands);
        if (calls.tag(*token, viewport, tags.data(), static_cast<uint32_t>(tags.size()), commands) != sl::Result::eOk) {
            *error = "slSetTagForFrame failed";
            return false;
        }
        std::array<const sl::BaseStructure*, 1> inputs{&viewport};
        const sl::Result evaluated = calls.evaluate(ray_reconstruction_ ? sl::kFeatureDLSS_RR : sl::kFeatureDLSS, *token,
                                                inputs.data(), static_cast<uint32_t>(inputs.size()), commands);
        if (evaluated != sl::Result::eOk) {
            *error = "slEvaluateFeature returned " + std::to_string(static_cast<int>(evaluated));
            return false;
        }
        return true;
    }

    [[nodiscard]] UpscaleJitterTerms jitter_terms() const override { return kDlssTerms; }

    void release(Backend& /*state*/) override
    {
        const SlState& sl_state = streamline();
        if (sl_state.device_set && sl_state.functions.free_resources != nullptr) {
            sl_state.functions.free_resources(ray_reconstruction_ ? sl::kFeatureDLSS_RR : sl::kFeatureDLSS,
                                              sl::ViewportHandle(kViewport));
        }
    }

private:
    bool ray_reconstruction_ = false;
    uint32_t frame_index_ = 0;
};

} // namespace

SlState& streamline()
{
    static SlState state;
    return state;
}

sl::Resource streamline_resource(const Image& image)
{
    sl::Resource resource(sl::ResourceType::eTex2d, image.image, nullptr, image.view,
                          static_cast<uint32_t>(VK_IMAGE_LAYOUT_GENERAL));
    resource.width = image.extent.width;
    resource.height = image.extent.height;
    resource.nativeFormat = static_cast<uint32_t>(image.format);
    resource.mipLevels = image.levels;
    resource.arrayLayers = 1;
    resource.flags = 0;
    resource.usage = static_cast<uint32_t>(image.usage);
    return resource;
}

sl::Constants streamline_constants(const Backend& state, const UpscaleFrame& frame, bool reset)
{
    const MotionVectors& motion = state.motion;
    const Float4x4 view = as_floats(frame.view);
    const Float4x4 projection = as_floats(frame.projection);
    Float4x4 to_view{};
    Float4x4 to_world{};
    Float4x4 clip_to_world{};
    motion_inverse(projection, &to_view);
    motion_inverse(view, &to_world);
    motion_inverse(motion_multiply(view, projection), &clip_to_world);
    const Float4x4 to_before = motion_multiply(clip_to_world, motion_multiply(motion.before.view, motion.before.projection));
    Float4x4 from_before{};
    motion_inverse(to_before, &from_before);
    sl::Constants constants{};
    constants.cameraViewToClip = as_sl(projection);
    constants.clipToCameraView = as_sl(to_view);
    constants.clipToLensClip = as_sl(std::array<std::array<float, 4>, 4>{
        {{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}}});
    constants.clipToPrevClip = as_sl(to_before);
    constants.prevClipToClip = as_sl(from_before);
    // (DLSS is given the offset that takes the jitter back out, as FSR)
    constants.jitterOffset = {-frame.jitter.at(0), -frame.jitter.at(1)};
    constants.mvecScale = {1.0F, 1.0F}; // (the motion is already in 0 - 1 of the picture)
    constants.cameraPinholeOffset = {0.0F, 0.0F};
    // the camera's place and axes: the inverse view's rows (D3D's: x right, y up, z forward)
    constexpr std::size_t kRow = 4;
    constants.cameraRight = {core::at(to_world, 0), core::at(to_world, 1), core::at(to_world, 2)};
    constants.cameraUp = {core::at(to_world, kRow), core::at(to_world, kRow + 1), core::at(to_world, kRow + 2)};
    constants.cameraFwd = {core::at(to_world, 2 * kRow), core::at(to_world, (2 * kRow) + 1),
                           core::at(to_world, (2 * kRow) + 2)};
    constants.cameraPos = {core::at(to_world, 3 * kRow), core::at(to_world, (3 * kRow) + 1),
                           core::at(to_world, (3 * kRow) + 2)};
    constants.cameraNear = frame.near_z;
    constants.cameraFar = frame.far_z;
    constants.cameraFOV = frame.vertical_fov;
    constants.cameraAspectRatio =
        static_cast<float>(frame.render.width) / static_cast<float>(std::max(frame.render.height, 1U));
    constants.depthInverted = sl::Boolean::eFalse;
    constants.cameraMotionIncluded = sl::Boolean::eTrue;
    constants.motionVectors3D = sl::Boolean::eFalse;
    constants.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    constants.orthographicProjection = sl::Boolean::eFalse;
    constants.motionVectorsDilated = sl::Boolean::eFalse;
    constants.motionVectorsJittered = sl::Boolean::eFalse;
    return constants;
}

bool streamline_frames_shared()
{
    const SlState& sl_state = streamline();
    return sl_state.device_set && (sl_state.reflex || sl_state.frame_generation);
}

sl::FrameToken* streamline_frame_token()
{
    SlState& sl_state = streamline();
    if (sl_state.token == nullptr && sl_state.functions.frame_token != nullptr) {
        const uint32_t index = ++sl_state.frame_index;
        if (sl_state.functions.frame_token(sl_state.token, &index) != sl::Result::eOk) {
            sl_state.token = nullptr;
        }
        sl_state.constants_given = false;
    }
    return sl_state.token;
}

void end_streamline_frame()
{
    SlState& sl_state = streamline();
    sl_state.token = nullptr;
    sl_state.constants_given = false;
}

ContextAdditions* dlss_context_additions() { return &additions(); }

bool dlss_device_pending() { return additions().device_set_up_pending(); }

bool ray_reconstruction_ready() { return streamline().ray_reconstruction; }

std::unique_ptr<UpscaleProvider> make_dlss_provider(Backend& /*state*/, Extent /*output*/, bool ray_reconstruction,
                                                    std::string* why)
{
    const SlState& sl_state = streamline();
    if (!sl_state.initialised) {
        *why = sl_state.problem.empty() ? "Streamline wasn't initialised before the device" : sl_state.problem;
        return nullptr;
    }
    if (!sl_state.nvidia) {
        *why = "not an NVIDIA device";
        return nullptr;
    }
    if (!sl_state.device_set || !sl_state.dlss || sl_state.functions.dlss_options == nullptr) {
        *why = sl_state.problem.empty() ? "DLSS isn't supported on this device or driver" : sl_state.problem;
        return nullptr;
    }
    bool reconstruct = ray_reconstruction;
    if (reconstruct && (!sl_state.ray_reconstruction || sl_state.functions.dlssd_options == nullptr)) {
        get_log("vulkan: upscaler: Ray Reconstruction isn't supported here - DLSS Super Resolution alone");
        reconstruct = false;
    }
    return std::make_unique<DlssProvider>(reconstruct);
}

#else

ContextAdditions* dlss_context_additions() { return nullptr; }

bool dlss_device_pending() { return false; }

bool ray_reconstruction_ready() { return false; }

std::unique_ptr<UpscaleProvider> make_dlss_provider(Backend& /*state*/, Extent /*output*/, bool /*ray_reconstruction*/,
                                                    std::string* why)
{
    *why = "this build has no DLSS (a 64-bit build with THUG2_DLSS on has it)";
    return nullptr;
}

#endif

} // namespace render::vulkan
