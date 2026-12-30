#pragma once

// NOT ORIGINAL - a level's lights as authored data (docs/design/lights-data.md, round LD1): one light file a level,
// which surfaces emit, their colour, their brightness and how they switch - drafted once from today's lamp rules
// (render_pc/draft/lamp_inventory.h: [debug] lights_draft=1, tools/game/lights_draft.ts), then corrected by hand. The
// renderer lights the level from this file (render_pc/rt_light_world.cpp: the emission writer) and reads nothing of the
// original's vertex lighting as light.
//
// The file: data/lights/<scene>.json in the repo (scene: the level's main scene checksum, 8 hex), installed beside the
// game as thug2-decomp-lights\<scene>.json. JSON, checksums and numbers only:
//
//   {
//     "version": 1, "scene": "4b7e41e2", "level": "TR",
//     "sun": { "toward": [x, y, z], "from": "..." },          (optional: the level's own sun - absent: none of its own)
//     "outside": "none",                                       (optional, round LD4b: no sun, moon or sky light in this level)
//     "north": 105.6,                                          (optional: the world heading of the level's north -
//                                                               rt_daylight.h NativeInputs; absent: where its sun puts it)
//     "lights": [
//       { "id": "high-bay-164",
//         "surface": { "sector": "1ef53cb3", "material": "edc9ca04", "texture": "9f12fad0",
//                      "triangles": [[x, y, z], ...] },        (or "surfaces": [ {...}, ... ] - one light on several)
//         "colour": { "kelvin": 5400 } | { "rgb": [r, g, b] },
//         "flux_lm": 25000, "emitting_m2": 1.25,               (or "luminance_nits": L - a surface whose size matters)
//         "faces": "front" | "back" | "both", "pattern": "texels" | "whole",
//         "switch": "always" | "dark" | { "photocell": s } | { "node": "36ed8862" },
//         "by": "hand", "off": true,                           (optional, round LD4b: a hand edit - protected; switched off)
//         "draft": { ... } }                                    (the draft's note: the game never reads it)
//     ],
//     "cards": { "hide": ["7f51d464", "1ef53cb3:edc9ca04"], "show": [] },
//     "glazing": [                                             (round GLAZING: painted windows whose glass passes rays)
//       { "id": "clerestory", "material": "950a972b", "texture": "f953ecf7",
//         "glass": { "rects": [[u0, v0, u1, v1], ...] } | { "key": [r, g, b], "within": 40 },
//         "by": "hand", "draft": { ... } } ],
//     "seals": [                                               (round GLAZING - LD6: light-only blockers)
//       { "id": "gable-south", "polygon": [[x, y, z], ...], "by": "hand" } ],
//     "fixtures": [                                            (round REMASTER2: fittings placed - copies of the level's own)
//       { "id": "west-exit-1", "kind": "copy", "of": ["<sector>", ...], "at": [x, y, z], "turn": 90,
//         "by": "hand" } ],
//     "unplaced": [ ... ]                                      (the draft's)
//   }
//
// A surface is named by what the level's data calls it, never by memory or vertex order: `sector` - the world mesh's
// sector (its node checksum) - or `"object": true` for an object's mesh (its triangles given where it stands); `material`
// and `texture` - the material's checksum and its first texture's; `triangles` - optional: the triangles of that
// material in that sector the light is, as their centroids (world units; matched within kLightTriangleMatch). Absent:
// every triangle of that material in that sector. An entry that matches fewer triangles than it lists, or nothing, is
// stale: reported (light_file_report), never dropped silently.
//
// The light's radiance: its colour's chromaticity at the luminance flux_lm / (pi x the area it is drawn over) - (round
// PHOTOMETRY) that area measured where the light is matched (render_pc/rt_light_world.cpp: its triangles' area x the
// share of their corners that are the light's - the store interpolates a vertex's emission over its triangles - x the
// faces they emit from x their emission map's mean over each - the pattern's share), so the world sends flux_lm whatever
// the file's emitting_m2 says - or luminance_nits when given. emitting_m2 is the draft's (or the editor's) measure of
// that area, kept for the editor and reported where it differs from the drawn one; before round PHOTOMETRY it set the
// luminance, and the drafts' lights sent 0.5 - 2 x their flux (the v34 lamps' luminance over another area).
// `faces`: (round LD3) the faces the light sends from - its triangles' front (the face the game draws one-sided: (b - a)
// x (c - a) x rt_scene.h kFrontFaceSign), their back or both - whatever its material: the light store carries it a vertex
// (light_store.h kStoreFacesShift) and every reader of an emitter's faces - the draws, the rays, the light list, ReSTIR DI -
// takes it from there. (LD1 / LD2: the material's sides decided, two-sided both - a troffer lit the ceiling over it.)
// `pattern`: texels - the texture's lamp texels emit (the emission map) - or the whole surface.
// `switch`: always on; dark - the open sky's lamps (rt_lights.h lamp_switch with no switch of its own); a photocell at an
// open sky's light (luma, the global unit - rt_lights.h lamp_on); a light node the level's scripts switch.
// `cards`: light cards (the original's halos and pools drawn as cards) the rule hides (rt_record light_card_material /
// light_volume_mesh) are listed in `hide` by the draft - a material ("7f51d464": that card material everywhere) or a
// sector's ("1ef53cb3:edc9ca04": a light volume in that sector). The game hides what the rule hides or `hide` lists,
// unless `show` lists it (a glow card kept).
// `glazing`: (round GLAZING) a painted window - a wall texture whose panes are drawn on it - made glass: the texels of its
// material's first texture that are glass (`rects`: rectangles of the texture, 0 - 1 each way, u then v, the corners
// included - an authored pane grid; or `key`: within `within` (RGB distance, 0 - 255) of a colour) pass every ray and the
// draws (their alpha 0: the cut-out path - the alpha test, the rays' alpha test and opacity micromaps), so the sky is seen
// through the panes and its light comes in. Thin glass counted as an opening for light, as UE5 Lumen and RTX Remix take
// translucent glass for the sky light. `texture` 0 (absent): the material's first texture whatever it is.
// `fixtures`: (round REMASTER2 - lights-data.md 5.3) a light fitting where the level's geometry had none, placed as real
// geometry: sectors of its own in the level's scene (render_pc/light_fixtures.h), drawn, traced, reflected and shadowed
// as every other sector - and lit like one: a light names a material of it as its surface (`"surface": { "fixture":
// "<id>", "material": "<checksum>" }`) and emits from it by the one light path. A fixture without a light is a fitting
// switched off; a light is never without its lamp object. (Round REMASTER3) A fixture is a copy of a fitting the level
// has: `of` - the level's sectors that fitting is made of (their names' checksums; the whole of each is copied - its
// meshes, materials and textures as they are, at their size, without collision); `at` - where the middle of those
// sectors' box goes; `turn` - degrees about the up axis, from +z toward +x (absent: as the source stands). A source the
// level hasn't got: the fixture isn't placed (a line in the log). The copy of `of`'s first sector is the sector
// light_fixture_sector(id), of its n-th (from 0) light_fixture_sector(id, n): a surface says which with `"part": n`
// (absent: 0).
// `seals`: (round GLAZING - lights-data.md LD6) light-only blockers: a flat polygon (its corners in order, world units)
// that only the light rays meet - the sun's, the sky's, the lamps', the bounce light's - never a camera ray, a reflection,
// the collision: a missing wall or roof panel the original hid with its bake (UE5's shadow-only proxy: Visible off,
// Hidden Shadow on). Never inferred: authored, seen and removed by hand.
//
// API-neutral and pure: no file access (the callers read and write the text).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace render::rt {

