// NOT ORIGINAL (round FASTBOOT2) - the start-up's files read ahead: see boot_files.h.

#include "engine/file/boot_files.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/file/disk.h"
#include "engine/file/disk_worker.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"

namespace fs::boot_files {
namespace {

constexpr uint64_t kLargestFile = 16U << 20U; // a larger one (the streams' pack) is read where it is asked for
constexpr unsigned kMostThreads = 8;
constexpr std::size_t kOpenAtOnce = 64;
constexpr std::string_view kListHead = "thug2-decomp start-up files 1";

// What was asked of a path.
constexpr uint8_t kKind = 1;  // what it is
constexpr uint8_t kBytes = 2; // opened for reading
constexpr uint8_t kList = 4;  // a folder listed (the path a pattern)

enum class Step : uint8_t {
    kWaiting, // not asked yet
    kAsking,  // a thread is at it
    kReady,
    kLeft, // not from here: the disk's own answer, each time
};

struct Listed {
    std::string name;
    bool folder = false;
    uint32_t size_low = 0;
    uint64_t write_time = 0;
};

// A folder's listing kept.
class KeepListing final : public FoundVisitor {
public:
    explicit KeepListing(std::vector<Listed>& files) : files_(files) {}
    bool found(const Found& file) override
    {
        files_.get().push_back(
            {.name = file.name, .folder = file.folder, .size_low = file.size_low, .write_time = file.write_time});
        return true;
    }

private:
    std::reference_wrapper<std::vector<Listed>> files_;
};

using Bytes = std::shared_ptr<const std::vector<char>>;

// A path's questions and, once ready, their answers.
struct Entry {
    std::string path; // whole, in small letters
    uint8_t asked = 0;
    std::atomic<Step> step{Step::kWaiting};
    PathKind kind = PathKind::kNone;
    bool kind_known = false;
    Bytes bytes;            // null: it couldn't be opened (`error`), or it isn't kept here (`not_kept`: too large)
    bool not_kept = false;
    uint32_t error = 0;
    float began = 0.0F; // ms since the read-ahead began: when a thread came to it,
    float took = 0.0F;  // and how long the disk took
    bool listed = false; // whether the listing found anything
    std::vector<Listed> files;
};

struct PathHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view path) const noexcept { return std::hash<std::string_view>{}(path); }
};

// A start-up's read-ahead: made by begin, the index never changed after.
struct Session {
    std::vector<std::unique_ptr<Entry>> entries; // in the order asked
    std::unordered_map<std::string_view, Entry*, PathHash> index;
    std::atomic<std::size_t> next{0};
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
};

// A start's questions: the paths and what was asked of each, in the order first asked.
using Questions = std::vector<std::pair<std::string, uint8_t>>;

// A path as the entries have it: whole, `\` between its folders, in small letters (as Windows compares them).
class Key {
public:
    Key(std::string_view folder, const char* path)
    {
        const std::string_view given(path);
        const bool whole = given.size() > 1 && (given.at(1) == ':' || given.starts_with("\\\\"));
        if (!whole) {
            add(folder);
        }
        add(given);
    }
    [[nodiscard]] std::string_view get() const { return {text_.data(), size_}; }
    [[nodiscard]] bool fits() const { return fits_; }

private:
    void add(std::string_view part)
    {
        if (size_ + part.size() > text_.size()) {
            fits_ = false;
            return;
        }
        for (const char c : part) {
            char low = c;
            if (c >= 'A' && c <= 'Z') {
                low = static_cast<char>(c - 'A' + 'a');
            } else if (c == '/') {
                low = '\\';
            }
            core::at(text_, size_++) = low;
        }
    }
    static constexpr std::size_t kLongest = 512;
    std::array<char, kLongest> text_{};
    std::size_t size_ = 0;
    bool fits_ = true;
};

// The game's data (and a THUGPRO install's): what nothing but fs::disk() writes while the game starts. `folder` is the
// game's, as a key: what it is in itself says nothing (a game in d:\data\games).
bool is_data(std::string_view folder, std::string_view key)
{
    if (!folder.empty() && key.starts_with(folder)) {
        key.remove_prefix(folder.size() - 1); // (from its last `\` on)
    }
    static constexpr std::array<std::string_view, 3> kFolders{"\\data\\", "\\thug2-decomp-data\\", "\\thug2-decomp-ts\\"};
    return std::ranges::any_of(kFolders,
                               [key](std::string_view data) { return key.find(data) != std::string_view::npos; });
}

