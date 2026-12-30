#pragma once

#include <cstdint>

// NOT ORIGINAL - (round LS) how many pipelines the device has made: graphics, compute and ray tracing alike, whichever
// pass makes them. A pipeline is made the first time something is drawn or traced with it (vulkan_pipelines.h, and each
// pass's own on its first use), so a frame that made none drew only from what was ready - the load's first frames make
// them while the loading screen stays over the picture (render_pc/load_cover.h).
//
// Counted where every pass's creation goes through: the device's creation calls (volk's device functions), wrapped once
// when the device is made - so no pass has to remember to count.
namespace render::vulkan {

// The device's creation calls wrapped to count (after volkLoadDevice; again for a new device - the count goes on).
void count_pipeline_creation();
// (round STUTTER) [debug] cold_shaders - a run whose shaders no cache knows, to measure what a first run after an update
// of the game or of the driver costs while playing (the device's compiles on the workers, the frames meanwhile). The
// device's own disk cache can't be turned off from here and is shared by every program, so it is never deleted for a
// test: instead each module handed to the device carries this run's own number in its header's generator word (a word
// no reader of the code looks at) - the same code, another module to a cache that goes by the module's bytes. The
// pipeline cache kept between runs is neither read nor written then (vulkan_pipelines.h CachePart); the SPIR-V and the
// levels' keys are, as after a driver update. Set before the device is made.
void set_cold_shaders(bool on);
[[nodiscard]] bool cold_shaders();
// Pipelines made so far (any thread).
[[nodiscard]] uint64_t pipelines_made();
// (round QUITNET) The time spent in the device's creation calls so far, any thread: compute pipelines' or the others'.
[[nodiscard]] double pipeline_seconds(bool compute);

} // namespace render::vulkan
