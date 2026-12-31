#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// NOT ORIGINAL - a mesh's smoothing groups (docs/design/vulkan.md "Curves shaded by their curve"): which of its faces
// are one curved surface, found from the geometry alone - what the shading normals of a mesh without normals are made
// from (engine/gfx/shade_normals.h) - and the small types the passes over a mesh's vertices share.
//
// An edge joins its two faces when exactly two triangles of the mesh are on it, wound the same way, and
// - they meet at under the crease angle; or
// - they are sides of a long thin prism (rails, pipes, poles of 5 - 7 sides: 51 - 72 degrees between sides, over the
//   crease angle): both faces parallel to the edge, the edge at least twice as long as they are wide, they alike in width
//   and at most 16 units wide, and across each face the next edge parallel to it such an edge too, at an angle within
//   10 degrees (a ring of equal sides - a kerb's or a roof's profile isn't).
// A box's corners (90 degrees), boundaries and edges with three or more faces on them are hard.
namespace render::smoothing {

// A vertex's layout: three floats of position at 0; the rest optional (offset -1: none).
struct VertexLayout {
    uint32_t stride = 0;
    int normal_offset = -1; // three floats, renormalised when blended
    int colour_offset = -1; // four bytes, each blended
    int uv_offset = -1;     // `uv_sets` pairs of floats, each blended
    uint32_t uv_sets = 0;
};

// A made vertex's sources: the earlier vertices it is blended from (`count` of them), and their weights.
struct VertexSource {
    std::array<uint16_t, 3> from{};
    std::array<float, 3> weight{};
    uint8_t count = 0;
};

constexpr float kDefaultCreaseDegrees = 50.0F;

// A strip's triangles in drawing order and winding (odd ones turned round, as Direct3D draws them), the degenerate
// ones left out.
std::vector<std::array<uint16_t, 3>> strip_triangles(std::span<const uint16_t> strip);

// Each triangle of the strip that names three different vertices, in the strip's order and drawn winding.
struct Grouping {
    static constexpr uint32_t kNone = 0xFFFFFFFFU;
    struct Triangle {
        std::array<uint16_t, 3> corner{};
        uint32_t at = 0;                // where in the strip it starts
        bool degenerate = false;        // no area, or two corners at one place: in no group, on no edge
        std::array<uint32_t, 3> group{}; // each corner's group: a number shared by the corners joined at that place
        // each side (corner k to k + 1): the faces of the mesh on it (1: open; 3: three or more), the triangle it is
        // joined to across it (kNone: hard, open or crowded), and whether a prism's ring joined it
        std::array<uint8_t, 3> faces{};
        std::array<uint32_t, 3> across{kNone, kNone, kNone};
        std::array<bool, 3> prism{};
    };
    bool readable = false; // false: the mesh can't be read (positions of three floats at 0, a strip of them)
    std::vector<Triangle> triangles;
};
Grouping groups(std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride,
                std::span<const uint16_t> strip, float crease_degrees);

} // namespace render::smoothing
