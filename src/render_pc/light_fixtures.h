#pragma once

// NOT ORIGINAL - (round REMASTER2) the level's placed light fittings as its light file names them (engine/gfx/light_file.h
// `fixtures`, docs/design/lights-data.md 5.3): lamps the level's geometry never had, made real.
//
// A light without a lamp object lights nothing - so where a room needs light and the level drew no lamp, the file places
// a fitting, and the fitting is geometry like the rest of the level: each fixture a sector of its own in the level's main
// scene (its name light_file.h light_fixture_sector, its two meshes the fitting's body and its lens - light_fixture.h),
// made the way the engine itself makes a sector that wasn't in the level's file: a small scene built in memory in the
// level format (formats/scene_format.h) and its sectors copied into the level's scene (WorldScene::clone_sector_named -
// the park editor's pieces, the level editor's copies). From there nothing knows it is ours: the draws, the ray tracing's
// world meshes, reflections and shadows, the light stores - a light of the file whose surface is the fixture's lens
// (`"surface": { "fixture": id }`) is matched, measured and emits by the one light path of every other fixture.
// No collision is made (a fitting on a ceiling: nothing a skater's physics meets).
//
// Only while ray tracing lights the level by its file (rt_record calls sync each frame): the original's lighting draws
// the level as the original had it. The sectors go with the level's scene (they are its own), are made again when the
// file's fixtures change (a reading, an edit), and the scene their materials live in is let go of when the level's scene
// is unloaded (scene_unloaded - render_pc/pc_engine.cpp unload_scene).
namespace render {

struct WorldScene;

namespace light_fixtures {

// Each frame before the world is recorded (rt_record): the level's fixtures as its file places them now.
void sync();
// Ray tracing released while the game runs (rt_record forget_all): the fixtures taken out of the level.
void remove();
// A scene unloaded (pc_engine.cpp unload_scene, after its sectors and meshes are gone): the fixtures' own scene let go
// of when that was the level they stood in.
void scene_unloaded(const WorldScene* scene);

} // namespace light_fixtures
} // namespace render
