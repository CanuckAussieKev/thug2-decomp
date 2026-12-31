#pragma once

#include <cstdint>
#include <array>

#include "base/core/api.h"
#include "base/core/layout_32bit.h"
#include "engine/audio/audio_handles.h"

namespace objects {
class AudioStreamModule;
} // namespace objects
namespace script {
class Array;
} // namespace script

// Music: playlists of streamed tracks.
namespace audio {
constexpr int kPlaylistTracks = 80;      // tracks in a playlist
constexpr size_t kTrackNameBytes = 40;
constexpr size_t kTrackTitleSize = 100;     // a track's title as the music menu shows it
constexpr size_t kMaxUserTracks = 600;      // the user soundtrack's tracks
constexpr size_t kPlaylistPadBytes = 7;
constexpr size_t kPlaylistBytes = 0xCB0;
constexpr size_t kStreamNameCount = 8;
constexpr size_t kStreamBytes = 0x74;

// A playlist (0xCB0 bytes; three at 0x00698098, the current one's index at 0x0069BA9C): up to 80 tracks, and
// 128-bit masks of the tracks switched off (in the music menu) and those already played this round.
struct Playlist {
    std::array<std::array<char, kTrackNameBytes>, kPlaylistTracks> tracks; // a track's name first (the rest unknown)
    int count;
    uint32_t unknownc84_;
    std::array<uint64_t, 2> off; // tracks 0-63, 64-127
    std::array<uint64_t, 2> played;
    uint8_t unknownca8_; // set: no next track (cleared by queue_track, set by empty_queue / ChangeTrackState)
    std::array<uint8_t, kPlaylistPadBytes> padca9_;
};
static_assert(sizeof(Playlist) == kPlaylistBytes, "layout must match the original");

// 0x00452200 (reached by a jump from 0x00452910): start the next track when no stream is playing - on the
// script's chosen track for playlist 1, the track playing (0x0069806C) again when looping, else the next in the
// shuffled order of the playlist's tracks that are on (reshuffled when the order runs out; the last track
// played doesn't come first). Then runs a script (0x300CAD34) with the track's index. Originally from PartyMod Fixes: the shuffle
// draws from the C runtime's rand (seeded at start-up from the time), so the order differs from launch to
// launch.
// NOT ORIGINAL - the music's random numbers (this shuffle's, the draw that keeps the last track from coming first, and
// shuffle_user_soundtrack's) come from streams of its own, seeded with a fixed seed; the game's streams are never
// touched by the music. The original drew them from the game's: a track ends in real time (its stream's end), so where
// they fell in the game's sequence (4,000 numbers at a reshuffle - the first level of a session draws a new order)
// depended on the wall clock, and a stall or a slower machine changed every later random number
// (docs/design/simulation-rate.md "Determinism under load"). PartyMod's rand is the process's C runtime's (std::rand),
// not the game's (crt::game_rand, which demos seed), so it doesn't touch the game's either.
void play_next_track();

// PartyMod's shuffle draw (its our_random): one random number in [0, n) thrown away - the game's in the original, the
// music's own here (play_next_track) -, then rand() % n.
int shuffle_random(int count);

// 0x00452680 (reached by a jump from 0x00452910, when tracks play in order): like play_next_track, but the next
// track is the first of the playlist's tracks that's on and not played yet; when all are played the round
// starts again (nothing plays this time). No script's choice for playlist 1.
void play_next_track_in_order();

// 0x00452910: the music's per-frame update - the stream system's (0x00453940; a stream that ended: 0x00453BD0,
// and the music paused when it reports a failure), the streams that finished let go of, and every 64 frames,
// unless paused, the next track (play_next_track, or play_next_track_in_order when tracks don't play in random order
// and it isn't the user's playlist) - if the music is audible or it's playlist 1.
void tick_frame();

struct FamData;
using StreamAmpCurve = FamData;

// The three streams (0x74 bytes each, at 0x0069B938; started by start_stream / PlayStream, stream.h).
struct Stream {
    uint32_t name;         // +0 what's playing (a checksum: the id asked for, or the stream's)
    uint32_t id;           // +4 the stream's id
    float volume;          // +8 percent (100; play_stream_at_object scales it)
    float dropoff;         // +0xC (1020)
    int channel;           // +0x10 the platform's stream (-1: any; 0x00453270 says whether it's playing)
    int priority;          // +0x14
    int option;            // +0x18 PlayStream's (the script's 0xE46111E0)
    int name_position_;    // +0x1C (set 0; counts down as names are taken off the front)
    int name_count_;       // +0x20 names in use
    uint32_t begin_frame_; // +0x24 the frame it started (frame_clock::get_draw_frame)
    uint8_t use_pos_info_; // +0x28 its volume follows the owner's position (play_stream_at_object)
    std::array<uint8_t, 3> pad29;
    int falloff_curve_; // +0x2C
    StreamAmpCurve* listener; // +0x30 the stream's frame amplitudes (checksum and size cleared when it ends)
    struct Name {
        uint32_t checksum;
        StreamAmpCurve* frame_amp_;
    };
    std::array<Name, kStreamNameCount> names; // +0x34 its names (AddStream adds more) and their frame amplitudes
};
static_assert(core::layout_32bit(sizeof(Stream) == kStreamBytes), "layout must match the original");

// The music's data (music_player.cpp): the playlists and their track titles (100 characters per track, those of playlist 0),
// the three streams and the objects that started them, and the user soundtrack's shuffled order.
static_assert(core::layout_32bit(sizeof(Stream) == kStreamBytes), "layout must match the original");

// 0x00450220: whether no stream with this id is playing.
bool stream_id_finished(uint32_t id);
// 0x00450260: the stream playing with this id, else the one playing this name; -1 if none.
int find_playing_stream(uint32_t id_or_name);
// 0x004502D0: the first id from `id` up that no playing stream has.
uint32_t free_stream_id(uint32_t id);

// User soundtracks (the PC's own music folders, platform code at 0x004542D0 and on).
// 0x00450310: shuffle the order the current user soundtrack's tracks play in (at most 600; 2000 random swaps;
// the track last first before isn't first again).
void shuffle_user_soundtrack();
// 0x004503D0: play user soundtrack `soundtrack` (from the top of its shuffled order when shuffling is on).
void use_user_soundtrack(int soundtrack);
// 0x00450410: back to the game's own music.
void use_standard_soundtrack();
// 0x00450420: a jump to 0x004531A0 (the platform's music stop; not rewritten yet).
void stop_user_soundtrack();
// 0x004B2350: a jump to 0x004542D0 - the number of user soundtracks (found on first use; not rewritten yet).
int get_num_soundtracks();
// 0x004B2360: user soundtrack `index`'s name (wide) as text in a static buffer (0x00701590): at most 99
// characters, each through wsprintf's "%ls"; ones that don't convert, and the bytes 0xA1-0xAC, become '~'.
// "~" for no such soundtrack.
const char* get_soundtrack_name(int index);

// 0x00450430: whether the music is paused.
THUG2_API bool music_is_paused();
// 0x00450440 / 0x00450450: the music and sound effects volumes (0-100; 50 and 100 at start).
float get_music_volume();
float get_sfx_volume();
// 0x00450460: 1 if tracks play in random order (on at start), else 0.
int random_track_order();
// 0x00450470: loop the current track (play_next_track plays it again).
void set_music_looping(bool loop);
// 0x00450480 / 0x004504B0: playlist 0's masks of tracks switched off (0-63, 64-127).
void get_tracks_off(uint64_t* low, uint64_t* high);
void set_tracks_off(uint64_t low, uint64_t high);
// 0x004504E0: the volume of the user soundtrack, when it's the one playing (0x00453400, not rewritten yet).
void set_user_soundtrack_volume(float volume);

// NOT ORIGINAL (round C4MUSIC) - a soundtrack of its own in place of the game's: a ported career plays its source
// game's songs (its overlay entry's `music`, the converter's - game/skate/ported_career.cpp). `tracks` is an array of
// structures as the script global playlist_tracks holds the game's - {band track_title genre path} -, `name` the
// soundtrack's (the career). While it's on:
//  - playlist 0 holds its tracks, titled "band: track title" as LoadPermSongs titles the game's, and the global
//    playlist_tracks is a copy of `tracks` - every screen that shows a track (the song's title on screen, the pause
//    menu, the sound options' playlist) reads that, so they show the soundtrack's;
//  - the game's playlist 0 and its titles are put aside, the tracks the player switched off included:
//    get_tracks_off / set_tracks_off (the save file's) read and write the game's;
//  - the player's settings stand as they are: the music volume, random or in order, a user soundtrack (it still
//    plays in place of either);
//  - the track playing stops and the next one comes from the soundtrack, shuffled anew (play_next_track).
// A null `tracks` brings the game's back the same way. Nothing changes while the music is off (no sound).
void use_soundtrack(uint32_t name, script::Array* tracks);
// The soundtrack on (use_soundtrack's name), 0 while it's the game's.
uint32_t soundtrack_in_use();
// (round CAREERPLAYLIST) The soundtrack's own masks of tracks switched off (the player's playlist choices - what
// ChangeTrackState, the playlist menu and its genre toggles set), read / written while a soundtrack is on; false (nothing
// read or written) while the game's is. The career's file keeps them (game/skate/ported_career.cpp): each source game
// saved its playlist's off flags in its own save (THPS3 one 32-bit mask, THPS4 64 tracks, THUG1 THUG2's 128).
bool get_soundtrack_tracks_off(uint64_t* low, uint64_t* high);
bool set_soundtrack_tracks_off(uint64_t low, uint64_t high);

// The playlists and the music track (the script commands of the same names call these). Each does nothing
// (returns 0 / false) while the music is off: no sound, the null sound platform (0x007CEFA8 == 2), or the music
// header not loaded.

// 0x00450F70: pause (1) or unpause (0) the music; -1 unpauses only if it wasn't paused when last paused with 1
// (pausing notes whether it was). Scripts::fetch_int_value(0xD7BB618D) is read and ignored (a compiled-out debug print).
THUG2_API void pause_music(int pause);
// 0x004510B0: the music volume (0-100; others ignored). Applied to the track playing if it's the music's
// (stream type 0) - for playlists other than 0 only when the script integer 0x450BAE2D is set.
void set_music_volume(float volume);
// 0x00451130: the volume of streams played on the music's channel (PlayMusicStream: stream type 1) - 0-100;
// applied if one is playing. (The value get_sfx_volume reads.)
void set_music_stream_volume(float volume);
// 0x004511A0: add a track (the stream's file name, upper-cased; at most 80) to playlist `list`; for playlist 0 also
// its title (at most 99 characters; "No title provided" for none) - kept in one table by the track's index.
void queue_track(const char* name, int list, const char* title);
// 0x004512D0: empty playlist `list` (its masks cleared; marked as having no track to play).
void empty_queue(int list);
// 0x00451350: skip to the next track (stops the one playing; playlist 0 only).
void skip_music_track();
// 0x00451380: tracks in random order (non-zero) or in order; a positive mode also shuffles the user soundtrack
// and starts it from the top. The current playlist's round starts again.
void set_random_mode(int mode);
// 0x00451400: the volume of the track starting: the music volume for a user soundtrack, the sound effects volume
// for playlist 1 unless the script integer 0x450BAE2D is set, else unchanged.
void apply_track_volume();
// 0x00451450: whether track `track` of playlist `list` is the one playing (same name).
bool is_track_playing(int list, int track);
// NOT ORIGINAL (round PORTGAP) - playlist 0's track `track`'s title as the music keeps it ("band: track title", as
// LoadPermSongs and use_soundtrack title the tracks); null past its tracks or with the music off.
const char* track_title_at(int track);
// 0x004514C0: the number of tracks in playlist `list`.
int track_total(int list);
// 0x00451500: track `track` of playlist `list`'s file name after its last \ or /. With the music off: "Empty."
// (written over playlist 0's first track).
const char* track_label_at(int track, int list);
// 0x004515A0: play from playlist `list` (the track playing stops if it changes).
void set_music_mode(int list);
// 0x004515E0: load the music's header (PC: nothing to load) - the music is on while it succeeds.
bool load_music_header(const char* name);
// 0x00451C70: switch track `track` of playlist `list` off (stopping it if it's playing) or on; the shuffle starts
// again. Marks the playlist as having no track to play only when it's empty (the original's check, see source).
void change_track_state(int track, bool off, int list);
// 0x004520D0: play the music track `name` (copied to 0x0069806C; looping or not) at the music volume (the sound
// effects volume for playlists other than 0 unless the script integer 0x450BAE2D is set). A track that doesn't
// start is switched off in the current playlist (unless the debug checks are on). Not while a music stream plays.
void play_track(const char* name, bool loop);

// NOT ORIGINAL - the sound output (0x007D6A38: DirectSound's device, made through audio::Device; null without sound),
// as the audio code keeps it.
SoundOutput* get_sound_device();
void set_sound_device(SoundOutput* device);

} // namespace audio
