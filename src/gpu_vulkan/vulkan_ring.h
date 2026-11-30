#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <source_location>
#include <span>
#include <vector>
#include <volk.h>

#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_memory.h"

// NOT ORIGINAL - the ring the draws from memory copy their vertices and indices into (Gpu::draw_from_memory /
// draw_indexed_from_memory, Direct3D 9's DrawPrimitiveUP / DrawIndexedPrimitiveUP; docs/design/vulkan.md, V6): per frame
// in flight a buffer the processor writes and the device reads, used from the start each frame. When a frame needs more
// than its buffer holds, a buffer twice the size takes its place and the old one is kept until that frame comes round
// again (the device may still read it).
namespace render::vulkan {

// (round SLOT) What hands a ring's frame its slot: asked before each copy, so nothing is written into a frame in flight's
// buffer before that frame's slot has been waited for (Frames: the frame-latency wait - vulkan_frames.h wait_for_slot).
class SlotGate {
public:
    virtual void slot_needed(std::source_location where) = 0;

protected:
    SlotGate() = default;
    ~SlotGate() = default;
    SlotGate(const SlotGate&) = default;
    SlotGate& operator=(const SlotGate&) = default;
    SlotGate(SlotGate&&) = default;
    SlotGate& operator=(SlotGate&&) = default;
};

// Where a copy went: the buffer, the offset, and the bytes (the processor's view of them).
struct RingSpan {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    std::span<uint8_t> bytes;
};

class UploadRing {
public:
    static constexpr VkDeviceSize kFirstBytes = 1U << 20U; // each frame's buffer to begin with
    static constexpr VkBufferUsageFlags kDrawUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    UploadRing() = default;
    UploadRing(const UploadRing&) = delete;
    UploadRing& operator=(const UploadRing&) = delete;
    UploadRing(UploadRing&&) = delete;
    UploadRing& operator=(UploadRing&&) = delete;
    ~UploadRing() = default;

    // The draws' ring (vertices, indices, uniform blocks), or with `usage` another kind (the uploads' staging).
    bool init(Memory* memory, VkBufferUsageFlags usage = kDrawUsage);
    void shutdown();
    // The next frame in flight's buffer, from its start (its earlier frame has been waited for).
    void begin_frame(uint32_t frame);
    // (round SLOT) The gate asked before each copy (null: none - a ring of a check program's own).
    void set_gate(SlotGate* gate) { gate_ = gate; }
    // Room for `bytes` at a multiple of `alignment`, the bytes copied in; none when the memory ran out. The gate asked
    // first (`where`: the caller, for its check).
    std::optional<RingSpan> copy(std::span<const uint8_t> bytes, VkDeviceSize alignment,
                                 std::source_location where = std::source_location::current());
    // The current frame's buffer and how much of it is used (for the checks).
    [[nodiscard]] VkDeviceSize used() const { return used_; }
    [[nodiscard]] VkDeviceSize capacity() const;

private:
    struct FrameBuffers {
        DeviceBuffer buffer;
        std::vector<DeviceBuffer> retired; // outgrown this frame: released when the frame comes round again
    };
    Memory* memory_ = nullptr;
    SlotGate* gate_ = nullptr; // (round SLOT)
    VkBufferUsageFlags usage_ = kDrawUsage;
    std::array<FrameBuffers, Context::kFramesInFlight> frames_{};
    uint32_t frame_ = 0;
    VkDeviceSize used_ = 0;
};

} // namespace render::vulkan
