#pragma once

// NOT ORIGINAL - decals and clutter: the wear and the small things a lived-in place has, laid over a level's surfaces
// ([Graphics] rt_decals, clutter; docs/design/vulkan.md "Decals and clutter"). API-neutral, like the grass (grass.h):
// render_pc reads the loaded world's collision and its rails (scatter_world.h) and hands the result to a Sink - the
// Vulkan Gpu's scatter passes (gpu_vulkan/vulkan_scatter.h), installed while either setting is on. Direct3D 9 installs
// none: nothing is gathered or drawn there.
//
// Everything is read from the collision - the terrain each face's wheels sound on (engine/sound/surface_kind.h), its
// flags, its shape - and the level's grind rails, and placed by hashes of the faces' corners, the item's number and
// the seed (the level's): the same decals and clutter every run, whatever order the sectors load in.
//
// The decals (flat marks laid over the surface as layers of their own material - round DB, kDecalTile's comment;
// visual only):
//   - on flat ground (normal y >= kFlatUp): asphalt gets cracks, oil spots, tyre marks, stains and wet patches;
//     concrete (smooth, rough, wet, and the levels' default terrain) stains, gum, cracks and wet patches; paving
//     (sidewalk, tiles) gum, stains and cracks; brick and rock floors stains; dirt wet patches. Wet patches sit in dips
//     (the ground round them no lower, some of it higher) or in the gutter by a kerb; nothing on grass, gravel, metal,
//     wood, water, ice, snow, glass;
//   - at the foot of a wall (normal y within kWallUp of level) of brick, rock, concrete or the default terrain that
//     stands on flat ground: grime, darkest at the ground, fading up with drips.
//   Each decal is a quad on its face's plane cut to the faces of the same plane and surface it overlaps (seams between
//   coplanar triangles don't cut it; an edge - a kerb's lip, a step - does): triangles in the decal's coordinates.
//
// The clutter (small instanced props - visual only, no collision):
//   - leaves and litter (paper scraps, cans) on hard ground within kNearWall of where a wall or a kerb rises (more the
//     nearer, more in corners), leaves also scattered on grass and dirt;
//   - weeds at the very foot of walls and kerbs (within kWeedReach) and on dirt;
//   - pebbles on dirt and gravel.
//   (Round W2) Leaves and paper are brought by the wind: one is kept where the level's air transport (air_volume.h) says
//   the wind reaches, as often as its share there (none in a closed room, a few inside a doorway, all in the open); a weed
//   grows where the sky's rain and light reach, as often as their share. Cans and pebbles keep their own rules (people
//   drop cans anywhere; pebbles lie where the ground is gravel or dirt). Without a volume every place is open air.
//
// Skate lines are kept clear (decals and clutter alike): nothing within kRampReach of a ramp, quarter pipe, bank or vert
// face (a face neither flat nor a wall, or flagged vert - a slope of dirt, gravel or grass is a hillside, not a ramp),
// nothing within kDropReach of an edge that drops away (a ledge
// top, a stair tread, a kerb's top, a platform's edge), nothing within kRailReach of a grind rail (seen from above,
// from kRailBelow under it to kRailAbove over it), nothing under anything (a face kCoverFloor - kCoverReach above it:
// a ramp, a bench, a table), nothing on a raised platform (the ground followed out from it - up slopes, down slopes -
// ends in a drop of more than kDropDepth, or over nothing, within 160 units in at least six of eight ways: a wide
// ledge's, a box's or a planter's top); clutter also never at the foot of stairs (a low rise with
// another rise beyond it).
// Steep faces get no ground decals and no clutter.

#include <array>
#include <bit>
#include <functional>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/gfx/air_volume.h"

