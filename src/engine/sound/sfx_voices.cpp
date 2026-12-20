// The sound effects manager's positional sounds and the PC driver's voices (0x0047B8E0-0x0047D41E). See sfx.h.

#include "engine/gfx/viewport.h"
#include "engine/sound/sfx.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

#include <windows.h>

#include <array>
#include <gsl/assert>

#include "engine/memory/manager.h"
#include "base/core/dbg.h"
#include "engine/memory/mem.h"
#include "formats/wave_format.h"
#include "formats/byte_stream.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/file/file_system.h"
#include "engine/gfx/view_cam.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/sound_component.h"
#include "engine/audio/audio_device.h"
#include "engine/audio/audio_handles.h"
#include "engine/audio/music_player.h"
#include "engine/audio/music_api.h"
#include "engine/script/param_struct.h"
#include "engine/sys/game_config.h"
#include "platform/platform_system.h"
#include "engine/sys/stopwatch.h"
#include "base/core/ints.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/sound/sound_state.h"
#include "engine/gfx/renderer.h"
#include "base/core/checksums.h"
#include "base/core/span_copy.h"
#include "engine/sys/mlp.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace sound {

namespace {
constexpr size_t kVoiceCount = 48;
constexpr int kMaxVoices = 0x30;             // the voices used, at the most
constexpr int kFewHardwareBuffers = 0x10;    // a sound card with this many mixing buffers or fewer gets all the voices
constexpr float kFramesPerSecond = 60.0F;
constexpr float kPitchSettleDivisor = 12320.0F;
constexpr float kRangeSlack = 1.05F;        // a sound this far past its range (a twentieth) still counts as near
constexpr float kFalloffBlendWeight = 3.0F; // the standard falloff: (1 - t^2) + (1 - t) * 3, a quarter of it
constexpr float kFalloffBlendNorm = 0.25F;
constexpr size_t kExtentDataBytes = 0x10;
constexpr float kDropoffMargin = 480.0F; // a sound this far beyond its range is stopped
constexpr int kStopDelayMilliseconds = 2000;
constexpr int kMixerBytes = 8;
constexpr size_t kWaveFileNameSize = 256;
constexpr size_t kBufferDescBytes = (4 * sizeof(uint32_t)) + sizeof(void*) + 16; // a wave's DSBUFFERDESC (0x24 bytes, 0x28 on x64)
constexpr int kPcWaveUnknown12 = 0x40;
constexpr size_t kSoundsPrefixLength = 12;   // "data\sounds\"
constexpr size_t kSoundExtensionBytes = 5;   // ".snd" and its NUL
constexpr float kRadiansPerDegree = 0.017453292F;
constexpr float kMinDistance3d = 90.0F;
constexpr int kSilentAttenuation = -audio::kSilentAttenuation; // the quietest volume, hundredths of a decibel below 0
constexpr float kTenOverLn2 = 14.42695045F;  // 10 / ln 2: natural log to tenths of a decibel
constexpr int kHundredthsOfDecibel = 100;
constexpr float kPanScale = 1000.0F;
constexpr float kLevelDecibelScale = 2000.0F;
constexpr int kMaxFrequency = 200000;
constexpr int kMinFrequency = 100;
constexpr int kDescFlags3d = 0x400B0;
constexpr int kDescFlags2d = 0x400E0;

constexpr int kMaxPlaying = 48;
constexpr int kMaxPositional = 128;
constexpr uint32_t kDebugA = 0x6D2E270E;
constexpr uint32_t kDebugB = 0xD7BB618D;

std::array<PlayingSound, kPlayingSoundCount>& get_playing() { return sound_state().playing_sounds(); }
PositionalSound*& positional_head() { return sound_state().positional_head(); }
int& positional_count() { return sound_state().positional_count(); }
std::array<SoundWaveSlot, kWaveSlotCount>& permanent_waves() { return sound_state().permanent_waves(); }
int& permanent_count() { return sound_state().permanent_count(); }
float& default_dropoff() { return sound_state().default_dropoff(); }
bool quiet_misses() { return game_config::from_cd(); }
// NOT ORIGINAL: [debug] sound_volumes (default 0) - "sound-volumes:" lines for the volumes an object's sound starts with.
bool sound_volumes_on()
{
    static build_info::LiveInt switch_on{"debug", "sound_volumes", 0};
    return switch_on.on();
}
memory::HeapUnique<AudioMixer>& sole() { return sound_state().audio_mixer(); }

// NOT ORIGINAL grouping - the voices and their counts. Made on first use, never destroyed (voice_state()).
struct VoiceState {
    float voice_volume_{100.0F};
    uint32_t sfx_references_{};
    audio::SoundListener* listener_{};
    std::array<Voice, kVoiceCount> voices_{};
    int playing_voices_{};
    bool has_3d_{};
    int voice_count_{};
    int last_voice_{};
};

VoiceState& voice_state()
{
    static core::NoDestroy<VoiceState> state;
    return state.get();
}
// DS3DALG_DEFAULT (GUID_NULL: the default 3D algorithm), as the wave's description keeps it.
constexpr std::array<uint32_t, 4> kDefault3dAlgorithm{};

uint32_t& ref_tally() { return voice_state().sfx_references_; }

// The driver's state.
std::array<Voice, kVoiceCount>& get_voices() { return voice_state().voices_; }
int& playing_voices() { return voice_state().playing_voices_; }
bool& has_3d() { return voice_state().has_3d_; }
int& voice_count() { return voice_state().voice_count_; }
int& last_voice() { return voice_state().last_voice_; }
audio::SoundListener*& get_listener() { return voice_state().listener_; }
audio::SoundOutput* input_port() { return audio::get_sound_device(); }
float voice_volume() { return voice_state().voice_volume_; }

// The sound output the voices play on (its calls stand for the DirectSound calls the original made here).
audio::Device& output() { return audio::device(); }

// Cameras (not rewritten yet).
void* nearest_camera(const maths::Vec4* position, float* distance)
{
    return render::fetch_nearest_camera(position, distance);
}
void* viewport_camera(int viewport) { return render::obtain_active_lens(viewport); }
const maths::Vec4* viewer_location(void* camera) { return static_cast<gfx::ViewCam*>(camera)->fetch_location(); }
const maths::Mat4* cam_orientation(void* camera) { return static_cast<gfx::ViewCam*>(camera)->fetch_mat(); }
// The objects' sound parts: the "object" the sound manager is given is the object's sound component.
double get_extent(void* extent, const maths::Vec4* from)
{
    return static_cast<double>(maths::get_distance(*static_cast<const maths::Vec4*>(extent), *from));
}
bool object_sound_extent(objects::AudioEmitterModule* object, void* camera, void* out)
{
    return object->get_sound_extent(camera, static_cast<maths::Vec4*>(out));
}
maths::Vec4* object_sound_position(objects::AudioEmitterModule* object, maths::Vec4* out, void* camera)
{
    return object->get_sound_position(out, camera);
}
maths::Vec4* object_sound_previous(objects::AudioEmitterModule* object, maths::Vec4* out, void* camera)
{
    return object->get_previous_sound_position(out, camera);
}
void keep_looping_sound(objects::AudioEmitterModule* object, PlaybackProps* props, uint32_t time)
{
    object->keep_looping_sound(props, time);
}
void note_sound_update(objects::AudioEmitterModule* /*object*/, PlaybackProps* props)
{
    objects::AudioEmitterModule::update_props(props);
}
const maths::Vec4* object_position(objects::AudioEmitterModule* object) { return &object->at_point(); }

// The CRT's _ftol (0x006236FC): truncation, the low 32 bits of the 64-bit result.
int ftol(double x) { return static_cast<int>(static_cast<int64_t>(x)); }

void get_report_missing()
{
    if (!quiet_misses()) {
        script::fetch_int_value(kDebugA);
    }
}

// A positional sound's sound stopped (when it's playing) - as the original, the slot is found by unique id first.
void stop_positional_voice(AudioMixer* /*manager*/, const PositionalSound* entry)
{
    if (no_sound() || entry->unique_id_ == 0) {
        return;
    }
    for (int i = 0; i < kMaxPlaying; ++i) {
        if (core::at(get_playing(), i).unique_id_ != entry->unique_id_) {
            continue;
        }
        if ((is_voice_playing(i) != 0) && !no_sound()) {
            const int index = sound::AudioMixer::get_playing_index(entry->unique_id_);
            if (index >= 0) {
                stop_voice(index);
            }
        }
        return;
    }
}
void uncouple(PositionalSound* entry)
{
    if (entry->next) {
        entry->next->prev = entry->prev;
    }
    if (entry->prev) {
        entry->prev->next = entry->next;
    } else {
        positional_head() = entry->next;
    }
    --positional_count();
}

} // namespace