inline constexpr uint32_t kLightFileVersion = 1;
inline constexpr const char* kLightFileFolder = "thug2-decomp-lights";
// A listed triangle matches a level triangle whose centroid is this near (world units).
inline constexpr float kLightTriangleMatch = 2.0F;

enum class LightFaces : uint8_t { kFront, kBack, kBoth };
enum class LightPattern : uint8_t { kTexels, kWhole };
enum class LightSwitchKind : uint8_t { kAlways, kDark, kPhotocell, kNode };

struct LightSwitch {
    LightSwitchKind kind = LightSwitchKind::kAlways;
    float photocell = 0.0F; // (kPhotocell: the open sky's light it turns on under)
    uint32_t node = 0;      // (kNode: the light node's checksum)
};

struct LightSurface {
    bool object = false;   // an object's mesh (no sector: its triangles where it stands)
    uint32_t sector = 0;
    uint32_t material = 0;
    uint32_t texture = 0;
    std::vector<std::array<float, 3>> triangles; // centroids; empty: every triangle of the material in the sector
    // (round REMASTER2) `"fixture": "<id>"` - a surface of the file's placed fixture of that id: `sector` is then the
    // copy's (light_fixture_sector of the id and `part` - which of the fixture's sectors, from 0); kept as written for
    // the writer
    std::string fixture;
    uint32_t part = 0;
};

