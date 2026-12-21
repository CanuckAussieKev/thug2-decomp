// The PC's streamed audio: the music's and the three streams' slots, the thread servicing them, pcm.wad's
// index, pausing, freeing what finished, and the (absent) user soundtracks.

#include "engine/audio/stream.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <array>
#include <string>
#include <unordered_set>
#include <utility>

#include "engine/file/disk.h"
#include "base/core/format.h"
#include "engine/file/data_overlay.h"
#include "platform/run_log.h"
#include "base/core/checked_index.h"
#include "base/core/dbg.h"
#include "engine/memory/mem.h"
#include "formats/stream_index_format.h"
#include "formats/byte_stream.h"
#include "engine/sys/startup_init.h"
#include "base/core/no_destroy.h"
#include "engine/audio/audio_state.h"
#include "base/core/checksums.h"
#include <gsl/pointers>

namespace audio {

WadState& wad_state()
{
    static core::NoDestroy<WadState> state;
    return state.get();
}

namespace {
constexpr size_t kWadNameSize = 0x22;
constexpr size_t kOverlappedSlots = 256;
constexpr uint32_t kSizeUnknown = 0xFFFFFFFFU; // a size that couldn't be read (Win32's INVALID_FILE_SIZE)
constexpr int kIoPollMs = 5;

// The lock the game thread and the stream thread take around the streams (a mutex made at start-up).
HANDLE stream_lock() { return wad_state().stream_lock(); }

// (Never filled on PC - the count stays 0 - so the slots are only the original's room: 99 of them before the next variable.)
// A user soundtrack (0x4C bytes): its track count and name (none on PC).
struct UserSoundtrack {
    int tracks;
    uint32_t unknown4;
    std::array<wchar_t, kWadNameSize> name;
};
constexpr int kSoundtrackSlots = 99;

// NOT ORIGINAL grouping - the stream thread, the OVERLAPPED ring, the user soundtracks and the stream slots. Made on
// first use, never destroyed (stream_io_state()).
struct StreamIoState {
    int next_overlapped_{};
    uint32_t wad_entry_count_{};
    HANDLE thread_handle_{};
    bool stop_thread_{};
    bool soundtracks_counted_{};
    int soundtrack_count_{};
    // The ring of OVERLAPPED blocks streams read with, and the next one to try.
    std::array<OVERLAPPED, kOverlappedSlots> overlapped_{};
    std::array<UserSoundtrack, kSoundtrackSlots> soundtracks_{};
    std::array<StreamSlot, 3> stream_slots_{};
    StreamSlot music_slot_{};
};

StreamIoState& stream_io_state()
{
    static core::NoDestroy<StreamIoState> state;
    return state.get();
}

HANDLE& thread_handle() { return stream_io_state().thread_handle_; }
bool& stop_thread() { return stream_io_state().stop_thread_; }

// pcm.wad (opened for streaming) and pcm.dat's index of it.
fs::DiskFile*& get_wad_file() { return wad_state().wad_file(); }
WadEntry*& wad_entries() { return wad_state().wad_entries(); }
uint32_t& wad_entry_count() { return stream_io_state().wad_entry_count_; }

std::array<OVERLAPPED, kOverlappedSlots>& get_overlapped() { return stream_io_state().overlapped_; }
constexpr int kOverlapSlots = 256;
int& next_overlapped() { return stream_io_state().next_overlapped_; }

// The user soundtracks (0x4C bytes each at 0x006EE024: the track count, then the name at +8).
bool& soundtracks_counted() { return stream_io_state().soundtracks_counted_; }
int& soundtrack_count() { return stream_io_state().soundtrack_count_; }
UserSoundtrack& get_soundtrack(int index) { return core::at(stream_io_state().soundtracks_, index); }

constexpr uint32_t kPending = 0x8000000AU; // E_PENDING

// The BinkStream constructor and its open of a pcm.wad entry (written over BinkStreamView, stream_commands.h).
gsl::owner<BinkStream*> construct_bink_stream(void* memory, bool unknown, int plays)
{
    return new (memory) BinkStream(unknown, plays);
}
Result open_bink_from_wad(BinkStream* bink, uint32_t checksum, const char* path, uint32_t offset, uint32_t size)
{
    return bink->unseal(checksum, path, static_cast<long>(offset), size);
}

// Whether the slot's stream uses this OVERLAPPED block.
bool uses_overlapped(const StreamSlot& slot, const OVERLAPPED* overlapped)
{
    if (slot.wad()) {
        return slot.wad()->async_ctl() == overlapped;
    }
    if (slot.bink()) {
        return slot.bink()->async_ctl() == overlapped;
    }
    return false;
}

// A stream that finished (and isn't pending) or was asked to stop and may go.
template <typename Stream>
bool get_over(Stream* stream)
{
    if (stream->finished() && stream->get_standing() != kPending) {
        return true;
    }
    return stream->stop_requested() && stream->ready_to_free();
}
bool get_over(const StreamSlot& slot)
{
    if (slot.wad()) {
        return get_over(slot.wad());
    }
    if (slot.bink()) {
        return get_over(slot.bink());
    }
    return false;
}

bool prefetch_complete(const StreamSlot& slot)
{
    if (slot.wad()) {
        return slot.wad()->prefetch_complete();
    }
    if (slot.bink()) {
        return audio::BinkStream::prefetch_complete();
    }
    return true;
}

} // namespace

std::array<StreamSlot, 3>& stream_slots() { return stream_io_state().stream_slots_; }
std::span<WadEntry> wad_entry_run() { return {wad_state().wad_entries(), stream_io_state().wad_entry_count_}; }

namespace {
} // namespace

StreamSlot& music_slot() { return stream_io_state().music_slot_; }

// --- StreamSlot --------------------------------------------------------------------------------------------

// 0x00453500
void StreamSlot::fabricate(int type, bool unknown, int plays)
{
    if (type == 0) {
        void* memory = memory::alloc_zeroed(sizeof(WadStream));
        wad_ = memory ? memory::construct_in<WadStream>(memory, unknown) : nullptr;
    } else if (type == 1) {
        void* memory = memory::alloc_zeroed(sizeof(BinkStream));
        bink_ = memory ? construct_bink_stream(memory, unknown, plays) : nullptr;
    }
}

// 0x00453090
Result StreamSlot::unseal(uint32_t checksum, const char* path, Hdl wad_file, uint32_t offset, uint32_t size,
                          void* buffer)
{
    if (wad_) {
        return wad_->open_from_wad(wad_file, {.offset = offset, .size = size}, buffer);
    }
    if (bink_) {
        return open_bink_from_wad(bink_, checksum, path, offset, size);
    }
    return -1;
}

// 0x004530E0
void StreamSlot::set_volume_and_pan(float left, float right)
{
    if (wad_) {
        wad_->set_volume_and_pan(left, right);
    } else if (bink_) {
        bink_->set_volume_and_pan(left, right);
    }
}

// 0x004538F0
void StreamSlot::dealloc()
{
    if (WadStream* stream = wad_) {
        stream->destruct();
        memory::dealloc(stream);
        wad_ = nullptr;
    }
    if (BinkStream* stream = bink_) {
        stream->destruct();
        memory::dealloc(stream);
        bink_ = nullptr;
    }
}

// --- The stream thread -------------------------------------------------------------------------------------

namespace {

void update_slot(StreamSlot& slot)
{
    if (slot.wad()) {
        audio::WadStream::tick_frame();
    } else if (slot.bink()) {
        slot.bink()->tick_frame();
    }
}

} // namespace

// 0x00453100
unsigned long __stdcall stream_thread(void* /*unused*/)
{
    while (!stop_thread()) {
        if (WaitForSingleObject(stream_lock(), INFINITE) != WAIT_TIMEOUT) {
            update_slot(music_slot());
            for (int i = 0; i < kStreamSlots; ++i) {
                update_slot(core::at(stream_slots(), i));
            }
            ReleaseMutex(stream_lock());
        }
        Sleep(kIoPollMs);
    }
    return 0;
}

// 0x004531A0
void stop_stream_thread()
{
    if (HANDLE thread = thread_handle()) {
        stop_thread() = true;
        WaitForSingleObject(thread, INFINITE);
        thread_handle() = nullptr;
    }
}

// 0x004535E0
OVERLAPPED* new_overlapped()
{
    for (;;) {
        // (loops for ever if all 256 are in use)
        OVERLAPPED* overlapped = &core::at(get_overlapped(), next_overlapped());
        const int next = next_overlapped() + 1;
        next_overlapped() = next >= kOverlapSlots ? 0 : next;
        if (uses_overlapped(music_slot(), overlapped)) {
            continue;
        }
        bool used = false;
        for (int i = 0; i < kStreamSlots && !used; ++i) {
            used = uses_overlapped(core::at(stream_slots(), i), overlapped);
        }
        if (used) {
            continue;
        }
        std::memset(overlapped, 0, sizeof(*overlapped));
        return overlapped;
    }
}

namespace {

// An index (pcm.dat's form) read from `index` - closed after - into `out`, its entries in a wad of `wad_bytes`
// marked as wad `pack`'s. (Every entry is kept - a checksum the game's or an earlier pack's index has too as well:
// find_wad_entry picks among them, round T1VOICE.)
void read_stream_index(fs::DiskFile* index, uint64_t wad_bytes, uint32_t pack, std::vector<WadEntry>& out)
{
    const uint32_t size = fs::disk().size(index);
    std::vector<uint8_t> contents(size == kSizeUnknown ? 0 : size);
    uint32_t read = 0;
    if (!contents.empty() && !fs::disk().read(index, contents.data(), size, &read, nullptr)) {
        read = 0;
    }
    fs::disk().close(index);
    contents.resize(read);
    util::ByteReader reader(contents.data(), contents.size());
    uint32_t count = 0;
    if (!stream_index_format::read_count(reader, &count)) {
        debug::printf("pcm.dat damaged: %u entries, %u fit\n", count,
                      static_cast<uint32_t>(reader.remaining() / stream_index_format::kEntrySize));
        count = static_cast<uint32_t>(reader.remaining() / stream_index_format::kEntrySize);
        reader = util::ByteReader(contents.data(), contents.size());
        reader.skip(4);
    }
    for (uint32_t i = 0; i < count; ++i) {
        stream_index_format::Entry entry;
        stream_index_format::read_entry(reader, &entry);
        if (!stream_index_format::within(entry, wad_bytes)) {
            debug::printf("pcm.dat: stream %08x outside pcm.wad, dropped\n", entry.checksum);
            continue;
        }
        out.push_back(WadEntry{.checksum = entry.checksum, .offset = entry.offset, .size = entry.size, .pack = pack});
    }
}

// NOT ORIGINAL - the stream packs' wads (stream_pack_wad): index 0 unused (the game's own pcm.wad).
std::vector<std::string>& pack_wads()
{
    static core::NoDestroy<std::vector<std::string>> wads;
    return wads.get();
}
// NOT ORIGINAL (round T1VOICE) - the packs' folder names (as pack_wads; index 0 empty), and the packs looked up first
// (prefer_stream_packs; empty: none).
std::vector<std::string>& pack_folders()
{
    static core::NoDestroy<std::vector<std::string>> folders;
    return folders.get();
}
std::vector<uint32_t>& preferred_packs()
{
    static core::NoDestroy<std::vector<uint32_t>> packs;
    return packs.get();
}

// NOT ORIGINAL - every stream pack of the data overlay (<overlay>\streams\<folder>\pcm.dat + pcm.wad, folders in
// name order) added to `out`, through fs::Disk. Logs each pack it adds. (The folders a listing finds, not . and ..)
class FolderNames final : public fs::FoundVisitor {
public:
    std::vector<std::string> names;
    bool found(const fs::Found& file) override
    {
        const std::string name = file.name;
        if (file.folder && name != "." && name != "..") {
            names.push_back(name);
        }
        return true;
    }
};

void add_stream_packs(std::vector<WadEntry>& out)
{
    pack_wads().assign(1, std::string());
    pack_folders().assign(1, std::string());
    preferred_packs().clear();
    if (!frontend::data_overlay::is_present()) {
        return;
    }
    const std::string root = frontend::data_overlay::get_folder() + "\\streams\\";
    FolderNames folders;
    if (!fs::disk().list((root + "*").c_str(), folders)) {
        return;
    }
    std::sort(folders.names.begin(), folders.names.end());
    for (const std::string& folder : folders.names) {
        const std::string wad = root + folder + "\\pcm.wad";
        fs::FileStat wad_stat;
        if (!fs::disk().stat(wad.c_str(), &wad_stat) || wad_stat.folder) {
            continue;
        }
        const std::string index_path = root + folder + "\\pcm.dat";
        fs::DiskFile* index = fs::disk().open(index_path.c_str(),
                                              {.access = fs::Access::kRead, .sharing = fs::Sharing::kRead,
                                               .disposition = fs::Disposition::kOpenExisting,
                                               .hint = fs::Hint::kSequential});
        if (index == fs::no_file()) {
            continue;
        }
        const auto pack = static_cast<uint32_t>(pack_wads().size());
        pack_wads().push_back(wad);
        pack_folders().push_back(folder);
        const size_t before = out.size();
        read_stream_index(index, wad_stat.size, pack, out);
        // (how many of its names the game's own index or an earlier pack has too: those play the earlier one unless
        // this pack is preferred - prefer_stream_packs)
        std::unordered_set<uint32_t> earlier;
        for (size_t i = 0; i < before; ++i) {
            earlier.insert(core::at(out, i).checksum);
        }
        const auto shadowed = static_cast<uint32_t>(std::count_if(
            out.begin() + static_cast<std::ptrdiff_t>(before), out.end(),
            [&](const WadEntry& e) { return earlier.contains(e.checksum); }));
        get_log("stream pack %s: %u streams (%u of their names also earlier: the game's / an earlier pack's play "
                "unless this pack is preferred)",
                wad.c_str(), static_cast<uint32_t>(out.size() - before), shadowed);
    }
}

} // namespace

const char* stream_pack_wad(uint32_t pack)
{
    if (pack == 0 || pack >= pack_wads().size()) {
        return nullptr;
    }
    return core::at(pack_wads(), pack).c_str();
}

// 0x00453670
void init_platform()
{
    std::memset(&music_slot(), 0, sizeof(StreamSlot));
    std::memset(stream_slots().data(), 0, kStreamSlots * sizeof(StreamSlot));
    user_soundtrack_count();
    get_wad_file() = fs::disk().open(R"(data\streams\pcm\pcm.wad)",
                                     {.access = fs::Access::kRead, .sharing = fs::Sharing::kRead,
                                      .disposition = fs::Disposition::kOpenExisting,
                                      .hint = fs::Hint::kOverlappedUnbuffered});
    fs::DiskFile* index = fs::disk().open(R"(data\streams\pcm\pcm.dat)",
                                          {.access = fs::Access::kRead, .sharing = fs::Sharing::kRead,
                                           .disposition = fs::Disposition::kOpenExisting, .hint = fs::Hint::kSequential});
    std::vector<WadEntry> found;
    if (index != fs::no_file()) {
        // Not original - the index read whole and through stream_index_format.h: a count past the entries the file
        // holds is cut to them (the original took it as it came and read short, the rest of the table left as it
        // was), and an entry outside pcm.wad is dropped (it would be streamed from past the file).
        uint64_t wad_bytes = 0;
        if (get_wad_file() == fs::no_file() || !fs::disk().size64(get_wad_file(), &wad_bytes)) {
            wad_bytes = 0;
        }
        read_stream_index(index, wad_bytes, 0, found);
    }
    // NOT ORIGINAL - the ported games' stream packs after the game's own (stream_pack_wad).
    add_stream_packs(found);
    const auto bytes = static_cast<uint32_t>(std::max<size_t>(found.size(), 1) * sizeof(WadEntry));
    wad_entries() = static_cast<WadEntry*>(memory::alloc(bytes));
    std::copy(found.begin(), found.end(), wad_entries());
    wad_entry_count() = static_cast<uint32_t>(found.size());
    // Sorted by checksum for find_wad_entry (an exchange sort). NOT ORIGINAL (round T1VOICE): a checksum's entries
    // (the game's and packs' of one name) by pack after it - the game's own first, then the packs in folder order.
    const std::span<WadEntry> entries = wad_entry_run();
    const auto after = [](const WadEntry& a, const WadEntry& b) {
        return a.checksum != b.checksum ? a.checksum > b.checksum : a.pack > b.pack;
    };
    for (uint32_t i = 0; i < wad_entry_count(); ++i) {
        for (uint32_t j = i + 1; j < wad_entry_count(); ++j) {
            if (after(core::at(entries, i), core::at(entries, j))) {
                std::swap(core::at(entries, i), core::at(entries, j));
            }
        }
    }
    if (!thread_handle()) {
        DWORD id = 0;
        thread_handle() = CreateThread(nullptr, 0, stream_thread, nullptr, 0, &id);
        SetThreadPriority(thread_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
}

// --- pcm.wad's index ---------------------------------------------------------------------------------------

// 0x004533A0
int find_wad_entry(uint32_t checksum)
{
    int low = 0;
    int high = static_cast<int>(wad_entry_count()) - 1;
    while (low <= high) {
        const int middle = (low + high) / 2;
        const uint32_t found = core::at(wad_entry_run(), middle).checksum;
        if (found < checksum) {
            low = middle + 1;
        } else if (found == checksum) {
            // NOT ORIGINAL (round T1VOICE) - the name's entries side by side (the game's and packs' - stream_pack_wad):
            // a preferred pack's (prefer_stream_packs, in its order), else the first - the game's own, or the
            // earliest pack's.
            const std::span<WadEntry> run = wad_entry_run();
            int first = middle;
            while (first > 0 && core::at(run, first - 1).checksum == checksum) {
                --first;
            }
            int end = middle + 1;
            while (std::cmp_less(end, run.size()) && core::at(run, end).checksum == checksum) {
                ++end;
            }
            for (const uint32_t pack : preferred_packs()) {
                for (int i = first; i < end; ++i) {
                    if (core::at(run, i).pack == pack) {
                        return i;
                    }
                }
            }
            return first;
        } else {
            high = middle - 1;
        }
    }
    return -1;
}

// NOT ORIGINAL (round T1VOICE) - see stream.h.
void prefer_stream_packs(std::span<const std::string> folders)
{
    std::vector<uint32_t> packs;
    std::string named;
    for (const std::string& folder : folders) {
        for (uint32_t pack = 1; pack < pack_folders().size(); ++pack) {
            if (_stricmp(core::at(pack_folders(), pack).c_str(), folder.c_str()) == 0) {
                packs.push_back(pack);
                named += (named.empty() ? "" : ", ") + folder;
            }
        }
    }
    if (packs == preferred_packs()) {
        return;
    }
    preferred_packs() = std::move(packs);
    if (preferred_packs().empty()) {
        get_log("streams: the game's own first, then the stream packs in folder order");
        return;
    }
    // (how many names now play from a preferred pack that the game's own or an earlier pack has too)
    uint32_t taken = 0;
    const std::span<WadEntry> run = wad_entry_run();
    for (size_t i = 0; i < run.size(); ++i) {
        const WadEntry& e = core::at(run, i);
        if (i > 0 && core::at(run, i - 1).checksum == e.checksum) {
            continue;
        }
        const int at = find_wad_entry(e.checksum);
        taken += static_cast<uint32_t>(at >= 0 && std::cmp_not_equal(at, i));
    }
    get_log("streams: the stream pack(s) %s first (%u of their names the game's own or another pack has too play "
            "from them)",
            named.c_str(), taken);
}

// NOT ORIGINAL (round T1VOICE) - see stream.h.
const char* stream_source(uint32_t checksum)
{
    const int entry = find_wad_entry(checksum);
    if (entry < 0) {
        return nullptr;
    }
    const uint32_t pack = core::at(wad_entry_run(), entry).pack;
    return pack == 0U || pack >= pack_folders().size() ? "the game's" : core::at(pack_folders(), pack).c_str();
}

// NOT ORIGINAL (round T1VOICE) - see stream.h.
uint32_t stream_entries(uint32_t checksum)
{
    const std::span<WadEntry> run = wad_entry_run();
    const auto first = std::lower_bound(run.begin(), run.end(), checksum,
                                        [](const WadEntry& e, uint32_t c) { return e.checksum < c; });
    uint32_t count = 0;
    for (auto it = first; it != run.end() && it->checksum == checksum; ++it) {
        ++count;
    }
    return count;
}

// NOT ORIGINAL (round T1VOICE) - see stream.h.
std::string stream_fam_file(uint32_t checksum)
{
    const int entry = find_wad_entry(checksum);
    const uint32_t pack = entry < 0 ? 0U : core::at(wad_entry_run(), entry).pack;
    if (pack == 0U || pack >= pack_folders().size()) {
        return text::format("fam\\%08x.fam", checksum); // "fam\%08x.fam" (the original's)
    }
    return text::format("streams\\%s\\fam\\%08x.fam", core::at(pack_folders(), pack).c_str(), checksum);
}

// 0x004533E0
uint32_t stream_exists(checksums::Name stream_name, int music)
{
    const uint32_t checksum = stream_name.value();
    if (music != 0) {
        return 0;
    }
    return find_wad_entry(checksum) != -1 ? checksum : 0;
}

// --- State -------------------------------------------------------------------------------------------------

// 0x00453250
int music_status() { return music_slot().get_playing() ? 2 : 1; }

// 0x00453270
int stream_status(int slot)
{
    const int first = slot == -1 ? 0 : slot;
    const int end = slot == -1 ? kStreamSlots : slot + 1;
    for (int i = first; i < end; ++i) {
        if (!core::at(stream_slots(), i).get_playing()) {
            return 1;
        }
    }
    return 2;
}

// 0x00453220
bool music_preload_done() { return prefetch_complete(music_slot()); }

// 0x004531D0
bool stream_preload_done(int slot) { return prefetch_complete(core::at(stream_slots(), slot)); }

// 0x004532C0
void pause_streams(bool pause, int which)
{
    if (which == 1) {
        StreamSlot& music = music_slot();
        music.set_paused(pause);
        if (music.wad()) {
            music.wad()->get_freeze(pause ? 1 : 0);
        } else if (music.bink()) {
            music.bink()->get_freeze(pause ? 1 : 0);
        }
        return;
    }
    for (int i = 0; i < kStreamSlots; ++i) {
        StreamSlot& slot = core::at(stream_slots(), i);
        if (!slot.get_playing()) {
            continue;
        }
        if (slot.wad()) {
            slot.wad()->get_freeze(pause ? 1 : 0);
        } else if (slot.bink()) {
            slot.bink()->get_freeze(pause ? 1 : 0);
        }
        slot.set_paused(pause);
    }
}

// NOT ORIGINAL - (round CUTCOVER) see stream.h.
void hold_streams(bool hold)
{
    struct Held {
        const void* stream = nullptr; // (the slot's stream when it was held: one started since isn't ours to let go)
    };
    static core::NoDestroy<std::array<Held, kStreamSlots + 1>> held_state;
    std::array<Held, kStreamSlots + 1>& held = held_state.get();
    int count = 0;
    for (int i = 0; i <= kStreamSlots; ++i) {
        StreamSlot& slot = i < kStreamSlots ? core::at(stream_slots(), i) : music_slot();
        Held& mine = core::at(held, static_cast<std::size_t>(i));
        const void* stream = slot.wad() != nullptr ? static_cast<const void*>(slot.wad()) : static_cast<const void*>(slot.bink());
        if (hold) {
            mine.stream = nullptr;
            if (stream == nullptr || slot.paused()) {
                continue; // (nothing playing, or a script's pause: left as it is)
            }
            mine.stream = stream;
        } else if (mine.stream == nullptr || std::exchange(mine.stream, nullptr) != stream) {
            continue;
        }
        if (slot.wad() != nullptr) {
            slot.wad()->get_freeze(hold ? 1 : 0);
        } else {
            slot.bink()->get_freeze(hold ? 1 : 0);
        }
        ++count;
    }
    if (count != 0) {
        get_log("audio: %d stream%s %s with the simulation under the level's cover", count, count == 1 ? "" : "s",
                hold ? "held" : "let go");
    }
}

// 0x00453940
int update_streams()
{
    WaitForSingleObject(stream_lock(), INFINITE);
    if (get_over(music_slot())) {
        music_slot().dealloc();
    }
    for (int i = 0; i < kStreamSlots; ++i) {
        if (get_over(core::at(stream_slots(), i))) {
            core::at(stream_slots(), i).dealloc();
        }
    }
    ReleaseMutex(stream_lock());
    return 0;
}

// --- User soundtracks --------------------------------------------------------------------------------------

// 0x004542D0
int user_soundtrack_count()
{
    if (!soundtracks_counted()) {
        soundtracks_counted() = true;
        soundtrack_count() = 0; // (none on PC)
    }
    return soundtrack_count();
}

// 0x00454300
const wchar_t* user_soundtrack_name(int index)
{
    return index < soundtrack_count() ? get_soundtrack(index).name.data() : nullptr;
}

// 0x00454320
int user_soundtrack_tracks(int index)
{
    return index < soundtrack_count() ? get_soundtrack(index).tracks : 0;
}

} // namespace audio

namespace audio {

// 0x006409D0 (a static initialiser): the streams' lock, a mutex nobody owns.
void create_stream_lock() { wad_state().set_stream_lock(CreateMutexA(nullptr, FALSE, nullptr)); }

} // namespace audio
