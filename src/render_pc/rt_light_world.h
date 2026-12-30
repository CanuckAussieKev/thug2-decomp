#pragma once

// NOT ORIGINAL - the level's lights in the world the game draws (round LD2, docs/design/lights-data.md): the light file's
// emitting surfaces written into each world mesh's light store, nothing of the original's bake read as light.
//
// A ray-traced level is lit by its light file (engine/gfx/light_file.h - thug2-decomp-lights\<scene>.json beside the exe)
// and the sun, moon and sky of the lighting state (rt_daylight.h). Each world mesh the game draws - the level's own and
// the objects standing still where they stand (rt_record's world_meshes) - gets a light store (engine/gfx/light_store.h):
// two words a vertex, its flags (has a store, hidden, its texture's lamp-texel code) and its own emission. The file's
// lights are matched with the meshes by what the level's data calls them (the sector, the material, its first texture,
// the triangles' centroids); each light's vertices emit its radiance while its switch has it on (rt_lights.h
// lamp_switch: always, the open sky's photocell, the game's light node), through the mesh's emission map where the light
// is drawn in its texture's lamp texels. The light list (gpu_vulkan/vulkan_light_list.h) scans that emission for ReSTIR DI
// and GI; the lamps pass, the fog and the rain take the file's lights as emitter records (file_emitters).
// A level without a file has no lamps - the sun, the moon and the sky only - and the log says so.
//
// Hidden from every ray and from the draws: the original's light cards the file's `cards` list hides, and the bake's
// shadow drawn as geometry (rt_surface_class.h baked_shadow_mesh: a blended mesh whose colours are all black).
// The file is read when the level arrives and again on the console's `lights reload` (rt::request_light_file_reload);
// what matched is logged ("lights: ...") once the level holds still, with each entry that matches less than it lists
// (stale).
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_surface_class.h"

