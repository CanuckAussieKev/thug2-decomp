#pragma once

#include <cstdint>
#include <string>

#include "base/core/api.h"

// NOT ORIGINAL - (round LOOK) the Look panel: every visual setting edited while the game runs, seen as it moves, for the
// level played (its look - engine/config/settings_look.h, kept in its light file) or for every level (the player's own
// settings, thug2-decomp.ini). One panel, made by render_pc (render_pc/look_panel.h) and opened from three places through
// this interface, as the Lights mode is (lights_mode.h): over the game being played (its key, F5), in photo mode (the same
// key) and in the level editor (View > Look).
namespace render::look_panel {

enum class Host : uint8_t {
    kGame,   // over the game, which goes on: the panel's own ImGui frame, the cursor shown
    kPhoto,  // photo mode: the same frame over the clean picture, left out of screenshots
    kEditor, // the level editor: drawn in the editor's own ImGui frame
};

class Panel {
public:
    Panel() = default;
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;
    Panel(Panel&&) = delete;
    Panel& operator=(Panel&&) = delete;
    virtual ~Panel() = default;

    [[nodiscard]] virtual bool on() const = 0;
    [[nodiscard]] virtual Host host() const = 0;
    virtual void set_on(bool on, Host host) = 0;
    // (photo mode's) Photo mode came on or went off: the panel's key is photo mode's while it is on.
    virtual void photo_mode(bool on) = 0;
    [[nodiscard]] virtual int key() const = 0; // (SDL's scan code)
    // (the editor's) The panel's window in the current ImGui context.
    virtual void window(float scale) = 0;
    // The panel has the mouse, or a text field of it the keyboard (its own frame's hosts).
    [[nodiscard]] virtual bool has_mouse() const = 0;
    [[nodiscard]] virtual bool has_keyboard() const = 0;
    // The panel's LAMPS button pressed (the lamps are the Lights mode's: the host opens it) - taken once.
    virtual bool take_lamps_request() = 0;
    // The console's `look <verb> ...`: the panel's operations by name.
    virtual std::string command(const std::string& args) = 0;
};

// The panel (null: none made).
THUG2_API Panel* panel();
void set_panel(Panel* made);

} // namespace render::look_panel
