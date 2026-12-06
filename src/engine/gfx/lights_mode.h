#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "base/core/api.h"

struct ImDrawList;

// NOT ORIGINAL - the Lights mode (round LD3, docs/design/lights-data.md section 4): the level's lights as the light file
// says them, shown in the world and edited where they stand - the level editor's Lights mode (View > Lights, L) and photo
// mode's (L) are this one mode, made by render_pc (render_pc/lights_mode.h - it reads and edits the world's lights through
// rt_light_world) and reached through this interface by the editor's plugin and by photo mode, which can't include
// render_pc. One implementation, two places it is opened from: each host gives it the pointer, a place for its panel and
// its marks, and takes the camera jumps it asks for.
namespace render::lights_mode {

enum class Host : uint8_t {
    kEditor, // the level editor: the panel and the marks drawn in the editor's own ImGui frame (its Scene panel)
    kPhoto,  // photo mode: the mode's own ImGui frame over the clean picture, left out of screenshots
};

// (round LD4c) What a click does with the part under the pointer: takes it as the selection, adds it to the selection (and
// its light - Shift), takes it out (Ctrl), or keeps only it (Alt). The hover shows what a click would take.
enum class Pick : uint8_t {
    kSelect,
    kAdd,
    kRemove,
    kOnly, // (round LD4d) Alt: the part becomes the light's only emitting part on its mesh
};

class Mode {
public:
    Mode() = default;
    Mode(const Mode&) = delete;
    Mode& operator=(const Mode&) = delete;
    Mode(Mode&&) = delete;
    Mode& operator=(Mode&&) = delete;
    virtual ~Mode() = default;

    [[nodiscard]] virtual bool on() const = 0;
    [[nodiscard]] virtual Host host() const = 0;
    virtual void set_on(bool on, Host host) = 0;
    // The pointer over the view (`across`, `down` 0 - 1 of the 3D view; outside: not over it) - what it points at is
    // looked for (the camera ray's hit); `click`: a click there does `pick` with it (the host's modifier keys).
    virtual void pointer(float across, float down, bool click, Pick pick) = 0;
    // (the editor's) The panel - ImGui widgets in the current context, a window of their own - and the marks over the 3D
    // view drawn into `list` (the view's place in ImGui's pixels: x, y, width, height).
    virtual void lights_panel(float scale) = 0;
    virtual void draw_marks(ImDrawList* list, const std::array<float, 4>& view) = 0;
    // A camera jump the mode asked for (a light picked in its list): where to put the eye and what to look at - taken once.
    virtual bool take_jump(std::array<float, 3>* eye, std::array<float, 3>* target) = 0;
    // Undo the last edit (the hosts' Ctrl+Z while the mode is on). False: nothing to undo.
    virtual bool undo() = 0;
    // The console's `lights <verb> ...` - the panel's operations by name (select <id>, pick <across> <down> [add |
    // remove | only], angle <degrees>, whole on | off, glows on | off, up down | up | inside | outside | both, lumens <lm>,
    // kelvin <K>, same, apply, save, undo): what was done, a line.
    virtual std::string command(const std::string& args) = 0;
    // (photo mode's) Whether the mode's panel has the mouse now (the camera doesn't look then).
    [[nodiscard]] virtual bool panel_has_mouse() const = 0;
};

// The mode (null: none made - no ray tracing renderer).
THUG2_API Mode* mode();
void set_mode(Mode* made);

} // namespace render::lights_mode