// 0x0047B8E0
void AudioMixer::doppler_shift(float* pitch, const maths::Vec4* position, const maths::Vec4* previous,
                               float frame_seconds, void* camera)
{
    if (no_sound()) {
        return;
    }
    if (!camera) {
        camera = nearest_camera(position, nullptr);
        if (!camera) {
            return;
        }
    }
    const maths::Vec4* camera_at = &static_cast<gfx::ViewCam*>(camera)->old_pos(); // (its +0x4C, as the original)
    const float px = camera_at->x - previous->x;
    const float py = camera_at->y - previous->y;
    const float pz = camera_at->z - previous->z;
    const maths::Vec4* listener = viewer_location(camera);
    const double nx = static_cast<double>(listener->x) - position->x;
    const double ny = static_cast<double>(listener->y) - position->y;
    const double nz = static_cast<double>(listener->z) - position->z;
    const double now = std::sqrt((nz * nz) + (ny * ny) + (nx * nx));
    const double before =
        std::sqrt((static_cast<double>(pz) * pz) + (static_cast<double>(py) * py) + (static_cast<double>(px) * px));
    auto change = static_cast<float>(now - before);
    auto speed =
        static_cast<float>(std::fabs(static_cast<double>(change)) * (frame_clock::get_slomo_frame_seconds() * kFramesPerSecond));
    const double limit = frame_clock::get_slomo_frame_seconds() * 60.0F * 360.0F;
    if (limit < speed) { // (equal or unordered: shifted)
        return;
    }
    const double pitch_now = *pitch;
    *pitch = static_cast<float>(pitch_now - (change * pitch_now / (static_cast<double>(frame_seconds) * kPitchSettleDivisor)));
}

