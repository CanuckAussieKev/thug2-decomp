#pragma once

namespace ext {
class Extension;
}

// NOT ORIGINAL - (round LOOK) the Look panel - engine/gfx/look_panel.h is how the game, photo mode and the level editor
// open it; this is the one implementation.
//
// What it shows: the settings of engine/config/settings_look.h's table by section, each as its control - a slider, a list, a
// tick box, a colour - with the model's own help, and greyed with the model's reason while it does nothing (an effect that
// is off). A search box; VIEW: one term of the light alone ([debug] rt_debug_view - while the panel is open, never
// written).
//
// What it edits: THIS LEVEL - the level's look, in its light file (thug2-decomp-lights\<scene>.json `look`), for what a level
// can have for itself; EVERY LEVEL - the player's settings (thug2-decomp.ini), as the Options screen's. A control moved is
// seen in the next frame and written when it is let go; what a level's load reads waits for the next load. Each row can be put
// back (a level's: to the player's own; the player's: to the default), UNDO takes back one change, HOLD FOR BEFORE shows the
// picture as it was when the panel opened, COPY FROM A LEVEL takes another level's look.
//
// The level's look itself is put to use here too, panel or not: read with the level's light file, before the level's first
// frame is shown.
namespace render::look_panel {

ext::Extension& extension();

} // namespace render::look_panel