struct LightEntry {
    std::string id;
    std::vector<LightSurface> surfaces;
    bool kelvin_given = false;
    float kelvin = 0.0F;
    std::array<float, 3> rgb{1.0F, 1.0F, 1.0F};
    float flux_lm = 0.0F;
    float emitting_m2 = 0.0F;
    float luminance_nits = 0.0F; // (> 0: given in place of the flux)
    LightFaces faces = LightFaces::kFront;
    LightPattern pattern = LightPattern::kWhole;
    LightSwitch on;
    // (round LD4b) A hand edit: the editor made or changed this light (`"by": "hand"`). Hand lights are permanent level
    // data - a redraft, a collect, an install and a sync around them never replace or remove one (tools/game/lights_draft.ts).
    bool by_hand = false;
    // (round LD4b) `"off": true` - the light is switched off by hand: it stays in the file (matched, picked, shown grey in
    // the editor) and sends nothing, so a redraft can't bring the drafted lamp back.
    bool off = false;
    std::string draft; // (the draft's note, kept as its JSON text - the game never reads it)
};

// (round GLAZING) A painted window made glass (light_file.h's `glazing`).
struct LightGlazing {
    std::string id;
    uint32_t material = 0;
    uint32_t texture = 0; // (0: whatever the material's first texture is)
    std::vector<std::array<float, 4>> rects; // u0, v0, u1, v1 (0 - 1)
    bool key_given = false;
    std::array<float, 3> key{}; // (0 - 255)
    float within = 0.0F;
    bool by_hand = false;
    std::string draft;
};
// (round GLAZING - LD6) A light-only blocker: a flat polygon.
struct LightSeal {
    std::string id;
    std::vector<std::array<float, 3>> polygon;
    bool by_hand = false;
};

// (round REMASTER2) A placed light fitting (light_file.h's `fixtures`): (round REMASTER3) a copy of one the level has.
struct LightFixture {
    std::string id;
    std::vector<uint32_t> of;      // the level's sectors the fitting is made of
    std::array<float, 3> at{};     // where the middle of their box goes
    float turn = 0.0F;             // degrees about the up axis, from +z toward +x
    bool by_hand = false;
};
// A fixture's sectors in the level's scene: the copy of its `part`-th source (the checksum of "light_fixture_<id>", and
// of "light_fixture_<id>_<part>" from the second on).
[[nodiscard]] uint32_t light_fixture_sector(std::string_view id, uint32_t part = 0);
// Where a point of a fixture's source stands in the copy: turned about the up axis through `middle` (the middle of the
// sources' box), then moved so the middle is at the fixture's `at`.
[[nodiscard]] std::array<float, 3> light_fixture_point(const LightFixture& fixture, const std::array<float, 3>& middle,
                                                       const std::array<float, 3>& point);