// 0x0047BA00
PlaybackProps* AudioMixer::get_positional_props(objects::AudioEmitterModule* object, uint32_t id, bool by_checksum)
{
    for (const PositionalSound* entry = positional_head(); entry; entry = entry->next) {
        const uint32_t key = by_checksum ? entry->checksum : entry->unique_id_;
        if (entry->object == object && key == id) {
            int index = 0;
            if (!is_sound_playing(entry->unique_id_, &index)) {
                return nullptr;
            }
            return &core::at(get_playing(), index).props;
        }
    }
    return nullptr;
}

// 0x0047BAB0
bool AudioMixer::is_unique_id_free(uint32_t id)
{
    if (!no_sound() && id != 0) {
        for (int i = 0; i < kMaxPlaying; ++i) {
            if (core::at(get_playing(), i).unique_id_ == id) {
                if (is_voice_playing(i) != 0) {
                    return false;
                }
                break;
            }
        }
    }
    for (const PositionalSound* entry = positional_head(); entry; entry = entry->next) {
        if (entry->unique_id_ == id) {
            return false;
        }
    }
    return true;
}

// 0x0047BB20
uint32_t AudioMixer::fetch_distinct_id(uint32_t id)
{
    while (!is_unique_id_free(id)) {
        ++id;
    }
    return id;
}

// 0x0047BB50
void AudioMixer::stop_object_sounds(objects::AudioEmitterModule* object)
{
    for (PositionalSound* entry = positional_head(); entry;) {
        PositionalSound* next = entry->next;
        if (entry->object == object) {
            entry->in_use_ = 0;
            stop_positional_voice(this, entry);
            uncouple(entry);
        }
        entry = next;
    }
}

// 0x0047BC30
void AudioMixer::halt_object_sound(objects::AudioEmitterModule* object, uint32_t checksum)
{
    for (PositionalSound* entry = positional_head(); entry;) {
        PositionalSound* next = entry->next;
        if (entry->object == object && (checksum == 0 || entry->checksum == checksum)) {
            entry->in_use_ = 0;
            stop_positional_voice(this, entry);
            uncouple(entry);
        }
        entry = next;
    }
}

// 0x0047BD20
uint32_t AudioMixer::emit_sound(uint32_t checksum, VolumeRef* volume, PitchId pitch_id, const SoundParams* params,
                                int /*unused*/)
{
    auto pitch = pitch_id.pitch;
    const auto unique_id = pitch_id.unique_id_;
    if (no_sound()) {
        return 0;
    }
    SoundWaveSlot* entry = fetch_wave_slot(checksum);
    if (!entry) {
        return 0;
    }
    const uint32_t id = (unique_id != 0U) ? unique_id : checksum;
    if (!quiet_misses() && script::fetch_int_value(kDebugB) != 0 && !params) {
        is_unique_id_free(id); // (a debug check whose report is compiled out)
    }
    adjust_volume_and_pitch(volume, &pitch, entry);
    const int voice = play_voice(entry, volume, pitch);
    if (voice == -1) {
        return 0;
    }
    PlayingSound& sound = core::at(get_playing(), voice);
    sound.checksum = id;
    sound.unique_id_ = fetch_distinct_id(id);
    sound.entry = entry;
    init_playback_props(&sound.props, entry, params);
    if (!quiet_misses()) {
        script::fetch_int_value(kDebugB);
    }
    return sound.unique_id_;
}

