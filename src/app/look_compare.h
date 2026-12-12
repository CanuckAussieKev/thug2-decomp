#pragma once

namespace ext {
class Extension;
}

// NOT ORIGINAL (round LIVELOOK) - the look-compare key: while it is held, the other look is drawn in place - Classic over
// Enhanced, or over Classic Enhanced at the level the recommendation gives this machine (settings_levels.h other_look) -
// and let go, the look chosen is back. The ini is never written: the other look's values are run over it
// (settings_live.h preview), only what changes at once (ray tracing installed or released, the effects, the image);
// what is made as a level loads (building relief, smooth curves) stays as loaded.
//
// thug2-decomp.ini [debug] look_compare=1 (default 0, off) turns it on; [Keybinds] LookCompare= the key (an SDL scan code
// number or a key's name, "F1" by default). A tool key: never in a career mode (sys/tool_gate.h); with the switch off the
// key isn't read at all.
namespace app::look_compare {

ext::Extension& extension();

} // namespace app::look_compare
