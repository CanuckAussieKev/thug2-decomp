// NOT ORIGINAL - motion vectors for the upscaler (vulkan_motion.h; docs/design/vulkan.md "Upscaling").
#include "gpu_vulkan/vulkan_motion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/compiler.h"
#include "engine/gfx/gpu.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_matrix.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_pipelines.h"

namespace render::vulkan {

namespace {

constexpr std::size_t kWorldSlot = 0; // (GpuStateBlock::transforms: world, view, projection)
constexpr std::size_t kViewSlot = 1;
constexpr std::size_t kProjectionSlot = 2;
constexpr std::size_t kSide = 4;
// How close the sky's view's rotation is to the camera's to be taken as the same (it is made from the same frame by
// another sum: not bit for bit), and how near the origin its translation is.
constexpr float kRotationTolerance = 1.0e-4F;
constexpr float kOriginTolerance = 1.0e-3F;
constexpr double kSingular = 1.0e-30; // (a pivot this small: no inverse)

// (THUG2_FORCEINLINE: the products per draw left these as calls)
THUG2_FORCEINLINE float& cell(Float4x4& matrix, std::size_t row, std::size_t column)
{
    return core::at(matrix, (row * kSide) + column);
}
THUG2_FORCEINLINE float cell(const Float4x4& matrix, std::size_t row, std::size_t column)
{
    return core::at(matrix, (row * kSide) + column);
}

// The view's rotation alone (its translation row zeroed).
Float4x4 rotation_of(const Float4x4& view)
{
    Float4x4 rotation = view;
    for (std::size_t column = 0; column < 3; ++column) {
        cell(rotation, 3, column) = 0.0F;
    }
    return rotation;
}

// Whether `view` is `camera`'s rotation drawn from the origin (the sky's view).
bool is_rotation_of(const Float4x4& view, const Float4x4& camera)
{
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            if (std::fabs(cell(view, row, column) - cell(camera, row, column)) > kRotationTolerance) {
                return false;
            }
        }
    }
    for (std::size_t column = 0; column < 3; ++column) {
        if (std::fabs(cell(view, 3, column)) > kOriginTolerance) {
            return false;
        }
    }
    return true;
}

// The projection with this frame's jitter taken out (rt::jitter_projection's inverse).
Float4x4 unjittered(const Float4x4& projection, const Float4& jitter)
{
    Float4x4 result = projection;
    for (std::size_t row = 0; row < kSide; ++row) {
        cell(result, row, 0) -= core::at(jitter, 0) * cell(result, row, 3);
        cell(result, row, 1) -= core::at(jitter, 1) * cell(result, row, 3);
    }
    return result;
}

} // namespace

Float4x4 motion_multiply(const Float4x4& a, const Float4x4& b) { return matrix_product(a, b); }

bool motion_inverse(const Float4x4& matrix, Float4x4* inverse)
{
    // Gauss-Jordan with partial pivoting, in doubles
    std::array<std::array<double, 2 * kSide>, kSide> rows{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            core::at(core::at(rows, row), column) = cell(matrix, row, column);
        }
        core::at(core::at(rows, row), kSide + row) = 1.0;
    }
    for (std::size_t column = 0; column < kSide; ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < kSide; ++row) {
            if (std::fabs(core::at(core::at(rows, row), column)) > std::fabs(core::at(core::at(rows, pivot), column))) {
                pivot = row;
            }
        }
        const double lead = core::at(core::at(rows, pivot), column);
        if (std::fabs(lead) < kSingular) {
            return false;
        }
        std::swap(core::at(rows, pivot), core::at(rows, column));
        for (double& value : core::at(rows, column)) {
            value /= lead;
        }
        for (std::size_t row = 0; row < kSide; ++row) {
            if (row == column) {
                continue;
            }
            const double factor = core::at(core::at(rows, row), column);
            for (std::size_t k = 0; k < 2 * kSide; ++k) {
                core::at(core::at(rows, row), k) -= factor * core::at(core::at(rows, column), k);
            }
        }
    }
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            cell(*inverse, row, column) = static_cast<float>(core::at(core::at(rows, row), kSide + column));
        }
    }
    return true;
}

bool motion_wanted(const Backend& state, const Surface* colour, const Image* colour_image)
{
    const MotionVectors& motion = state.motion;
    return motion.active && colour != nullptr && colour == motion.target && colour_image != nullptr &&
           colour_image->samples == VK_SAMPLE_COUNT_1_BIT && motion.image.image != VK_NULL_HANDLE &&
           motion.image.extent.width == colour_image->extent.width &&
           motion.image.extent.height == colour_image->extent.height;
}

void fill_motion_uniforms(Backend& state, const GpuStateBlock& block, VertexUniforms* uniforms)
{
    MotionVectors& motion = state.motion;
    const Float4x4& world = core::at(block.transforms, kWorldSlot);
    const Float4x4& view = core::at(block.transforms, kViewSlot);
    const Float4x4& projection = core::at(block.transforms, kProjectionSlot);
    // the world: the key's the frame before
    Float4x4 world_before = world;
    if (motion.source.key != 0) {
        motion.worlds_now[motion.source.key] = world;
        if (const auto found = motion.worlds_before.find(motion.source.key); found != motion.worlds_before.end()) {
            world_before = found->second;
        }
    }
    // the view and the projection: the camera's the frame before, for the camera's own and its rotation (the sky)
    Float4x4 view_before = view;
    Float4x4 projection_before = unjittered(projection, motion.jitter);
    if (motion.now.known && motion.before.known) {
        if (view == motion.now.view) {
            view_before = motion.before.view;
            if (projection_before == motion.now.projection) {
                projection_before = motion.before.projection;
            }
        } else if (is_rotation_of(view, motion.now.view)) {
            view_before = rotation_of(motion.before.view);
        }
    }
    uniforms->previous_clip = motion_multiply(motion_multiply(world_before, view_before), projection_before);
    uniforms->motion_jitter = motion.jitter;
    ++motion.draws;
}