// 0x0047BE10
bool AudioMixer::fetch_loudness(VolumeRef* volume, const maths::Vec4* position, Falloff falloff_in, void* camera,
                                void* extent) const
{
    auto dropoff = falloff_in.dropoff;
    const auto falloff = falloff_in.falloff;
    if (no_sound()) {
        return true;
    }
    volume->change_muted();
    if (is_frozen()) {
        return true;
    }
    if (!camera) {
        camera = nearest_camera(position, nullptr);
        if (!camera) {
            return true;
        }
    }
    const maths::Vec4* listener = viewer_location(camera);
    const double dx = static_cast<double>(listener->x) - position->x;
    const double dy = static_cast<double>(listener->y) - position->y;
    const double dz = static_cast<double>(listener->z) - position->z;
    auto distance = static_cast<float>(std::sqrt((dz * dz) + (dy * dy) + (dx * dx)));
    if (extent) {
        dropoff = static_cast<float>(get_extent(extent, viewer_location(camera)) + distance);
    } else if (dropoff == 0.0F) {
        dropoff = default_dropoff();
    }
    if (!(distance < dropoff) && !std::isnan(distance) && !std::isnan(dropoff)) { // (unordered: on, as nearer)
        return static_cast<double>(distance) * kRangeSlack <= dropoff;
    }
    auto falloff_blend = static_cast<float>(static_cast<double>(distance) / dropoff);
    float level = 0.0F;
    switch (falloff) {
    case 0:
        level = static_cast<float>(
            ((1.0F - (static_cast<double>(falloff_blend) * falloff_blend)) + ((1.0F - static_cast<double>(falloff_blend)) * kFalloffBlendWeight)) *
            kFalloffBlendNorm * 100.0F);
        break;
    case 1:
        level = static_cast<float>((1.0F - static_cast<double>(falloff_blend)) * 100.0F);
        break;
    case 2: {
        const double left = 1.0F - static_cast<double>(falloff_blend);
        level = static_cast<float>(left * left * 100.0F);
        break;
    }
    case 3:
        level = static_cast<float>(std::sqrt(1.0F - static_cast<double>(falloff_blend)) * 100.0F);
        break;
    default:
        break;
    }
    volume->set_kind_tag(VolumeRef::kType3d);
    const float magnitude = std::fabs(level);
    if (std::fabs(volume->find_peak_channel()) < magnitude) {
        // which way the sound is: in front of the camera, to its side
        maths::Vec4 to_sound = *position - *viewer_location(camera);
        to_sound.make_unit();
        const maths::Vec4 front = -core::at(cam_orientation(camera)->row, 0);
        const double facing = (static_cast<double>(front.z) * to_sound.z) +
                              (static_cast<double>(front.y) * to_sound.y) + (static_cast<double>(front.x) * to_sound.x);
        const double side = (facing + 1.0F) * 0.5F;
        auto right = static_cast<float>((1.0F - (side * side)) * level);
        const double left = (1.0F - ((1.0F - side) * (1.0F - side))) * level;
        if (volume->kind_tag() == VolumeRef::kTypePositional) {
            // (never: the type was just set to 3D)
            bool louder = false;
            if (left > core::at(volume->lanes(), 0)) {
                core::at(volume->lanes(), 0) = static_cast<float>(left);
                louder = true;
            }
            if (right > core::at(volume->lanes(), 1)) {
                core::at(volume->lanes(), 1) = right;
                louder = true;
            }
            if (louder) {
                const maths::Vec4 behind = -core::at(cam_orientation(camera)->row, 2);
                const double ahead = (static_cast<double>(behind.z) * to_sound.z) +
                                     (static_cast<double>(behind.y) * to_sound.y) +
                                     (static_cast<double>(behind.x) * to_sound.x);
                if (ahead < 0.0) {
                    core::at(volume->lanes(), 0) = core::at(volume->lanes(), 0) * -1.0F;
                }
            }
        } else {
            if (left > core::at(volume->lanes(), 0)) {
                core::at(volume->lanes(), 0) = static_cast<float>(left);
            }
            core::at(volume->lanes(), 1) = std::max(core::at(volume->lanes(), 1), right);
        }
    }
    volume->set_dropoff(dropoff);
    volume->anchor_point() = *position;
    return true;
}

// 0x0047C140
uint32_t AudioMixer::play_object_sound(uint32_t checksum, const SoundParams* params,
                                       objects::AudioEmitterModule* object, bool not_positional, bool force) const
{
    if (no_sound()) {
        return 0;
    }
    SoundWaveSlot* entry = fetch_wave_slot(checksum);
    if (!entry) {
        return 0;
    }
    VolumeRef volume;
    const maths::Vec4 at = *object_position(object);
    void* camera = nearest_camera(&at, nullptr);
    if (camera) {
        std::array<uint8_t, kExtentDataBytes> extent_data = {};
        void* extent = object_sound_extent(object, camera, extent_data.data()) ? extent_data.data() : nullptr;
        // (NOT ORIGINAL, round SOUNDDROP: a THPS3 / THPS4 career starts the sound from the WAVE's range - see
        // set_object_sound_range_from_wave; the call's dropoff still goes into the playing sound's record below)
        const float dropoff = (params->dropoff != 0.0F && !sound_state().object_sound_range_from_wave()) ? params->dropoff : entry->dropoff;
        const int falloff = params->falloff;
        maths::Vec4 heard{};
        const maths::Vec4* heard_at = object_sound_position(object, &heard, camera);
        fetch_loudness(&volume, heard_at, {.dropoff = dropoff, .falloff = falloff}, camera, extent);
        if (sound_volumes_on()) {
            // (NOT ORIGINAL: [debug] sound_volumes) what the start computed, at the distance it computed it
            const maths::Vec4* listener = viewer_location(camera);
            const double dx = static_cast<double>(listener->x) - heard_at->x;
            const double dy = static_cast<double>(listener->y) - heard_at->y;
            const double dz = static_cast<double>(listener->z) - heard_at->z;
            get_log("sound-volumes: f=%u object sound %08x call dropoff %.1f wave dropoff %.1f range used %.1f distance %.1f extent %d at (%.0f, %.0f, %.0f) -> L %.2f R %.2f%s",
                    frame_loop::frames_run(), checksum, params->dropoff, entry->dropoff, (dropoff == 0.0F ? default_dropoff() : dropoff),
                    std::sqrt((dx * dx) + (dy * dy) + (dz * dz)), extent != nullptr ? 1 : 0, heard_at->x, heard_at->y, heard_at->z, core::at(volume.lanes(), 0), core::at(volume.lanes(), 1),
                    volume.is_audio_off() ? " (refused: out of range)" : "");
        }
    } else {
        volume.change_muted();
    }
    if (volume.is_audio_off() && !force) {
        if (not_positional || !entry->looping) {
            return 0;
        }
        const uint32_t id = fetch_distinct_id(checksum);
        PlaybackProps props{};
        init_playback_props(&props, entry, params);
        keep_looping_sound(object, &props, frame_clock::get_time());
        return id;
    }
    volume.percent_tweak(params->volume);
    const uint32_t id = emit_sound(checksum, &volume, {.pitch = params->pitch, .unique_id_ = 0}, params, 0);
    if (sound_volumes_on()) {
        get_log("sound-volumes: f=%u object sound %08x %s", frame_loop::frames_run(), checksum, id != 0U ? "started (a voice)" : "NOT started (no voice)");
    }
    get_report_missing();
    if (!not_positional) {
        add_positional_sound(id, checksums::Name{checksum}, object);
        get_report_missing();
    }
    return id;
}

