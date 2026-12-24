// NOT ORIGINAL - thug2_boot_files_check.exe: the start-up's files read ahead (engine/file/boot_files.h). A small game
// folder is made in the system's temporary folder; the same questions are put to the Win32 disk and to the read-ahead
// in front of it - is it there, what is in it (whole, in pieces, after a seek, as a stream), what does a folder list -
// and every answer must be the same: at a first start (no list), at later ones (the list's questions asked ahead), and
// after a file was changed between two starts or written, made, moved and removed during one.
//   thug2_boot_files_check
// Exit code: 0 when every check passed, 1 when one failed.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <vector>

#include "engine/file/boot_files.h"
#include "engine/file/disk.h"
#include "engine/file/disk_worker.h"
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

constexpr fs::OpenSpec kRead{.access = fs::Access::kRead,
                             .sharing = fs::Sharing::kRead,
                             .disposition = fs::Disposition::kOpenExisting,
                             .hint = fs::Hint::kNormal};
constexpr fs::OpenSpec kMake{.access = fs::Access::kWrite,
                             .sharing = fs::Sharing::kNone,
                             .disposition = fs::Disposition::kCreateAlways,
                             .hint = fs::Hint::kNormal};

void write_plain(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// A file's bytes in pieces of 7 from `from`, its size first; or the error it couldn't be opened for.
std::string by_handle(fs::Disk& disk, const std::string& path, int32_t from)
{
    fs::DiskFile* const file = disk.open(path.c_str(), kRead);
    if (file == fs::no_file()) {
        return "error " + std::to_string(disk.last_error());
    }
    std::string text = std::to_string(disk.size(file)) + " at " + std::to_string(disk.seek(file, from, fs::Origin::kBegin)) + ":";
    std::vector<char> piece(7);
    for (uint32_t got = 0; disk.read(file, piece.data(), static_cast<uint32_t>(piece.size()), &got, nullptr) && got > 0;) {
        text.append(piece.data(), got);
    }
    disk.close(file);
    return text;
}

// A file's last 5 bytes and then the whole of it, as a stream.
std::string by_stream(fs::Disk& disk, const std::string& path)
{
    fs::DiskStream* const stream = disk.open_stream(path.c_str(), "rb", fs::StreamSharing::kAll);
    if (stream == nullptr) {
        return "none";
    }
    std::vector<char> piece(64);
    std::string text = std::to_string(disk.stream_seek(stream, -5, SEEK_END)) + " at " + std::to_string(disk.stream_tell(stream)) + ":";
    text.append(piece.data(), disk.stream_read(stream, piece.data(), 1, piece.size()));
    disk.stream_seek(stream, 0, SEEK_SET);
    text += '|';
    for (std::size_t got = 0; (got = disk.stream_read(stream, piece.data(), 1, piece.size())) > 0;) {
        text.append(piece.data(), got);
    }
    disk.stream_close(stream);
    return text;
}

class Names final : public fs::FoundVisitor {
public:
    bool found(const fs::Found& file) override
    {
        text += std::string(file.name) + (file.folder ? "/" : "") + " " + std::to_string(file.size_low) + " " +
                std::to_string(file.write_time) + "\n";
        return true;
    }
    std::string text;
};

std::string by_list(fs::Disk& disk, const std::string& pattern)
{
    Names names;
    const bool any = disk.list(pattern.c_str(), names);
    return std::to_string(static_cast<int>(any)) + "\n" + names.text;
}

// Everything asked of every path, as one text.
std::string all_answers(fs::Disk& disk, const std::string& root)
{
    std::string text;
    for (const char* const name : {"Data\\a.txt", "data\\A.TXT", "Data/sub/b.bin", "Data\\sub", "Data\\none.txt", "Data\\empty.txt",
                                   "Data\\made.txt", "Data\\moved.txt", "Data\\sub\\none\\c.txt", "settings.ini"}) {
        const std::string path = root + name;
        text += path + " kind " + std::to_string(static_cast<int>(disk.kind(path.c_str()))) + "\n";
        text += by_handle(disk, path, 0) + "\n" + by_handle(disk, path, 3) + "\n" + by_stream(disk, path) + "\n";
    }
    for (const char* const pattern : {"Data\\*", "Data\\sub\\*.bin", "Data\\none\\*"}) {
        text += by_list(disk, root + pattern);
    }
    return text;
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    // (the game's folder is in a folder called data itself: that alone makes nothing in it data)
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "thug2_boot_files_check" / "data" / "game";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Data" / "sub");
    write_plain(root / "Data" / "a.txt", "the first file, some thirty letters");
    write_plain(root / "Data" / "sub" / "b.bin", std::string(100000, 'b') + "end");
    write_plain(root / "Data" / "empty.txt", "");
    write_plain(root / "settings.ini", "a=1");
    const std::string folder = root.string() + "\\";
    const std::string list_file = folder + "start-files.txt";

    fs::Disk& plain = fs::win32::disk();
    const auto start = [&]() -> fs::Disk& { return fs::boot_files::begin(plain, folder, list_file); };
    const auto over = [] {
        fs::boot_files::end(true);
        static_cast<void>(fs::wait_for_background_work(10000));
    };
    const auto same = [&](fs::Disk& ahead, const std::string& what) {
        expect(all_answers(ahead, folder) == all_answers(plain, folder), what);
    };

    same(start(), "a first start, with no list: the disk's answers");
    over();
    expect(std::filesystem::exists(list_file), "its questions kept");
    const auto list_text = [&] {
        std::ifstream file(list_file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    const std::string list = list_text();
    expect(list.find("a.txt") != std::string::npos && list.find("settings.ini") == std::string::npos,
           "the data's questions in the list, the settings' not");

    for (int i = 0; i < 20; ++i) {
        same(start(), "a start with the list: the disk's answers");
        over();
    }
    expect(list_text() == list, "the list as it was");

    write_plain(root / "Data" / "a.txt", "changed between two starts");
    same(start(), "a file changed since the last start: its new text");
    over();

    for (int i = 0; i < 20; ++i) {
        fs::Disk& ahead = start();
        if (i % 2 == 1) {
            same(ahead, "before the changes"); // (the answers there already; else the threads still at them)
        }
        uint32_t written = 0;
        fs::DiskFile* const made = ahead.open((folder + "Data\\made.txt").c_str(), kMake);
        const std::string text = "made in start " + std::to_string(i);
        expect(made != fs::no_file() && ahead.write(made, text.data(), static_cast<uint32_t>(text.size()), &written) && ahead.close(made),
               "a file made during a start");
        same(ahead, "its text given, and its folder's listing with it");
        expect(ahead.replace((folder + "Data\\made.txt").c_str(), (folder + "Data\\moved.txt").c_str(), false), "it is moved");
        same(ahead, "found where it was moved to, and only there");
        expect(ahead.remove((folder + "Data\\moved.txt").c_str()), "it is removed");
        same(ahead, "gone");
        over();
    }
    same(start(), "after them all");
    fs::boot_files::end(false);
    same(fs::boot_files::begin(plain, folder, list_file), "begun again");
    over();

    // (round EDMAKE4) A file another program writes while a start reads ahead (the level editor's New Level / Import:
    // make_menu_level rewriting the overlay's level list): the read-ahead knows only the game's own writes - once it
    // is over, the disk's bytes, through the same disk.
    {
        fs::Disk& ahead = start();
        same(ahead, "a start reading ahead"); // (its answers there: a.txt's bytes kept)
        write_plain(root / "Data" / "a.txt", "written by another program during the run");
        fs::boot_files::end(false);
        static_cast<void>(fs::wait_for_background_work(10000));
        expect(by_handle(ahead, folder + "Data\\a.txt", 0) == by_handle(plain, folder + "Data\\a.txt", 0) &&
                   by_handle(plain, folder + "Data\\a.txt", 0).find("another program") != std::string::npos,
               "after the end: a file another program wrote is read as it is on the disk");
        same(ahead, "after the end: every answer the disk's");
    }

    std::filesystem::remove_all(root.parent_path().parent_path());
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed == 0 ? 0 : 1;
}