// A file open from memory.
struct OpenFile {
    std::atomic<bool> used{false};
    Bytes bytes;
    uint64_t at = 0;
};

// The position `offset` from where it is counted; false if that is before the start.
bool move_to(OpenFile& file, int64_t offset, Origin origin)
{
    int64_t from = 0;
    if (origin == Origin::kCurrent) {
        from = static_cast<int64_t>(file.at);
    } else if (origin == Origin::kEnd) {
        from = static_cast<int64_t>(file.bytes->size());
    }
    if (from + offset < 0) {
        return false;
    }
    file.at = static_cast<uint64_t>(from + offset);
    return true;
}

std::size_t take(OpenFile& file, void* buffer, std::size_t length)
{
    const std::size_t size = file.bytes->size();
    const std::size_t at = file.at < size ? static_cast<std::size_t>(file.at) : size;
    const std::size_t count = std::min(length, size - at);
    if (count > 0) {
        std::memcpy(buffer, std::span(*file.bytes).subspan(at).data(), count);
    }
    file.at += count;
    return count;
}

// The files open from memory: the handle given out is the slot's own address.
class OpenFiles {
public:
    OpenFile* open(const Bytes& bytes)
    {
        for (OpenFile& file : slots_) {
            if (!file.used.load(std::memory_order_relaxed) && !file.used.exchange(true, std::memory_order_acquire)) {
                file.bytes = bytes;
                file.at = 0;
                return &file;
            }
        }
        return nullptr;
    }
    static void close(OpenFile& file)
    {
        file.bytes.reset();
        file.used.store(false, std::memory_order_release);
    }
    // The slot `handle` is (null: it is the system's own handle).
    OpenFile* find(const void* handle)
    {
        const std::less<const void*> before;
        if (before(handle, slots_.data()) || !before(handle, std::span(slots_).last(0).data())) {
            return nullptr;
        }
        for (OpenFile& file : slots_) {
            if (static_cast<const void*>(&file) == handle) {
                return &file;
            }
        }
        return nullptr;
    }
    template <typename Handle>
    static Handle* handle(OpenFile* file) noexcept
    {
        void* const address = file;
        return static_cast<Handle*>(address);
    }

private:
    std::array<OpenFile, kOpenAtOnce> slots_;
};

// --- the list file: a head line, then a question a line - its number and its path ---

std::string read_list_text(Disk& under, const std::string& list_file)
{
    std::string text;
    DiskStream* const stream = under.open_stream(list_file.c_str(), "rb", StreamSharing::kAll);
    if (stream == nullptr) {
        return text;
    }
    constexpr std::size_t kPiece = 1U << 16U;
    std::vector<char> piece(kPiece);
    for (std::size_t got = 0; (got = under.stream_read(stream, piece.data(), 1, piece.size())) > 0;) {
        text.append(piece.data(), got);
    }
    under.stream_close(stream);
    return text;
}

void read_list(Disk& under, const std::string& folder, const std::string& list_file, Session& session)
{
    const std::string text = read_list_text(under, list_file);
    std::string_view rest(text);
    bool first = true;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (std::exchange(first, false)) {
            if (line != kListHead) {
                return; // (another version's)
            }
            continue;
        }
        constexpr std::size_t kPathAt = 2; // "3 c:\..."
        if (line.size() <= kPathAt) {
            continue;
        }
        auto entry = std::make_unique<Entry>();
        entry->asked = static_cast<uint8_t>(line.front() - '0');
        entry->path = line.substr(kPathAt);
        if (is_data(folder, entry->path)) {
            session.entries.push_back(std::move(entry));
        }
    }
    session.index.reserve(session.entries.size());
    for (const std::unique_ptr<Entry>& entry : session.entries) {
        session.index.emplace(entry->path, entry.get());
    }
}

bool same(const Session& session, const Questions& questions)
{
    return session.entries.size() == questions.size() && std::ranges::all_of(questions, [&session](const auto& question) {
        const auto found = session.index.find(std::string_view(question.first));
        return found != session.index.end() && found->second->asked == question.second;
    });
}

