#pragma once

// NOT ORIGINAL - (round WORLDPAINT) The level's world paint (engine/gfx/rt_world_paint.h - the rule): every world mesh
// of the level's scenes, shown or hidden - so a script showing a sector later finds the same verdict -, read from its
// vertex buffer's copy in memory, with its material's first texture's colour (the game's own texture's - note_dictionary)
// and the light file's lamps; decided once a
// level and again when its light file changes (rt_light_world.cpp: the stores written with it - light_store.h
// kStorePaintFlags). `[debug] world_paint=0` turns it off (every world vertex colour light, as before), for comparisons.
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "engine/gfx/light_file.h"

namespace render {

struct MeshRef;

namespace rt_world_paint {

// A world mesh of the level and its sector (its node's checksum - the light file names surfaces by it).
struct LevelMesh {
    const MeshRef* mesh = nullptr;
    uint32_t sector = 0;
};

// Each mesh's vertices that are paint (one byte a vertex, 1: paint); a mesh with none isn't in the map. Logged: a summary
// and each painted surface (its sector, material, texture, regions and colour).
void decide(std::span<const LevelMesh> meshes, const rt::LightFile* file,
            std::unordered_map<const MeshRef*, std::vector<uint8_t>>* out);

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
