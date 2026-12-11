#pragma once

// NOT ORIGINAL - (round WORLDPAINT) The level's world paint (engine/gfx/rt_world_paint.h - the rule): every world mesh
// of the level's scenes, shown or hidden - so a script showing a sector later finds the same verdict -, read from its
// own vertex colours (round WORLDPAINT3: never the time of day's - LevelMesh::own_colours), with its material's first
// texture's colour (the game's own texture's - note_dictionary)
// and the light file's lamps; decided once a
// level and again when its light file changes (rt_light_world.cpp: the stores written with it - light_store.h
// kStorePaintWord). `[debug] world_paint=0` turns it off (every world vertex colour light, as before), for comparisons.
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "engine/gfx/light_file.h"

namespace render {

struct MeshRef;

namespace rt_world_paint {

// A world mesh of the level and its sector (its node's checksum - the light file names surfaces by it).
// (round WORLDPAINT3) `own_colours`: the level's own vertex colours for this mesh where its geometry keeps a copy
// (engine_geom.h kept_tints: RGBA words, one a vertex) - the buffers' may be the time of day's (its lamps recolour them);
// empty: the buffer's are the level's own.
struct LevelMesh {
    const MeshRef* mesh = nullptr;
    uint32_t sector = 0;
    std::span<const uint32_t> own_colours;
};

// Each mesh's paint, one store word a vertex (rt_world_paint.h paint_word; 0: light); a mesh with none isn't in the map.
// Logged: a summary and each painted surface (its sector, material, texture, regions and colour).
void decide(std::span<const LevelMesh> meshes, const rt::LightFile* file,
            std::unordered_map<const MeshRef*, std::vector<uint32_t>>* out);

// Whether the rule is on ([debug] world_paint, default 1).
[[nodiscard]] bool on();

// (round WORLDPAINT2) A texture dictionary being loaded (pc_texture.cpp load_textures_from_file, `name` as the game asks
// for it): when a texture set serves it (engine/gfx/texture_sets.h - upscaled texels, whose colour the upscaler shifts:
// Boston's 1dabab18 0.007 in the game's own texture, 0.069 in SeedVR2's), the game's own dictionary is read too and each
// texture's colour of its own (rt::paint_texture_chroma of its first level) kept by checksum - the rule judges the
// original's art whatever set is shown. Nothing while the rule is off or the game's own dictionary is served.
void note_dictionary(const char* name);

} // namespace rt_world_paint
} // namespace render