void write_list(Disk& under, const std::string& list_file, const Questions& questions)
{
    std::string text(kListHead);
    text += '\n';
    for (const auto& [path, asked] : questions) {
        text += static_cast<char>('0' + asked);
        text += ' ';
        text += path;
        text += '\n';
    }
    // (written beside it and moved over it: a game ended meanwhile leaves the old list)
    const std::string fresh = list_file + ".new";
    DiskStream* const stream = under.open_stream(fresh.c_str(), "wb", StreamSharing::kAll);
    if (stream == nullptr) {
        return;
    }
    const bool written = under.stream_write(stream, text.data(), 1, text.size()) == text.size();
    if (under.stream_close(stream) == 0 && written) {
        under.replace(fresh.c_str(), list_file.c_str(), false);
    }
}

// --- the questions asked ahead ---

void read_whole(Disk& under, Entry& entry)
{
    DiskFile* const file = under.open(entry.path.c_str(), {.access = Access::kRead,
                                                           .sharing = Sharing::kReadWriteDelete,
                                                           .disposition = Disposition::kOpenExisting,
                                                           .hint = Hint::kSequential});
    if (file == no_file()) {
        entry.error = under.last_error();
        return;
    }
    entry.kind = PathKind::kFile; // (a folder can't be opened so)
    entry.kind_known = true;
    uint64_t size = 0;
    entry.not_kept = !under.size64(file, &size) || size > kLargestFile;
    if (!entry.not_kept) {
        auto bytes = std::make_shared<std::vector<char>>(static_cast<std::size_t>(size));
        uint32_t got = 0;
        if (size == 0 || (under.read(file, bytes->data(), static_cast<uint32_t>(size), &got, nullptr) && got == size)) {
            entry.bytes = std::move(bytes);
        } else {
            entry.not_kept = true; // (not read here: the disk's answer)
        }
    }
    under.close(file);
}

void ask(Disk& under, Entry& entry)
{
    if ((entry.asked & kList) != 0U) {
        KeepListing keep(entry.files);
        entry.listed = under.list(entry.path.c_str(), keep);
        return;
    }
    if ((entry.asked & kBytes) != 0U) {
        read_whole(under, entry);
    }
    if (!entry.kind_known && (entry.asked & kKind) != 0U) {
        entry.kind = under.kind(entry.path.c_str());
        entry.kind_known = true;
    }
}

void ask_ahead(Disk& under, Session& session)
{
    for (std::size_t at = 0; (at = session.next.fetch_add(1)) < session.entries.size();) {
        Entry& entry = *session.entries.at(at);
        Step waiting = Step::kWaiting;
        if (!entry.step.compare_exchange_strong(waiting, Step::kAsking)) {
            continue; // (the main thread got to it first)
        }
        const auto now = [&session] {
            return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - session.began).count();
        };
        entry.began = now();
        ask(under, entry);
        entry.took = now() - entry.began;
        entry.step.store(Step::kReady, std::memory_order_release);
        entry.step.notify_all();
    }
}

// What the log says of the disk: when the last answer was there, and the questions it took longest over - a slow start's
// cause by name.
void log_slowest(const Session& session)
{
    constexpr std::size_t kNamed = 3;
    constexpr float kSlow = 100.0F;
    std::vector<const Entry*> slow;
    float last = 0.0F;
    for (const std::unique_ptr<Entry>& entry : session.entries) {
        if (entry->step.load() == Step::kReady) {
            last = std::max(last, entry->began + entry->took);
            if (entry->took > kSlow) {
                slow.push_back(entry.get());
            }
        }
    }
    get_log("start-up files: the read-ahead's last answer after %.0f ms; %zu took the disk over %.0f ms", last, slow.size(), kSlow);
    std::ranges::sort(slow, [](const Entry* a, const Entry* b) { return a->took > b->took; });
    for (const Entry* const entry : std::span(slow).first(std::min(slow.size(), kNamed))) {
        get_log("start-up files: %.0f ms from %.0f ms on: %s", entry->took, entry->began, entry->path.c_str());
    }
}

// The entry taken for the disk's own answer from here on; a thread at it is waited for (its file must be closed before
// the caller's write opens it).
void leave(Entry& entry)
{
    for (Step step = entry.step.load(); step != Step::kLeft;) {
        if (step == Step::kAsking) {
            entry.step.wait(Step::kAsking);
            step = entry.step.load();
        } else if (entry.step.compare_exchange_weak(step, Step::kLeft)) {
            return;
        }
    }
}