// 0x0047C360
bool AudioMixer::update_positional_sound(objects::AudioEmitterModule* object, PlayingSound* sound, uint32_t time) const
{
    PlaybackProps* props = &sound->props;
    const float dropoff = props->dropoff == 0.0F ? default_dropoff() : props->dropoff;
    const maths::Vec4 at = *object_position(object);
    float distance = 0.0F;
    void* camera = nearest_camera(&at, &distance);
    if (!camera) {
        return true;
    }
    std::array<uint8_t, kExtentDataBytes> extent_data{};
    void* extent = nullptr;
    if (object_sound_extent(object, camera, extent_data.data())) {
        extent = extent_data.data();
    } else if (sound->unknown38 <= time) {
        if (static_cast<double>(dropoff) + kDropoffMargin <= distance) {
            // well out of range: stopped (a looping one kept by the object to start again)
            if (sound->entry->looping) {
                keep_looping_sound(object, props, time);
            }
            return false;
        }
        sound->unknown38 = time + kStopDelayMilliseconds;
    }
    float pitch = 100.0F;
    VolumeRef volume;
    const AudioMixer* manager = sole().get();
    volume.set_kind_tag(manager ? manager->fallback_channel_mode_ : VolumeRef::kTypeStereo);
    volume.change_muted();
    if (extent || distance < dropoff) {
        maths::Vec4 heard{};
        const maths::Vec4* position = object_sound_position(object, &heard, camera);
        const maths::Vec4 here = *position;
        if ((sound->entry->flags & 1) != 0) {
            auto frame_seconds = static_cast<float>(frame_clock::get_slomo_frame_seconds());
            maths::Vec4 previous{};
            doppler_shift(&pitch, &here, object_sound_previous(object, &previous, camera), frame_seconds, camera);
        }
        fetch_loudness(&volume, &here, {.dropoff = dropoff, .falloff = static_cast<int>(props->falloff)}, camera, extent);
    }
    get_report_missing();
    return set_sound_params_scaled(sound->unique_id_, &volume, pitch);
}

// 0x0047C560
void AudioMixer::tick_positional_sounds()
{
    const uint32_t time = frame_clock::get_time();
    for (PositionalSound* entry = positional_head(); entry;) {
        PositionalSound* next = entry->next;
        int index = 0;
        if (!is_sound_playing(entry->unique_id_, &index)) {
            entry->in_use_ = 0;
            uncouple(entry);
        } else {
            PlayingSound* sound = &core::at(get_playing(), index);
            note_sound_update(entry->object, &sound->props);
            if (!update_positional_sound(entry->object, sound, time)) {
                entry->in_use_ = 0;
                stop_positional_voice(this, entry);
                uncouple(entry);
            }
        }
        entry = next;
    }
}

// 0x0047BA60
void create_manager(bool create)
{
    if (!sole() && create) {
        void* memory = memory::alloc_zeroed(kMixerBytes, nullptr, 1);
        if (memory) {
            sole() = memory::HeapUnique<AudioMixer>(memory::construct_in<AudioMixer>(memory));
            ++ref_tally();
            return;
        }
        sole() = nullptr;
    }
    ++ref_tally();
}

// 0x0047C6C0
void release_manager()
{
    if (ref_tally() > 1) {
        --ref_tally();
        return;
    }
    if (AudioMixer* manager = sole().release()) { // (no destructor: swept up, its block given back)
        if (!no_sound()) {
            sound::AudioMixer::sweep_up();
        }
        memory::Hub::dealloc(manager);
    }
    ref_tally() = 0;
}

// 0x0047C720
int fetch_idle_voice(PcWave* wave)
{
    auto last = static_cast<uint32_t>(last_voice());
    auto count = static_cast<uint32_t>(voice_count());
    Expects(count != 0); // (no voices made: the original divided by zero)
    int chosen = static_cast<int>((last + 1) % count);
    for (int i = 0; i < ints::as_signed(count); ++i) {
        const int voice = static_cast<int>((last + i) % count);
        if (core::at(get_voices(), voice).playing) {
            continue;
        }
        if (core::at(get_voices(), voice).wave == wave) {
            last_voice() = voice;
            return voice;
        }
        chosen = voice;
    }
    if (chosen >= 0) {
        last_voice() = chosen;
    }
    return chosen;
}

