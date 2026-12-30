// NOT ORIGINAL - the Look panel's interface (look_panel.h).
#include "engine/gfx/look_panel.h"

namespace render::look_panel {

namespace {
Panel*& slot()
{
    static Panel* made = nullptr;
    return made;
}
} // namespace

Panel* panel() { return slot(); }

void set_panel(Panel* made) { slot() = made; }

} // namespace render::look_panel
