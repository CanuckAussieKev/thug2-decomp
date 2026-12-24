#pragma once

#include <string>

// NOT ORIGINAL - the level editor's messages (ours; see level_editor.h): one line at a time, shown by the UI's status
// bar and the message toast (level_editor_ui.h reads current_message) and written to the log. The old HUD of screen
// elements is gone (round EDUI: it couldn't host the Start page, Open Level, Import or the unsaved prompt).
namespace frontend::level_editor::hud {

constexpr double kDefaultMessageSeconds = 2.5;
// The editor's message durations, by how long the message is (the panels' own kinds keep their own).
constexpr double kShortMessageSeconds = 4.0;
constexpr double kMessageSeconds = 5.0;
constexpr double kLongMessageSeconds = 6.0;

// The editor starting: no message.
void get_reset();
// The message being shown (empty: none).
const std::string& current_message();
// A message for `seconds` (also in the log, once).
void get_message(const std::string& text, double seconds = kDefaultMessageSeconds);
// Once a frame: the message cleared when its time is up.
void tick();

} // namespace frontend::level_editor::hud
