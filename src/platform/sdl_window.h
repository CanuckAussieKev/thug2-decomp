#pragma once

// Contains code from PartyMod (MIT, (c) 2024 PARTYMANX) - see THIRD_PARTY_NOTICES.md

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;

// The game's window on PC: an SDL window ([Graphics] in thug2-decomp.ini: ResolutionX / ResolutionY - 0 = the
// desktop's -, Windowed, Borderless) in place of the original's Win32 one (create_game_window 0x005F5860, 640x480
// full screen). WinMain keeps its handle where the game keeps its window (0x007D6A28); render::init_direct_3d makes the
// device at its size, windowed or not.
namespace sys {

// The graphics API the window is made for: Vulkan's needs SDL's Vulkan window flag (NOT ORIGINAL; chosen by the app's
// renderer selection, app/renderer_choice.h).
enum class WindowApi : uint8_t { kDirect3D9, kVulkan };

// Read the settings, make the window (WinMain) and show it; the cursor hidden; the game's focus flag (0x007CCBE4) set.
// `api` adds the Vulkan flag for a Vulkan window. Returns the window's Win32 handle. (WinMain registers the handler of its focus events first: they set the focus
// flag and allow / stop device recreation, 0x00786AB4.)
HWND create_sdl_window(WindowApi api = WindowApi::kDirect3D9);
// The window's Win32 handle where WinMain keeps it (the original's 0x007D6A28; null before the window is made): the
// device is made for it, DirectSound and DirectInput cooperate with it.
HWND& game_window();

// The Windowed setting, and the window's size (at least 640x480; 0 before the window is made unless set).
bool& get_windowed();
int& get_window_width();
int& get_window_height();
// Not PartyMod's - the SDL window itself (null before create_sdl_window), for the level editor's UI layer
// (editor/level_editor_ui.h).
SDL_Window* sdl_window();
// Not PartyMod's - another SDL window of the game's by its id (a level editor panel's own window, which Dear ImGui's
// SDL3 backend made and names by id): null when there is none.
SDL_Window* sdl_window_by_id(uint32_t id);
// NOT ORIGINAL - (round CS) [Graphics] ResolutionX / ResolutionY / Windowed / Borderless read again while the game runs
// (engine/config/settings_live.h - the display made again, render::Device::apply_display_settings): the window given
// its new size, full screen or not, its border, centred again on its display (WindowDisplay); its client size in pixels
// returned - what the back buffer is made at. An application's window (app_window.h) keeps its own size: 0x0.
struct ClientSize {
    int width = 0;
    int height = 0;
};
ClientSize apply_window_settings();
// Typed text from the window (SDL's text input events: the on-screen keyboard's typing, the chat, the editor's
// fields) - always on, as SDL 2 had it; SDL 3 starts with it off and Dear ImGui's backend turns it off when its own
// text field is left. Called before each event pump.
void keep_text_input();

// NOT ORIGINAL - (round SETTINGS1) the display a full-screen game window opens on, as create_sdl_window finds it -
// [Graphics] WindowDisplay `window_display` (1 the first...; 0 or one that isn't there: the primary) - with the process
// made DPI aware as `dpi_aware` asks first ([Graphics] dpi_aware): its desktop size in pixels, its refresh rate, its name
// and its full-screen modes. SDL's video started for it and stopped again; no window made. Asked before any window is
// (thug2-decomp.exe -recommend-settings: app/recommend_settings.h).
struct DisplayMode {
    int width = 0;
    int height = 0;
    float refresh_hz = 0.0F;
};
struct DisplayFacts {
    bool found = false;
    int number = 0; // 1 the first display, as WindowDisplay counts
    bool primary = false;
    std::string name;
    DisplayMode desktop;             // its desktop mode: the native size (the full-screen window's at ResolutionX = 0)
    std::vector<DisplayMode> modes;  // its full-screen modes, largest first
    std::string problem;             // why none was found
    std::vector<std::string> listed; // every display SDL sees: "1 <name> 2560x1440 165 Hz (primary)"
};
DisplayFacts display_facts(int window_display, bool dpi_aware);

} // namespace sys
