// NOT ORIGINAL - thug2_whole_write_check.exe: fs::write_whole (engine/file/disk_files.h), the writer of the level
// editor's layouts, snapshots, prefabs and bookmarks, against the Win32 disk with faults put in its way. In a folder of
// the system's temporary folder:
//   - a file written whole, then written again with the previous one kept as <name>.bak (one generation: a third write
//     keeps the second);
//   - each step failing in turn - the temporary file not made, a write cut short, the flush failing, the read-back
//     finding other bytes, the previous file not readable, the rename refused - leaves the file exactly as it was, no
//     <name>.tmp behind, and a reason;
//   - fs::write_text, the writer layouts used before, shown to leave a cut-short file in place (what write_whole is
//     for).
//   thug2_whole_write_check
// Exit code: 0 when every check passed, 1 when one failed.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>

#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "fs_win32/win32_disk.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

// The faults: each makes one kind of call fail (for a path ending in `suffix`, when it has one).
struct Faults {
    bool open_fails = false;   // opening a file by path for writing
    bool short_write = false;  // a write writes half of what it's given
    bool flush_fails = false;
    bool read_differs = false; // a stream read gives a byte changed
    bool stream_fails = false; // a stream can't be opened (the previous file unreadable)
    bool replace_fails = false;
    std::string suffix;
};

bool ends_with(const char* path, const std::string& suffix)
{
    const std::string_view text(path);
    return suffix.empty() || (text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix);
}

// The Win32 disk with the faults in its way.
class FaultDisk final : public fs::Disk {
public:
    explicit FaultDisk(fs::Disk& real) : real_(real) {}
    FaultDisk(const FaultDisk&) = delete;
    FaultDisk& operator=(const FaultDisk&) = delete;
    FaultDisk(FaultDisk&&) = delete;
    FaultDisk& operator=(FaultDisk&&) = delete;
    ~FaultDisk() = default;
    Faults faults;

    fs::DiskFile* open(const char* path, fs::OpenSpec spec) override
    {
        if (faults.open_fails && spec.access != fs::Access::kRead && ends_with(path, faults.suffix)) {
            return fs::no_file();
        }
        return real_.open(path, spec);
    }
    bool close(fs::DiskFile* file) override { return real_.close(file); }
    bool read(fs::DiskFile* file, void* buffer, uint32_t length, uint32_t* bytes, void* overlapped) override
    {
        return real_.read(file, buffer, length, bytes, overlapped);
    }
    bool write(fs::DiskFile* file, const void* data, uint32_t length, uint32_t* written) override
    {
        if (faults.short_write) {
            return real_.write(file, data, length / 2, written);
        }
        return real_.write(file, data, length, written);
    }
    uint32_t seek(fs::DiskFile* file, int32_t offset, fs::Origin origin) override { return real_.seek(file, offset, origin); }
    bool seek_to(fs::DiskFile* file, uint64_t offset) override { return real_.seek_to(file, offset); }
    uint32_t size(fs::DiskFile* file) override { return real_.size(file); }
    bool size64(fs::DiskFile* file, uint64_t* size) override { return real_.size64(file, size); }
    bool flush(fs::DiskFile* file) override { return !faults.flush_fails && real_.flush(file); }
    bool overlapped_result(fs::DiskFile* file, void* overlapped, uint32_t* bytes, bool wait) override
    {
        return real_.overlapped_result(file, overlapped, bytes, wait);
    }
    uint32_t last_error() override { return real_.last_error(); }
    fs::DiskStream* open_stream(const char* path, const char* mode, fs::StreamSharing sharing) override
    {
        if (faults.stream_fails && ends_with(path, faults.suffix)) {
            return nullptr;
        }
        return real_.open_stream(path, mode, sharing);
    }
    size_t stream_read(fs::DiskStream* stream, void* buffer, size_t size, size_t count) override
    {
        const size_t got = real_.stream_read(stream, buffer, size, count);
        if (faults.read_differs && got > 0) {
            *static_cast<char*>(buffer) ^= 1;
        }
        return got;
    }
    size_t stream_write(fs::DiskStream* stream, const void* data, size_t size, size_t count) override
    {
        if (faults.short_write) {
            return real_.stream_write(stream, data, size, count / 2);
        }
        return real_.stream_write(stream, data, size, count);
    }
    int stream_seek(fs::DiskStream* stream, long offset, int origin) override { return real_.stream_seek(stream, offset, origin); }
    long stream_tell(fs::DiskStream* stream) override { return real_.stream_tell(stream); }
    int stream_flush(fs::DiskStream* stream) override { return real_.stream_flush(stream); }
    int stream_close(fs::DiskStream* stream) override { return real_.stream_close(stream); }
    fs::PathKind kind(const char* path) override { return real_.kind(path); }
    bool stat(const char* path, fs::FileStat* stat) override { return real_.stat(path, stat); }
    bool local_time(uint64_t write_time, fs::LocalTime* local) override { return real_.local_time(write_time, local); }
    bool make_folder(const char* path) override { return real_.make_folder(path); }
    bool make_folders(const char* path) override { return real_.make_folders(path); }
    bool remove(const char* path) override { return real_.remove(path); }
    bool replace(const char* from, const char* to, bool write_through) override
    {
        return !faults.replace_fails && real_.replace(from, to, write_through);
    }
    bool list(const char* pattern, fs::FoundVisitor& visitor) override { return real_.list(pattern, visitor); }
    bool free_space(uint64_t* available) override { return real_.free_space(available); }

private:
    fs::Disk& real_;
};

