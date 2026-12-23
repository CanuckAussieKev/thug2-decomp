#include "engine/file/file_load.h"

#include <cstdint>
#include <cstring>
#include <array>
#include <chrono>
#include <span>
#include <string_view>
#include <thread>

#include "base/core/dbg.h"
#include "engine/file/archive.h"
#include "engine/file/data_overlay.h"
#include "engine/file/disk.h"
#include "engine/file/file_sources.h"
#include "engine/file/file_system.h"
#include "engine/file/language_copy.h"
#include "engine/gfx/loading_console.h"
#include "engine/sys/game_config.h"
#include "platform/run_log.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"

namespace file {

namespace {
constexpr size_t kDataPrefixSize = 6;      // "data\" and its NUL
constexpr int kDataPrefixLength = 5;
constexpr size_t kDevelopmentPrefixLength = 15; // the paths written for the original development machine start with this many characters
constexpr int kDiskPathLast = 255;         // the last index of a disk path that keeps room for the NUL
static_assert(kOverlayPathSize == fs::kLoosePathSize, "a loose copy's path is the overlay's");
constexpr uint32_t kErrorFileNotFound = 2;  // Win32's ERROR_FILE_NOT_FOUND
constexpr uint32_t kErrorPathNotFound = 3;  // Win32's ERROR_PATH_NOT_FOUND
constexpr uint32_t kErrorHandleEof = 38;    // Win32's ERROR_HANDLE_EOF
constexpr int kOpenRetries = 10;            // NOT ORIGINAL - a file that won't open: tried again this many times,
constexpr std::chrono::milliseconds kOpenRetryWait{50}; // this far apart (half a second in all), then missing
// A data file opened for reading: by the data folder's open (nothing shared), by the overlay's (shared reading).
constexpr fs::OpenSpec kDataFileRead{.access = fs::Access::kRead, .sharing = fs::Sharing::kNone,
                                     .disposition = fs::Disposition::kOpenExisting, .hint = fs::Hint::kNormal};
constexpr fs::OpenSpec kOverlayFileRead{.access = fs::Access::kRead, .sharing = fs::Sharing::kRead,
                                        .disposition = fs::Disposition::kOpenExisting, .hint = fs::Hint::kNormal};

// NOT ORIGINAL grouping - the archive's "handled" flag and the alternate drive switch. Made on first use, never
// destroyed (file_load_state()).
struct FileLoadState {
    bool handled_by_archive_{};
    int use_alternate_drive_{};
};

FileLoadState& file_load_state()
{
    static core::NoDestroy<FileLoadState> state;
    return state.get();
}

} // namespace

namespace {

// While a pre manager exists, each file call goes to it first; it sets the "handled" flag when the file was
// in one of its archives.
bool archives_active() { return pre::hub() != nullptr; }
bool& handled_by_archive() { return file_load_state().handled_by_archive_; }

pre::ArchiveFile::FileInfo* as_archive_file(Hdl file) { return static_cast<pre::ArchiveFile::FileInfo*>(file); }
fs::DiskFile* as_disk_file(Hdl file) { return static_cast<fs::DiskFile*>(file); }
bool archive_exist(const char* name) { return pre::is_present(name); }
Hdl archive_open(const char* name, const char* mode) { return pre::unseal({.name = name, .mode = mode}, false); }
int archive_close(Hdl file) { return pre::shut(as_archive_file(file), false); }
int archive_read(void* buffer, int size, int count, Hdl file)
{
    return pre::get_take_in(buffer, size, count, as_archive_file(file));
}
int archive_write(const void* buffer, int size, int count, Hdl file)
{
    return pre::emit_out(buffer, size, count, as_archive_file(file));
}
uint32_t archive_seek(Hdl file, int offset, int origin)
{
    return static_cast<uint32_t>(pre::seek_to(as_archive_file(file), offset, origin));
}
uint32_t archive_get_file_size(Hdl file) { return static_cast<uint32_t>(pre::get_file_size(as_archive_file(file))); }

// Never set anywhere in the exe: a leftover that would open files from another drive.
bool use_alternate_drive() { return file_load_state().use_alternate_drive_ != 0; }

// Not original - the loading console (engine/gfx/loading_console.h): a file opened, with its size (read without
// FileLoad::GetFileSize, which would change the "handled by an archive" flag callers may still look at).
void note_opened(const char* name, Hdl file, bool archive)
{
    if (!gfx::loading_console::live_now()) {
        return;
    }
    if (!file) {
        gfx::loading_console::note_file("missing", name, -1);
        return;
    }
    long long size = -1;
    if (archive) {
        size = as_archive_file(file)->size;
    } else {
        uint64_t bytes = 0;
        if (fs::disk().size64(as_disk_file(file), &bytes)) {
            size = static_cast<long long>(bytes);
        }
    }
    gfx::loading_console::note_file(archive ? "open" : "read", name, size);
}

} // namespace

bool& archive_handled() { return handled_by_archive(); }

void make_disk_path(std::span<char, kDiskPathSize> path, const char* name)
{
    std::memcpy(path.data(), "data\\", kDataPrefixSize);
    // Paths written for the original development machine.
    std::string_view text(name);
    if (text.starts_with(
            "c:")) { // (a shorter name than the prefix: the original read on past its end; nothing is left here)
        text = text.size() > kDevelopmentPrefixLength ? text.substr(kDevelopmentPrefixLength) : std::string_view();
    }
    int length = kDataPrefixLength;
    for (const char character : text) {
        if (length >= kDiskPathLast) {
            break;
        }
        core::at(path, length++) = character == '/' ? '\\' : character;
    }
    core::at(path, length) = '\0';

    const char last = core::at(path, length - 1);
    if (last == 'x' && core::at(path, length - 2) == 'e' && core::at(path, length - 3) == 't') {
        core::at(path, length - 2) = 'x'; // .tex -> .txx
    }
    if (last == 'e' && core::at(path, length - 2) == 'r' && core::at(path, length - 3) == 'p') {
        core::at(path, length - 1) = 'x'; // .pre -> .prx
    }
}

// 0x005B9CB0
Hdl open_on_disk(const char* name)
{
    std::array<char, kDiskPathSize> path{};
    make_disk_path(path, name);

    Hdl file = fs::no_file();
    if (use_alternate_drive()) {
        core::at(path, 0) = 'Z';
        file = fs::disk().open(path.data(), kDataFileRead);
    }
    // NOT ORIGINAL: the original showed the disc error screen ("There's a problem with the disc you're using.") for
    // any failure but a missing file and waited there for ever. Here a file in a missing folder (ERROR_PATH_NOT_FOUND)
    // is missing too, and any other failure - a file locked for a moment (a virus scan, the content tools writing
    // it) - is tried again for half a second, then logged and taken as missing.
    for (int attempt = 0; file == fs::no_file(); ++attempt) {
        file = fs::disk().open(path.data(), kDataFileRead);
        if (file != fs::no_file()) {
            break;
        }
        const uint32_t error = fs::disk().last_error();
        if (error == kErrorFileNotFound || error == kErrorPathNotFound) {
            return nullptr;
        }
        if (attempt == kOpenRetries) {
            debug::printf("file: couldn't open %s (error %u) - taken as missing\n", path.data(), error);
            return nullptr;
        }
        std::this_thread::sleep_for(kOpenRetryWait);
    }
    return file;
}

namespace {

// The sources (engine/file/file_system.h), in the order app/ adds them. Each is the part of the original's FileLoad::
// calls (0x005B9E00-0x005BA010: archives first, then the data folder) - or of our overlay - that was its.

// NOT ORIGINAL - the data overlay (engine/file/data_overlay.h): a file of the overlay is opened from it, before any
// archive, and its files exist. Its handle is a disk file's, not an archive's: the calls on it fall through the
// archives (which find it isn't theirs) to the data folder's disk calls.
class OverlaySource final : public fs::Source {
public:
    fs::Answer<bool> exists(const char* name) override
    {
        std::array<char, kOverlayPathSize> overlay{};
        if (frontend::data_overlay::get_overlay_path(name, overlay)) {
            return {.handled = true, .value = true};
        }
        return {};
    }
    fs::Answer<Hdl> open(const char* name, const char* /*mode*/) override
    {
        std::array<char, kOverlayPathSize> overlay{};
        if (frontend::data_overlay::get_overlay_path(name, overlay)) {
            fs::DiskFile* file = fs::disk().open(overlay.data(), kOverlayFileRead);
            if (file != fs::no_file()) {
                note_opened(name, file, false);
                return {.handled = true, .value = file};
            }
        }
        return {};
    }
    bool loose_copy(const char* name, std::span<char, fs::kLoosePathSize> path) override
    {
        return frontend::data_overlay::get_overlay_path(name, path);
    }
};

// The loaded .pre archives, while a pre manager exists: each call goes to it, and its "handled" flag says whether the
// file was in one of its archives.
class ArchiveSource final : public fs::Source {
public:
    [[nodiscard]] bool in_memory() const override { return true; }