struct LightFile {
    uint32_t version = kLightFileVersion;
    uint32_t scene = 0;
    std::string level;
    bool sun_given = false;
    std::array<float, 3> sun_toward{};
    std::string sun_from;
    bool north_given = false;   // (round LD2 - the level's compass: degrees round from +z toward +x)
    float north_heading = 0.0F;
    // (round LD4b) `"outside": "none"` - a sealed interior: the sun, the moon and the sky light nothing in this level, and
    // a ray that escapes it sees black (rt_daylight.h set_outside_none; UE5 / HDRP's interior with no directional or sky light).
    bool outside_none = false;
    // (round LOOK) `"look": { "rt_exposure": "0.3", ... }` - the level's own look: [Graphics] settings and their values over
    // the player's while the level is played (engine/config/settings_look.h says which; the Look panel's edits -
    // render_pc/look_panel.h). As the file has them: checked where they are put to use.
    std::vector<std::pair<std::string, std::string>> look;
    std::vector<LightEntry> lights;
    std::vector<std::string> hide; // "material" or "sector:material", 8 hex each
    std::vector<std::string> show;
    std::string unplaced; // (kept as their JSON text: the draft's lights with no surface, for the editor)
    std::vector<LightGlazing> glazing; // (round GLAZING)
    std::vector<LightSeal> seals;      // (round GLAZING - LD6)
    std::vector<LightFixture> fixtures; // (round REMASTER2)
};

// The file's name for a level's main scene (no folder).
[[nodiscard]] std::string light_file_name(uint32_t scene);
// The file read; false (with `why`) when it isn't a light file of a version this game reads.
bool read_light_file(std::string_view text, LightFile* out, std::string* why);
// The file's text (stable: the same file gives the same text - a diff the user can read).
[[nodiscard]] std::string write_light_file(const LightFile& file);

// A blackbody's colour at `kelvin` as linear sRGB with luma 1 (the Planckian locus by Kim et al. 2002's cubic splines
// in CIE 1931 xy, 1667 - 25 000 K; Y 1).
[[nodiscard]] std::array<float, 3> blackbody_colour(float kelvin);
// (round LD2) A light's emitter record's intensity (per unit of luma - rt_lights.h Emitter): `lumens` sent every way from
// a point of radius `core` (world units), its light right at that radius in the global unit (`unit_lux` - rt_sky.h
// unit_illuminance); 0 without one of them.
[[nodiscard]] float light_point_intensity(double lumens, float core, double unit_lux);
// A light's colour as linear Rec. 709 with luminance 1 (Rec. 709 luma): a black body's at `kelvin`, else its rgb.
[[nodiscard]] std::array<float, 3> light_chromaticity(const LightEntry& light);
// Its surface's luminance (cd/m^2) drawn over `drawn_m2` (the emitting area as drawn - the faces and the pattern's mean
// in it, as above): luminance_nits when given, else flux / (pi x drawn_m2); 0 when neither says or nothing is drawn.
[[nodiscard]] float light_luminance(const LightEntry& light, double drawn_m2);
// Its radiance in the global unit (rt_light_world's light store): the chromaticity x light_luminance over
// `unit_luminance` (the luminance of a white diffuser under the unit's illuminance - unit_illuminance / pi).
[[nodiscard]] std::array<float, 3> light_radiance(const LightEntry& light, double drawn_m2, float unit_luminance);
// (the draft's) The emitting area (m^2) a surface sending `flux_lm` at `luminance` (cd/m^2) has: flux / (pi L); 0
// without a luminance.
[[nodiscard]] float light_emitting_area(float flux_lm, float luminance);
// The switch as rt_lights.h lamp_switch takes it: the game's light (0: none) and the sky switch.
[[nodiscard]] uint32_t light_game_light(const LightSwitch& on);
[[nodiscard]] float light_switch_sky(const LightSwitch& on);
// (round LD3) A light's faces as the light store's code (light_store.h kStoreFacesFront / Back / Both), and how many
// faces send its light (both: 2).
[[nodiscard]] uint32_t light_faces_code(LightFaces faces);
[[nodiscard]] double light_face_count(LightFaces faces);

