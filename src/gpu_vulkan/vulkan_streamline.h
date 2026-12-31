#pragma once

// NOT ORIGINAL - NVIDIA Streamline's shared state (a 64-bit build with THUG2_DLSS only - cmake/upscalers.cmake): the
// library loaded once and initialised before the instance by the upscaler's DLSS provider (vulkan_upscale_dlss.cpp,
// which owns it), its functions looked up by name, and what Reflex (vulkan_reflex.cpp) uses of it: its functions, and the
// frame token every feature of a frame shares.
#ifdef THUG2_DLSS
#include <SDL3/SDL_loadso.h>
#include <bit>
#include <cstdint>
#include <string>

#include "gpu_vulkan/vulkan_upscale.h"

// (Streamline's headers: C++, MIT)
#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_d.h>
#include <sl_helpers_vk.h>
#include <sl_pcl.h>
#include <sl_reflex.h>

namespace render::vulkan {

// sl.interposer.dll's functions (looked up by name: no import library), and the features' own (slGetFeatureFunction).
struct SlFunctions {
    SDL_SharedObject* library = nullptr;
    PFun_slInit* init = nullptr;
    PFun_slShutdown* shutdown = nullptr;
    PFun_slIsFeatureSupported* supported = nullptr;
    PFun_slGetFeatureRequirements* requirements = nullptr;
    PFun_slGetFeatureVersion* version = nullptr;
    PFun_slGetFeatureFunction* feature_function = nullptr;
    PFun_slGetNewFrameToken* frame_token = nullptr;
    PFun_slSetConstants* constants = nullptr;
    PFun_slSetTagForFrame* tag = nullptr;
    PFun_slEvaluateFeature* evaluate = nullptr;
    PFun_slFreeResources* free_resources = nullptr;
    PFun_slSetVulkanInfo* vulkan_info = nullptr;
    PFun_slDLSSSetOptions* dlss_options = nullptr;
    PFun_slDLSSDSetOptions* dlssd_options = nullptr;
    PFun_slReflexSetOptions* reflex_options = nullptr;
    PFun_slReflexSleep* reflex_sleep = nullptr;
    PFun_slPCLSetMarker* pcl_marker = nullptr;
};

// Streamline's state across the context's life: initialised (before the instance), the device given, which features
// loaded and supported.
struct SlState {
    SlFunctions functions;
    bool initialised = false;
    bool device_set = false;
    bool nvidia = false;
    bool dlss = false;
    bool ray_reconstruction = false;
    bool reflex_loaded = false; // Reflex and PCL asked for at slInit ([Graphics] reflex)
    bool reflex = false;        // Reflex supported on the device, its mode set
    std::string problem; // why it can't be used
    std::string version;
    // the frame being made: its index and token (streamline_frame_token below)
    uint32_t frame_index = 0;
    sl::FrameToken* token = nullptr;
};

SlState& streamline();

// A pointer of one type as another, through its address (a DLL's export, Streamline's function lookups, a Vulkan
// handle): the same bits.
template <typename To, typename From> To same_address(From from)
{
    return std::bit_cast<To>(std::bit_cast<std::uintptr_t>(from));
}

// Whether the frames share one token (Reflex running: its markers and DLSS's constants and tags must name the frame
// presented); and the frame's, made on first use and let go at its present (end_streamline_frame).
[[nodiscard]] bool streamline_frames_shared();
sl::FrameToken* streamline_frame_token();
void end_streamline_frame();
// The common constants of a frame from the upscaler's (DLSS's provider gives them), `reset` its history.
[[nodiscard]] sl::Constants streamline_constants(const Backend& state, const UpscaleFrame& frame, bool reset);
// An image as Streamline's resource (VK_IMAGE_LAYOUT_GENERAL).
[[nodiscard]] sl::Resource streamline_resource(const Image& image);
// (vulkan_reflex.cpp) Reflex's and PCL's functions looked up and their support asked, Reflex's mode (`asked`) set, once
// the device is given to Streamline - into `sl_state` (round FASTBOOT: the device set-up's copy, on its own thread).
void streamline_reflex_device_made(SlState* sl_state, const sl::AdapterInfo& adapter, Reflex asked);

} // namespace render::vulkan
#endif
