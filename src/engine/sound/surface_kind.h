#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include "base/maths/x87.h"
#include "base/core/api.h"
#include "base/maths/random.h"
#include "base/maths/vec4.h"

namespace maths {
class Vec4;
}
namespace script {
class Struct;
}

// The terrain manager (0x004442C0-0x00444EB0): the terrain types and the sound tables of terrain.qb, and the sounds
// a skater's wheels, grinds, landings... make on each terrain.
//
// Two hash tables, filled by load_terrain_types from the script arrays:
// - Terrain_Types (0x006968D0): a terrain's checksum (TERRAIN_CONCSMOOTH...) -> its index, the byte collision faces
//   and rail nodes keep (an 8-byte item: the index, the checksum);
// - Terrain_Actions (0x006968E8): a sound table's index (TABLE_WHEELROLL is 0...) -> its type (TABLE_*) and action
//   (TA_ROLL...) (a 12-byte item: the index, the type, the action).
// A terrain's settings are the global structure named by its checksum (or STANDARD_TERRAIN_DEFAULT's); its sounds
// are its SoundActions: for each action (TA_*), one soundAction or an array of {useUpTo soundAction} picked by a
// value (speed...), a soundAction itself being one structure or an array of {chance ...} picked at random.
namespace surface_kind {

// A terrain sound's settings (0x84 bytes; the defaults 100 except floor_loudness_ 0).
constexpr size_t kSoundNameSize = 0x68;
constexpr size_t kSoundInfoBytes = 0x84;
constexpr size_t kChecksumOffset = 0x68;
constexpr size_t kLoadVolOffset = 0x80;
struct SoundInfo {
    std::array<char, kSoundNameSize> name;       // +0x00 the sound's file (sound=)
    uint32_t checksum;     // +0x68 the checksum of its name without folders
    float max_pitch_;      // +0x6C
    float min_pitch_;      // +0x70
    float max_vol_;        // +0x74
    float floor_loudness_; // +0x78
    float load_pitch_;     // +0x7C
    float load_vol_;       // +0x80
};
static_assert(sizeof(SoundInfo) == kSoundInfoBytes && offsetof(SoundInfo, checksum) == kChecksumOffset &&
                  offsetof(SoundInfo, load_vol_) == kLoadVolOffset,
              "layout must match the original");

// 0x004442C0: the index of the terrain `checksum` (one that isn't a terrain type reads address 0: a crash, as the
// original).
THUG2_API uint8_t get_terrain_index(uint32_t checksum);
// 0x00444310: the action (TA_*) of the sound table `table` (an unknown table reads address 8: a crash).
uint32_t get_table_action(uint8_t table);
// NOT ORIGINAL: whether `table` is a sound table (get_table_action reads an unknown one through null; a table number
// from the network is checked with this first - online::guards).
bool is_sound_table(uint8_t table);
// 0x00444360: the checksum of the terrain with index `terrain` (0 if there's none).
uint32_t fetch_surface_key(uint8_t terrain);
// 0x004443B0: the index of the sound table of type `type` (TABLE_*; 0 if there's none).
uint8_t get_table_index(uint32_t type);
// 0x00444400: the structure `name` of the terrain's settings (or of STANDARD_TERRAIN_DEFAULT) into `out`; whether
// there was one. 0x00444480: the same with the arguments in another order.
bool get_terrain_structure(uint8_t terrain, script::Struct** out, uint32_t name);
bool get_terrain_structure_into(script::Struct** out, uint8_t terrain, uint32_t name);
// 0x00444460: both tables emptied (the items aren't freed - as the original).
void clear_terrain_types();
// 0x004444A0: both tables filled from the script arrays Terrain_Types and Terrain_Actions.
void load_terrain_types();
// 0x004445B0: `info` from a soundAction structure (sound= and the pitch / volume settings). False without sound
// (nothing touched) or without a sound name.
bool get_sound_info(script::Struct* sound_action, SoundInfo* info);
// 0x00444710: `percent` of the sound's volume range (floor_loudness_ to maxVol; the percentage itself when that's 0-100),
// clamped to maxVol if asked. (Returned unrounded, as the original's ST0.)
maths::X87 get_scaled_volume(const SoundInfo* info, float percent, bool clamp);
// 0x00444760: the soundAction of an entry: its soundAction structure, or one of its soundAction array picked at
// random weighted by their chance (null if the pick runs out).
script::Struct* pick_sound_action(script::Struct* entry);
// NOT ORIGINAL (round PHYS20) - while set, pick_sound_action's draw comes from these streams instead of the game's (a
// ported career whose game chose its terrain sounds without a draw: game/rider/career_physics.h
// kTerrainSoundOwnStreams). Null (the default): the game's, as the original.
void set_choice_streams(maths::RandomStreams* own);
// A terrain sound table and the value looked up in it.
struct TableValue {
    uint8_t table{};
    float value{};
};

// 0x00444830: the soundAction of the table's action in `soundActions`: its structure, or the first entry of its
// array whose useUpTo isn't below `value` (or has none). Null if none fits.
script::Struct* find_sound_action(script::Struct* sound_actions, TableValue table_value);
// 0x004448E0: the soundAction's sound loaded (permanent, its load pitch and volume).
void load_sound_action(script::Struct* sound_action);
// 0x00444950: every sound of the table's action in `soundActions` (or TERRAIN_DEFAULT's SoundActions) loaded.
void load_table_sounds(script::Struct* sound_actions, uint8_t table);
// A terrain, its sound table and the value looked up in it.
struct TerrainLookup {
    uint8_t terrain{};
    uint8_t table{};
    float value{};
};

// 0x00444B10: the sound the terrain makes for the table's action at `value`, into `info`. Whether there is one.
bool get_terrain_sound(SoundInfo* info, TerrainLookup lookup);
// A terrain sound table and the terrain.
struct TableTerrain {
    uint8_t table{};
    uint8_t terrain{};
};

// 0x00444BB0: that sound played at `position`, its volume and pitch `loudness_percent` / `pitchPercent` of their
// ranges; with `propagate`, also sent to the server (message 0x35) for the other players.
void play_terrain_sound(TableTerrain table_terrain, const maths::Vec4* position, float loudness_percent,
                        float pitch_percent, float value, bool propagate);
// 0x00444EB0: every sound of the terrain `checksum` loaded (its SoundActions merged over TERRAIN_DEFAULT's). False
// without sound.
bool load_terrain_sounds(uint32_t checksum);

// NOT ORIGINAL (THAW's BMX, game/rider/thaw_bmx.h): `info` played at `position` as play_terrain_sound plays the sound it
// finds (its volume and pitch `loudness_percent` / `pitchPercent` of their ranges), not sent to the other players.
void play_sound_info(const SoundInfo& info, const maths::Vec4* position, float loudness_percent, float pitch_percent);

} // namespace surface_kind
