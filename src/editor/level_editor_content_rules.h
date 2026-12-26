#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "editor/level_editor.h"
#include "editor/level_editor_fields.h"

// NOT ORIGINAL - the level editor's rules for new things and surfaces (ours, round EDCONTENT; see level_editor.h) that
// need no game, kept apart so the editor's check program (src/editor/check/content_checks.cpp) proves them:
//   - shared collision in parts (B30): a moved piece's collision of more faces than one collision object without a tree
//     can answer for is split into parts by place, never cut;
//   - surfaces (F15): a face's terrain, a piece's mesh's material, its texture co-ordinates and its vertex colours, as
//     the layout keeps them and as they are worked out from the level's own;
//   - new things (G6): the game's own definitions of the things a level places - every level's node array, read from
//     its .qb file without defining anything - sorted into kinds by rule, the fields a new one takes from its definition
//     (what names the source level's own nodes and scripts left out) and the assets it names.
namespace frontend::level_editor::content_rules {

// --- shared collision in parts (B30) ---------------------------------------------------------------------------------

// The faces a part holds at most (shared_collision::kMostFaces: the no-tree face list the queries fall back on).
constexpr int kPartFaces = 2048;
// How many parts `faces` faces need (0 for none).
int part_count(int faces);
// The faces' order for the parts (indices into `centres`, the faces' middles): along the axis their middles spread
// most, ties by index - each run of kPartFaces is then one slab of the piece, a tight box for the collision grid.
std::vector<int> chunk_order(const std::vector<V3>& centres);

// --- surfaces (F15) --------------------------------------------------------------------------------------------------

// A sector's faces' terrain as edited (the record `faceterrain`): face index -> terrain (an index into the game's
// Terrain_Types), faces ascending.
struct FaceTerrain {
    uint32_t sector = 0;
    std::vector<std::pair<uint16_t, uint16_t>> faces;
};
// faceterrain <sector> <face>:<terrain>,<face>:<terrain>...   (terrain in decimal)
std::string write_terrain(const std::vector<FaceTerrain>& sectors);
// One record after the word (false: malformed - nothing listed, a face twice, a number that isn't one or is too big).
bool read_terrain(std::istringstream& in, FaceTerrain* out);

// A texture co-ordinate edit: scaled by (su, sv), turned by `degrees` (counter-clockwise), then moved by (du, dv) -
// about the texture's own origin (0, 0), as the level's own co-ordinates are.
struct UvEdit {
    float du = 0.0F, dv = 0.0F;
    float su = 1.0F, sv = 1.0F;
    float degrees = 0.0F;
    bool operator==(const UvEdit& other) const = default;
};
bool uv_identity(const UvEdit& edit);
void apply_uv(const UvEdit& edit, float* u, float* v);
// Vertex colours: tint multiplies each channel by the colour's (0x80 the level's own - the PS2 range the game's
// colours use, 2.0 at 0xFF), clamped; paint sets red, green and blue to the colour's and keeps the vertex's alpha.
enum class ColourMode : uint8_t { kTint, kPaint };
// A vertex colour as stored (D3DCOLOR: B, G, R, A bytes in memory - 0xAARRGGBB as a word), the edit's colour
// 0xRRGGBBAA, the result as stored.
uint32_t apply_colour(ColourMode mode, uint32_t colour_rgba, uint32_t stored_argb);
// One mesh of a piece as edited (the record `surface`): its material (0: the level's own), texture co-ordinates and
// vertex colours.
struct MeshSurface {
    uint32_t sector = 0;
    uint16_t mesh = 0;  // (its index among the sector's meshes in the level's scene file - file_meshes)
    uint32_t material = 0;
    bool has_uv = false;
    UvEdit uv;
    bool has_colour = false;
    uint32_t colour_rgba = 0x80808080U; // (tint: 0x80 a channel as the level has it)
    ColourMode mode = ColourMode::kTint;
    bool operator==(const MeshSurface& other) const = default;
};
// The scene file's meshes among a geometry's: `load_indices` is each geometry mesh's load index (the number of the
// file's mesh it was read from - pc_scene.cpp read_sector). A mesh the load made from another one (a grass layer,
// appended after its ground mesh with the ground's index - pc_grass.cpp make_grass) shares that index and comes after
// it, so file mesh k is the first geometry mesh with index k. Out[k]: that mesh's place in the geometry; the count is
// the file's (the meshes read before a damaged one).
std::vector<int> file_meshes(std::span<const uint16_t> load_indices);
// Whether it changes nothing (left out of the layout).
bool surface_vacant(const MeshSurface& surface);
// surface <sector> <mesh> [mat=<8 hex>] [uv=<du>,<dv>,<su>,<sv>,<degrees>] [col=<RRGGBBAA>] [paint]
std::string write_surface(const MeshSurface& surface);
// One record after the word (false: malformed - unknown key, a value that isn't one, a zero scale).
bool read_surface(std::istringstream& in, MeshSurface* out);

// --- new things (G6) -------------------------------------------------------------------------------------------------

// The kinds of thing, by rule from a node's fields: its class (Pedestrian, Vehicle, ParticleObject, GameObject,
// LevelObject), the bouncy flag (a rigid body) and links (a path it follows). Others (rails, restarts, waypoints,
// triggers, lights...) aren't things.
enum class Kind : uint8_t { kNone, kPed, kCar, kParticles, kPickup, kObject, kBouncy, kMoving };
struct NodeFacts {
    uint32_t cls = 0;
    bool bouncy = false;
    bool linked = false;
    bool has_model = false; // (model= or a profile: something to draw)
    // (round EDCONTENT3) A LevelObject: the game draws and collides it with the scene sector of its name (the model
    // component's set_up_mesh, the collision component's configure_from_data) - something to draw without a model.
    bool drawn_by_sector = false;
};
Kind kind_of(const NodeFacts& facts);
const char* kind_label(Kind kind);
// The classes' checksums (Class=<name>).
uint32_t class_pedestrian();
uint32_t class_vehicle();
uint32_t class_particles();
uint32_t class_game_object();
uint32_t class_level_object();

// A node of a level's node array as its .qb file has it: its name and fields (the file's shared structures - the
// unnamed names naming its own ncomp_<class>_<n> - put in their place, in order; a later field of the same key wins
// when read, as the game's lookups take the last).
struct SourceNode {
    uint32_t name = 0;
    std::vector<fields::Edit> fields;
};
struct SourceFile {
    uint32_t node_array = 0;              // the <level>_NodeArray symbol
    std::vector<SourceNode> nodes;
    std::vector<uint32_t> scripts;        // the scripts it defines
    std::map<uint32_t, std::string> names; // its checksum name table
};
// A level's .qb file read (old format, as the levels ship): nothing defined, nothing run. False (`error`): not one -
// no node array, a token the reader doesn't know where a value should be.
bool read_level_file(std::span<const uint8_t> bytes, SourceFile* out, std::string* error);
// A field of a node (the last of that key; null: none).
const fields::Edit* field_of(const SourceNode& node, uint32_t key);
NodeFacts facts_of(const SourceNode& node);
// The fields a new thing takes from its definition: all but its name, place and turn (the new one's own), and every
// field naming something only its level has - one of that file's nodes (links, clusters, proximity objects) or
// scripts (its TriggerScript) - so that nothing points into another level. Repeated keys: the last kept.
std::vector<fields::Edit> portable_fields(const SourceNode& node, const SourceFile& file);
// What a thing needs loaded for it to be made (by the components that read them): its animation sets (AnimName,
// Extra_Anims - the animblender component's: scripts that load them) and a particle system's texture (Texture - a
// level loads it as "particles\<name>" with LoadParticleTexture). Its model loads on demand (the asset manager).
struct Assets {
    std::vector<uint32_t> anim_scripts;
    std::vector<uint32_t> particle_textures;
};
Assets assets_of(const std::vector<fields::Edit>& fields);
// A definition's key: one per class, type, profile, model and texture (as the Place palette's type_key).
std::string definition_key(const std::vector<fields::Edit>& fields);

// A new thing as the layout keeps it (the record `make`): its name, its definition's level and node, where it is and
// how it's turned, and the fields it took (so the record plays without the other level's files).
struct Made {
    uint32_t name = 0;
    std::string level;
    uint32_t source = 0;
    V3 pos{};
    float yaw = 0.0F;
    std::vector<fields::Edit> fields;
    // (round EDCONTENT3) A thing drawn by its sector from another level: the object pack holding that sector
    // (level_editor_props.h - its sector for `source` is copied as the thing's own); empty: none (its sector, if it is
    // drawn by one, is this level's of the name `source`).
    std::string pack;
};
// The record's words before its f. fields: make <name 8 hex> <level> <source 8 hex> pos=x,y,z yaw=<radians>
// [pack=<id>]; the fields are written by the game side (fields::get_token). Read: those words (false: malformed);
// `rest` the f. tokens.
std::string write_made_head(const Made& made);
bool read_made_head(std::istringstream& in, Made* out, std::vector<std::string>* rest);

// --- sets (round EDCONTENT2): things a level places together ------------------------------------------------------

// A set's stem: the name with its trailing digits, then trailing '_', taken off ("BO_Bouncy_Ball01" ->
// "BO_Bouncy_Ball"); the name itself when that would leave nothing. Bouncy things of one level that share a stem are
// one set (the Place palette's and the Game Library's).
std::string set_stem(const std::string& name);
// The point a set is placed about: its members' middle across (x, z) and its lowest y.
V3 pin_anchor_point(const std::vector<V3>& places);

// --- things drawn by their sectors from other levels (round EDCONTENT3) -------------------------------------------

// An object pack's sector cut from its source level's sector `source` (the source's name checksum): the pack's
// `sectors` with their source names as its manifest spells them (`names` - a name, or 0x<hex> for one the level's file
// doesn't name: prop_packs/pack.ts makeObjectPack). 0: none.
uint32_t sector_from(std::span<const uint32_t> sectors, std::span<const std::string> names, uint32_t source);

// --- sounds (round EDCONTENT2) ---------------------------------------------------------------------------------------

// A command statement of a .qb file's scripts: its arguments in order (key 0: a positional value - a bare name is a
// kName with key 0, as the game's structures keep it).
struct CallArg {
    uint32_t key = 0;
    fields::Value value;
};
// Each statement calling one of `commands` (a name token, then its arguments up to the line's end), in file order.
// Statements the reader can't step through end the walk (what was found kept).
struct Call {
    uint32_t command = 0;
    std::vector<CallArg> args;
};
std::vector<Call> read_calls(std::span<const uint8_t> bytes, std::span<const uint32_t> commands);
// A sound as a level's script loads it (LoadSound "<file>" [vol=] [dropoff=] [pitch=] [FLAG_PERM | bank=]
// [PosUpdateWithDoppler | NoReverb] - sound_cfuncs.cpp): `name` is the engine's key for it, the file's name without its
// folders (AudioMixer::ingest_sound).
struct SoundLoad {
    std::string file;
    uint32_t name = 0;
    std::vector<CallArg> args; // (the statement's others, as written)
    bool permanent = false;    // (FLAG_PERM: the game keeps it loaded always)
};
uint32_t sound_name(std::string_view file);
// Every LoadSound statement of a file (the first of each sound kept).
std::vector<SoundLoad> read_sound_loads(std::span<const uint8_t> bytes);
// The sounds a file's scripts play by name (PlaySound / Obj_PlaySound <name>), each once.
std::vector<uint32_t> read_sounds_played(std::span<const uint8_t> bytes);

} // namespace frontend::level_editor::content_rules