// 0x0047C790
int group_count() { return -1; }

// 0x0047C7A0
void stop_voice(int voice)
{
    if (audio::SoundBuffer* buffer = core::at(get_voices(), voice).buffer) {
        output().stop_buffer(buffer);
    }
}

// 0x0047C7C0
void set_voice_volume(float volume) { voice_state().voice_volume_ = volume; }

namespace {
// NOT ORIGINAL grouping - the pitch and file name of the wave loading. Made on first use, never destroyed
// (wave_load_state()).
struct WaveLoadState {
    float voice_pitch_{1.0F};
    std::array<char, kWaveFileNameSize> wave_file_name_{{"data\\sounds\\"}};
};

WaveLoadState& wave_load_state()
{
    static core::NoDestroy<WaveLoadState> state;
    return state.get();
}
} // namespace

// 0x0047C7D0
void set_voice_pitch(float pitch) { wave_load_state().voice_pitch_ = pitch; }

// 0x0047C7E0
int is_voice_playing(int voice) { return core::at(get_voices(), voice).playing && core::at(get_voices(), voice).buffer ? 1 : 0; }

// 0x0047C810
void update_voice_states()
{
    for (int i = 0; i < voice_count(); ++i) {
        Voice& voice = core::at(get_voices(), i);
        if (!voice.playing || !voice.buffer) {
            continue;
        }
        if (output().buffer_finished(voice.buffer)) {
            --playing_voices();
            voice.playing = false;
        }
    }
}

// 0x0047CA50
void init_voices(AudioMixer* manager)
{
    if (manager) {
        manager->set_fallback_channel_mode(VolumeRef::kTypeStereo);
    }
    for (int i = 0; i < kMaxPlaying; ++i) {
        core::at(get_voices(), i).buffer = nullptr;
        core::at(get_voices(), i).buffer_3d_ = nullptr;
        core::at(get_voices(), i).wave = nullptr;
        core::at(get_voices(), i).playing = false;
    }
    audio::OutputCaps caps{};
    const bool known = output().get_caps(input_port(), caps);
    has_3d() = false;
    if (!known) {
        voice_count() = kMaxVoices;
        return;
    }
    has_3d() = caps.free_3d_buffers > 0;
    const uint32_t mixing = caps.free_mixing_buffers;
    if (mixing <= kFewHardwareBuffers) {
        voice_count() = kMaxVoices;
    } else {
        voice_count() = static_cast<int>(mixing - 4);
        voice_count() = std::min(voice_count(), kMaxVoices);
    }
    if (!has_3d()) {
        return;
    }
    // the primary buffer's listener
    get_listener() = output().create_listener(input_port());
}

// 0x0047CBD0
void stop_all_voices()
{
    audio::stop_music();
    audio::halt_streams(-1);
    for (int i = 0; i < voice_count(); ++i) {
        if (audio::SoundBuffer* buffer = core::at(get_voices(), i).buffer) {
            output().stop_buffer(buffer);
        }
    }
}

// 0x0047CC10
void free_permanent_waves()
{
    stop_all_voices();
    for (int i = 0; i < permanent_count(); ++i) {
        if (PcWave* wave = core::at(permanent_waves(), i).wave) {
            if (wave->data) {
                memory::Hub::dealloc(wave->data);
            }
            memory::Hub::dealloc(wave);
        }
        core::at(permanent_waves(), i).wave = nullptr;
    }
    permanent_count() = 0;
}

