#pragma once

#include "base/core/api.h"

// NOT ORIGINAL: thug2-decomp.ini [features] mute_audio=1 (default 0: unchanged) silences all of the game's sound
// from the first frame - for test games in the agents' workspaces (tools/game/game_lock.ps1 and the launchers set
// it there), never the user's own install. A file `thug2-decomp-always-muted` beside the exe mutes it whatever the ini
// says: the workspaces carry one (tools/game's Set-WorkspaceMuted / ensureWorkspaceMuted), so a test that writes its
// own ini can't make a workspace game heard.
//
// app/ installs the muted sound output then (engine/audio/muted_device.h): the process's Windows audio session (the
// default endpoint's GUID_NULL session, the one DirectSound and the movie codec's sound play into) muted right
// after the output is made and unmuted when it's released (Windows keeps a session's mute for the exe's next run
// otherwise), every voice's volume silent and every movie's and stream's track at 0. The game's own volume settings
// (and what the save stores) are left alone.

namespace sound {

// The switch (read from the ini once).
bool& audio_muted();

// [features] mute_unfocused (default 1; live): the sound goes silent while the game's window hasn't the focus - a second
// reason to be silent beside mute_audio, the two combined by audio_silent(). The window's focus events set
// window_unfocused() (app/winmain.cpp: focus moving to one of the game's own windows, the editor's, doesn't count).
bool& mute_when_unfocused();
bool& window_unfocused();
// Whether the output is to be silent now: mute_audio, or mute_unfocused with the window out of focus.
bool audio_silent();

// Mutes (or unmutes) this process's audio session on the default playback device. False if there's no device
// or Core Audio refused.
THUG2_API bool set_audio_session_muted(bool muted);
// The session's mute as Windows has it (false without a device).
bool audio_session_muted();

} // namespace sound
