#pragma once

namespace script {
class Context;
class Struct;
} // namespace script

// The world's scenes (Nx engine): the script commands that load them.
namespace render {

// 0x00445130: the LoadScene script command - LoadScene scene = "<name>" [is_dictionary] [is_sky] [is_net]
// [no_supersectors]. Loads levels\<name>\<name>.tex (the texture dictionary) and the scene with it; a name
// containing "_sky" (any case) is a sky (drawn in the sky pass, no super sectors), as is.is_sky. Always returns true.
bool cfunc_load_scene(script::Struct* params, script::Context context);
// NOT ORIGINAL - (round RESIDENTFE) LoadScene's load of a level's scene (no flags but is_net) without the extensions'
// scene_loaded: what resident_scenes::preload loads.
void load_level_scene(const char* name, bool is_net);

} // namespace render
