#pragma once

#include "engine/gfx/gpu_context.h"
#include "gpu_vulkan/gpu_vulkan.h"

// NOT ORIGINAL - NVIDIA Reflex low latency ([Graphics] reflex - gpu_vulkan.h's Reflex; docs/design/vulkan.md "Reflex"):
// Streamline's sl.reflex (with NVIDIA's NvLowLatencyVk.dll) and sl.pcl, loaded by the upscaler's Streamline
// (vulkan_upscale_dlss.cpp, vulkan_streamline.h) when reflex asks. A frame's start (GpuContext::latency_marker - the main
// loop's simulation start, also a render-only frame's) waits for Reflex's best time to begin; the markers time the
// simulation, the draws' recording and the present.
namespace render::vulkan {

// The setting while the backend's lock is held.
[[nodiscard]] Reflex reflex_locked();
// Whether Reflex runs on the device (asked for, and supported); without it the calls below do nothing.
[[nodiscard]] bool reflex_running();
// The frame's markers and Reflex's wait (GpuContext::latency_marker), and the present's (record_present).
void reflex_marker(GpuContext::LatencyMarker marker);
void reflex_present_marker(bool start);
// The frame presented (or given up): Streamline's frame token let go - the next frame takes a new one.
void reflex_frame_done();

} // namespace render::vulkan