class ReadAheadDisk final : public Disk {
public:
    void start(Disk& under, std::string folder, std::string list_file)
    {
        under_ = &under;
        folder_ = std::move(folder);
        if (!folder_.empty() && folder_.back() != '\\') {
            folder_ += '\\';
        }
        folder_ = Key("", folder_.c_str()).get(); // (in small letters)
        given_.store(0);
        missed_.store(0);
        list_file_ = std::move(list_file);
        const auto session = std::make_shared<Session>();
        read_list(under, folder_, list_file_, *session);
        session_.store(session);
        on_.store(true);
        if (session->entries.empty()) {
            return;
        }
        const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2, 2U, kMostThreads);
        for (unsigned i = 0; i < threads; ++i) {
            std::thread([&under, session] { ask_ahead(under, *session); }).detach();
        }
    }

    void finish(bool keep_list)
    {
        if (!on_.exchange(false)) {
            return;
        }
        const std::shared_ptr<Session> session = session_.exchange(nullptr);
        session->next.store(session->entries.size()); // (what wasn't asked yet isn't)
        Questions questions;
        {
            const std::scoped_lock lock(asked_mutex_);
            questions = std::exchange(asked_, {});
            places_.clear();
        }
        get_log("start-up files: %u questions answered by the read-ahead, %u by the disk; %zu in the list", given_.load(),
                missed_.load(), session->entries.size());
        log_slowest(*session);
        // (the rest on the disk worker, the entries' memory given back too: it is some 80 MB in thousands of pieces)
        run_in_background([this, keep_list, session, questions = std::move(questions)] {
            if (keep_list && !same(*session, questions)) {
                write_list(*under_, list_file_, questions);
            }
        });
    }

    // --- a file by its handle ---
    DiskFile* open(const char* path, OpenSpec spec) override
    {
        failed_with() = 0;
        if (on_.load(std::memory_order_relaxed)) {
            if (spec.access != Access::kRead || spec.disposition != Disposition::kOpenExisting) {
                forget(path);
            } else if (const Answer answer = look_up(path, kBytes); answer.entry != nullptr && !answer.entry->not_kept) {
                if (answer.entry->bytes == nullptr) {
                    failed_with() = answer.entry->error;
                    return no_file();
                }
                if (OpenFile* const file = files_.open(answer.entry->bytes)) {
                    return OpenFiles::handle<DiskFile>(file);
                }
            }
        }
        return under_->open(path, spec);
    }
    bool close(DiskFile* file) override
    {
        if (OpenFile* const ours = files_.find(file)) {
            OpenFiles::close(*ours);
            return true;
        }
        return under_->close(file);
    }
    bool read(DiskFile* file, void* buffer, uint32_t length, uint32_t* bytes, void* overlapped) override
    {
        failed_with() = 0;
        OpenFile* const ours = files_.find(file);
        if (ours == nullptr) {
            return under_->read(file, buffer, length, bytes, overlapped);
        }
        if (overlapped != nullptr) {
            ours->at = 0; // (an overlapped read is a whole file's, from its start: engine/file/async.cpp)
        }
        const std::size_t count = take(*ours, buffer, length);
        if (bytes != nullptr) {
            *bytes = static_cast<uint32_t>(count);
        }
        return true;
    }
    bool write(DiskFile* file, const void* data, uint32_t length, uint32_t* written) override
    {
        return files_.find(file) == nullptr && under_->write(file, data, length, written);
    }
    uint32_t seek(DiskFile* file, int32_t offset, Origin origin) override
    {
        OpenFile* const ours = files_.find(file);
        if (ours == nullptr) {
            return under_->seek(file, offset, origin);
        }
        // (all ones: Win32's INVALID_SET_FILE_POINTER, the position where it was)
        return move_to(*ours, offset, origin) ? static_cast<uint32_t>(ours->at) : ~0U;
    }
    bool seek_to(DiskFile* file, uint64_t offset) override
    {
        if (OpenFile* const ours = files_.find(file)) {
            ours->at = offset;
            return true;
        }
        return under_->seek_to(file, offset);
    }
    uint32_t size(DiskFile* file) override
    {
        const OpenFile* const ours = files_.find(file);
        return ours != nullptr ? static_cast<uint32_t>(ours->bytes->size()) : under_->size(file);
    }
    bool size64(DiskFile* file, uint64_t* size) override
    {
        if (const OpenFile* const ours = files_.find(file)) {
            *size = ours->bytes->size();
            return true;
        }
        return under_->size64(file, size);
    }
    bool flush(DiskFile* file) override { return files_.find(file) != nullptr || under_->flush(file); }
    bool overlapped_result(DiskFile* file, void* overlapped, uint32_t* bytes, bool wait) override
    {
        return files_.find(file) == nullptr && under_->overlapped_result(file, overlapped, bytes, wait);
    }
    uint32_t last_error() override { return failed_with() != 0 ? failed_with() : under_->last_error(); }

    // --- a buffered stream ---
    DiskStream* open_stream(const char* path, const char* mode, StreamSharing sharing) override
    {
        failed_with() = 0;
        if (on_.load(std::memory_order_relaxed)) {
            const std::string_view how(mode);
            if (how.find_first_of("wa+") != std::string_view::npos) {
                forget(path);
            } else if (how == "rb") { // (text reading translates line ends: the C runtime's own)
                if (const Answer answer = look_up(path, kBytes); answer.entry != nullptr && !answer.entry->not_kept) {
                    if (answer.entry->bytes == nullptr) {
                        failed_with() = answer.entry->error;
                        return nullptr;
                    }
                    if (OpenFile* const file = files_.open(answer.entry->bytes)) {
                        return OpenFiles::handle<DiskStream>(file);
                    }
                }
            }
        }
        return under_->open_stream(path, mode, sharing);
    }
    size_t stream_read(DiskStream* stream, void* buffer, size_t size, size_t count) override
    {
        if (OpenFile* const ours = files_.find(stream)) {
            return size == 0 ? 0 : take(*ours, buffer, size * count) / size;
        }
        return under_->stream_read(stream, buffer, size, count);
    }
    size_t stream_write(DiskStream* stream, const void* data, size_t size, size_t count) override
    {
        return files_.find(stream) != nullptr ? 0 : under_->stream_write(stream, data, size, count);
    }
    int stream_seek(DiskStream* stream, long offset, int origin) override
    {
        OpenFile* const ours = files_.find(stream);
        if (ours == nullptr) {
            return under_->stream_seek(stream, offset, origin);
        }
        Origin from = Origin::kBegin;
        if (origin == SEEK_CUR) {
            from = Origin::kCurrent;
        } else if (origin == SEEK_END) {
            from = Origin::kEnd;
        }
        return move_to(*ours, offset, from) ? 0 : -1;
    }
    long stream_tell(DiskStream* stream) override
    {
        const OpenFile* const ours = files_.find(stream);
        return ours != nullptr ? static_cast<long>(ours->at) : under_->stream_tell(stream);
    }
    int stream_flush(DiskStream* stream) override
    {
        return files_.find(stream) != nullptr ? 0 : under_->stream_flush(stream);
    }
    int stream_close(DiskStream* stream) override
    {
        if (OpenFile* const ours = files_.find(stream)) {
            OpenFiles::close(*ours);
            return 0;
        }
        return under_->stream_close(stream);
    }

    // --- paths and folders ---
    PathKind kind(const char* path) override
    {
        if (on_.load(std::memory_order_relaxed)) {
            if (const Answer answer = look_up(path, kKind); answer.entry != nullptr && answer.entry->kind_known) {
                return answer.entry->kind;
            }
        }
        return under_->kind(path);
    }
    bool stat(const char* path, FileStat* stat) override { return under_->stat(path, stat); }
    bool local_time(uint64_t write_time, LocalTime* local) override { return under_->local_time(write_time, local); }
    bool make_folder(const char* path) override
    {
        forget(path);
        return under_->make_folder(path);
    }
    bool make_folders(const char* path) override
    {
        forget(path);
        return under_->make_folders(path);
    }
    bool remove(const char* path) override
    {
        forget(path);
        return under_->remove(path);
    }
    bool replace(const char* from, const char* to, bool write_through) override
    {
        forget(from);
        forget(to);
        return under_->replace(from, to, write_through);
    }
    bool list(const char* pattern, FoundVisitor& visitor) override
    {
        if (on_.load(std::memory_order_relaxed)) {
            if (const Answer answer = look_up(pattern, kList); answer.entry != nullptr) {
                for (const Listed& file : answer.entry->files) {
                    if (!visitor.found({.name = file.name.c_str(),
                                        .folder = file.folder,
                                        .size_low = file.size_low,
                                        .write_time = file.write_time})) {
                        break;
                    }
                }
                return answer.entry->listed;
            }
        }
        return under_->list(pattern, visitor);
    }
    bool free_space(uint64_t* available) override { return under_->free_space(available); }