// (round LD3 - the editor's SAME LAMP EVERYWHERE) A fixture's shape, the same wherever a copy of it stands and however it
// is turned about the vertical: each triangle's distance from the fixture's centre across (x, z) and its height over it,
// and its area - each sorted. Two shapes are the same fixture when they have as many triangles and each sorted list
// agrees within `tolerance` (world units; areas within tolerance x the fixture's size).
struct LightShape {
    std::vector<float> across;
    std::vector<float> height;
    std::vector<float> area;
    float size = 0.0F; // (the fixture's largest distance from its centre)
};
using LightTriangle = std::array<std::array<float, 3>, 3>;
[[nodiscard]] LightShape light_shape(std::span<const LightTriangle> triangles);
[[nodiscard]] bool same_light_shape(const LightShape& a, const LightShape& b, float tolerance);
inline constexpr float kLightShapeTolerance = 1.0F;

// (round REMASTER - a light with no way out) The rays that say whether an emitting triangle's light leaves its fixture:
// from its centroid, lifted off the face it sends from (kWayOutLift), along that face's normal and round it at
// kWayOutDegrees - `front` (b - a) x (c - a) x rt_scene.h kFrontFaceSign, `back` the other way, `both` each. A lamp
// tagged on the wrong side - a closed bulb sending inward, a shade's inside behind its lens - sends every one of them
// into its own fixture: next event estimation never reaches it, and what light there is arrives by the rare path that
// hits it (speckle). The editor traces them (lights mode `blocked`) and counts those nothing opaque stops within
// kWayOutReach - farther than any shade, can or housing reaches. (A light's own size was tried as the reach: a tube's
// length shut it in against a wall two metres away, its width let a lamp inside a can out.)
struct WayOutRay {
    std::array<float, 3> origin{};
    std::array<float, 3> direction{};
};
inline constexpr float kWayOutLift = 0.02F;
inline constexpr float kWayOutDegrees = 60.0F;
inline constexpr std::size_t kWayOutRound = 6;
void way_out_rays(const LightTriangle& triangle, LightFaces faces, std::vector<WayOutRay>* out);
// How far a ray must get for its light to count as out of the fixture: 3 m (world units - inches).
inline constexpr float kWayOutReach = 118.0F;

// (round REMASTER2 - the light a surface gets, in lux) The illuminance a diffuse emitting triangle of luminance 1 cd/m^2
// gives a point with a normal: the triangle cut into pieces small against their distance (a piece's area over its
// squared distance at most kLuxPieceShare, at most kLuxMostCuts cuts in four), each piece a sample - where its light
// leaves from (its centroid) and its weight: cos at the point x cos at the emitter x its area / distance^2 (the faces it
// sends from: front (b - a) x (c - a) x kFrontFaceSign, back, both), 0 pieces left out. The illuminance in lux is the
// luminance x the sum of the weights of the samples the point sees (the caller's rays): lighting practice's point
// method (E = L dA cos cos / d^2), the same for a tube overhead and a lens two rooms away.
struct LuxSample {
    std::array<float, 3> from{};
    double weight = 0.0;
};
inline constexpr double kLuxPieceShare = 0.02;
inline constexpr int kLuxMostCuts = 10;
void illuminance_samples(const LightTriangle& triangle, LightFaces faces, const std::array<float, 3>& point,
                         const std::array<float, 3>& normal, std::vector<LuxSample>* out);

// (round LD4c - the editor's part of a fixture) A fixture's triangles are joined where they share an edge: two corners at
// the same place (within kFixtureWeld - a mesh's corners are split by their texture coordinates and normals).
// smooth_region: the triangles reached from `seed` across shared edges where the faces turn by at most `crease_degrees`
// from one to the next (each face's own normal, (b - a) x (c - a)) - Blender's "select linked" delimited by sharp edges,
// the smoothing groups of modelling tools. A shade's sides and a lamp's lens turn gently into each other; the lens's rim
// or the bracket meet them at a sharp edge. 180 or more: every triangle joined to it.
inline constexpr float kFixtureWeld = 0.05F;
inline constexpr float kSmoothRegionDegrees = 40.0F;
void smooth_region(std::span<const LightTriangle> triangles, std::size_t seed, float crease_degrees,
                   std::vector<std::size_t>* out);
