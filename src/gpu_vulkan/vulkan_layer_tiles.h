#pragma once

#include <cstdint>
#include <string_view>
#include <volk.h>

// NOT ORIGINAL - round U1 LAYERS (docs/design/render-unify.md section 3; docs/design/vulkan.md "Round U1 LAYERS"): the
// layered G-buffer's work lists. One lighting and denoising path runs on two layers of each pixel - layer 0, the nearest
// opaque surface (the prepass's depth), and layer 1, the nearest see-through surface in front of it (the front layer's
// depth, vulkan_front_layer.h) - each pass of ReSTIR DI, ReSTIR GI and the denoiser dispatched once a layer over that
// layer's list of 8 x 8 tiles: the same pipeline, the layer only choosing the images and buffers it binds and the list
// it runs over (tile classification - the compacted, indirect dispatch real-time denoisers and deferred renderers run
// their per-pixel work with: NVIDIA NRD's tiles, Frostbite's tiled deferred passes). Layer 0's list is every tile of the
// view; layer 1's the tiles that hold a layer-1 pixel (made each frame by the front layer's classification pass).
// A list's memory: a head - the indirect dispatch (x the tiles across the view, y the rows of the list, z 1) and its
// length - then one word a tile (its x | y << 16, in tiles from the view's corner). A work group's tile is entry
// y x across + x; past the length its group does nothing.
namespace render::vulkan {

struct Backend;

inline constexpr uint32_t kLayerTileSide = 8;      // (every listed pass: local_size 8 x 8)
inline constexpr VkDeviceSize kLayerTilesHead = 16; // (the head's four words, before the entries)

// A layer's list for this frame: the buffer (its indirect dispatch at offset 0) and its device address (the shaders'
// pass block). buffer VK_NULL_HANDLE: none.
struct LayerTiles {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
};

// The GLSL every listed pass includes (after GL_EXT_buffer_reference): layer_pixel(list address, out local) - the
// invocation's pixel of the view from the view's corner; false where its group is past the list's end.
[[nodiscard]] std::string_view layer_tiles_glsl();

// Layer 0's list: every tile of a view `width` x `height` (made again when the size changes; kept). False: it couldn't be
// made. The caller holds the lock.
bool all_tiles(Backend& state, uint32_t width, uint32_t height, LayerTiles* out);

// One listed pass recorded: its pipeline and descriptors bound by the caller, the dispatch the list's own.
void dispatch_layer(VkCommandBuffer commands, const LayerTiles& tiles);

// Released with ray tracing (the device idle). The caller holds the lock.
void release_layer_tiles(Backend& state);

} // namespace render::vulkan
