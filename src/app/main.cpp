// The entry point of the game (thug2-decomp.exe), with its extensions (app/extensions.h) and the plugins they load (the
// level editor: engine/ext/plugin.h).
//
// What runs before this is the C runtime's start-up, as the original's entry point (0x0062583D) did before its WinMain
// (0x004E2680): heap, threads, stdio, command line and environment, then the C and C++ initialiser tables - the
// compiler's dynamic initialisers of our own globals; its start-up code (WinMainCRTStartup) then calls this with what the
// original passes: the module handle, null, the command line after the program's name, and STARTUPINFO's wShowWindow
// when STARTF_USESHOWWINDOW is set, else SW_SHOWDEFAULT. The original's C runtime also set the x87 precision to 53 bits
// (_fpmath -> __setdefaultprecision), which is how Windows starts a process anyway, and started in the "C" locale, as
// ours does. Its game initialisers - the other half of that start-up - run first thing here.

#include <windows.h>

#include <cstring>
#include <array>
#include <span>

#include "platform/output_sinks.h"
#include "platform/mute_audio.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"
#include "platform/test_workspace.h"
#include "engine/sys/startup_init.h"
#include "app/command_table.h"
#include "app/extensions.h"
#include "engine/ext/extension.h"
#include "app/winmain.h"
#include "app/renderer_choice.h"
#include "app/recommend_settings.h"
#include "audio_dsound/dsound_device.h"
#include "engine/audio/audio_device.h"
#include "engine/audio/muted_device.h"
#include "engine/file/boot_files.h"
#include "engine/file/disk.h"
#include "engine/file/file_sources.h"
#include "engine/file/file_system.h"
#include "fs_win32/win32_disk.h"
#include "net_winsock/winsock_transport.h"
#include "engine/net/loopback_transport.h"
#include "engine/net/transport.h"
#include "engine/media/movie.h"
#include "media_ffmpeg/ffmpeg_movie.h"
#include "media_ffmpeg/ffmpeg_video.h"
#include "engine/media/video_writer.h"
#include "app/clip_frames.h"
#include "app/encode_video.h"
#include "engine/script/host.h"
#include "script_qb/qb_host.h"
#include "script_qb/ts_bridge.h"
#include "script_qb/script_check.h"
#include "engine/pad_input/input_source.h"
#include "engine/pad_input/sdl_input.h"
#include "input_dinput/dinput_source.h"
#include "engine/gfx/loading_console.h"
#include "render_pc/loading_console_panel.h"
#include "render_pc/draft/relit_bake.h"
#include "engine/config/settings_state.h"
#include "game/commands/node_hooks.h"
#include "game/front_end/pad_hooks.h"
#include "game/online/transport_hooks.h"
#include "game/rider/debug_collision.h"
#include "game/skate/render_hooks.h"
#include "game/skate/sys_hooks.h"
#include "game/world/object_hooks.h"

namespace {

// NOT ORIGINAL: a game folder may hold a dinput8.dll of its own (mod loaders and proxies are often called that), which
// Windows would find first for a DLL loaded by name. Nothing here imports DirectInput by name (SDL makes it through COM,
// whose registration names the system's DLL by its path), but anything that did - an import, a delay-load, a
// LoadLibrary("dinput8.dll") - would get that one. Loaded from the system directory by its full path first, the
// system's is the dinput8.dll of this process: a later load by name finds it already loaded.
void load_system_direct_input()
{
    std::array<char, MAX_PATH> path{};
    const UINT length = GetSystemDirectoryA(path.data(), MAX_PATH);
    if (length == 0 || length + sizeof("\\dinput8.dll") > MAX_PATH) {
        return;
    }
    std::memcpy(std::span<char>(path).subspan(length).data(), "\\dinput8.dll", sizeof("\\dinput8.dll"));
    LoadLibraryExA(path.data(), nullptr, 0);
}

} // namespace

