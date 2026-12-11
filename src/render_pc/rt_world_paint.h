#pragma once

// NOT ORIGINAL - (round WORLDPAINT) The level's world paint (engine/gfx/rt_world_paint.h - the rule): every world mesh
// of the level's scenes, shown or hidden - so a script showing a sector later finds the same verdict -, read from its
// vertex buffer's copy in memory, with its material's first texture's colour and the light file's lamps; decided once a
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

} // namespace rt_world_paint
} // namespace render