// 0x0047C870
bool read_in(PcWave& pc_wave, const char* file_name, uint32_t flags)
{
    // Not original: the data overlay's copy first (thug2-decomp-data\sounds\..., engine/file/data_overlay.h - THAW's
    // BMX sounds, tools/pipeline/thaw_bmx/convert.ts).
    std::array<char, fs::kLoosePathSize> overlay{};
    if (fs::file_system().loose_override(file_name, overlay)) {
        file_name = overlay.data();
    }
    fs::OwnedStream file = fs::open_stream(file_name, "rb"); // (fopen)
    if (!file) {
        return false;
    }
    // Not original - the whole file read and its chunks parsed through wave_format.h (the original read the format
    // chunk whole into this object - a chunk past 0x44 bytes wrote past it -, decoded from no data when there was no
    // data chunk, and decoded the format's bytes-a-second's worth of samples whatever the data held): a file cut
    // short, without its format or data, or with less data than it decodes is not loaded.
    std::vector<uint8_t> contents;
    fs::disk().stream_seek(file.get(), 0, SEEK_END);
    const long length = fs::disk().stream_tell(file.get());
    fs::disk().stream_seek(file.get(), 0, SEEK_SET);
    if (length > 0) {
        contents.resize(static_cast<size_t>(length));
        contents.resize(fs::disk().stream_read(file.get(), contents.data(), 1, contents.size()));
    }
    file.reset();
    util::ByteReader reader(contents.data(), contents.size());
    wave_format::Wave wave;
    const bool read = wave_format::read_wave(reader, &wave);
    if (!read || wave_format::sample_bytes_needed(wave.bytes_per_second()) > wave.sample_bytes()) {
        debug::printf("sound %s damaged: cut short, no format or data, or less data than it decodes\n", file_name);
        return false;
    }
    std::memcpy(&pc_wave, wave.format().data(), wave_format::kFormatSize); // (the WAVEFORMATEX at its start)
    pc_wave.unknown12 = kPcWaveUnknown12;
    pc_wave.looping = wave.looping();
    uint32_t size = pc_wave.bytes_per_second_;
    pc_wave.bytes_per_second_ = pc_wave.bits_per_sample_ * pc_wave.samples_per_second_ >> 3;
    void* converted = memory::alloc(size);
    os_layer::decode_adpcm(std::span<int16_t>(static_cast<int16_t*>(converted), size >> 1),
                           std::span<const uint8_t>(wave.samples(), wave.sample_bytes()));
    pc_wave.data = static_cast<uint8_t*>(converted);
    pc_wave.data_size_ = size;
    pc_wave.desc_size_ = 0;
    pc_wave.desc_flags_ = 0;
    pc_wave.desc_bytes_ = 0;
    pc_wave.desc_reserved_ = 0;
    pc_wave.desc_format_ = nullptr;
    std::memset(pc_wave.desc_3d_algorithm_.data(), 0, sizeof(pc_wave.desc_3d_algorithm_));
    pc_wave.desc_size_ = kBufferDescBytes;
    pc_wave.desc_flags_ = flags;
    pc_wave.desc_format_ = &pc_wave;
    if (pc_wave.block_align_ != 0U) {
        size -= size % pc_wave.block_align_;
    }
    pc_wave.desc_bytes_ = size;
    return true;
}

// 0x0047CC70
bool load_wave(const char* path, uint32_t /*checksum*/, SoundWaveSlot* entry, int load_type, int /*unused*/)
{
    // data\sounds\<path>.snd, in a static buffer (0x0067DB10)
    auto& file_name = wave_load_state().wave_file_name_;
    const size_t length = std::strlen(path);
    core::copy_into(std::span<const char>(path, length), std::span(file_name).subspan(kSoundsPrefixLength));
    core::copy_into(std::span<const char>(".snd", kSoundExtensionBytes), std::span(file_name).subspan(kSoundsPrefixLength + length));
    auto* wave = static_cast<PcWave*>(memory::alloc(sizeof(PcWave)));
    if (wave) {
        wave->data_size_ = 0;
        wave->data = nullptr;
    }
    const bool loaded = read_in(*wave, file_name.data(), 0x400E0);
    if (loaded) {
        entry->wave = wave;
        entry->looping = wave->looping;
        entry->not_streamed_ = load_type == 0;
        return true;
    }
    OutputDebugStringA(file_name.data());
    OutputDebugStringA("\n");
    entry->wave = nullptr;
    entry->looping = false;
    entry->not_streamed_ = false;
    if (wave) {
        if (wave->data) {
            memory::Hub::dealloc(wave->data);
        }
        memory::Hub::dealloc(wave);
    }
    return false;
}