namespace render {

struct MeshRef;
struct VertexBufferData;

namespace rt_light_world {

// A world mesh as rt_record knows it: its id in the RayTracing, its geometry and the buffer it was drawn from.
struct WorldMesh {
    const MeshRef* mesh = nullptr;
    rt::MeshId id = 0;
    const rt::Geometry* geometry = nullptr;
    const VertexBufferData* source = nullptr;
    // its material's first pass blends over what is under it (not additive): with black vertex colours such a mesh adds
    // no colour of its own - the bake's shadow drawn as geometry (College's court: the fence's shadow lines), hidden
    bool blended = false;
    // (round HEADS) how every ray meets it (rt_surface_class.h - add_instance's class): a black blended mesh that covers
    // what is under it wholly is a surface, not the bake's shadow (baked_shadow_mesh)
    rt::SurfaceClass surface = rt::SurfaceClass::kOpaque;
    // (the draft's - render_pc/draft) drawn additively, its texture still (rt_record.cpp glow_card): a light card - the
    // draft's evidence of a lamp; the game hides it only where the light file says so
    bool glow = false;
    // (the draft's) the lamps pass can light it per pixel (vulkan_rt_lights.h kLightsSurfaceMask)
    bool lit_per_pixel = true;
    // (round P10) one of the level's objects drawn with its own colours, standing still: its instance's transform
    // (Direct3D's rows: world = (x, y, z, 1) x it) - read in world space where it stands. Null: the level's own mesh.
    const void* object = nullptr;
    std::array<float, 16> to_world{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                                   0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
};

// A world mesh read from its vertex buffer's copy in memory: its positions in world space (an object's where it
// stands), its normals where the format has them, its baked colours (the draft's evidence; the runtime reads them only
// to tell the bake's shadow drawn as geometry), the vertices the game animates, its triangles as the RayTracing numbers
// them. False: nothing to read (refusal says why).
struct ReadMesh {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<uint32_t> colours;
    std::vector<uint8_t> animated;
    std::vector<std::array<uint32_t, 3>> triangles;
    bool two_sided = false;
};
[[nodiscard]] const char* refusal(const WorldMesh& world);
bool read_mesh(const WorldMesh& world, ReadMesh* out);
// (round P10) A mesh read in its object's space put where the object stands (`to_world`, Direct3D's rows): its positions
// and normals moved, its triangles wound back where the transform mirrors. True: it mirrors.
bool place_object(const std::array<float, 16>& to_world, ReadMesh* mesh);

// A new world's first frame (rt_record's new_world_work): the world's meshes listed, the level's light file read - and
// the level's own sun, the file's (found false: none of its own).
[[nodiscard]] rt::BakedSun new_world(std::span<const WorldMesh> world);
// Each frame (rt_record's record_frame, after the new world's work): the last frame's world meshes, and whether the
// world has stood still long enough - their stores made and written.
void update(std::span<const WorldMesh> world, bool stable);
// A mesh destroyed / a vertex buffer destroyed (rt_record): whatever was kept for it forgotten.
void mesh_released(const MeshRef* mesh);
void buffer_released(const VertexBufferData* buffer);
// (round LIVELOOK) Ray tracing released while the game runs (rt_record.h forget_all): the stores given up as when the
// level goes - the world matched again, as a new level, when ray tracing is back.
void forget_world();
// The level's main scene - the first world scene that isn't a sky -, its checksum (0: none).
[[nodiscard]] uint32_t level_scene();
// The level's lights as emitter records for the lamps pass, the fog and the rain (each a disc of its matched triangles'
// area at their centre sending its flux - its own surface emits: `surfaced` 1 a lamp). Empty without a file.
void file_emitters(std::vector<rt::Emitter>* out, std::vector<uint8_t>* surfaced);
// The light at a level's own time from a sun given (the draft tool's: the bake's fitted sun - relit_bake; the lamps'
// photocells' own sky) and the level's time-of-day state now (rt_daylight.h fit_native_day - the day the clock makes),
// physical, in the global unit. Not what the game is lit by: that is the published lighting state (rt_daylight.h
// day_light - round ONESUN).
[[nodiscard]] rt::DayLight level_own_day(const rt::BakedSun& sun);
// Whether the level has a light file.
[[nodiscard]] bool light_file_found();
// The light store of a buffer (its words a vertex - light_store.h) and the emission map its emission is drawn through;
// null: none (the draw keeps its vertex colour).
[[nodiscard]] GpuVertexBuffer* light_store(const VertexBufferData* buffer);
[[nodiscard]] GpuTexture* emission_map(const VertexBufferData* buffer);
// (round LD4c) Whether a buffer's draws must show its back faces too: a light of its store sends from the back of a mesh
// whose material is drawn one-sided (an open shade lit inside). A surface is drawn from every face its light leaves - the
// glow seen where the light comes from; the game's one-sided material hid the inside it never lit.
[[nodiscard]] bool emits_from_back(const VertexBufferData* buffer);
// Whether `mesh` is a light card the lit level doesn't draw: the light file's `cards` hide it (a material, or a sector's
// material) and don't show it. The halo the artists drew is the camera's and the air's response to the lamp - drawn, it
// counted the lamp twice.
[[nodiscard]] bool light_card_hidden(const MeshRef* mesh);
// (round FOUNLIGHT) Whether a light of the level's file (not switched off) emits from a surface of `material` (its
// checksum): a surface that glows by its own heat or light - molten metal, lava, a lit panel. Such a surface is an
// emitter, never water (render_pc/water_materials.cpp is_water), whatever its passes do: Foundry's molten pool moves (a
// UV wibble) and shows its surface like water, and was shaded as a white reflecting pool. The file is read for the level
// now if it hasn't been (the water meshes are measured as the level loads, before its first frame). False: no level, no
// file, or no light of it on that material.
[[nodiscard]] bool emitting_material(uint32_t material);
// (round GLAZING) The level's file as its painted windows' glass (`glazing`) and its light-only seals (`seals`) read it:
// the file (null: no level, or no file) and a key that moves whenever its glazing or seals change (another level, the
// file read again, an edit). The file is read for the level now if it hasn't been (a material is glazed the first time
// the rays meet it - rt_glazing.h -, which can be before the light stores' first update).
struct OpeningsNow {
    const rt::LightFile* file = nullptr;
    uint64_t key = 0;
};
[[nodiscard]] OpeningsNow openings_now();
// (round REMASTER2) The level's file as its placed fixtures read it (light_file.h `fixtures`, render_pc/light_fixtures.h):
// the file (null: no level, or no file) and a key that moves whenever its fixtures change.
[[nodiscard]] OpeningsNow fixtures_now();
// Whether the lit level doesn't show `mesh` to any ray: a hidden light card or the bake's shadow drawn as geometry.
// rt_record gives it no instance. `kept`: the caller's verdict, taken again only when what it reads has changed.
struct HiddenKept {
    bool hidden = false;
    uint64_t generation = 0; // (0: not taken)
};
[[nodiscard]] bool ray_hidden(const MeshRef* mesh);
[[nodiscard]] bool ray_hidden(const MeshRef* mesh, HiddenKept* kept);
// (the one lighting path - load readiness) Whether the frame shown should still be the loading screen's picture: while
// ray tracing lights the level, the clock may light it (rt_daylight.h tod_may_run) and the lighting isn't ready - the
// clock's light published and the level's own scripts for the state it set ended (day_clock.h light_ready), the stores
// written for the lamps' switches now - at most kFirstLightMostSeconds. Called once a frame by draw_world (load_cover.h);
// `loading` true while the loading screen is up.
inline constexpr double kFirstLightMostSeconds = 10.0;
[[nodiscard]] bool hold_first_light(bool loading);
// --- (round LD3) the Lights mode's (render_pc/lights_mode.h): the level's light file edited in the game ---------------
// The file the world is lit by now (as read, or as edited since); null: no level. `found` false: the level has no file
// (an edit makes one).
struct FileNow {
    const rt::LightFile* file = nullptr;
    bool found = false;
    bool edited = false; // (changed since it was read or saved)
    std::string path;    // (where it is read from and saved to: thug2-decomp-lights\<scene>.json beside the exe)
    uint32_t level = 0;  // (its scene)
    uint64_t reading = 0; // (round LOOK: moves on with every reading - a level arrived, a reload)
};
[[nodiscard]] FileNow light_file_now();
// The level's file replaced in memory by `file` (an edit - the Lights mode then saves it at once, round LD4b): the lights whose surfaces, faces, pattern
// or colour changed are matched again (the world meshes of their surfaces' keys - the emission writer rewrites those
// stores at the next update, as at a reading), the others keep their match (their flux or switch is the stores' state:
// those stores are written again). The same path a reading takes: match_entry, measure_entry, write_store. False: no
// level.
bool edit_light_file(rt::LightFile file);
// The file now written where it is read from; "" when written, else why not. The file then counts as read (not edited).
[[nodiscard]] std::string save_light_file();
// (round LOOK) The level's own look (light_file.h LightFile::look) replaced in the file as it is now - no light touched;
// the caller saves it. False: no level.
bool edit_level_look(std::vector<std::pair<std::string, std::string>> look);
// A number that moves on whenever what the lights match may have changed (an edit, a reading, a mesh met or gone).
[[nodiscard]] uint64_t lights_version();
// A triangle of the world (its corners where it is drawn).
using Triangle = std::array<std::array<float, 3>, 3>;
// Each light's triangles where the world matches it now (every corner of them its own), by the file's order.
void light_triangles(std::vector<std::vector<Triangle>>* per_light);
// Each light's state now: matched wholly (not stale), on (0 - 1), the area it is drawn over (m^2) and its luminance.
struct LightNow {
    bool stale = false;
    float on = 0.0F;
    double drawn_m2 = 0.0;
    float luminance = 0.0F;
};
void lights_now(std::vector<LightNow>* out);
// What a ray hit (`mesh`, `primitive` - rt::ProbeResult's): the world mesh's surface key, the light whose triangle it is
// (kNoLightHere: none), and (round LD4c) the parts of the mesh round it, each with its triangles' centroids as the light
// file names them (a tenth of a unit): `fixture` - the triangles joined to it (sharing a corner where they are drawn: the
// whole piece - a lamp's shade, bracket and lens); `piece` - the part a click takes: the smooth region round the hit in
// its fixture (light_file.h smooth_region, `crease_degrees`; 180 or more: the whole fixture); `lit` - the hit light's
// triangles in this mesh (every corner its own), or (fixture_copies) the light on the copy's fixture.
inline constexpr uint32_t kNoLightHere = 0xFFFFFFFFU;
struct SurfacePart {
    std::vector<Triangle> triangles;
    std::vector<std::array<float, 3>> centroids;
};
struct SurfaceHit {
    bool found = false;
    bool object = false;
    uint32_t sector = 0;
    uint32_t material = 0;
    uint32_t texture = 0;
    uint32_t light = kNoLightHere;
    SurfacePart piece;
    SurfacePart fixture;
    SurfacePart lit;
};
[[nodiscard]] bool surface_hit(rt::MeshId mesh, uint32_t primitive, float crease_degrees, SurfaceHit* out);
// The copies of a fixture in the world (SAME LAMP EVERYWHERE): every joined piece of the meshes of `like`'s material and
// texture whose shape is `like`'s fixture's (light_file.h same_light_shape), `like`'s own among them - each with `like`'s
// piece put on it by its place in the fixture (map_fixture_part: the same part of every copy, however it is turned), and
// the light on it (`light`, `lit`: the first light with triangles in the copy's fixture).
void fixture_copies(const SurfaceHit& like, std::vector<SurfaceHit>* out);

// (round REMASTER - the editor's CARDS) The level's light cards as the draft's rule finds them among its sectors' meshes
// (rt_record light_card_material - a glow card's material everywhere - and light_volume_mesh - a light volume in its
// sector), as the keys a light file's `cards.hide` takes (light_file.h light_card_key), sorted. What a level drafted
// from relit data gets in its file; a level without (a port) gets them here, for the editor to list and hide.
void rule_cards(std::vector<std::string>* out);

// (the console's `rt probe`, `rt census`) A mesh's store, a world mesh's bucket, the state in a line.
[[nodiscard]] std::string describe_mesh(rt::MeshId id);
[[nodiscard]] std::string census_bucket(const WorldMesh& world);
[[nodiscard]] std::string status_text();

} // namespace rt_light_world
} // namespace render
