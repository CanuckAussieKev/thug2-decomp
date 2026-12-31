// NOT ORIGINAL - what a scene mesh was in its file, kept beside it (mesh_source.h).
#include "render_pc/mesh_source.h"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/smoothing_groups.h"
#include "engine/gfx/surface_material.h"
#include "formats/scene_format.h"

namespace render::mesh_source {

namespace {

constexpr uint32_t kFvfPositionMask = 0x400E;
constexpr uint32_t kFvfKnown = kFvfXyz | kFvfNormal | kFvfDiffuse | 0xF00U; // position, normal, colour, sets
constexpr uint32_t kFvfTexShift = 8;
constexpr uint32_t kFvfTexMask = 0xF;
constexpr uint32_t kMaxSets = 4;
constexpr uint32_t kPositionBytes = 12;
constexpr uint32_t kColourBytes = 4;
constexpr uint32_t kUvBytes = 8;

// The meshes' original strips, of those the load made again (original_strip).
std::unordered_map<const IndexBufferData*, std::vector<uint16_t>>& originals()
{
    static std::unordered_map<const IndexBufferData*, std::vector<uint16_t>> kept;
    return kept;
}

// the copied vertices' sources (remember_sources)
std::unordered_map<const IndexBufferData*, std::vector<smoothing::VertexSource>>& made_sources()
{
    static std::unordered_map<const IndexBufferData*, std::vector<smoothing::VertexSource>> kept;
    return kept;
}

// (round LV) the changed meshes' file vertices and made vertices' sources (remember_made)
struct Made {
    uint32_t original = 0;
    std::vector<smoothing::VertexSource> made;
};
std::unordered_map<const IndexBufferData*, Made>& made_vertices()
{
    static std::unordered_map<const IndexBufferData*, Made> kept;
    return kept;
}

} // namespace

bool layout_of(uint32_t fvf, const scene_format::MeshBody& body, smoothing::VertexLayout* out)
{
    if ((fvf & kFvfPositionMask) != kFvfXyz || (fvf & ~kFvfKnown) != 0U) {
        return false;
    }
    const uint32_t sets = (fvf >> kFvfTexShift) & kFvfTexMask;
    if (sets > kMaxSets) {
        return false;
    }
    uint32_t at = kPositionBytes;
    out->stride = body.stride;
    if ((fvf & kFvfNormal) != 0U) {
        if (core::at(body.offsets, 0) != at) {
            return false;
        }
        out->normal_offset = static_cast<int>(at);
        at += kPositionBytes;
    }
    if ((fvf & kFvfDiffuse) != 0U) {
        if (core::at(body.offsets, 1) != at) {
            return false;
        }
        out->colour_offset = static_cast<int>(at);
        at += kColourBytes;
    }
    if (sets > 0) {
        if (core::at(body.offsets, 2) != at) {
            return false;
        }
        out->uv_offset = static_cast<int>(at);
        out->uv_sets = sets;
        at += kUvBytes * sets;
    }
    return at == body.stride;
}

void remember_original(const IndexBufferData* drawn, std::vector<uint16_t> original)
{
    if (drawn != nullptr && !original.empty()) {
        originals()[drawn] = std::move(original);
    }
}

std::span<const uint16_t> original_strip(const IndexBufferData* drawn)
{
    const auto found = originals().find(drawn);
    return found == originals().end() ? std::span<const uint16_t>{} : std::span<const uint16_t>(found->second);
}

void remember_sources(const IndexBufferData* drawn, uint32_t vertex_count, std::vector<smoothing::VertexSource> sources)
{
    if (drawn != nullptr && !sources.empty() && sources.size() <= vertex_count) {
        made_sources()[drawn] = std::move(sources);
    }
}

std::span<const smoothing::VertexSource> sources_of(const IndexBufferData* drawn)
{
    const auto found = made_sources().find(drawn);
    return found == made_sources().end() ? std::span<const smoothing::VertexSource>{}
                                         : std::span<const smoothing::VertexSource>(found->second);
}

void remember_made(const IndexBufferData* drawn, uint32_t original, std::vector<smoothing::VertexSource> made)
{
    if (drawn != nullptr && original > 0 && !made.empty()) {
        made_vertices()[drawn] = Made{.original = original, .made = std::move(made)};
    }
}

MadeVertices made_of(const IndexBufferData* drawn)
{
    const auto found = made_vertices().find(drawn);
    return found == made_vertices().end() ? MadeVertices{}
                                          : MadeVertices{.original = found->second.original, .made = found->second.made};
}

void copy_original(const IndexBufferData* from, const IndexBufferData* to)
{
    const std::span<const smoothing::VertexSource> made = sources_of(from);
    if (!made.empty() && to != nullptr) {
        made_sources()[to] = std::vector<smoothing::VertexSource>(made.begin(), made.end());
    }
    if (const auto kept = made_vertices().find(from); kept != made_vertices().end() && to != nullptr) {
        Made copy = kept->second;
        made_vertices()[to] = std::move(copy);
    }
    const std::span<const uint16_t> original = original_strip(from);
    if (!original.empty() && to != nullptr) {
        originals()[to] = std::vector<uint16_t>(original.begin(), original.end());
    }
}

void forget_original(const IndexBufferData* drawn)
{
    if (!made_sources().empty()) {
        made_sources().erase(drawn);
    }
    if (!made_vertices().empty()) {
        made_vertices().erase(drawn);
    }
    if (!originals().empty()) {
        originals().erase(drawn);
    }
}

} // namespace render::mesh_source
