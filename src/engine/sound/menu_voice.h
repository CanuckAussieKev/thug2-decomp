#pragma once

#include <cstdint>

// NOT ORIGINAL - the menus' voice (round GAMEUI): the game's menu sounds are named cues - its scripts play SK6_Menu_Move,
// SK6_Menu_Select, SK6_Menu_Back... with PlaySound - and the front end's style (src/frontend/new_frontend_style.h) may
// voice a cue with another sound: the skin's (a board's clack for a choice, a scrape for Back). One hook, read by
// PlaySound (sound_cfuncs.cpp) before it plays anything; none set, or a sound the hook doesn't name: played as asked.
namespace sound {

// A sound about to be played: its name's checksum, volume and pitch (percent) - the voice may change all three. The
// volume is a share of the one the script asked for, unless the voice makes it `absolute` (round UISKATER: a ported
// career's menu sound plays at its own game's volume, whatever THUG2's script asked).
struct VoicedSound {
    uint32_t sound = 0;
    float volume = 100.0F;
    float pitch = 100.0F;
    bool absolute = false;
    bool silent = false; // (round T4GOALS3) not played at all - a cue the voice has no sound for in its place
};
using MenuVoice = void (*)(VoicedSound* voiced);

// The voice (null: none). The front end sets it once.
void set_menu_voice(MenuVoice voice);
[[nodiscard]] MenuVoice menu_voice();

} // namespace sound