    fs::Answer<bool> exists(const char* name) override
    {
        if (!archives_active()) {
            return {};
        }
        const bool result = archive_exist(name);
        return {.handled = handled_by_archive(), .value = result};
    }
    fs::Answer<Hdl> open(const char* name, const char* mode) override
    {
        if (!archives_active()) {
            return {};
        }
        Hdl file = archive_open(name, mode);
        if (!handled_by_archive()) {
            return {};
        }
        note_opened(name, file, true);
        return {.handled = true, .value = file};
    }
    fs::Answer<int> close(Hdl file) override
    {
        if (!archives_active()) {
            return {};
        }
        const int result = archive_close(file);
        return {.handled = handled_by_archive(), .value = result};
    }
    fs::Answer<int> read(void* buffer, int size, int count, Hdl file) override
    {
        if (!archives_active()) {
            return {};
        }
        const int result = archive_read(buffer, size, count, file);
        return {.handled = handled_by_archive(), .value = result};
    }
    fs::Answer<int> write(const void* buffer, int size, int count, Hdl file) override
    {
        if (!archives_active()) {
            return {};
        }
        const int result = archive_write(buffer, size, count, file);
        return {.handled = handled_by_archive(), .value = result};
    }
    fs::Answer<uint32_t> seek(Hdl file, fs::SeekTo seek) override
    {
        if (!archives_active()) {
            return {};
        }
        const uint32_t result = archive_seek(file, seek.offset, seek.origin);
        return {.handled = handled_by_archive(), .value = result};
    }
    fs::Answer<uint32_t> size(Hdl file) override
    {
        if (!archives_active()) {
            return {};
        }
        const uint32_t result = archive_get_file_size(file);
        return {.handled = handled_by_archive(), .value = result};
    }
};

// NOT ORIGINAL - a data file's copy in the game's language, beside it in Data (language_copy.h: <name>.fr / <name>.de,
// what the localised archive held where it isn't English's): opened in the file's place in French and German - after
// the loaded archives, as the localised archive's copy was read in place of English's. Its handle is a disk file's, as
// the overlay's: the calls on it fall through to the data folder's disk calls.
class LanguageCopySource final : public fs::Source {
public:
    fs::Answer<bool> exists(const char* name) override
    {
        std::array<char, fs::kLoosePathSize> copy{};
        if (copy_of(name, copy)) {
            return {.handled = true, .value = true};
        }
        return {};
    }
    fs::Answer<Hdl> open(const char* name, const char* /*mode*/) override
    {
        std::array<char, fs::kLoosePathSize> copy{};
        if (!copy_of(name, copy)) {
            return {};
        }
        fs::DiskFile* file = fs::disk().open(copy.data(), kDataFileRead);
        if (file == fs::no_file()) {
            return {};
        }
        note_opened(name, file, false);
        get_log("file: %s read in the game's language - %s", name, copy.data());
        return {.handled = true, .value = file};
    }
    bool loose_copy(const char* name, std::span<char, fs::kLoosePathSize> path) override { return copy_of(name, path); }

private:
    // The path of `name`'s copy in the game's language, when copies are read and it is there.
    static bool copy_of(const char* name, std::span<char, fs::kLoosePathSize> path)
    {
        if (!language_copy::enabled() || language_copy::suffix(game_config::get_language()).empty()) {
            return false;
        }
        std::array<char, kDiskPathSize> disk{};
        make_disk_path(disk, name);
        return language_copy::path_of(path, disk.data(), game_config::get_language()) &&
               fs::disk().kind(path.data()) == fs::PathKind::kFile;
    }
};

// The data folder on disk (open_on_disk's path): last, it handles every call that reaches it.
class DataFolderSource final : public fs::Source {
public:
    fs::Answer<bool> exists(const char* name) override
    {
        // (the file opened, then closed by the chain's close - the archives are asked first, as for any file)
        Hdl file = open_on_disk(name);
        if (file) {
            fs::file_system().close(file);
        }
        return {.handled = true, .value = file != nullptr};
    }
    fs::Answer<Hdl> open(const char* name, const char* /*mode*/) override
    {
        Hdl file = open_on_disk(name);
        note_opened(name, file, false);
        return {.handled = true, .value = file};
    }
    bool loose_copy(const char* name, std::span<char, fs::kLoosePathSize> path) override
    {
        make_disk_path(path.first<kDiskPathSize>(), name);
        return true;
    }
    fs::Answer<int> close(Hdl file) override
    {
        fs::disk().close(as_disk_file(file));
        return {.handled = true, .value = 0};
    }
    fs::Answer<int> read(void* buffer, int size, int count, Hdl file) override
    {
        uint32_t bytes_read = 0;
        if (!fs::disk().read(as_disk_file(file), buffer, static_cast<uint32_t>(size) * static_cast<uint32_t>(count),
                             &bytes_read, nullptr)) {
            const uint32_t error = fs::disk().last_error();
            // NOT ORIGINAL: the original showed the disc error screen here for ever; a failed read is logged and gives
            // what was read (a short read, as at the end of the file).
            if (error != kErrorHandleEof) {
                debug::printf("file: a read failed (error %u) - %u bytes read\n", error, bytes_read);
            }
        }
        return {.handled = true, .value = static_cast<int>(bytes_read)};
    }
    // Writing isn't supported.
    fs::Answer<int> write(const void* /*buffer*/, int /*size*/, int /*count*/, Hdl /*file*/) override
    {
        return {.handled = true, .value = 0};
    }
    fs::Answer<uint32_t> seek(Hdl file, fs::SeekTo seek) override
    {
        fs::Origin from = fs::Origin::kBegin; // (0: from the start, 1: from here, anything else: from the end)
        if (seek.origin == 1) {
            from = fs::Origin::kCurrent;
        } else if (seek.origin != 0) {
            from = fs::Origin::kEnd;
        }
        return {.handled = true, .value = fs::disk().seek(as_disk_file(file), seek.offset, from)};
    }
    fs::Answer<uint32_t> size(Hdl file) override { return {.handled = true, .value = fs::disk().size(as_disk_file(file))}; }
};

} // namespace

fs::Source& overlay_source()
{
    static core::NoDestroy<OverlaySource> source;
    return source.get();
}
fs::Source& archive_source()
{
    static core::NoDestroy<ArchiveSource> source;
    return source.get();
}
fs::Source& language_copy_source()
{
    static core::NoDestroy<LanguageCopySource> source;
    return source.get();
}
fs::Source& data_folder_source()
{
    static core::NoDestroy<DataFolderSource> source;
    return source.get();
}

// The original's FileLoad:: calls, each now the chain of sources (fs::file_system(), in app/'s order: the overlay, the
// archives, the data folder).

// 0x005B9E60
Hdl unseal(const char* name, const char* mode) { return fs::file_system().open(name, mode); }

// 0x005B9EA0
int shut(Hdl file) { return fs::file_system().close(file); }

// 0x005B9EE0
int get_take_in(void* buffer, int size, int count, Hdl file) { return fs::file_system().read(buffer, size, count, file); }

// 0x005B9F60
int emit_out(const void* buffer, int size, int count, Hdl file)
{
    return fs::file_system().write(buffer, size, count, file);
}

// 0x005B9FA0
uint32_t seek_to(Hdl file, int offset, int origin)
{
    return fs::file_system().seek(file, {.offset = offset, .origin = origin});
}

// 0x005B9E00
uint32_t get_file_size(Hdl file) { return fs::file_system().size(file); }

// 0x005BA010
bool is_present(const char* name) { return fs::file_system().exists(name); }

} // namespace file

namespace {

// 0x005B8040 / 0x005B8050: one-line accessors for the archive manager and the "handled" flag.
bool archives_active_accessor() { return pre::hub() != nullptr; }
bool handled_by_archive_accessor() { return file::archive_handled(); }

} // namespace
