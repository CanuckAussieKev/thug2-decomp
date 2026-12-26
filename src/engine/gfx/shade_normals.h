#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/gfx/smooth_tess.h"

// NOT ORIGINAL - (round RAMP1) the shading normals of meshes that have none (docs/design/vulkan.md "Curves shaded by
// their curve").
//
// Most level meshes carry no vertex normals, so a surface was shaded by each triangle's own facing: a quarter pipe of
// eight strips showed eight bands of light. Here a scene's meshes get the normals their geometry describes, from the
// same smoothing groups that round the shape (smooth_tess.h `groups`: the crease angle, the prisms' rings), in two
// steps:
//
// 1. A mesh by itself (`analyse`, as its body is read): its groups; where one vertex is a corner of two groups (a hard
//    edge whose two sides share their vertices - a box, a kerb, the coping of a pipe) the vertex is repeated once a
//    further group, after the file's own vertices, and the strips are written again with each triangle naming its own
//    group's copy. The copies are the same vertex in everything but their index (position, colour, texture
//    coordinates), so whatever draws the mesh without normals draws the same picture. After it every vertex is in one
//    group: one normal a vertex is enough, and a made vertex (tessellation, relief) takes the blend of its sources'.
//
// 2. The scene as a whole (`scene_normals`, once its meshes are all read): positions welded over every mesh of one
//    space, so a curve that runs on from one mesh into the next (another sector, another material) is one curve - an
//    edge open in two meshes, their two faces the only ones on it, wound alike and under the crease angle, joins their
//    groups as an edge inside a mesh does. A group's normal is the sum of its faces' normals, each weighted by the
//    area of the flat piece of surface it belongs to (the faces joined across edges where they turn by under
//    kFlatDegrees - a floor, a deck, one strip of a pipe - however that piece is cut into triangles: a piece's weight
//    is shared out among its triangles at the place). So where a narrow strip meets a wide floor the floor stays flat
//    and the strip takes the bend; the two sides of a mesh's border get the same normal to the bit, since both read the
//    one group's sum.
//
// Not here: where the normals are kept and who reads them (render_pc/mesh_normals.h). Nothing in this file knows a
// level, a mesh's name or a material.
namespace render::shade_normals {

using Vec3 = std::array<float, 3>;

inline constexpr uint32_t kNone = 0xFFFFFFFFU;
inline constexpr float kFlatDegrees = 1.0F; // faces turning by less across a joined edge are one flat piece
// The furthest a curve's strips may stand off the round surface they are facets of (units, about inches; a strip of
// width w turning by t: w * t / 8), at the curve's median: past it the shape is one of flat faces. It decides what
// reads as a polygon; how far a light ray may start over a facet has its own bound (rt_brdf.h kMostLift).
inline constexpr float kMostGap = 6.0F;
inline constexpr uint32_t kMostVertices = 0xFFFF; // a mesh's vertices are counted in 16 bits (index 0xFFFF is not made)
inline constexpr uint32_t kMostIndices = 0xFFFF;  // ... and a strip's indices

// What a group's faces are weighted by. kFace is the rule; the other two are kept for the check program's comparison
// (tess_check: floor to quarter pipe, deck to coping, wall - bevel - wall, an even pipe, an uneven one).
enum class Weight : uint8_t {
    kFace,  // the area of the face's flat piece, shared out among its triangles at the place
    kAngle, // the triangle's corner angle (what smooth_tess rounds the shape by)
    kArc,   // sin(corner angle) / (the corner's two edge lengths): exact for points on a sphere (Max 1999)
};

struct Options {
    float crease_degrees = tess::kDefaultCreaseDegrees;
    float flat_degrees = kFlatDegrees;
    float most_gap = kMostGap;
    Weight weight = Weight::kFace;
};

// A mesh as the scene's pass needs it: its vertices' positions, its first strip's triangles (those with area) with each
// corner's group, and each vertex's one group when the mesh takes normals.
struct MeshShape {
    struct Triangle {
        std::array<uint32_t, 3> corner{};
        std::array<uint32_t, 3> group{};                      // the mesh's own numbering, 0 .. groups - 1
        std::array<uint32_t, 3> across{kNone, kNone, kNone};  // across each side: the triangle joined to it
        std::array<uint8_t, 3> faces{};                       // ... the mesh's faces on it (1: open)
    };
    std::vector<Vec3> positions;
    std::vector<Triangle> triangles;
    std::vector<uint32_t> vertex_group; // (a mesh that takes normals) each vertex's group; kNone: a corner of nothing
    uint32_t groups = 0;
    bool takes = false; // normals are made for it (else it is only a neighbour: a mesh with normals of its own)
    uint32_t space = 0; // meshes join only within one space (a scene's sectors without a hierarchy share one)
};

// Step 1's result. `changed`: vertices were repeated - `vertices` is the file's followed by the copies (`sources`: the
// vertex each copy repeats), `strips` every level of detail's strip written again. `refused`: the mesh would pass
// 65,535 vertices or a strip 65,535 indices - it is left as it was and takes no normals.
struct Split {
    bool changed = false;
    bool refused = false;
    std::vector<uint8_t> vertices;
    uint32_t vertex_count = 0;
    std::vector<std::vector<uint16_t>> strips;
    std::vector<uint16_t> sources;
};

// A mesh's groups (`shape`: filled, `takes` as asked unless refused or unreadable) and, when it is to take normals, its
// vertices repeated where two groups share one. `strips`: its levels of detail, the first what the groups are found on.
Split analyse(std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride,
              std::span<const std::span<const uint16_t>> strips, bool takes, const Options& options, MeshShape* shape);

// What the audit counts over a scene (tools and the check program; none of it decides anything).
struct Audit {
    static constexpr std::size_t kAngleBins = 18;  // 5 degrees each, 0 - 90
    static constexpr std::size_t kRatioBins = 3;   // the smaller flat piece's area over the larger: < 0.1, < 0.5, more
    static constexpr std::size_t kTiltBins = 5;    // a big flat piece's corner normal off its face: > 1, 3, 5, 10, 20
    uint32_t meshes = 0;
    uint32_t taking = 0;
    uint32_t vertices = 0;        // of the meshes that take normals
    uint32_t triangles = 0;
    // edges inside the groups (joined, turning by more than the flat angle) with a side that takes normals: every one
    // steps without normals; after, those whose two sides still shade apart at an end
    uint32_t curved_edges = 0;
    uint32_t curved_across_meshes = 0; // of them, between two meshes
    uint32_t still_stepping = 0;
    uint32_t beside_own_normals = 0;   // of those: the other side is a mesh with normals of its own
    // every edge of two faces with a side that takes normals, by its angle and the two flat pieces' areas: joined (flat
    // or a curve's), hard, or two flats meeting
    std::array<std::array<uint32_t, kRatioBins>, kAngleBins> joined{};
    std::array<std::array<uint32_t, kRatioBins>, kAngleBins> hard{};
    std::array<std::array<uint32_t, kRatioBins>, kAngleBins> ended{}; // under the crease angle, two flats meeting
    std::array<std::array<uint32_t, kRatioBins>, kAngleBins> faceted{}; // a strip's, its curve over the gap's bound
    // the strips' edges (curved or faceted) by their curve's median gap - up to each step, then over the last - and by
    // what they are: hollow and facing up (a pipe, a bowl), humped and facing up, upright (walls, towers), facing down
    static constexpr std::array<float, 11> kGapSteps{0.25F, 0.5F, 1.0F, 2.0F, 3.0F, 4.0F, 5.0F, 6.0F, 8.0F, 12.0F, 20.0F};
    static constexpr std::size_t kHollowUp = 0;
    static constexpr std::size_t kHumpedUp = 1;
    static constexpr std::size_t kUpright = 2;
    static constexpr std::size_t kDown = 3;
    static constexpr std::size_t kGapKinds = 4;
    std::array<std::array<uint32_t, kGapSteps.size() + 1>, kGapKinds> gaps{};
    // flat pieces of at least kBigArea: the largest angle a corner's normal leaves its face by, and how many faces pass
    // each step
    float big_tilt_degrees = 0.0F;
    std::array<uint32_t, kTiltBins> big_tilted{};
    uint32_t big_faces = 0;
    // the smooth surface's height over each face (rt_brdf.h smooth_height: the terminator's lifted ray start before its
    // bound) at the face's edge middles and centre: the largest, and how many faces pass 1 and 4 units
    float lift = 0.0F;
    uint32_t lift_over_1 = 0;
    uint32_t lift_over_4 = 0;
    // the faces that lead those two counts (a scene's own: not summed), for looking at them
    struct Face {
        float tilt_degrees = 0.0F;
        float lift = 0.0F;
        float piece_area = 0.0F;
        Vec3 centre{};
        Vec3 facing{};
    };
    static constexpr std::size_t kWorst = 8;
    std::vector<Face> most_tilted; // of the big flat pieces
    std::vector<Face> most_lifted;
    // hollow curves facing up (pipes, bowls) left faceted by the gap's bound, the nearest to it first: an edge's
    // middle, its turn (tilt_degrees) and its curve's median gap (lift)
    std::vector<Face> faceted_hollows;
    void add(const Audit& other);
};
inline constexpr float kBigArea = 10000.0F; // (square units: a piece 100 x 100)

// Step 2: each mesh's normals, a vertex each (empty for a mesh that takes none; zero for a vertex in no triangle).
std::vector<std::vector<Vec3>> scene_normals(std::span<const MeshShape> meshes, const Options& options,
                                             Audit* audit = nullptr);

} // namespace render::shade_normals
