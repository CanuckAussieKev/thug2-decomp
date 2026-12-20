// The sound effects manager (0x0047AC10-0x0047D41E). See sfx.h.

#include "engine/sound/sfx.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <span>
#include <string_view>

#include "base/core/checksums.h"
#include "engine/memory/mem.h"
#include "engine/audio/music_player.h"
#include "engine/script/param_struct.h"
#include "engine/sys/game_config.h"
#include "engine/gfx/loading_bar_cfuncs.h"
#include "engine/objects/movie_manager.h"
#include <gsl/pointers>
#include <array>
#include "base/core/ints.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/sound/sound_state.h"

namespace sound {
constexpr uint32_t kFalloffLinear = 0xF221474C;      // linear
constexpr uint32_t kFalloffExponential = 0x9706104B; // exponential
constexpr uint32_t kFalloffThird = 0x0CA64C41;       // text unknown (the fourth of the falloff curves)
constexpr uint32_t kFalloffStandard = 0xEF082878;    // standard (the default)
constexpr int kHardwareWithoutMixer = 6;             // game_config::hardware() values with no sound device mixing: 2 and 6
constexpr float kEngineVolumePercent = 50.0F;        // every sound plays at half its volume before the entry's own
constexpr float kSilentVolume = 0.1F;                // a volume under this is off

SoundState& sound_state()
{
    static core::NoDestroy<SoundState> state;
    return state.get();
}
AudioMixer* get_audio_mixer() { return sound_state().audio_mixer().get(); }
std::span<const SoundWaveSlot, kWaveSlotCount> loaded_level_waves() { return sound_state().level_waves(); }
int level_wave_count() { return sound_state().level_count(); }
namespace {
// NOT ORIGINAL grouping - the mixer's volume scale, master volume, pitch and the positional sounds' entries. Made on
// first use, never destroyed (mix_state()).
struct MixState {
    float volume_scale_{100.0F};
    float master_gain_{100.0F};
    float pitch_{1.0F};
    std::array<PositionalSound, kPositionalVoiceCount> spatial_voices_{};
};

MixState& mix_state()
{
    static core::NoDestroy<MixState> state;
    return state.get();
}
} // namespace

namespace {

constexpr int kMaxPlaying = 48;
constexpr int kMaxPositional = 128;
constexpr int kMaxWaves = 256;

// Script globals the original reads (their values unused here; debug switches).
constexpr uint32_t kDebugA = 0x6D2E270E;
constexpr uint32_t kDebugB = 0xD7BB618D;

std::array<PlayingSound, kPlayingSoundCount>& get_playing() { return sound_state().playing_sounds(); }

std::array<PositionalSound, kPositionalVoiceCount>& positional_pool() { return mix_state().spatial_voices_; }
PositionalSound*& positional_head() { return sound_state().positional_head(); }
int& positional_count() { return sound_state().positional_count(); }
std::array<SoundWaveSlot, kWaveSlotCount>& permanent_waves() { return sound_state().permanent_waves(); }
int& permanent_count() { return sound_state().permanent_count(); }
std::array<SoundWaveSlot, kWaveSlotCount>& level_waves() { return sound_state().level_waves(); }
int& get_level_count() { return sound_state().level_count(); }
float& default_dropoff() { return sound_state().default_dropoff(); }
float& master_loudness() { return mix_state().master_gain_; }
float& get_pitch() { return mix_state().pitch_; }
// Whether a missing sound goes unreported (the report itself is compiled out; only the global is read).
bool quiet_misses() { return game_config::from_cd(); }

// The missing-sound report (compiled out; the global still read).
void get_report_missing()
{
    if (!quiet_misses()) {
        script::fetch_int_value(kDebugA);
    }
}

// (debug output, compiled out)
inline void print_sound_debug(int /*unused*/, int /*unused*/, int /*unused*/) {}
inline void print_group(int /*unused*/) {}

} // namespace

// 0x0047AC10
int falloff_from_checksum(uint32_t checksum)
{
    switch (checksum) {
    case kFalloffLinear:
        return 1;
    case kFalloffExponential:
        return 2;
    case kFalloffThird:
        return 3;
    case kFalloffStandard: // (named, but the default)
    default:
        return 0;
    }
}

// 0x0047B030
VolumeRef::VolumeRef()
{
    const AudioMixer* manager = sound_state().audio_mixer().get();
    kind_tag_ = manager ? manager->fallback_channel_mode() : kTypeStereo;
    change_muted();
}

// 0x0047B070
VolumeRef* VolumeRef::change_species(int type)
{
    kind_tag_ = type;
    return this;
}

// 0x0047AC50
void VolumeRef::percent_tweak(float percent)
{
    for (int i = 0; i < channel_count(); ++i) {
        core::at(lanes_, i) = static_cast<float>(static_cast<double>(percent) * core::at(lanes_, i) * kPercentScale);
    }
}

// 0x0047ACF0
bool VolumeRef::is_audio_off()
{
    for (int i = 0; i < channel_count(); ++i) {
        if (core::at(lanes_, i) != 0.0F) {
            return false;
        }
    }
    return kind_tag_ != kType3d;
}

// 0x0047AD60
void VolumeRef::change_muted()
{
    for (float& channel : lanes_) {
        channel = 0.0F;
    }
}

// 0x0047B080
float VolumeRef::find_peak_channel()
{
    float loudest = core::at(lanes_, 0);
    for (int i = 1; i < channel_count(); ++i) {
        if (std::fabs(loudest) < std::fabs(core::at(lanes_, i))) {
            loudest = core::at(lanes_, i);
        }
    }
    return loudest;
}

// 0x0047B010
bool no_sound()
{
    if (!audio::get_sound_device()) {
        return true;
    }
    const int platform = game_config::hardware();
    return platform == 2 || platform == kHardwareWithoutMixer;
}

// 0x0047AFD0
float fetch_master_loudness() { return master_loudness(); }

// 0x0047AFE0
int count_playing_voices()
{
    int playing = 0;
    for (int voice = 0; voice < kMaxPlaying; ++voice) {
        if (is_voice_playing(voice) != 0) {
            ++playing;
        }
    }
    return playing;
}

// 0x0047B160
AudioMixer::AudioMixer()
{
    if (!no_sound()) {
        fallback_channel_mode_ = VolumeRef::kTypeStereo;
        init_voices(this);
        for (int i = 0; i < kMaxPlaying; ++i) {
            core::at(get_playing(), i).unique_id_ = 0;
            core::at(get_playing(), i).checksum = 0;
        }
    }
}

// 0x0047AD80
int AudioMixer::get_playing_index(uint32_t id)
{
    for (int i = 0; i < kMaxPlaying; ++i) {
        if (core::at(get_playing(), i).unique_id_ == id && (is_voice_playing(i) != 0)) {
            return i;
        }
    }
    for (int i = 0; i < kMaxPlaying; ++i) {
        if (core::at(get_playing(), i).checksum == id && (is_voice_playing(i) != 0)) {
            // (a debug report, compiled out)
            if (script::fetch_int_value(kDebugA) == 0) {
                script::fetch_int_value(kDebugB);
            }
            return i;
        }
    }
    return -1;
}

// 0x0047AE20
void AudioMixer::add_positional_sound(uint32_t unique_id, checksums::Name sound_name, objects::AudioEmitterModule* object)
{
    const uint32_t checksum = sound_name.value();
    if (unique_id == 0 || positional_count() == kMaxPositional) {
        return;
    }
    ++positional_count(); // (counted even when no entry is free, as the original)
    PositionalSound* entry = nullptr;
    for (int i = 0; i < kMaxPositional; ++i) {
        if ((core::at(positional_pool(), i).in_use_ & 1) == 0U) {
            entry = &core::at(positional_pool(), i);
            break;
        }
    }
    if (!entry) {
        return;
    }
    if (PositionalSound* head = positional_head()) {
        head->prev = entry;
    }
    entry->next = positional_head();
    entry->in_use_ = 1;
    entry->prev = nullptr;
    positional_head() = entry;
    entry->unique_id_ = unique_id;
    entry->checksum = checksum;
    entry->object = object;
}

// 0x0047AE90
void AudioMixer::stop_group(int group)
{
    (void)group;
    group_count();
}

// 0x0047AEA0
void AudioMixer::unload_group(int group)
{
    int count = permanent_count();
    for (int i = 0; i < count;) {
        SoundWaveSlot& entry = core::at(permanent_waves(), i);
        if (entry.load_type_ == 2 && entry.group == ints::as_unsigned(group)) {
            --count;
            entry = core::at(permanent_waves(), count); // (the last moves into its place)
        } else {
            ++i;
        }
    }
    if (permanent_count() > 0) {
        permanent_count() = count;
    }
    print_group(group);
}

// 0x0047AF10
void AudioMixer::unload_all_groups()
{
    for (int group = 0; group < group_count(); ++group) {
        unload_group(group);
    }
}

// 0x0047AF40
void AudioMixer::init_playback_props(PlaybackProps* props, SoundWaveSlot* entry, const SoundParams* params)
{
    if (params) {
        props->pitch = params->pitch;
        props->volume = params->volume;
        props->dropoff = params->dropoff != 0.0F ? params->dropoff : entry->dropoff;
        props->unknown20 = 0;
        props->unknown24 = 0;
        props->pitch3 = props->pitch;
        props->pitch2 = props->pitch;
        props->volume3 = props->volume;
        props->volume2 = props->volume;
        props->falloff = static_cast<uint32_t>(params->falloff);
    } else {
        props->pitch = 100.0F;
        props->volume = 100.0F;
        props->dropoff = 0.0F;
        props->falloff = 0;
    }
    props->checksum = entry->checksum;
}

// 0x0047B1B0
void AudioMixer::sweep_up()
{
    if (no_sound()) {
        return;
    }
    positional_head() = nullptr;
    positional_count() = 0;
    for (int i = 0; i < kMaxPositional; ++i) {
        core::at(positional_pool(), i).in_use_ = 0;
    }
    free_permanent_waves();
    permanent_count() = 0;
    default_dropoff() = kDefaultDropoff;
}

// 0x0047B210
void AudioMixer::set_default_dropoff(float dropoff)
{
    if (!no_sound()) {
        default_dropoff() = dropoff;
    }
}

// NOT ORIGINAL (round SOUNDDROP)
void AudioMixer::set_object_sound_range_from_wave(bool on) { sound_state().object_sound_range_from_wave() = on; }

// 0x0047B240
void AudioMixer::stop_all_sounds()
{
    if (no_sound()) {
        return;
    }
    stop_all_voices();
    positional_head() = nullptr;
    positional_count() = 0;
    for (int i = 0; i < kMaxPositional; ++i) {
        core::at(positional_pool(), i).in_use_ = 0;
    }
}

// 0x0047B2A0
void AudioMixer::update_voice_volumes()
{
    if (!no_sound()) {
        silence_voices();
    }
}

// 0x0047B2C0
SoundWaveSlot* AudioMixer::fetch_wave_slot(uint32_t checksum)
{
    if (no_sound()) {
        return nullptr;
    }
    for (int i = 0; i < get_level_count(); ++i) {
        if (core::at(level_waves(), i).checksum == checksum) {
            return &core::at(level_waves(), i);
        }
    }
    for (int i = 0; i < permanent_count(); ++i) {
        if (core::at(permanent_waves(), i).checksum == checksum) {
            return &core::at(permanent_waves(), i);
        }
    }
    return nullptr;
}

// 0x0047B340
bool AudioMixer::is_frozen() const
{
    if (mute_override_ != 0U) {
        return false;
    }
    return (render::loading_screen_shown() != 0U) || objects::simulation_halted();
}

// 0x0047B360
bool AudioMixer::ingest_sound(const char* path, SoundLoad sound_load, SoundLevels levels)
{
    const auto dropoff = levels.dropoff;
    const auto pitch = levels.pitch;
    const auto volume = levels.volume;
    const auto flags = sound_load.flags;
    const auto load_type = sound_load.load_type_;
    const auto group = sound_load.group;
    if (no_sound()) {
        return false;
    }
    // the name without its folders
    const std::string_view full(path);
    size_t name_at = 0;
    for (size_t i = 0; i < full.size(); ++i) {
        if (core::at(full, i) == '\\' || core::at(full, i) == '/') {
            name_at = i + 1;
        }
    }
    const char* name = std::next(path, static_cast<std::ptrdiff_t>(name_at));
    const uint32_t checksum = checksums::hash_from_text(name);
    if (fetch_wave_slot(checksum)) {
        return false;
    }
    SoundWaveSlot* entry = nullptr;
    if (load_type == 0) {
        if (get_level_count() >= kMaxWaves) {
            return false;
        }
        entry = &core::at(level_waves(), get_level_count());
        if (!load_wave(path, checksum, entry, load_type, group)) {
            return false;
        }
        ++get_level_count();
    } else {
        if (permanent_count() >= kMaxWaves) {
            return false;
        }
        entry = &core::at(permanent_waves(), permanent_count());
        if (!load_wave(path, checksum, entry, load_type, group)) {
            return false;
        }
        ++permanent_count();
    }
    entry->pitch = pitch;
    entry->checksum = checksum;
    entry->dropoff = dropoff;
    entry->load_type_ = static_cast<uint8_t>(load_type);
    entry->group = static_cast<uint8_t>(group);
    entry->volume = volume;
    entry->flags = flags;
    return true;
}

// 0x0047B480
void AudioMixer::adjust_volume_and_pitch(VolumeRef* volume, float* pitch, SoundWaveSlot* entry)
{
    if (no_sound()) {
        return;
    }
    volume->percent_tweak(kEngineVolumePercent);
    if (entry->volume != 100.0F) {
        volume->percent_tweak(entry->volume);
    }
    if (entry->pitch != 100.0F) {
        *pitch = static_cast<float>(static_cast<double>(*pitch) * entry->pitch * kPercentScale);
    }
}

// 0x0047B4E0
bool AudioMixer::stop_sound(uint32_t id)
{
    if (no_sound()) {
        return true;
    }
    const int index = get_playing_index(id);
    if (index < 0) {
        return false;
    }
    stop_voice(index);
    return true;
}

// 0x0047B520
bool AudioMixer::set_sound_params(uint32_t id, VolumeRef* volume, float pitch)
{
    if (no_sound()) {
        return true;
    }
    const int index = get_playing_index(id);
    if (index < 0) {
        get_report_missing();
        return false;
    }
    SoundWaveSlot* entry = core::at(get_playing(), index).entry;
    if (!entry) {
        return false;
    }
    if (!volume->is_audio_off()) {
        adjust_volume_and_pitch(volume, &pitch, entry);
    }
    apply_voice_settings(index, volume, pitch);
    return true;
}

// 0x0047B5D0
void AudioMixer::change_master_loudness(float volume)
{
    if (no_sound()) {
        return;
    }
    script::fetch_int_value(kDebugB);
    master_loudness() = volume;
    auto scaled = static_cast<float>(static_cast<double>(mix_state().volume_scale_) * volume * kPercentScale);
    if (scaled < kSilentVolume) {
        scaled = 0.0F;
    }
    set_voice_volume(scaled);
    audio::set_user_soundtrack_volume(scaled);
}

// 0x0047B650
void AudioMixer::set_pitch(float pitch, int /*unused1*/, int /*unused2*/)
{
    if (no_sound()) {
        return;
    }
    script::fetch_int_value(kDebugB);
    if (!(pitch > kPercentScale) && !std::isnan(pitch)) {
        pitch = kPercentScale;
    }
    get_pitch() = pitch;
    set_voice_pitch(pitch);
    // (then a call with the pitch to 0x004504F0, a jump to the folded stub returning false: nothing to do)
}

// 0x0047B6B0
void AudioMixer::print_sounds(int a, int b, int value)
{
    if (!no_sound()) {
        print_sound_debug(a, b, value);
    }
}

// 0x0047B6F0
bool AudioMixer::is_sound_playing(uint32_t unique_id, int* index)
{
    if (no_sound() || unique_id == 0) {
        return false;
    }
    for (int i = 0; i < kMaxPlaying; ++i) {
        if (core::at(get_playing(), i).unique_id_ == unique_id) {
            if (is_voice_playing(i) == 0) {
                return false;
            }
            if (index) {
                *index = i;
            }
            return true;
        }
    }
    return false;
}

// 0x0047B760
float AudioMixer::get_dropoff_distance(uint32_t checksum)
{
    if (no_sound()) {
        return default_dropoff();
    }
    const SoundWaveSlot* entry = fetch_wave_slot(checksum);
    if (!entry) {
        return 0.0F;
    }
    return entry->dropoff == 0.0F ? default_dropoff() : entry->dropoff;
}

// 0x0047B7C0
bool AudioMixer::set_sound_params_scaled(uint32_t unique_id, VolumeRef* volume, float pitch)
{
    if (no_sound()) {
        return true;
    }
    int index = 0;
    for (; index < kMaxPlaying; ++index) {
        if (core::at(get_playing(), index).unique_id_ == unique_id) {
            break;
        }
    }
    if (index == kMaxPlaying || (is_voice_playing(index) == 0)) {
        get_report_missing();
        return false;
    }
    const PlayingSound& sound = core::at(get_playing(), index);
    if (!volume->is_audio_off()) {
        if (sound.props.volume != 100.0F) {
            volume->percent_tweak(sound.props.volume);
        }
        if (sound.props.pitch != 100.0F) {
            pitch = static_cast<float>(static_cast<double>(sound.props.pitch) * pitch * kPercentScale);
        }
    }
    SoundWaveSlot* entry = sound.entry;
    if (!entry) {
        return false;
    }
    if (!volume->is_audio_off()) {
        adjust_volume_and_pitch(volume, &pitch, entry);
    }
    apply_voice_settings(index, volume, pitch);
    return true;
}

} // namespace sound