private:
    // An entry that is ready, and what keeps it.
    struct Answer {
        std::shared_ptr<Session> session;
        const Entry* entry = nullptr;
    };

    // The path's entry once its answer is there (one another thread is at is waited for); none if it has to be asked of
    // the disk. The question is noted for the next start either way.
    Answer look_up(const char* path, uint8_t question)
    {
        const Key key(folder_, path);
        if (!key.fits() || !is_data(folder_, key.get())) {
            return {};
        }
        note(key.get(), question);
        const std::shared_ptr<Session> session = session_.load();
        if (session != nullptr) {
            const auto found = session->index.find(key.get());
            if (found != session->index.end() && (found->second->asked & question) != 0U) {
                Entry& entry = *found->second;
                Step step = Step::kWaiting;
                if (entry.step.compare_exchange_strong(step, Step::kLeft)) {
                    step = Step::kLeft; // (not begun: asked of the disk here, and not again by the threads)
                }
                if (step == Step::kAsking) {
                    const startup_timeline::FileTimer timed(startup_timeline::FileWork::kRead);
                    entry.step.wait(Step::kAsking, std::memory_order_acquire);
                    step = entry.step.load(std::memory_order_acquire);
                }
                if (step == Step::kReady) {
                    given_.fetch_add(1, std::memory_order_relaxed);
                    return {.session = session, .entry = &entry};
                }
            }
        }
        missed_.fetch_add(1, std::memory_order_relaxed);
        return {};
    }

    void note(std::string_view key, uint8_t question)
    {
        const std::scoped_lock lock(asked_mutex_);
        if (const auto at = places_.find(key); at != places_.end()) {
            asked_.at(at->second).second |= question;
            return;
        }
        places_.emplace(std::string(key), asked_.size());
        asked_.emplace_back(std::string(key), question);
    }

    // `path` is about to change: what was read of it, of the folders it is in and of their listings isn't given any more.
    void forget(const char* path)
    {
        const std::shared_ptr<Session> session = session_.load();
        if (session == nullptr) {
            return;
        }
        const Key key(folder_, path);
        const std::string_view whole = key.get();
        for (std::string_view at = whole; !at.empty();) {
            if (const auto found = session->index.find(at); found != session->index.end()) {
                leave(*found->second);
            }
            const std::size_t up = at.rfind('\\');
            at = up == std::string_view::npos ? std::string_view{} : at.substr(0, up);
        }
        for (const std::unique_ptr<Entry>& entry : session->entries) {
            const std::string_view listed(entry->path);
            if ((entry->asked & kList) != 0U && whole.starts_with(listed.substr(0, listed.rfind('\\') + 1))) {
                leave(*entry);
            }
        }
    }

    // The error of this thread's last call, when it was answered from memory (0: the disk's own).
    static uint32_t& failed_with()
    {
        thread_local uint32_t error = 0;
        return error;
    }

    Disk* under_ = nullptr;
    std::string folder_;
    std::string list_file_;
    std::atomic<bool> on_{false};
    std::atomic<std::shared_ptr<Session>> session_;
    OpenFiles files_;
    std::mutex asked_mutex_;
    Questions asked_; // this start's
    std::unordered_map<std::string, std::size_t, PathHash, std::equal_to<>> places_; // where each path is in it
    std::atomic<unsigned> given_{0};
    std::atomic<unsigned> missed_{0};
};

ReadAheadDisk& read_ahead()
{
    static core::NoDestroy<ReadAheadDisk> disk;
    return disk.get();
}

} // namespace

Disk& begin(Disk& under, std::string folder, std::string list_file)
{
    read_ahead().start(under, std::move(folder), std::move(list_file));
    return read_ahead();
}

void end(bool keep_list) { read_ahead().finish(keep_list); }

} // namespace fs::boot_files