bool begin_motion(Backend& state, const rt::ViewDrawn& view, const Image& colour, Extent output)
{
    MotionVectors& motion = state.motion;
    motion.active = false;
    motion.resolve = false;
    // the motion attachment, the target's size
    constexpr VkImageUsageFlags kMotionUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    Image& image = motion.image;
    if (image.image == VK_NULL_HANDLE || image.format != kMotionFormat || image.extent.width != colour.extent.width ||
        image.extent.height != colour.extent.height) {
        retire_image(state, &image);
        const ImageRequest request{.format = kMotionFormat,
                                   .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                                   .extent = colour.extent,
                                   .levels = 1,
                                   .samples = VK_SAMPLE_COUNT_1_BIT,
                                   .usage = kMotionUsage,
                                   .alpha_one = false};
        if (!state.memory.create_image(request, &image)) {
            return false;
        }
        image.resting = VK_IMAGE_LAYOUT_GENERAL;
        prepare_image(state, &image);
    }
    // the frame before's cameras, worlds and vertices (once a frame)
    if (motion.frame != state.frame || !motion.now.known) {
        // (round RR1) ... where they ARE the frame before's. A view whose motion wasn't begun in the frame before - the
        // upscaler's first scaled view after a setting changed (its view before, drawn whole, is no longer begun as its
        // own), the first view after frames without one - has no camera and no worlds before: the last ones kept, however
        // old, would be read as this frame's motion.
        const bool before_known = motion.now.known && motion.frame + 1 == state.frame;
        motion.before = before_known ? motion.now : MotionCamera{};
        motion.worlds_before.swap(motion.worlds_now);
        motion.worlds_now.clear();
        motion.vertices_before.swap(motion.vertices_now);
        motion.vertices_now.clear();
        if (!before_known) {
            motion.worlds_before.clear();
            motion.vertices_before.clear();
        }
        motion.frame = state.frame;
    }
    constexpr float kTwo = 2.0F; // (clip space: 2 across)
    const uint32_t width = std::max(core::at(view.rect, 2), 1U);
    const uint32_t height = std::max(core::at(view.rect, 3), 1U);
    motion.jitter = {kTwo * core::at(view.jitter, 0) / static_cast<float>(width),
                     -kTwo * core::at(view.jitter, 1) / static_cast<float>(height), 0.0F, 0.0F};
    motion.output_scale = {static_cast<float>(output.width) / static_cast<float>(width),
                           static_cast<float>(output.height) / static_cast<float>(height)};
    motion.now.known = true;
    Float4x4 view_matrix{};
    Float4x4 projection{};
    for (std::size_t row = 0; row < kSide; ++row) {
        for (std::size_t column = 0; column < kSide; ++column) {
            cell(view_matrix, row, column) = core::at(core::at(view.camera.view, row), column);
            cell(projection, row, column) = core::at(core::at(view.camera.projection, row), column);
        }
    }
    motion.now.view = view_matrix;
    motion.now.projection = unjittered(projection, motion.jitter);
    if (!motion.before.known) {
        motion.before = motion.now;
    }
    motion.target = core::at(state.targets, 0);
    motion.depth = state.depth;
    motion.fresh = true;
    motion.active = true;
    motion.source = {};
    return true;
}

void scale_pre_transformed(const Backend& state, VertexUniforms* uniforms)
{
    core::at(uniforms->pixel, 0) /= core::at(state.motion.output_scale, 0);
    core::at(uniforms->pixel, 1) /= core::at(state.motion.output_scale, 1);
}

std::pair<VkBuffer, VkDeviceSize> previous_vertices(Backend& state, const DrawCall& call)
{
    MotionVectors& motion = state.motion;
    const std::pair<VkBuffer, VkDeviceSize> own{call.vertex_buffer, call.vertex_offset};
    if (motion.source.key == 0) {
        return own;
    }
    // (noted where the draw is given: a draw kept for the shading and recorded again there finds its buffer's current
    // version another body's by then - it was noted when it was kept. Vertices from memory are the ring's: gone with
    // their frame, not noted)
    Buffer* const source = core::at(state.streams, 0).buffer;
    if (source != nullptr && state.buffers.contains(source) && !source->versions.empty()) {
        BufferVersion& version = core::at(source->versions, source->current);
        if (version.memory.buffer == call.vertex_buffer) {
            // (the next frame's draw of this key reads them: a discard doesn't hand their memory out until that frame
            // is over)
            version.held_frame = std::max(version.held_frame, state.frames.frame() + 1);
            motion.vertices_now[motion.source.key] = {
                .owner = source, .buffer = call.vertex_buffer, .offset = call.vertex_offset, .stride = call.stride};
        }
    }
    const auto found = motion.vertices_before.find(motion.source.key);
    if (found == motion.vertices_before.end() || found->second.stride != call.stride) {
        return own;
    }
    return {found->second.buffer, found->second.offset};
}

void motion_forget_buffer(MotionVectors* motion, const Buffer* buffer)
{
    const auto of_buffer = [buffer](const auto& kept) { return kept.second.owner == buffer; };
    std::erase_if(motion->vertices_now, of_buffer);
    std::erase_if(motion->vertices_before, of_buffer);
}

} // namespace render::vulkan
