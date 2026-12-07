#pragma once

// NOT ORIGINAL - (round SETTINGS1) the exe recommends its graphics settings for this machine (the installer's wizard
// runs it):
//
//   thug2-decomp.exe -recommend-settings <ini> [-json <file>]
//
// No game, no level, no window: the Vulkan device the game would draw with (the renderer's own probe -
// app/settings_capabilities.h, with <ini>'s vulkan_device) and the display a full-screen window would open on (SDL's -
// platform/sdl_window.h display_facts, with <ini>'s WindowDisplay and dpi_aware), the settings decided by the settings
// model's recommendation (engine/config/settings_recommend.h), written into <ini> (only the keys decided; every other
// line and comment kept; a missing file made) and reported as JSON to <file> (each setting's value, reason and
// alternatives) - no log of its own. On its standard error: a line per setting, or "recommend: error - <why>". Exit code
// 0 when written; 1 when it couldn't read / write; 2 when the settings model refused a value (nothing written - a bug).
namespace app {

// With -recommend-settings on the command line: the settings recommended and the exit code (true, `exit_code` set);
// else false.
bool run_recommend_settings(int* exit_code);

} // namespace app
