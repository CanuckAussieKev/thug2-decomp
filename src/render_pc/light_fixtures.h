#pragma once

// NOT ORIGINAL - (round REMASTER2) the level's placed light fittings as its light file names them (engine/gfx/light_file.h
// `fixtures`, docs/design/lights-data.md 5.3): lamps where the level's geometry had none, made real.
//
// A light without a lamp object lights nothing - so where a room needs light and the level drew no lamp, the file places
// a fitting, and the fitting is geometry like the rest of the level. (Round REMASTER3) It is a copy of a fitting the
// level has: the file names that fitting's sectors, and each is copied whole within the level's main scene the way the
// engine itself copies a sector (WorldScene::clone_sector_named - the park editor's pieces, the level editor's copies:
// its meshes with buffers of their own, its materials and textures the level's), named light_file.h
// light_fixture_sector, then turned and moved to its place (MeshRef::place_by). Nothing of a game's data is in the
// build: the geometry is read from the loaded level. From there nothing knows it is ours: the draws, the ray tracing's
// world meshes, reflections and shadows, the light stores - a light of the file whose surface is a material of the copy
// (`"surface": { "fixture": id, "material": ... }`) is matched, measured and emits by the one light path of every other
// fitting. A copy isn't collided with (its collision, where the source has one, is copied by the engine but never put
// in the scene's grid, and is switched off). A source the level hasn't got: that fixture isn't placed, and the log says
// which.
//
// Only while ray tracing lights the level by its file (rt_record calls sync each frame): the original's lighting draws
// the level as the original had it. The sectors go with the level's scene (they are its own) and are made again when the
// file's fixtures change (a reading, an edit).
namespace render {

struct WorldScene;

namespace light_fixtures {

// Each frame before the world is recorded (rt_record): the level's fixtures as its file places them now.
void sync();
// Ray tracing released while the game runs (rt_record forget_all): the fixtures taken out of the level.
void remove();
// A scene unloaded (pc_engine.cpp unload_scene, after its sectors and meshes are gone): the fixtures that stood in it
// forgotten.
void scene_unloaded(const WorldScene* scene);

} // namespace light_fixtures
} // namespace render