// (its parameters named as the Windows SDK declares them)
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, char* lpCmdLine, int nShowCmd)
{
    // NOT ORIGINAL: -encode-video - the exe as a video encoder (app/encode_video.h), before anything of the game's (no
    // log of its own: a game's log in the folder is left as it is).
    if (int exit_code = 0; app::run_encode_video(&exit_code)) {
        return exit_code;
    }
    // NOT ORIGINAL: -clip-frames - the exe as a clip reader (app/clip_frames.h), the same way.
    if (int exit_code = 0; app::run_clip_frames(&exit_code)) {
        return exit_code;
    }
    // NOT ORIGINAL: -recommend-settings - the graphics settings recommended for this machine (app/recommend_settings.h),
    // the same way.
    if (int exit_code = 0; app::run_recommend_settings(&exit_code)) {
        return exit_code;
    }
    // NOT ORIGINAL: the debugger output and the run log's error lines behind the base layer's sinks; thug2-decomp.log
    // next to the exe and the crash handling (a crash logged with its call stack, never a dialog).
    platform::install_output_sinks();
    log_open();
    get_log("%s standalone", app::exe_name());
    startup_timeline::mark("the game's code begins (WinMain)"); // (not original: round FEHOME3)
    load_system_direct_input();
    // NOT ORIGINAL: the operating system's files (engine/file/disk.h): Win32's, before anything opens one.
    fs::install_disk(fs::win32::disk());
    // NOT ORIGINAL - (round FASTBOOT2) the files the last start asked for read ahead (engine/file/boot_files.h).
    if (!platform::batch_run()) {
        fs::install_disk(fs::boot_files::begin(fs::win32::disk(), game_folder_path(""),
                                               game_folder_path("thug2-decomp-start-files.txt")));
    }
    // NOT ORIGINAL: where the game's data files come from (engine/file/file_system.h), in the order the game looks: the
    // data overlay, the loaded .pre archives, a file's copy in the game's language (engine/file/language_copy.h), the Data
    // folder.
    fs::file_system().add(file::overlay_source());
    fs::file_system().add(file::archive_source());
    fs::file_system().add(file::language_copy_source());
    fs::file_system().add(file::data_folder_source());
    // NOT ORIGINAL: the network sockets and address lookups (engine/net/transport.h): Winsock's - or, with
    // [debug] net_loopback=1 (default 0), the in-process loopback over it (engine/net/loopback_transport.h: local
    // protocol tests; no network, no online).
    if (config_int("debug", "net_loopback", 0) != 0) {
        get_log("net: the in-process loopback transport (no network)");
        net::install_transport(net::loopback_transport(net::winsock::transport()));
    } else {
        net::install_transport(net::winsock::transport());
    }
    // NOT ORIGINAL: the script runtime the game runs its scripts with (engine/script/host.h): the QB interpreter.
    script::install_host(script::qb::host());
    // NOT ORIGINAL: TypeScript scripts - [features] ts_scripts (src/script_qb/ts_bridge.h), before any .qb file loads.
    script::qb::ts::install();
    // NOT ORIGINAL: the script command table, composed in app/command_table.cpp, given to the script engine.
    app::install_command_tables();
    // NOT ORIGINAL: the exe's extensions (the new front end, the dev tools, our game features; the level editor from its
    // plugin) registered before any of the original's code runs (app/extensions.h). The command line kept first (WinMain
    // keeps it again before anything parses it): the editor mode is read from it as the plugins are loaded
    // (engine/sys/editor_mode.h).
    sys::set_startup_command_line(GetCommandLineA());
    // NOT ORIGINAL: the relit bake's own settings over the user's ini (render_pc/draft/relit_bake.h: -relit-bake <level>),
    // before anything reads a setting
    if (render::relit_bake::requested()) {
        config::set_overrides(render::relit_bake::overrides());
    }
    app::register_extensions();
    startup_timeline::mark("the extensions and plugins registered"); // (not original: round FASTBOOT2)
    // NOT ORIGINAL: the script check (-script-check: src/script_qb/script_check.h), after the others.
    ext::add(script::qb::check::extension());
    // NOT ORIGINAL: the online session's hooks into the network transport (game/online/transport_hooks.h).
    online::install_transport_hooks();
    // NOT ORIGINAL: the node commands the engine's time of day and colour cycles call (game/commands/node_hooks.h).
    commands::install_node_hooks();
    // NOT ORIGINAL: what the engine's objects ask of the game (game/world/object_hooks.h).
    objects::install_game_hooks();
    // NOT ORIGINAL: what the engine's graphics ask of the game (game/skate/render_hooks.h).
    render::install_game_hooks();
    // NOT ORIGINAL: what the engine's input asks of the game (game/front_end/pad_hooks.h).
    sio::install_game_hooks();
    // NOT ORIGINAL: what the engine's main loop and debug mode ask of the game (game/skate/sys_hooks.h).
    sys::install_game_hooks();
    // NOT ORIGINAL: the graphics backend the engine draws with (engine/gfx/render_device.h) and Dear ImGui's platform
    // and renderer backends for our UI layers (engine/gfx/ui_backend.h): [Graphics] renderer= picks them
    // (app/renderer_choice.h; Direct3D 9's today).
    app::install_renderer();
    startup_timeline::mark("the renderer chosen (the machine asked what it can do)"); // (not original: round FASTBOOT2)
    // NOT ORIGINAL: the sound output the engine plays on (engine/audio/audio_device.h): DirectSound's - or, with
    // [features] mute_audio=1, the muted output over it (engine/audio/muted_device.h). (Round CS: always over it - it
    // forwards every call unmuted - so the switch can change while the game runs.)
    audio::install_device(audio::muted_device(audio::dsound::device()));
    // NOT ORIGINAL: the level editor mutes the audio session while it edits (editor/level_editor_shell.cpp), and
    // Windows keeps that mute for the exe's next run: cleared here unless this run is muted itself.
    if (!sound::audio_muted() && sound::audio_session_muted()) {
        sound::set_audio_session_muted(false);
        get_log("audio: the audio session's mute left by the last run cleared");
    }
    // NOT ORIGINAL: the movie codec the movies and streams play with (engine/media/movie.h): FFmpeg's Bink decoders
    // (media_ffmpeg/ffmpeg_movie.h), from the DLLs next to the exe.
    if (media::ffmpeg::usable()) {
        get_log("movies: FFmpeg's Bink decoders");
    } else {
        get_log("movies: FFmpeg's DLLs can't be used (above): the movies and the music / sound streams won't play");
    }
    media::install_movie(media::ffmpeg::movie());
    // NOT ORIGINAL: the video writer the demos are saved as videos with (engine/media/video_writer.h): FFmpeg's encoders
    // and MP4 muxer (media_ffmpeg/ffmpeg_video.h).
    media::install_video_writer(media::ffmpeg::open_video_writer);
    // NOT ORIGINAL: the input sources (engine/pad_input/input_source.h), in the original's order: DirectInput's (the
    // keyboard read once a frame, the joysticks, the original's pad read - none made since PartyMod's input), SDL's
    // game controllers and keyboard, then the exe's extensions' (the game's: the test-automation channel's pressed
    // buttons - a dev tool: nothing pressed unless the workspace's [features] automation is on).
    input::add_source(input::dinput::keyboard());
    input::add_source(sio::sdl_source());
    app::add_input_sources();
    // NOT ORIGINAL: the loading console's panel, which that backend draws (engine/gfx/loading_console.h).
    gfx::loading_console::install_panel(gfx::loading_console::panel_hooks());
    // NOT ORIGINAL: [features] debug_collision's log after each feeler query (game/rider/debug_collision.h).
    collision_overlay::install();
    sys::run_startup_initialisers();
    return sys::win_main(hInstance, hPrevInstance, lpCmdLine, nShowCmd);
}
