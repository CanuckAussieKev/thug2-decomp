// NOT ORIGINAL - the installed disk (disk.h) and the owners and whole-file helpers over it (disk_files.h).

#include "engine/file/disk.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "base/core/no_destroy.h"
#include "engine/file/disk_files.h"

namespace fs {

namespace {

constexpr size_t kReadPieceBytes = 4096; // a whole file is read in pieces of this many bytes

// NOT ORIGINAL grouping - the answers is_file_remembered gave (were globals). Made on first use, never destroyed.
struct Remembered {
    std::mutex mutex_;
    std::unordered_map<std::string, bool> files_;
};

Remembered& remembered()
{
    static core::NoDestroy<Remembered> state;
    return state.get();
}

// The disk app/ installed (a constant-initialised pointer: no guard, nothing to destroy).
Disk*& installed()
{
    static Disk* disk = nullptr;
    return disk;
}

} // namespace

Disk& disk() { return *installed(); }

bool is_file_remembered(const std::string& path)
{
    {
        const std::scoped_lock lock(remembered().mutex_);
        if (const auto found = remembered().files_.find(path); found != remembered().files_.end()) {
            return found->second;
        }
    }
    const bool is_one = disk().kind(path.c_str()) == PathKind::kFile; // (the disk, with no lock held)
    const std::scoped_lock lock(remembered().mutex_);
    remembered().files_.emplace(path, is_one);
    return is_one;
}

void install_disk(Disk& disk) { installed() = &disk; }

void OwnedFile::reset(DiskFile* file) noexcept
{
    if (valid()) {
        disk().close(file_);
    }
    file_ = file;
}

int OwnedStream::reset(DiskStream* stream) noexcept
{
    int result = 0;
    if (stream_) {
        result = disk().stream_close(stream_);
    }
    stream_ = stream;
    return result;
}

OwnedStream open_stream(const char* path, const char* mode, StreamSharing sharing)
{
    return OwnedStream(disk().open_stream(path, mode, sharing));
}

bool read_text(const std::string& path, std::string* text)
{
    const OwnedStream stream = open_stream(path.c_str(), "rb");
    if (!stream) {
        return false;
    }
    text->clear();
    std::array<char, kReadPieceBytes> piece{};
    for (size_t bytes = 0; (bytes = disk().stream_read(stream.get(), piece.data(), 1, piece.size())) > 0;) {
        text->append(piece.data(), bytes);
    }
    return true;
}

Written write_text(const std::string& path, std::string_view text)
{
    OwnedStream stream = open_stream(path.c_str(), "wb");
    if (!stream) {
        return {};
    }
    Written result;
    result.written = disk().stream_write(stream.get(), text.data(), 1, text.size()) == text.size();
    result.closed = stream.reset() == 0;
    return result;
}

namespace {

// The last part of a path (for the messages).
std::string file_part(const std::string& path)
{
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

void say(std::string* why, const std::string& text)
{
    if (why != nullptr) {
        *why = text;
    }
}

// `text` into `temporary` (made or emptied), flushed and closed, then read back: whether it holds exactly `text`.
bool write_and_check(const std::string& temporary, std::string_view text)
{
    {
        OwnedFile file(disk().open(temporary.c_str(), {.access = Access::kWrite,
                                                       .sharing = Sharing::kNone,
                                                       .disposition = Disposition::kCreateAlways,
                                                       .hint = Hint::kNormal}));
        if (!file) {
            return false;
        }
        size_t done = 0;
        while (done < text.size()) {
            constexpr size_t kMostPiece = size_t{1} << 30U; // (one write's count is 32-bit)
            const auto piece = static_cast<uint32_t>(std::min(text.size() - done, kMostPiece));
            uint32_t written = 0;
            if (!disk().write(file.get(), std::next(text.data(), static_cast<std::ptrdiff_t>(done)), piece, &written) ||
                written != piece) {
                return false;
            }
            done += piece;
        }
        if (!disk().flush(file.get())) {
            return false;
        }
    }
    std::string back;
    return read_text(temporary, &back) && back == text;
}

} // namespace

std::string previous_of(const std::string& path) { return path + ".bak"; }

bool write_whole(const std::string& path, std::string_view text, WholeWrite how, std::string* why)
{
    const std::string temporary = path + ".tmp";
    if (!write_and_check(temporary, text)) {
        disk().remove(temporary.c_str());
        say(why, "Couldn't write " + file_part(path));
        return false;
    }
    if (how.keep_previous && disk().kind(path.c_str()) == PathKind::kFile) {
        std::string previous;
        if (!read_text(path, &previous) || !write_whole(previous_of(path), previous, {}, nullptr)) {
            disk().remove(temporary.c_str());
            say(why, "Couldn't keep the last " + file_part(path));
            return false;
        }
    }
    if (!disk().replace(temporary.c_str(), path.c_str(), true)) {
        disk().remove(temporary.c_str());
        say(why, "Couldn't replace " + file_part(path));
        return false;
    }
    return true;
}

} // namespace fs