std::string plain_read(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "thug2_whole_write_check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    FaultDisk disk(fs::win32::disk());
    fs::install_disk(disk);
    const std::filesystem::path file = root / "0123ABCD.txt";
    const std::string path = file.string();
    const std::filesystem::path temporary = root / "0123ABCD.txt.tmp";
    const std::filesystem::path previous = root / "0123ABCD.txt.bak";
    expect(fs::previous_of(path) == previous.string(), "the previous generation is <name>.bak");

    // Written whole; again, the previous kept; a third time, the second kept (one generation).
    std::string why;
    const std::string first = "thug2-decomp layout 9\nscene 0123ABCD\nsector 11111111 0 0 0 0 0\n";
    const std::string second = first + "sector 22222222 1 2 3 4 0\n";
    const std::string third = std::string(200000, 'x') + "\n";
    expect(fs::write_whole(path, first, {}, &why) && plain_read(file) == first, "a new file written whole");
    expect(!std::filesystem::exists(previous), "no previous file kept when there was none");
    expect(fs::write_whole(path, second, {.keep_previous = true}, &why) && plain_read(file) == second &&
               plain_read(previous) == first,
           "written again: the first kept as .bak");
    expect(fs::write_whole(path, third, {.keep_previous = true}, &why) && plain_read(file) == third &&
               plain_read(previous) == second,
           "a third time: the second kept (one generation)");
    expect(!std::filesystem::exists(temporary), "no .tmp left after a write");
    expect(fs::write_whole(path, second, {}, &why) && plain_read(previous) == second,
           "without keep_previous the .bak is left alone");

    // Every step failing in turn: the file as it was, no .tmp, a reason.
    struct Case {
        const char* what;
        Faults faults;
    };
    const Case cases[] = {
        {.what = "the temporary file can't be made", .faults = {.open_fails = true, .suffix = ".tmp"}},
        {.what = "a write is cut short (a full disk)", .faults = {.short_write = true}},
        {.what = "the flush fails", .faults = {.flush_fails = true}},
        {.what = "the read-back finds other bytes", .faults = {.read_differs = true}},
        {.what = "the previous file can't be read", .faults = {.stream_fails = true, .suffix = "0123ABCD.txt"}},
        {.what = "the rename is refused", .faults = {.replace_fails = true}},
    };
    for (const Case& one : cases) {
        disk.faults = one.faults;
        why.clear();
        const bool written = fs::write_whole(path, first, {.keep_previous = true}, &why);
        disk.faults = {};
        expect(!written, std::string(one.what) + ": refused");
        expect(plain_read(file) == second, std::string(one.what) + ": the file as it was");
        expect(!std::filesystem::exists(temporary), std::string(one.what) + ": no .tmp left");
        expect(!why.empty(), std::string(one.what) + ": a reason (" + why + ")");
    }

    // What layouts were written with before: a write cut short leaves a cut-short file in place.
    disk.faults = {.short_write = true};
    const fs::Written plain = fs::write_text(path, third);
    disk.faults = {};
    expect(!plain.written && plain_read(file).size() < third.size(),
           "write_text cut short leaves a cut-short file (what write_whole prevents)");

    std::filesystem::remove_all(root);
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed == 0 ? 0 : 1;
}
