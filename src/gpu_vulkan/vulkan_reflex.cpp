// NOT ORIGINAL - NVIDIA Reflex (vulkan_reflex.h; docs/design/vulkan.md "Reflex"): Streamline 2.14's sl.reflex (with
// NvLowLatencyVk.dll - NVIDIA's RTX SDKs licence, THIRD_PARTY_NOTICES.md) and sl.pcl. The frame's start waits in
// slReflexSleep, the PCL markers time the simulation, the draws and the present.
#include "gpu_vulkan/vulkan_reflex.h"

#include <cstdint>
#include <mutex>
#include <string>

#include "gpu_vulkan/vulkan_backend.h"

#ifdef THUG2_DLSS
#include "gpu_vulkan/vulkan_streamline.h"
#include "platform/frame_profile.h"
#include "platform/run_log.h"
#endif

namespace render::vulkan {

namespace {

// The setting, and the markers' state.
struct LatencyState {
    Reflex asked = Reflex::kOff;
    bool simulation_started = false; // the frame's token had its simulation start marked
    uint64_t sleeps = 0;
};

LatencyState& latency()
{
    static LatencyState state;
    return state;
}

} // namespace

// --- the setting ---------------------------------------------------------------------------------------------------

Reflex reflex_locked() { return latency().asked; }

void set_reflex(Reflex reflex)
{
    const std::scoped_lock lock(backend().mutex);
    latency().asked = reflex;
}

bool parse_reflex(const std::string& text, Reflex* reflex)
{
    if (text.empty() || text == "off" || text == "0") {
        *reflex = Reflex::kOff;
    } else if (text == "on" || text == "1") {
        *reflex = Reflex::kOn;
    } else if (text == "boost" || text == "2") {
        *reflex = Reflex::kBoost;
    } else {
        return false;
    }
    return true;
}

ReflexCounts reflex_counts()
{
    const std::scoped_lock lock(backend().mutex);
    return {.running = reflex_running(), .sleeps = latency().sleeps};
}

// --- the frame -----------------------------------------------------------------------------------------------------

#ifdef THUG2_DLSS
namespace {

void set_marker(sl::PCLMarker marker)
{
    const SlFunctions& calls = streamline().functions;
    sl::FrameToken* token = streamline_frame_token();
    if (token != nullptr && calls.pcl_marker != nullptr) {
        calls.pcl_marker(marker, *token);
    }
}

} // namespace

void streamline_reflex_device_made(SlState* sl_state, const sl::AdapterInfo& adapter, Reflex asked)
{
    SlFunctions& calls = sl_state->functions;
    sl_state->reflex = false;
    if (!sl_state->reflex_loaded || calls.supported == nullptr) {
        return;
    }
    const auto lookup = [&calls]<typename Function>(sl::Feature feature, const char* name, Function** into) {
        void* function = nullptr;
        *into = calls.feature_function != nullptr && calls.feature_function(feature, name, function) == sl::Result::eOk
                    ? same_address<Function*>(function)
                    : nullptr;
    };
    lookup(sl::kFeatureReflex, "slReflexSetOptions", &calls.reflex_options);
    lookup(sl::kFeatureReflex, "slReflexSleep", &calls.reflex_sleep);
    lookup(sl::kFeaturePCL, "slPCLSetMarker", &calls.pcl_marker);
    const bool supported = calls.supported(sl::kFeatureReflex, adapter) == sl::Result::eOk;
    if (supported && calls.reflex_options != nullptr && calls.reflex_sleep != nullptr && calls.pcl_marker != nullptr) {
        sl::ReflexOptions options{};
        options.mode = asked == Reflex::kBoost ? sl::ReflexMode::eLowLatencyWithBoost : sl::ReflexMode::eLowLatency;
        options.frameLimitUs = 0;
        sl_state->reflex = calls.reflex_options(options) == sl::Result::eOk;
    }
    get_log("vulkan: Reflex: %s", sl_state->reflex ? (asked == Reflex::kBoost ? "low latency + boost" : "low latency")
                                                    : "not supported here (an NVIDIA device and driver have it)");
}

bool reflex_running() { return streamline().reflex; }

void reflex_marker(GpuContext::LatencyMarker marker)
{
    if (!reflex_running()) {
        return;
    }
    const SlState& sl_state = streamline();
    LatencyState& own = latency();
    switch (marker) {
    case GpuContext::LatencyMarker::kSimulationStart: {
        // (a frame that was never presented - drawing skipped - gives its token up: a new frame starts)
        if (own.simulation_started) {
            end_streamline_frame();
        }
        sl::FrameToken* token = streamline_frame_token();
        if (token != nullptr && sl_state.functions.reflex_sleep != nullptr) {
            const frame_profile::Scope phase("reflex_sleep"); // (round PACE: the frame start's wait, [debug] frame_profile)
            sl_state.functions.reflex_sleep(*token);
            ++own.sleeps;
        }
        set_marker(sl::PCLMarker::eSimulationStart);
        own.simulation_started = true;
        break;
    }
    case GpuContext::LatencyMarker::kSimulationEnd:
        set_marker(sl::PCLMarker::eSimulationEnd);
        break;
    case GpuContext::LatencyMarker::kRenderSubmitStart:
        set_marker(sl::PCLMarker::eRenderSubmitStart);
        break;
    case GpuContext::LatencyMarker::kRenderSubmitEnd:
        set_marker(sl::PCLMarker::eRenderSubmitEnd);
        break;
    }
}

void reflex_present_marker(bool start)
{
    if (reflex_running()) {
        set_marker(start ? sl::PCLMarker::ePresentStart : sl::PCLMarker::ePresentEnd);
    }
}

void reflex_frame_done()
{
    if (streamline_frames_shared()) {
        end_streamline_frame();
        latency().simulation_started = false;
    }
}

#else

bool reflex_running() { return false; }
void reflex_marker(GpuContext::LatencyMarker /*marker*/) {}
void reflex_present_marker(bool /*start*/) {}
void reflex_frame_done() {}

#endif

} // namespace render::vulkan