namespace render::scatter {

using Vec3 = std::array<float, 3>;

inline constexpr float kTileSize = 512.0F;   // a tile's side (world units: inches)
inline constexpr float kFlatUp = 0.96F;      // ground: its normal's y at least this
inline constexpr float kWallUp = 0.25F;      // a wall: its normal's y within this of level
inline constexpr float kNearWall = 30.0F;    // leaves and litter this near a rise
inline constexpr float kWeedReach = 8.0F;    // weeds this near a rise
inline constexpr float kLeastRise = 3.0F;    // a rise (a kerb at least)
inline constexpr float kLowRise = 12.0F;     // a rise lower than this may be a stair's riser
inline constexpr float kStairLook = 20.0F;   // ... a stair when another rise is this near beyond its top
inline constexpr float kRampReach = 40.0F;   // nothing this near a ramp, a quarter pipe, a bank, a vert face
inline constexpr float kRampHeight = 48.0F;  // (a ramp's part from just below to this far above the point)
inline constexpr float kDropReach = 20.0F;   // nothing this near an edge that drops away
inline constexpr float kDropDepth = 3.0F;    // (an edge drops at least this)
inline constexpr float kRailReach = 30.0F;   // nothing this near a grind rail (across, seen from above) ...
inline constexpr float kRailBelow = 12.0F;   // ... from this far below it ...
inline constexpr float kRailAbove = 72.0F;   // ... to this far above it (a rail this high over the ground counts)
inline constexpr float kCoverFloor = 0.5F;   // a face this far above a point (or more) and ...
inline constexpr float kCoverReach = 120.0F; // ... at most this far covers it
inline constexpr float kLeastDensity = 0.1F;
inline constexpr float kMostDensity = 4.0F;
inline constexpr std::size_t kMostItems = 1000000;         // clutter (beyond: the density lowered, logged)
inline constexpr std::size_t kMostDecalVertices = 3000000; // decals' (beyond: no more decals, logged)

// A collision face's surface, from its terrain.
enum class Surface : uint8_t {
    kOther,    // metal, wood, glass, water, ice, snow, carpet...: nothing on it, nothing at its foot
    kAsphalt,  // ASPHALT
    kConcrete, // CONCSMOOTH, CONCROUGH, WETCONC, DEFAULT (the levels' commonest: their concrete and paint)
    kPaving,   // SIDEWALK, TILE
    kBrick,    // BRICK, ROCK
    kDirt,     // DIRT, DIRTPACKED, SAND
    kGravel,   // GRAVEL
    kGrass,    // GRASS, GRASSDRIED
    kCount,
};
inline constexpr std::size_t kSurfaceCount = static_cast<std::size_t>(Surface::kCount);
// The surface a terrain's name gives (TERRAIN_ASPHALT...; anything else: kOther).
[[nodiscard]] Surface surface_of_terrain(const std::string& name);

struct Face {
    std::array<Vec3, 3> corners{}; // world (y up)
    Surface surface = Surface::kOther;
    bool vert = false; // flagged vert (a quarter pipe's face): a skate line
};

// A grind rail's segment (its two nodes, world), or a lone node (a == b).
struct Rail {
    Vec3 a{};
    Vec3 b{};
};

// --- decals --------------------------------------------------------------------------------------------------------

enum class DecalKind : uint8_t {
    kCrack,
    kStain,
    kOil,
    kTyre,
    kGum,
    kWet,
    kGrime,
    kCount,
};
inline constexpr std::size_t kDecalKinds = static_cast<std::size_t>(DecalKind::kCount);
inline constexpr uint32_t kDecalVariants = 4; // the art's versions of each kind (the atlas's columns)

// A decal vertex as the GPU reads it (24 bytes): where, its place in the decal (0 - 1 across, 0 - 1 along/up), and
// packed - bits 0-3 the kind, 4-5 the variant, 8-15 its opacity (/255); the rest 0. (No distance fade: a decal is drawn
// wherever it is seen, a far one resolved by its atlas's mips like any texture - vulkan_scatter.h.)
struct DecalVertex {
    Vec3 position{};
    std::array<float, 2> uv{};
    uint32_t packed = 0;
};
inline constexpr std::size_t kDecalVertexBytes = 24;
static_assert(sizeof(DecalVertex) == kDecalVertexBytes, "the decal shaders' vertex");

// A placed decal (the log's and the check's): its centre, kind, size (across, along), the face it was put on, and its
// triangles [first_vertex, first_vertex + vertex_count) (in its tile's run).
struct Decal {
    Vec3 centre{};
    Vec3 normal{};
    DecalKind kind = DecalKind::kStain;
    uint8_t variant = 0;
    std::array<float, 2> size{};
    uint32_t face = 0;
    uint32_t first_vertex = 0;
    uint32_t vertex_count = 0;
};

// --- clutter -------------------------------------------------------------------------------------------------------

enum class ItemKind : uint8_t {
    kLeaf,
    kPaper,
    kCan,
    kWeed,
    kPebble,
    kCount,
};
inline constexpr std::size_t kItemKinds = static_cast<std::size_t>(ItemKind::kCount);

// An item as the GPU reads it (32 bytes): its root, packed - bits 0-7 its rank (the level-of-detail order), 8-11 the
// kind, 12-15 a variant, 16-23 the way it faces (turns / 256), 24-31 a hash for its colour -, its size (world units: the
// mesh's scale), its tilt (radians, about its own across), and two spare words.
struct Item {
    Vec3 root{};
    uint32_t packed = 0;
    float size = 0.0F;
    float tilt = 0.0F;
    std::array<uint32_t, 2> spare{};
};
inline constexpr std::size_t kItemBytes = 32;
static_assert(sizeof(Item) == kItemBytes, "the clutter shaders' item");
inline constexpr uint32_t kItemKindShift = 8;
inline constexpr uint32_t kItemVariantShift = 12;
inline constexpr uint32_t kItemFacingShift = 16;
inline constexpr uint32_t kItemHashShift = 24;

// A tile: its decal vertices and items (each in its own arrays: first, count - the items in rank order) and its box.
struct Tile {
    std::array<float, 3> low{};
    std::array<float, 3> high{};
    uint32_t first_vertex = 0;
    uint32_t vertex_count = 0;
    uint32_t first_item = 0;
    uint32_t item_count = 0;
};

// Why candidates were turned away (the log's and the check's).
struct Rejected {
    uint32_t covered = 0;
    uint32_t ramp = 0;
    uint32_t drop = 0;
    uint32_t rail = 0;
    uint32_t stairs = 0;
    uint32_t far_from_wall = 0; // (clutter on hard ground: no rise near enough)
    uint32_t no_air = 0;        // (round W2: leaves and paper the wind doesn't bring, weeds without sky)
    uint32_t no_dip = 0;        // (a wet patch: not in a dip)
};

struct Scatter {
    uint64_t serial = 0; // a new number per scatter made
    uint32_t seed = 0;
    float decal_density = 0.0F;              // what it was made at (0: no decals)
    float clutter_density = 0.0F;            // (0: no clutter)
    std::vector<DecalVertex> decal_vertices; // triangle lists, by tile
    std::vector<Decal> decals;
    std::vector<Item> items; // by tile, each tile's in rank order
    std::vector<Tile> tiles;
    std::array<uint32_t, kDecalKinds> decals_of{};
    std::array<uint32_t, kItemKinds> items_of{};
    std::array<uint32_t, kSurfaceCount> faces_of{}; // (the faces read, by surface)
    uint32_t rails = 0;
    Rejected decal_rejected;
    Rejected item_rejected;
    bool items_capped = false;
    bool decals_capped = false;
};

struct Input {
    std::span<const Face> faces;
    std::span<const Rail> rails;
    uint32_t seed = 0;            // the level's (its name's checksum): another level, other placements
    float decal_density = 0.0F;   // 0: none; else kLeastDensity - kMostDensity
    float clutter_density = 0.0F; // likewise
    // (round W2) the level's air transport (null: every place open air) - (round FASTBOOT) asked for once, when the
    // clutter is laid: it may still be being made while the decals are, and is waited for then (unset: open air)
    std::function<std::shared_ptr<const air::Volume>()> air;
};

// The decals and clutter of `input` (the same input: the same result, byte for byte).
[[nodiscard]] Scatter make_scatter(const Input& input);

// Whether a point on the ground would be a skate line's (the placement's rules - the check's question): within reach
// of a ramp, an edge that drops, a rail, or covered. `faces` / `rails` as given to make_scatter.
struct Placement {
    bool flat = false;
    bool covered = false;
    bool ramp = false;
    bool drop = false;
    bool rail = false;
    float rise_distance = -1.0F; // the nearest rise's distance (-1: none within kNearWall)
};
[[nodiscard]] Placement placement_at(std::span<const Face> faces, std::span<const Rail> rails, const Vec3& point);

// --- the art (procedural: nothing fetched, nothing third-party) ---------------------------------------------------

// The decals' atlas: kDecalVariants columns x kDecalKinds rows of kDecalTile squares, RGBA8 - rgb the mark's own
// colour (display-encoded, as the game's textures are), a its coverage (0: untouched); row k is DecalKind k (each row's
// art drawn for its kind's shape: a tyre mark's runs along v). The same bytes every time.
// (Round DB) A mark is a layer of its own material laid over the surface's before the surface is lit - the deferred
// decal's model (UE's DBuffer decals, RTX Remix's decal textures; gpu_vulkan/vulkan_scatter.h): a pigment layer (oil,
// rubber, gum, grit, a dried stain, grime) takes the surface's albedo toward its colour by its coverage, its roughness
// and F0 toward its kind's (decal_material); the wet patch is water in the surface (no colour of its own: it darkens
// the albedo by its colour's luminance - the art's darkening of a wet patch - and takes the roughness and F0 toward
// still water's by its coverage). Where nothing lights a surface per pixel (no ray tracing, no relit level) the mark
// multiplies the lit colour by mix(1, its colour, its coverage) - the same as before for one mark.
// Art over art inside a tile composes as layers do: coverage a = 1 - (1 - a1)(1 - a2), colour the premultiplied sum
// (ArtTile::paint).
inline constexpr uint32_t kDecalTile = 256;
inline constexpr uint32_t kAtlasWidth = kDecalTile * kDecalVariants;
inline constexpr uint32_t kAtlasHeight = kDecalTile * static_cast<uint32_t>(kDecalKinds);
[[nodiscard]] std::vector<uint8_t> make_decal_atlas();
// The decals' atlas's mip `level` (1 the first below it) from its first level (RGBA8 rows, `width` x `height`): each
// texel the alpha-weighted mean of the 2^level square under it (rgb the mean of rgb x alpha over the mean alpha; alpha
// its mean), made from the first level so the rounding is a level's own - the mark the pass multiplies in
// (mix(1, rgb, alpha)) averaged as the light it takes away. A cell's texels never mix with another's (cells are
// kDecalTile, a power of two).
[[nodiscard]] std::vector<uint8_t> decal_atlas_mip(std::span<const uint8_t> texels, uint32_t width, uint32_t height,
                                                   uint32_t level);
// The atlas and every mip of it, the first level first, down to a cell a texel.
inline constexpr auto kAtlasLevels = static_cast<uint32_t>(std::bit_width(kDecalTile));
[[nodiscard]] std::vector<std::vector<uint8_t>> make_decal_atlas_levels();
// NOT ORIGINAL - (round QUITNET) the atlas painted ahead on a thread of its own, its mips too
// (make_decal_atlas_levels: ~0.9 s, a pure function
// of nothing - the art's seeds are fixed), begun at start-up so the first frame that lays decals doesn't paint it; and
// that atlas taken (waited for if still being painted - painted now if never begun; once: a second call paints again).
void begin_decal_atlas();
[[nodiscard]] std::vector<std::vector<uint8_t>> take_decal_atlas();

// (round DB) A decal kind's layer: what it is (a pigment over the surface, or water in it), its F0 and its roughness
// (perceptual, as the material table's - rt_material_table.h) - one rule, no per-decal values:
//   crack, grime: grit / dirt - the table's ground; stain: a dried residue - the table's ground; oil: a film of motor
//   oil (refractive index 1.47, F0 0.036) levelled smooth over the asphalt's grain - roughness 0.3; tyre, gum: rubber
//   (the table's: index 1.52, roughness 0.75); wet: still water (engine/gfx/rain.h - the puddles' and the rain's own,
//   kWaterRoughness, water_f0()).
enum class DecalLayer : uint8_t { kPigment, kWater };
struct DecalMaterial {
    DecalLayer layer = DecalLayer::kPigment;
    float f0 = 0.04F;
    float roughness = 0.5F;
};
[[nodiscard]] DecalMaterial decal_material(DecalKind kind);
inline constexpr float kOilIndex = 1.47F;     // motor oil's refractive index
inline constexpr float kOilRoughness = 0.3F;  // a film levelled over the asphalt's grain (its tips poke through)

// The clutter's meshes: kMeshVertices vertices each (a triangle list; unused ones collapse to the origin), by ItemKind:
// x, y, z in a unit item (y up, its root at 0) and the vertex's shade (0 - 1: the mesh's own light - a leaf's veins, a
// can's rim), then the normal and the part (0: body, 1: a second colour - a can's label, a weed's flower).
inline constexpr uint32_t kMeshVertices = 48;
struct MeshVertex {
    std::array<float, 4> position{}; // x, y, z, shade
    std::array<float, 4> normal{};   // x, y, z, part
};
[[nodiscard]] std::vector<MeshVertex> make_meshes();

// --- the clutter in the rays (round PG; scatter_rays.cpp) ------------------------------------------------------------
// The clutter is an instanced mesh in the ray-traced scene as in the raster (UE's instanced static meshes, RTX Remix's
// instances): one bottom-level structure per item kind's part (kRayParts: each kind's body; a can's printed label its
// own), an instance per item the raster draws from the first view (at least kClutterLeastPixels tall there, at any
// distance - round NOCULL: nothing is culled by distance) - an occluder for the light rays and a surface for the secondary rays; never
// a camera ray's (rt::kDrawnApart). Its proxy for the rays: the item's mesh as the raster places it - its tilt, turn,
// size and a pebble's own proportions - without the wind's bend (a few units at most, on a leaf's edge or a weed's
// stem), and its material a flat colour (kRayShades of each part: the item's own colour by its colour hash, the
// raster's own_colour at the shade's middle) - no texture, as the raster has none.

// An item's height on screen (pixels) below which it is left out - sub-pixel, so it never pops - the raster's and the
// rays' one rule (round NOCULL: no distance; it was the game's lod_dist2 for small objects x lod_distance_scale).
inline constexpr float kClutterLeastPixels = 0.5F;
// Whether an item `height` tall (world units) at `distance` is drawn with `focal_pixels` (the projection's y scale x
// half the view's height): at least kClutterLeastPixels tall on screen.
[[nodiscard]] inline bool clutter_seen(float height, float distance, float focal_pixels)
{
    return height * focal_pixels >= kClutterLeastPixels * distance;
}

inline constexpr uint32_t kRayParts = kItemKinds + 1; // each kind's body, then the can's label
inline constexpr uint32_t kRayCanLabel = kItemKinds;
inline constexpr uint32_t kRayShades = 4;             // an item's colour hash in this many shades
// An item's mesh part: its kind's body (its kind's number) or the can's label (kRayCanLabel).
// The part's triangles (from make_meshes: its kind's, those of the part - a can's label only in kRayCanLabel; the
// collapsed ones left out), three vertices each.
[[nodiscard]] std::vector<MeshVertex> ray_part_triangles(std::span<const MeshVertex> meshes, uint32_t part);
// The parts an item of `kind` is made of (the can: body and label).
[[nodiscard]] std::span<const uint32_t> ray_parts_of(ItemKind kind);
// The shade (0 - kRayShades - 1) of an item's colour hash (bits 24-31 of its packed word).
[[nodiscard]] uint32_t ray_shade(const Item& item);
// A part's colour at a shade, display-referred as the game's textures are (the material's colour - the hit shaders
// decode it): the clutter's vertex shader's own_colour at the shade's middle (a pebble the gravel's albedo there).
[[nodiscard]] Vec3 ray_part_colour(uint32_t part, uint32_t shade);
// The item's object-to-world rows (x' = row . (x, y, z, 1)): the clutter's vertex shader's placing (vulkan_scatter.cpp
// kItemVertexBody - a pebble's proportions, the tilt about its x, the turn about y, its size, its root) without the
// wind's bend.
[[nodiscard]] std::array<std::array<float, 4>, 3> ray_item_transform(const Item& item);
// The items whose instances are in the frame's scene: every one the raster would draw from `camera` with
// `focal_pixels` (clutter_seen, the frustum aside - tiles whose tallest item is too small skipped whole; none when
// focal_pixels isn't above 0), in the scatter's order.
void ray_items(const Scatter& made, const Vec3& camera, float focal_pixels, std::vector<uint32_t>* out);

// --- the backend -------------------------------------------------------------------------------------------------

class Sink {
public:
    virtual ~Sink() = default;
    // The densities wanted (0: none - decals / clutter off).
    [[nodiscard]] virtual float wanted_decals() const = 0;
    [[nodiscard]] virtual float wanted_clutter() const = 0;
    // A new scatter (the world loaded, a density changed); null: none.
    virtual void set_scatter(std::shared_ptr<const Scatter> scatter) = 0;
};
void set_sink(Sink* sink);
Sink* sink();

} // namespace render::scatter