// A part of one copy of a fixture (`part`: indices into `from`) put on another copy (`to` - same_light_shape as `from`) by
// its place in the fixture, not in the world: the turn about the vertical through the fixtures' centres that lays
// `from`'s triangles on `to`'s best, and each part triangle the nearest of `to` there. `out`: indices into `to`. False:
// no turn lays every triangle within `tolerance` (world units) of one of `to`'s (not the same fixture - or a mirrored one).
bool map_fixture_part(std::span<const LightTriangle> from, std::span<const std::size_t> part,
                      std::span<const LightTriangle> to, float tolerance, std::vector<std::size_t>* out);

// The triangles of a mesh a surface's listed centroids name: each listed centroid takes the nearest centroid of
// `centroids` within kLightTriangleMatch not taken by another (index into `centroids`), or none. `matched`: per listed
// centroid, the triangle (SIZE_MAX: none).
void match_light_triangles(std::span<const std::array<float, 3>> listed, std::span<const std::array<float, 3>> centroids,
                           std::vector<std::size_t>* matched);

// (round GLAZING) Whether a texel (its RGB, 0 - 255, at texel x, y of a width x height texture) is glass by a glazing:
// its centre inside one of the rects, or its colour within `within` of the key.
[[nodiscard]] bool glass_texel(const LightGlazing& glazing, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                               const std::array<uint8_t, 3>& rgb);
// A glazed texture's levels (R, G, B, A bytes a texel, rows top first): the first the image's texels with alpha 0 at its
// glass and 255 elsewhere; each next one half the size (at least 1), its colour the 2 x 2 box filter's, its alpha 0 or 255
// by the threshold that keeps the first level's share of solid texels (coverage kept - Castano 2010's alpha-tested
// mipmaps: a far window as open as a near one). `glass_share`: the first level's share of glass texels. Empty for an
// empty image.
struct GlazedLevel {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<std::array<uint8_t, 4>> texels;
};
[[nodiscard]] std::vector<GlazedLevel> glazed_levels(const LightGlazing& glazing, uint32_t width, uint32_t height,
                                                     std::span<const std::array<uint8_t, 4>> texels, double* glass_share);
// The glazing of `material` drawn with `texture` (its first texture's checksum): the file's entry, or null.
[[nodiscard]] const LightGlazing* glazing_of(const LightFile& file, uint32_t material, uint32_t texture);
// (round GLAZING - LD6) A seal's triangles: its polygon fanned from its first corner (a polygon of fewer than three
// corners: none).
[[nodiscard]] std::vector<LightTriangle> seal_triangles(const LightSeal& seal);

// A card key: "material" or "sector:material" (8 hex each, lower case).
[[nodiscard]] std::string light_card_key(uint32_t sector, uint32_t material);
// The cards' lists made quick to ask (sorted): the materials listed alone, and the sector:material pairs.
struct LightCardLists {
    std::vector<uint32_t> hide_materials;
    std::vector<uint32_t> show_materials;
    std::vector<uint64_t> hide_pairs; // (sector << 32 | material)
    std::vector<uint64_t> show_pairs;
    std::vector<uint32_t> pair_materials; // (the materials a pair names: only those need the mesh's sector)
};
[[nodiscard]] LightCardLists light_card_lists(const LightFile& file);
[[nodiscard]] bool light_card_lists_empty(const LightCardLists& lists);
// Whether a pair names `material` (the caller then looks up the mesh's sector).
[[nodiscard]] bool light_card_needs_sector(const LightCardLists& lists, uint32_t material);
// Whether a card is hidden: the rule's verdict or listed in `hide`, unless listed in `show`.
[[nodiscard]] bool light_card_hidden_in(const LightCardLists& lists, uint32_t sector, uint32_t material, bool rule);
[[nodiscard]] bool light_card_hidden_by(const LightFile& file, uint32_t sector, uint32_t material, bool rule);

// (`lights reload` - the console) asked the renderer to read the level's file again; the count of such asks.
void request_light_file_reload();
[[nodiscard]] uint64_t light_file_reloads();
// (the renderer's) the light file's state now, a line: what the console's `lights` prints.
void set_light_file_report(std::string report);
[[nodiscard]] std::string light_file_report();

} // namespace render::rt
