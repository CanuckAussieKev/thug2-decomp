// NOT ORIGINAL - the Lights mode's interface (lights_mode.h).
#include "engine/gfx/lights_mode.h"

namespace render::lights_mode {

namespace {
Mode*& slot()
{
    static Mode* made = nullptr;
    return made;
}
} // namespace

Mode* mode() { return slot(); }

void set_mode(Mode* made) { slot() = made; }

} // namespace render::lights_mode
