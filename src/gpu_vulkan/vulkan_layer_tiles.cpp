// NOT ORIGINAL - round U1 LAYERS: the layers' work lists (vulkan_layer_tiles.h).
#include "gpu_vulkan/vulkan_layer_tiles.h"

#include <cstdint>
#include <cstring>
#include <vector>
#include <volk.h>

#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_memory.h"

namespace render::vulkan {

namespace {

constexpr const char* kTilesGlsl = R"(
// (round U1 LAYERS - vulkan_layer_tiles.h) a layer's list of 8 x 8 tiles: its indirect dispatch (x the tiles across, y
// the list's rows), its length, then a word a tile (x | y << 16)
layout(buffer_reference, buffer_reference_align = 16, scalar) readonly buffer LayerTileList {
    uvec4 head;
    uint tiles[];
};
// The invocation's pixel of the view (from the view's corner) in the layer's list `list` (a device address); false where
// its work group lies past the list's end (the whole group: uniform)
bool layer_pixel(uvec2 list, out ivec2 local)
{
    LayerTileList l = LayerTileList(list);
    uvec4 head = l.head;
    uint index = gl_WorkGroupID.y * head.x + gl_WorkGroupID.x;
    if (index >= head.w) {
        local = ivec2(-1);
        return false;
    }
    uint t = l.tiles[index];
    local = ivec2(int(t & 0xFFFFu), int(t >> 16)) * 8 + ivec2(gl_LocalInvocationID.xy);
    return true;
}
)";

struct TilesState {
    DeviceBuffer all;
    uint32_t across = 0;
    uint32_t rows = 0;
};

TilesState& tiles_state()
{
    static TilesState made;
    return made;
}

} // namespace

std::string_view layer_tiles_glsl() { return kTilesGlsl; }

bool all_tiles(Backend& state, uint32_t width, uint32_t height, LayerTiles* out)
{
    TilesState& own = tiles_state();
    const uint32_t across = (width + kLayerTileSide - 1) / kLayerTileSide;
    const uint32_t rows = (height + kLayerTileSide - 1) / kLayerTileSide;
    if (across == 0 || rows == 0) {
        return false;
    }
    if (own.all.buffer == VK_NULL_HANDLE || own.across != across || own.rows != rows) {
        retire_buffer(state, &own.all);
        const VkDeviceSize bytes = kLayerTilesHead + (VkDeviceSize{across} * rows * sizeof(uint32_t));
        if (!state.memory.create_buffer(bytes,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                        BufferPlace::kUpload, &own.all) ||
            own.all.mapped == nullptr || own.all.address == 0) {
            own.all = DeviceBuffer{};
            return false;
        }
        // (every tile in the view's order: the same work groups and pixels the 2D dispatch over the view had)
        std::vector<uint32_t> words;
        words.reserve(4 + (static_cast<std::size_t>(across) * rows));
        words.insert(words.end(), {across, rows, 1U, across * rows});
        for (uint32_t y = 0; y < rows; ++y) {
            for (uint32_t x = 0; x < across; ++x) {
                words.push_back(x | (y << 16U));
            }
        }
        std::memcpy(own.all.mapped, words.data(), words.size() * sizeof(uint32_t));
        own.across = across;
        own.rows = rows;
    }
    *out = {.buffer = own.all.buffer, .address = own.all.address};
    return true;
}

void dispatch_layer(VkCommandBuffer commands, const LayerTiles& tiles) { vkCmdDispatchIndirect(commands, tiles.buffer, 0); }

void release_layer_tiles(Backend& state)
{
    TilesState& own = tiles_state();
    if (own.all.buffer != VK_NULL_HANDLE) {
        state.memory.destroy_buffer(&own.all);
    }
    own = TilesState{};
}

} // namespace render::vulkan
