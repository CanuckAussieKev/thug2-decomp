// Music: picking the next track of a playlist.
// Contains code from PartyMod (MIT, (c) 2024 PARTYMANX) - see THIRD_PARTY_NOTICES.md (PartyMod's changes in it).

#include "engine/audio/music_player.h"
#include "engine/audio/audio_handles.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <array>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "base/core/stubs.h"
#include "base/maths/random.h"
#include "engine/audio/music_api.h"
#include "engine/audio/music_log.h"
#include "engine/audio/stream.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/sound/sfx.h"
#include "engine/sys/game_config.h"
#include "engine/objects/stream_component.h"
#include "base/core/compiler.h"
#include "base/core/checked_index.h"
#include "engine/audio/audio_state.h"
#include "base/core/no_destroy.h"
#include "base/core/str.h"
#include "engine/gfx/engine_parts.h"
#include "platform/run_log.h"
#include <gsl/pointers>

namespace audio {

MusicState& music_state()
{
    static core::NoDestroy<MusicState> state;
    return state.get();
}

SoundOutput* get_sound_device() { return music_state().sound_device(); }
void set_sound_device(SoundOutput* device) { music_state().set_sound_device(device); }

namespace {
constexpr int kTracksPerMask = 64;        // a playlist's masks are two 64-bit words
constexpr size_t kSpecialTrackSize = 44;
constexpr uint32_t kCurrentTrack = 0x8D02705DU;                 // current_track
constexpr uint32_t kSpawnUpdateMusicTrackText = 0x300CAD34U;    // spawn_update_music_track_text
constexpr uint32_t kDebugSoundFx = 0xD7BB618DU;                 // DebugSoundFX
constexpr uint32_t kForceAmbientSfxToMusicVolume = 0x450BAE2DU; // ForceAmbientSFXToMusicVolume
constexpr int kCaseOffset = 0x20;                              // 'a' - 'A'
constexpr int kTitleLastIndex = 99;                            // the last character of a title: the NUL goes here
constexpr size_t kNoTitleBytes = 18;                           // "No title provided" and its NUL
constexpr size_t kEmptyTitleBytes = 7;                         // "Empty." and its NUL
constexpr int kShuffleAttempts = 2000;
constexpr int kUpdateFrameMask = 0x3F;                         // the music is checked every 64 frames
constexpr size_t kNumberTextSize = 12;
constexpr int kLatinSymbolFirst = 0xA1;                        // the Latin-1 symbols a title's text turns into plain characters
constexpr int kLatinSymbolLast = 0xAC;
// NOT ORIGINAL grouping - the shuffled track order, the special track, the soundtrack's name and the player's flags.
// Made on first use, never destroyed (shuffle_state()).
struct ShuffleState {
    std::array<int, kMaxUserTracks> track_order_{}; // the shuffled order (the word before it, 0x00696D9C, is read once)
    std::array<char, kSpecialTrackSize> special_track_{};
    std::array<char, kTrackTitleSize> soundtrack_name_{};
    uint8_t random_order_{1};
    bool reshuffle_{true};
    int order_count_{1};
    bool looping_{};
    int cleared_by_clear_playlist_{};
    bool bgm_held_{};
    int order_position_{};
    bool music_paused_before_{};
};

ShuffleState& shuffle_state()
{
    static core::NoDestroy<ShuffleState> state;
    return state.get();
}

std::array<Playlist, 2>& get_playlists() { return music_state().playlists(); }
int& current_playlist() { return music_api_state().current_playlist(); }
// The track playing (40 bytes, just before the playlists) and whether it loops (SetMusicLooping).
std::array<char, kSpecialTrackSize>& special_track() { return shuffle_state().special_track_; }

bool& get_looping() { return shuffle_state().looping_; }
int& current_track() { return music_api_state().current_track_index(); }

// The shuffled order: the indices of the tracks that are on, how many, and the position of the last one
// played. The track played before the shuffle is read at order[count - 1] - with an empty order that's the
// word before it (0x00696D9C, the movie frame dump counter).
std::array<int, kMaxUserTracks>& get_order() { return shuffle_state().track_order_; }
int& order_count() { return shuffle_state().order_count_; }
int& order_position() { return shuffle_state().order_position_; }
bool& reshuffle() { return shuffle_state().reshuffle_; }

bool music_on()
{
    return (music_state().sound_device() != nullptr) && game_config::hardware() != 2 &&
           music_state().music_header_loaded();
}
// The same for streamed sound effects (0x0067D7E1).
bool streams_on()
{
    return (music_state().sound_device() != nullptr) && game_config::hardware() != 2 && music_state().streams_on();
}

std::array<Stream, 3>& get_streams() { return music_state().streams(); }
constexpr int kStreams = 3;
// Whether the platform's stream `channel` is playing (stream_status: 1 free, 2 playing).
bool get_playing(const Stream& stream) { return stream_status(stream.channel) != 1; }
// The stream components that started each stream (null: none); each notes the stream's id.
std::array<objects::AudioStreamModule*, 3>& stream_owners() { return music_state().stream_owners(); }
int& frame_count() { return music_api_state().frame_count(); }

// The user soundtrack: which, whether it's playing (in place of the game's music), its shuffled order and the
// track in it, whether it's shuffled.
int& user_soundtrack() { return music_api_state().user_soundtrack(); }
bool& custom_soundtrack_active() { return music_api_state().custom_playlist_on(); }
std::array<int, kMaxUserTracks>& user_order() { return music_state().user_order(); }
constexpr int kUserOrderSize = 600;
uint32_t& user_track() { return music_api_state().user_track(); }
uint32_t& user_position() { return music_api_state().user_position(); }
bool shuffle_user() { return music_state().shuffle_user(); }

// 1 << n as the C runtime's 64-bit shift (__allshl) does it: by n's low byte, 0 from 64 up.
uint64_t get_bit(int bit)
{
    auto shift = static_cast<uint8_t>(bit);
    return shift >= kTracksPerMask ? 0 : uint64_t{1} << shift;
}
bool is_off(const Playlist& list, int track)
{
    return track < kTracksPerMask ? (get_bit(track) & core::at(list.off, 0)) != 0 : (get_bit(track - kTracksPerMask) & core::at(list.off, 1)) != 0;
}

// The track's start: the stream played, and the script told which track it is.
void start_track(Playlist& list, int track)
{
    play_track(core::at(list.tracks, track).data(), false);
    current_track() = track;
    gsl::owner<script::Struct*> params = script::new_struct();
    params->put_int(checksums::Name{kCurrentTrack}, current_track());
    script::launch_script(kSpawnUpdateMusicTrackText, params, nullptr, false, nullptr);
    if (params) {
        params->get_clear();
        script::delete_struct(params);
    }
}

// The volumes (0-100): the music's, and that of streams played on the music's channel.
float& current_music_volume() { return music_state().music_volume(); }
float& music_stream_volume() { return music_state().music_stream_volume(); }
// What the music's channel plays: 0 a track, 1 a music stream (0x00450EF0), 2 another kind of stream (0x004509E0).
int& music_channel_kind() { return music_state().bgm_stream_kind(); }
// Set by the music's initialisation (0x00450D60).
bool initialised() { return music_api_state().initialised(); }
bool& music_halted() { return shuffle_state().bgm_held_; }
bool& music_paused_before() { return shuffle_state().music_paused_before_; }
bool& music_header_loaded() { return music_state().music_header_loaded(); }
uint8_t& random_order() { return shuffle_state().random_order_; }
bool& shuffle_user_flag() { return music_state().shuffle_user(); }
// Playlist 0's track titles, by the track's index (100 characters each).
char* get_title(int track) { return core::at(music_state().track_titles(), track).data(); }
// A global empty_queue clears (just past the three streams; nothing else uses it).
int& cleared_by_clear_playlist() { return shuffle_state().cleared_by_clear_playlist_; }

// The platform's music: its volume and pause (music 1 / streams 0).
void set_platform_volume(float volume) { platform_set_music_volume(volume); }
void platform_pause(bool pause, int music) { pause_streams(pause, music); }
// The sound effects manager's volume (the original calls it as a method of 0x006F85A8; it reads a global).
float sfx_volume() { return sound::fetch_master_loudness(); }
// 0x005B9760 (the shared `return true` stub): whether the file is there (the PS2's check, nothing on the PC).
bool file_there(const char* /*unused*/, int /*unused*/) { return stubs::return_true(); }
// A script integer that's read and ignored: what used it is compiled out (debug output).
void read_debug_flag() { script::fetch_int_value(kDebugSoundFx); }
// Set: playlists other than 0 play at the music volume, not the sound effects one.
bool other_lists_at_music_volume() { return script::fetch_int_value(kForceAmbientSfxToMusicVolume) != 0; }

bool in_range(float volume) { return !(volume > 100.0F) && !(volume < 0.0F); } // (NaN passes)

// NOT ORIGINAL - the music's own random streams (play_next_track's and shuffle_user_soundtrack's shuffles). The
// original drew them from the game's: a track ends when its stream does, in real time, so where in the game's sequence
// those draws fell (4,000 at a reshuffle) depended on the wall clock, and a stall moved every later random number of
// the game. Seeded once, always with the same seed; the game's streams are never touched by the music.
constexpr uint32_t kMusicRandomSeed = 0x4D555349U; // ("MUSI")
maths::RandomStreams& music_streams()
{
    static core::NoDestroy<maths::RandomStreams> streams{maths::seeded_streams(kMusicRandomSeed)};
    return streams.get();
}

// NOT ORIGINAL - the music's streams swapped in for the game's over a scope that draws them, and back out after.
class MusicDraws {
public:
    MusicDraws() : own_(music_streams()) {}

private:
    maths::OwnStreams own_;
};

// NOT ORIGINAL (round C4MUSIC) - a soundtrack of its own in place of the game's (use_soundtrack): its name (0: the
// game's is on), the game's playlist 0 and titles put aside, and the script global playlist_tracks' own array put
// aside for the copy of the soundtrack's it holds meanwhile.
constexpr uint32_t kPlaylistTracksGlobal = 0x34E4D9E2U; // playlist_tracks
constexpr uint32_t kTrackPath = 0xF4AB74F0U;            // path
constexpr uint32_t kTrackBand = 0xB7205D14U;            // band
constexpr uint32_t kTrackTitle = 0xA43E2533U;           // track_title
struct SoundtrackSwap {
    uint32_t name{};
    Playlist game_list{};
    std::array<std::array<char, kTrackTitleSize>, kPlaylistTracks> game_titles{};
    script::Array* game_tracks{};
    gsl::owner<script::Array*> tracks{};
};

SoundtrackSwap& soundtrack_swap()
{
    static core::NoDestroy<SoundtrackSwap> swap;
    return swap.get();
}

// The game's own playlist 0: put aside while a soundtrack of its own is on.
Playlist& game_playlist()
{
    SoundtrackSwap& swap = soundtrack_swap();
    return swap.name != 0U ? swap.game_list : core::at(get_playlists(), 0);
}

// A new round of playlist 0: nothing played yet, the order shuffled anew, from its first track.
void restart_order()
{
    Playlist& playlist = core::at(get_playlists(), 0);
    core::at(playlist.played, 0) = 0;
    core::at(playlist.played, 1) = 0;
    reshuffle() = true;
    current_track() = 0;
}

// The game's soundtrack back: its playlist, titles and playlist_tracks; the soundtrack's copy freed.
void put_back_game_soundtrack()
{
    SoundtrackSwap& swap = soundtrack_swap();
    stop_music();
    core::at(get_playlists(), 0) = swap.game_list;
    music_state().track_titles() = swap.game_titles;
    script::SymbolTableEntry* global = script::find_symbol(kPlaylistTracksGlobal);
    if (global != nullptr && global->type() == script::QbValueKind::kArray && global->value().array() == swap.tracks) {
        global->value().set_array(swap.game_tracks);
    }
    script::free_array(swap.tracks);
    get_log("music: soundtrack %08x off - the game's back (%d tracks)", swap.name, swap.game_list.count);
    swap.tracks = nullptr;
    swap.game_tracks = nullptr;
    swap.name = 0;
    restart_order();
}

} // namespace

// 0x00450F70
void pause_music(int pause)
{
    if (!music_on()) {
        return;
    }
    if (pause == -1) {
        if (music_paused_before()) {
            return;
        }
        pause = 0;
    }
    if (pause == 0) {
        read_debug_flag();
        music_halted() = false;
        platform_pause(false, 1);
    } else if (pause == 1) {
        read_debug_flag();
        music_paused_before() = music_halted();
        music_halted() = true;
        platform_pause(true, 1);
    }
}

// 0x004510B0
void set_music_volume(float volume)
{
    if (!music_on() || !in_range(volume)) {
        return;
    }
    current_music_volume() = volume;
    if (!initialised() || music_channel_kind() != 0) {
        return;
    }
    if (current_playlist() != 0 && !other_lists_at_music_volume()) {
        return;
    }
    set_platform_volume(volume);
}

// 0x00451130
void set_music_stream_volume(float volume)
{
    if (!music_on() || !in_range(volume)) {
        return;
    }
    music_stream_volume() = volume;
    if (initialised() && music_channel_kind() == 1) {
        set_platform_volume(volume);
    }
}

// 0x004511A0
void queue_track(const char* name, int list, const char* title)
{
    if (!music_on()) {
        return;
    }
    Playlist& playlist = core::at(get_playlists(), list);
    if (playlist.count >= kPlaylistTracks) {
        return;
    }
    auto& slot_text = core::at(playlist.tracks, playlist.count);
    text::copy_into(slot_text, name); // (the slot is 40 bytes; names are shorter)
    const char* track = slot_text.data();
    for (size_t i = 0; i < std::strlen(track); ++i) {
        auto character = static_cast<signed char>(core::at(slot_text, i));
        if (character >= 'a' && character <= 'z') {
            core::at(slot_text, i) = static_cast<char>(character - kCaseOffset);
        }
    }
    if (list == 0) {
        char* slot = get_title(playlist.count);
        if (title) {
            THUG2_MSVC_WARNING(suppress : 4996) // (terminated by hand, as in the original)
            std::strncpy(slot, title, kTrackTitleSize);
            core::at(std::span<char>(slot, kTrackTitleSize), kTitleLastIndex) = 0;
        } else {
            std::memcpy(slot, "No title provided", kNoTitleBytes); // "No title provided"
        }
    }
    if (file_there(track, 1)) {
        playlist.unknownca8_ = 0;
        ++playlist.count;
    }
}

// 0x004512D0
void empty_queue(int list)
{
    if (!music_on()) {
        return;
    }
    Playlist& playlist = core::at(get_playlists(), list);
    playlist.count = 0;
    playlist.unknownca8_ = 1;
    core::at(playlist.off, 0) = 0;
    core::at(playlist.off, 1) = 0;
    core::at(playlist.played, 0) = 0;
    core::at(playlist.played, 1) = 0;
    cleared_by_clear_playlist() = 0;
}

// 0x00451350
void skip_music_track()
{
    if (music_on() && current_playlist() == 0) {
        stop_music();
    }
}

// 0x00451380
void set_random_mode(int mode)
{
    if (!music_on()) {
        return;
    }
    random_order() = static_cast<uint8_t>(mode != 0);
    shuffle_user_flag() = mode > 0;
    if (mode != 0) {
        shuffle_user_soundtrack();
        user_position() = 0;
        user_track() = core::at(user_order(), 0);
    }
    Playlist& playlist = core::at(get_playlists(), current_playlist());
    core::at(playlist.played, 0) = 0;
    core::at(playlist.played, 1) = 0;
}

// 0x00451400
void apply_track_volume()
{
    const bool at_music_volume = other_lists_at_music_volume();
    if (custom_soundtrack_active()) {
        set_platform_volume(current_music_volume());
    } else if (current_playlist() == 1 && !at_music_volume) {
        set_platform_volume(sfx_volume());
    }
}

// 0x00451450
bool is_track_playing(int list, int track)
{
    if (!music_on() || music_status() == 1) { // 1: no stream playing
        return false;
    }
    if (track >= core::at(get_playlists(), list).count) {
        return false;
    }
    const uint32_t name = checksums::hash_from_text(core::at(core::at(get_playlists(), list).tracks, track).data());
    return checksums::hash_from_text(static_cast<const char*>(special_track().data())) == name;
}

// NOT ORIGINAL (round PORTGAP)
const char* track_title_at(int track)
{
    if (!music_on() || track < 0 || track >= core::at(get_playlists(), 0).count) {
        return nullptr;
    }
    return get_title(track);
}

// 0x004514C0
int track_total(int list) { return music_on() ? core::at(get_playlists(), list).count : 0; }

// 0x00451500
const char* track_label_at(int track, int list)
{
    if (!music_on()) {
        char* first = core::at(core::at(get_playlists(), 0).tracks, 0).data();
        std::memcpy(first, "Empty.", kEmptyTitleBytes); // "Empty."
        return first;
    }
    const char* name = core::at(core::at(get_playlists(), list).tracks, track).data();
    const std::string_view full(name);
    size_t file_at = 0;
    for (size_t i = 0; i < full.size(); ++i) {
        if (core::at(full, i) == '\\' || core::at(full, i) == '/') {
            file_at = i + 1;
        }
    }
    return std::next(name, static_cast<std::ptrdiff_t>(file_at));
}

// 0x004515A0
void set_music_mode(int list)
{
    if (!music_on()) {
        return;
    }
    if (current_playlist() != list) {
        stop_music();
    }
    current_playlist() = list;
}

// 0x004515E0
bool load_music_header(const char* name)
{
    if (!music_on()) {
        return false;
    }
    music_header_loaded() = file_there(name, 0);
    return music_header_loaded();
}

// 0x00451C70
void change_track_state(int track, bool off, int list)
{
    if (!music_on()) {
        return;
    }
    Playlist& playlist = core::at(get_playlists(), list);
    reshuffle() = true;
    if (!off) {
        if (track < kTracksPerMask) {
            core::at(playlist.off, 0) &= ~get_bit(track);
        } else {
            core::at(playlist.off, 1) &= ~get_bit(track - kTracksPerMask);
        }
        playlist.unknownca8_ = 0;
        return;
    }
    if (track < kTracksPerMask) {
        core::at(playlist.off, 0) |= get_bit(track);
    } else {
        core::at(playlist.off, 1) |= get_bit(track - kTracksPerMask);
    }
    if (is_track_playing(list, track)) {
        stop_music();
    }
    // Original quirk: every track is tested against both masks (1 << (i - 64) is 0 for i < 64), so any track at
    // all counts as one that's on - only an empty playlist is marked.
    const uint64_t low = core::at(playlist.off, 0);
    for (int i = 0; i < playlist.count; ++i) {
        if ((get_bit(i) & low) == 0 || (get_bit(i - kTracksPerMask) & core::at(playlist.off, 1)) == 0) {
            playlist.unknownca8_ = 0;
            return;
        }
    }
    playlist.unknownca8_ = 1;
}

// 0x004520D0
void play_track(const char* name, bool loop)
{
    if (!music_on() || music_channel_kind() != 0) {
        return;
    }
    text::copy_into(special_track(), name); // (40 bytes, as in the original)
    const char* playing = special_track().data();
    const int list = current_playlist();
    const bool at_music_volume = other_lists_at_music_volume();
    const float volume = list != 0 && !at_music_volume ? sfx_volume() : current_music_volume();
    get_looping() = loop;
    music_log::track_started(playing); // NOT ORIGINAL - [debug] music_log
    if (play_track_by_name(playing, volume) || game_config::from_cd()) { // (the debug checks)
        return;
    }
    // It doesn't play: switch it off.
    Playlist& playlist = core::at(get_playlists(), list);
    for (int i = 0; i < playlist.count; ++i) {
        const uint32_t crc = checksums::hash_from_text(core::at(playlist.tracks, i).data());
        if (checksums::hash_from_text(name) == crc) {
            change_track_state(i, true, list);
            return;
        }
    }
}

// PartyMod's our_random, at the shuffle's two draws (0x004523A7 / 0x004523B4). It keeps drawing a Rnd number, thrown
// away, so the stream advances as the original's did - the music's own streams here (MusicDraws), the game's in the
// original. (rand() % 0 would divide by zero; Rnd(0) is 0, so that's kept for an empty order.)
int shuffle_random(int count)
{
    const int game = maths::rnd(count);
    if (count == 0) {
        return game;
    }
    return std::rand() % count;
}

// 0x00452200
void play_next_track()
{
    const MusicDraws draws; // NOT ORIGINAL (the music's own random numbers)
    Playlist& list = core::at(get_playlists(), current_playlist());
    if (!music_on() || (list.unknownca8_ != 0U)) {
        return;
    }
    if (music_status() != 1) { // 1: no stream playing
        return;
    }
    music_state().set_bgm_stream_kind(0);
    apply_track_volume(); // the music volume
    if (current_playlist() == 1) {
        const int track = script::fetch_int_value(0xF18AB1F9U);
        if (track < core::at(get_playlists(), 1).count) {
            play_track(core::at(core::at(get_playlists(), 1).tracks, track).data(), false);
        }
        return;
    }
    if (get_looping()) {
        play_track(static_cast<const char*>(special_track().data()), true);
        return;
    }
    if (list.count == 0) {
        return;
    }

    int position = 0;
    if (reshuffle()) {
        // (an empty order: the original reads the word before it, which is the movie frame dump counter - by name
        // here, as our globals aren't laid out as the original's)
        const int last = order_count() > 0 ? core::at(get_order(), order_count() - 1) : render::engine_parts().movie_dump_count();
        order_count() = 0;
        int count = 0;
        for (int track = 0; track < list.count; ++track) {
            if (!is_off(list, track)) {
                core::at(get_order(), count++) = track;
            }
        }
        order_count() = count;
        debug::printf("shuffling random song order num_songs=%i\n",
                      count); // "shuffling random song order num_songs=%i\n"
        // 2000 swaps of two random places. PartyMod draws them with shuffle_random; the original with
        // maths::Rnd(order_count()).
        for (int i = 0; i < kShuffleAttempts; ++i) {
            const int first = shuffle_random(order_count());
            const int second = shuffle_random(order_count());
            if (first != second) {
                const int swap = core::at(get_order(), first);
                core::at(get_order(), first) = core::at(get_order(), second);
                core::at(get_order(), second) = swap;
            }
        }
        // Not the last one again first: swap it with another place (this draw is Rnd's, under PartyMod too - the music's own streams).
        if (core::at(get_order(), 0) == last) {
            const int other = order_count() > 1 ? maths::rnd(order_count() - 1) + 1 : 0;
            const int swap = core::at(get_order(), 0);
            core::at(get_order(), 0) = core::at(get_order(), other);
            core::at(get_order(), other) = swap;
        }
        order_position() = 0;
        reshuffle() = false;
        core::at(list.played, 0) = 0;
        core::at(list.played, 1) = 0;
        position = 0;
    } else {
        position = ++order_position();
        if (position >= order_count() - 1) {
            reshuffle() = true;
        }
    }
    if (list.count <= 0) {
        return;
    }
    // The track at that position, unless it's off or already played (then nothing). (The original repeats
    // this same test list.count times.)
    const int track = core::at(get_order(), position);
    if ((get_bit(track) & core::at(list.off, 0)) == 0 && track < kTracksPerMask && (get_bit(track) & core::at(list.played, 0)) == 0) {
        core::at(list.played, 0) |= get_bit(track);
        start_track(list, track);
    } else if ((get_bit(track - kTracksPerMask) & core::at(list.off, 1)) == 0 && track >= kTracksPerMask && (get_bit(track - kTracksPerMask) & core::at(list.played, 1)) == 0) {
        core::at(list.played, 1) |= get_bit(track - kTracksPerMask);
        start_track(list, track);
    }
}

// 0x00452680
void play_next_track_in_order()
{
    if (!music_on()) {
        return;
    }
    Playlist& list = core::at(get_playlists(), current_playlist());
    if (list.unknownca8_ != 0U) {
        return;
    }
    if (music_status() != 1) { // 1: no stream playing
        return;
    }
    music_state().set_bgm_stream_kind(0);
    apply_track_volume(); // the music volume
    if (get_looping()) {
        play_track(static_cast<const char*>(special_track().data()), true);
        return;
    }
    for (int track = 0; track < list.count; ++track) {
        if ((get_bit(track) & core::at(list.off, 0)) == 0 && track < kTracksPerMask && (get_bit(track) & core::at(list.played, 0)) == 0) {
            core::at(list.played, 0) |= get_bit(track);
            start_track(list, track);
            return;
        }
        if ((get_bit(track - kTracksPerMask) & core::at(list.off, 1)) == 0 && track >= kTracksPerMask && (get_bit(track - kTracksPerMask) & core::at(list.played, 1)) == 0) {
            core::at(list.played, 1) |= get_bit(track - kTracksPerMask);
            start_track(list, track);
            return;
        }
    }
    core::at(list.played, 0) = 0;
    core::at(list.played, 1) = 0;
}

// 0x00452910
void tick_frame()
{
    if (!music_state().sound_device() || game_config::hardware() == 2) {
        return;
    }
    if (!music_state().music_header_loaded() && !music_state().streams_on()) {
        return;
    }
    const int streams = update_streams(); // the stream system's update
    if (streams != 0) {
        if (streams_on()) {
            halt_streams();
        }
        if (streams < 0) {
            stop_music(); // pause the music
        }
    }
    ++frame_count();
    for (int i = 0; i < kStreams; ++i) {
        objects::AudioStreamModule*& owner = core::at(stream_owners(), i);
        if (owner && !update_stream_volume(i)) { // (false: the stream is over)
            core::at(owner->streams(), i) = 0;
            owner = nullptr;
        }
    }
    for (int i = 0; i < kStreams; ++i) {
        Stream& stream = core::at(get_streams(), i);
        if (stream.listener && !get_playing(stream)) {
            if (stream.listener->name != 0U) {
                stream.listener->name = 0;
                stream.listener->size = 0;
            }
            stream.listener = nullptr;
        }
    }
    if ((frame_count() & kUpdateFrameMask) != 0) {
        return;
    }
    const int playlist = current_playlist();
    if (music_state().music_volume() == 0.0F && playlist != 1) { // (the music volume)
        return;
    }
    if (music_is_paused()) {
        return;
    }
    if ((random_track_order() == 0) && playlist != 1) {
        play_next_track_in_order();
    } else {
        play_next_track();
    }
}

// 0x00450220
bool stream_id_finished(uint32_t id)
{
    for (int i = 0; i < kStreams; ++i) {
        if (core::at(get_streams(), i).id == id && get_playing(core::at(get_streams(), i))) {
            return false;
        }
    }
    return true;
}

// 0x00450260
int find_playing_stream(uint32_t id_or_name)
{
    for (int i = 0; i < kStreams; ++i) {
        if (core::at(get_streams(), i).id == id_or_name && get_playing(core::at(get_streams(), i))) {
            return i;
        }
    }
    for (int i = 0; i < kStreams; ++i) {
        if (core::at(get_streams(), i).name == id_or_name && get_playing(core::at(get_streams(), i))) {
            return i;
        }
    }
    return -1;
}

// 0x004502D0
uint32_t free_stream_id(uint32_t id)
{
    for (;; ++id) {
        bool used = false;
        for (int i = 0; i < kStreams && !used; ++i) {
            used = core::at(get_streams(), i).id == id && get_playing(core::at(get_streams(), i));
        }
        if (!used) {
            return id;
        }
    }
}

// 0x00450310 (with Rnd - the music's own streams, MusicDraws: PartyMod's shuffle change is only in play_next_track's)
void shuffle_user_soundtrack()
{
    const MusicDraws draws; // NOT ORIGINAL (the music's own random numbers)
    int count = user_soundtrack_tracks(user_soundtrack()); // the soundtrack's tracks
    if (count == 0) {
        return;
    }
    count = std::min(count, kUserOrderSize);
    const int last = core::at(user_order(), count - 1); // (the last of the order before - not the track played last)
    for (int i = 0; i < count; ++i) {
        core::at(user_order(), i) = i;
    }
    for (int i = 0; i < kShuffleAttempts; ++i) {
        const int first = maths::rnd(count);
        const int second = maths::rnd(count);
        const int swap = core::at(user_order(), first);
        core::at(user_order(), first) = core::at(user_order(), second);
        core::at(user_order(), second) = swap;
    }
    if (core::at(user_order(), 0) == last) {
        const int other = count > 1 ? maths::rnd(count - 1) + 1 : 0;
        const int swap = core::at(user_order(), 0);
        core::at(user_order(), 0) = core::at(user_order(), other);
        core::at(user_order(), other) = swap;
    }
}

// 0x004503D0
void use_user_soundtrack(int soundtrack)
{
    user_soundtrack() = soundtrack;
    custom_soundtrack_active() = true;
    if (shuffle_user()) {
        shuffle_user_soundtrack();
        user_position() = 0;
        user_track() = core::at(user_order(), 0);
    } else {
        user_track() = 0;
    }
}

// 0x00450410
void use_standard_soundtrack() { custom_soundtrack_active() = false; }

// 0x00450420
void stop_user_soundtrack() { stop_stream_thread(); }

// 0x004B2350
int get_num_soundtracks() { return user_soundtrack_count(); }

// 0x004B2360
const char* get_soundtrack_name(int index)
{
    auto& name = shuffle_state().soundtrack_name_;
    const wchar_t* wide = user_soundtrack_name(index); // (null past the last)
    if (wide) {
        int length = 0;
        for (const wchar_t unit : std::wstring_view(wide)) {
            std::array<wchar_t, 2> one = {{unit, 0}};
            std::array<char, kNumberTextSize> converted{};
            // (the original: wsprintfA "%ls" - the system code page's character, '?' for one it lacks)
            WideCharToMultiByte(CP_ACP, 0, one.data(), 1, converted.data(), static_cast<int>(converted.size() - 1),
                                nullptr, nullptr);
            if (length < kTitleLastIndex) {
                core::at(name, length) = (core::at(converted, 0) != '\0') ? core::at(converted, 0) : '~';
                ++length;
            }
        }
        core::at(name, length) = 0;
    } else {
        std::memcpy(name.data(), "~", 2);
    }
    const int length = static_cast<int>(std::strlen(name.data()));
    for (int i = 0; i < length; ++i) {
        auto character = static_cast<signed char>(core::at(name, i));
        if (character >= static_cast<signed char>(kLatinSymbolFirst) && character <= static_cast<signed char>(kLatinSymbolLast)) {
            core::at(name, i) = '~';
        }
    }
    return name.data();
}

// 0x00450430
bool music_is_paused() { return shuffle_state().bgm_held_; }

// 0x00450440
float get_music_volume() { return music_state().music_volume(); }

// 0x00450450
float get_sfx_volume() { return music_state().music_stream_volume(); }

// 0x00450460
int random_track_order() { return shuffle_state().random_order_; }

// 0x00450470
void set_music_looping(bool loop) { get_looping() = loop; }

// 0x00450480 (NOT ORIGINAL: the game's playlist while a soundtrack of its own is on - game_playlist)
void get_tracks_off(uint64_t* low, uint64_t* high)
{
    *low = core::at(game_playlist().off, 0);
    *high = core::at(game_playlist().off, 1);
}

// 0x004504B0 (NOT ORIGINAL: the game's playlist, as get_tracks_off)
void set_tracks_off(uint64_t low, uint64_t high)
{
    core::at(game_playlist().off, 0) = low;
    core::at(game_playlist().off, 1) = high;
}

// NOT ORIGINAL (round C4MUSIC)
void use_soundtrack(uint32_t name, script::Array* tracks)
{
    SoundtrackSwap& swap = soundtrack_swap();
    if (!music_on() || (tracks != nullptr && swap.name == name)) {
        return;
    }
    if (swap.name != 0U) {
        put_back_game_soundtrack();
    }
    if (tracks == nullptr) {
        return;
    }
    script::SymbolTableEntry* global = script::find_symbol(kPlaylistTracksGlobal);
    if (global == nullptr || global->type() != script::QbValueKind::kArray) {
        get_log("music: no playlist_tracks global - soundtrack %08x not used", name);
        return;
    }
    swap.name = name;
    swap.game_list = core::at(get_playlists(), 0);
    swap.game_titles = music_state().track_titles();
    swap.game_tracks = global->value().array();
    swap.tracks = script::new_array();
    script::duplicate_array(swap.tracks, tracks);
    global->value().set_array(swap.tracks);
    stop_music();
    empty_queue(0);
    for (uint32_t i = 0; i < tracks->extent(); ++i) {
        script::Struct* track = tracks->struct_at(i);
        const char* path = nullptr;
        const char* band = "";
        const char* title = "";
        if (track == nullptr || !track->fetch_text(kTrackPath, &path, 0) || path == nullptr) {
            continue;
        }
        track->fetch_text(kTrackBand, &band, 0);
        track->fetch_text(kTrackTitle, &title, 0);
        queue_track(path, 0, (std::string(band) + ": " + title).c_str()); // (LoadPermSongs' "%b: %t")
    }
    restart_order();
    get_log("music: soundtrack %08x - %d tracks in place of the game's (%d)", name, core::at(get_playlists(), 0).count,
            swap.game_list.count);
}

uint32_t soundtrack_in_use() { return soundtrack_swap().name; }

// NOT ORIGINAL (round CAREERPLAYLIST)
bool get_soundtrack_tracks_off(uint64_t* low, uint64_t* high)
{
    if (soundtrack_swap().name == 0U) {
        return false;
    }
    *low = core::at(core::at(get_playlists(), 0).off, 0);
    *high = core::at(core::at(get_playlists(), 0).off, 1);
    return true;
}

// NOT ORIGINAL (round CAREERPLAYLIST)
bool set_soundtrack_tracks_off(uint64_t low, uint64_t high)
{
    if (soundtrack_swap().name == 0U) {
        return false;
    }
    core::at(core::at(get_playlists(), 0).off, 0) = low;
    core::at(core::at(get_playlists(), 0).off, 1) = high;
    return true;
}

// 0x004504E0
void set_user_soundtrack_volume(float volume)
{
    if (current_playlist() == 1) {
        platform_set_music_volume(volume);
    }
}

} // namespace audio
