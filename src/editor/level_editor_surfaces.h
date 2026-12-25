#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "editor/level_editor_content_rules.h"
#include "editor/level_editor_faces.h"

struct ImFont;

// NOT ORIGINAL - the level editor's surfaces (ours, round EDCONTENT - the audit's F15: "makes a copied ledge sound and
// look right"): a collision face's terrain, and a piece's meshes' material, texture co-ordinates and vertex colours.
//
//   - Terrain: the faces selected (Faces mode, K - level_editor_faces.h; All faces for a whole piece) get a terrain
//     type, one of the game's own (the Terrain_Types array: its index is what a face keeps, TriMeshSource face +2).
//     The skater's feelers read a face's terrain at every query - its sounds (the terrain's roll / land / grind sounds)
//     and anything the game does by terrain follow it as on the level's own faces. A face a moved piece's shared
//     collision took along is set in the companion (level_editor_shared_coll.h); the original gets it back when the
//     companion goes.
//   - Material: a mesh of a piece drawn with another of the level's materials (its textures, passes and flags - the
//     mesh's material pointer, as the scene's load sets it from the mesh's material checksum).
//   - Texture co-ordinates: the mesh's first set scaled, turned and moved (content_rules::apply_uv) from the level's
//     own; vertex colours tinted or painted (content_rules::apply_colour). Written into the mesh's vertex buffers from a
//     copy of the level's (kept the first time), and sent to the card.
// Every change is one undo step; Home on the Inspector's Surface section puts the piece back as the level has it.
// Layout records (version 2 still; an older reader keeps them as another module's):
//   faceterrain <sector> <face>:<terrain>,...              (content_rules.h)
//   surface <sector> <mesh> [mat=] [uv=] [col=] [paint]   (content_rules.h)
// tools/game/apply_layout.ts bakes them into the edited copy's .col (the faces' terrain) and .scn (the meshes'
// material checksum, texture co-ordinates and colours).
namespace frontend::level_editor::surfaces {

// The game's terrain types (Terrain_Types' desc, in order: the index is the terrain); empty before scripts load.
const std::vector<std::string>& terrain_names();
// The terrain of a face now (as the skater meets it). False: no such face.
bool terrain_of(faces::FaceKey key, uint16_t* terrain);
// The selected faces' terrain set - one undo step. False: nothing changed.
bool set_terrain(uint16_t terrain);

// A piece's meshes and what each is drawn with now.
int mesh_count(uint32_t sector);
content_rules::MeshSurface surface_of(uint32_t sector, int mesh);
// The materials the level's meshes use (their checksums, sorted) - what a mesh can be given.
std::vector<uint32_t> level_materials();
// A mesh's surface set as `surface` says (its material, co-ordinates and colours from the level's own) - one undo step
// (`label`); every mesh of the piece when `all`. False (`message`): not a piece, no such mesh or material.
bool set_surface(const content_rules::MeshSurface& surface, bool all, std::string* message);
// The piece put back as the level has it (its faces' terrain too) - one undo step. False: nothing to put back.
bool home_piece(uint32_t sector);

// The layout's records (registered once: add_extension).
void prepare_all();
// Once a frame while the editor runs: what the Inspector asked for.
void tick_frame();
// The Inspector's section (the faces selected: their terrain; one piece selected: its meshes' surfaces).
void inspector_section(ImFont* mono, ImFont* small_font);
// The automation channel's `fe editor surface ...` (level_editor_shell.cpp).
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::surfaces