// 0x0047CD70
void apply_voice_settings(int index, VolumeRef* volume, float pitch)
{
    Voice& voice = core::at(get_voices(), index);
    if (!voice.buffer) {
        return;
    }
    if (has_3d() && volume->kind_tag() == VolumeRef::kType3d && voice.buffer_3d_) {
        // 3D: the sound placed relative to the camera hearing it, the listener facing the viewport's way
        void* camera = nearest_camera(&volume->anchor_point(), nullptr);
        void* viewport = viewport_camera(0);
        maths::Vec4 relative = volume->anchor_point() - *viewer_location(camera);
        if (camera != viewport && viewport) {
            const maths::Vec4 front = -core::at(cam_orientation(viewport)->row, 2);
            output().orient_listener(get_listener(), {.x = front.x, .y = front.y, .z = front.z});
            const maths::Vec4 heard = -core::at(cam_orientation(camera)->row, 2);
            const maths::Vec4 seen = -core::at(cam_orientation(viewport)->row, 2);
            const auto angle = static_cast<double>(maths::read_turn_angle(heard, seen));
            relative.rotate_about_y(static_cast<float>(angle * kRadiansPerDegree));
        } else {
            const maths::Vec4 front = -core::at(cam_orientation(camera)->row, 2);
            output().orient_listener(get_listener(), {.x = front.x, .y = front.y, .z = front.z});
        }
        const float range = volume->dropoff();
        output().place_buffer_3d(voice.buffer_3d_, {.max_distance = range, .min_distance = kMinDistance3d},
                                 {.x = relative.x, .y = relative.y, .z = relative.z});
        int attenuation = -kSilentAttenuation;
        const double level = static_cast<double>(voice_volume()) * 0.0099999998F;
        if (level > 0.0) {
            attenuation = ftol(std::log(level) * kTenOverLn2) * kHundredthsOfDecibel;
            if (attenuation < -kSilentAttenuation) {
                attenuation = -kSilentAttenuation;
            } else if (attenuation > 0) {
                attenuation = 0;
            }
        }
        const bool audible = core::at(volume->lanes(), 0) > 0.0F || core::at(volume->lanes(), 1) > 0.0F;
        output().set_buffer_volume(voice.buffer, audible ? attenuation : -kSilentAttenuation);
        if (get_listener()) {
            output().commit_listener(get_listener());
        }
        return;
    }
    // stereo: the louder channel's level and the balance between the two as decibels
    int pan = 0;
    int attenuation = -kSilentAttenuation;
    const float left = core::at(volume->lanes(), 0);
    const float right = core::at(volume->lanes(), 1);
    if (left > 0.0F || right > 0.0F) {
        double louder = 0.0;
        double ratio = 0.0;
        if (!(left < right)) {
            louder = left;
            ratio = static_cast<double>(left) / right;
        } else {
            louder = right;
            ratio = static_cast<double>(right) / left;
        }
        pan = ftol(std::log10(ratio) * kPanScale);
        const double level = louder * voice_volume() * 0.0099999998F;
        if (level > 0.0) {
            attenuation = ftol(std::log10(level * kPercentScale) * kLevelDecibelScale);
            if (attenuation < -kSilentAttenuation) {
                attenuation = -kSilentAttenuation;
            } else if (attenuation > 0) {
                attenuation = 0;
            }
        }
    }
    output().set_buffer_volume(voice.buffer, attenuation);
    output().set_buffer_pan(voice.buffer, pan);
    if (pitch == 0.0F) {
        return;
    }
    int frequency = 0;
    if (pitch == 100.0F) {
        frequency = voice.base_frequency_;
    } else {
        frequency = ftol(static_cast<double>(static_cast<uint32_t>(voice.base_frequency_)) * pitch * kPercentScale);
        if (frequency > kMaxFrequency) {
            frequency = kMaxFrequency;
        } else if (frequency < kMinFrequency) {
            frequency = kMinFrequency;
        }
    }
    if (frequency != voice.frequency) {
        voice.frequency = frequency;
        if (static_cast<bool>(render::renderer().frequency_setting_allowed())) {
            output().set_buffer_frequency(voice.buffer, static_cast<uint32_t>(frequency));
        }
    }
}

// 0x0047D130
int play_voice(const SoundWaveSlot* entry, VolumeRef* volume, float pitch)
{
    PcWave* wave = entry->wave;
    if (!wave) {
        return -1;
    }
    const int index = fetch_idle_voice(wave);
    if (index < 0) {
        return -1;
    }
    Voice& voice = core::at(get_voices(), index);
    if (voice.playing && voice.buffer) {
        output().stop_buffer(voice.buffer);
    }
    if (wave != voice.wave) {
        if (voice.buffer_3d_) {
            output().release_buffer_3d(voice.buffer_3d_);
        }
        voice.buffer_3d_ = nullptr;
        if (voice.buffer) {
            output().release_buffer(voice.buffer);
        }
        voice.buffer = nullptr;
        voice.wave = nullptr;
        const bool three_d = has_3d() && volume->kind_tag() == VolumeRef::kType3d;
        wave->desc_flags_ = three_d ? kDescFlags3d : kDescFlags2d;
        wave->desc_3d_algorithm_ = kDefault3dAlgorithm;
        // (the wave's buffer description, sfx.h; its format the wave's first fields - the original pointed
        // DirectSound at them in place)
        const audio::BufferDesc desc{.format = {.format_tag = wave->format_tag_,
                                                .channels = wave->channels,
                                                .samples_per_second_ = wave->samples_per_second_,
                                                .bytes_per_second_ = wave->bytes_per_second_,
                                                .block_align_ = wave->block_align_,
                                                .bits_per_sample_ = wave->bits_per_sample_,
                                                .extra_size_ = wave->extra_size_},
                                     .desc_size_ = wave->desc_size_,
                                     .flags = wave->desc_flags_,
                                     .bytes = wave->desc_bytes_,
                                     .reserved = wave->desc_reserved_,
                                     .algorithm = wave->desc_3d_algorithm_};
        const audio::MadeBuffer created = output().create_buffer(input_port(), desc);
        voice.buffer = created.buffer;
        if (!created.made) {
            return -1;
        }
        if (has_3d() && volume->kind_tag() == VolumeRef::kType3d) {
            voice.buffer_3d_ = output().buffer_3d(created.buffer);
        }
        output().fill_buffer(created.buffer, std::span<const uint8_t>(wave->data, wave->desc_bytes_));
        voice.wave = wave;
    }
    voice.base_frequency_ = static_cast<int>(wave->samples_per_second_);
    voice.frequency = 0;
    apply_voice_settings(index, volume, pitch);
    const bool played = output().play_buffer(voice.buffer, entry->looping);
    ++playing_voices();
    voice.playing = true;
    return played ? index : -1;
}

// 0x0047D390
void silence_voices()
{
    VolumeRef volume;
    volume.change_muted();
    for (int i = 0; i < voice_count(); ++i) {
        if (core::at(get_voices(), i).playing && core::at(get_voices(), i).buffer) {
            apply_voice_settings(i, &volume, 0.0F);
        }
    }
    // (then the volume's destructor: empty)
}

} // namespace sound
