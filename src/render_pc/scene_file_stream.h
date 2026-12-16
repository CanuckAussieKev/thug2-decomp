#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "engine/file/file_load.h"

// NOT ORIGINAL - a scene file read through the file system with scene_format's reads (scene_format::MemoryStream's
// interface): its size taken when opened, every read and skip counted against it. A failed read zero-fills its
// output; after one, nothing more is read.
namespace scene_format {

class FileStream {
public:
    explicit FileStream(file::Hdl file) : file_(file), size_(file::get_file_size(file)) {}

    bool take(void* out, size_t bytes)
    {
        if (!fits(bytes)) {
            ok_ = false;
            std::memset(out, 0, bytes);
            return false;
        }
        const std::span<uint8_t> into(static_cast<uint8_t*>(out), bytes);
        size_t done = 0;
        while (done < bytes) {
            if (at_ == block_.size() && !next_block()) {
                ok_ = false;
                std::memset(into.subspan(done).data(), 0, bytes - done);
                return false;
            }
            const size_t here = std::min(bytes - done, block_.size() - at_);
            std::memcpy(into.subspan(done, here).data(), std::span(block_).subspan(at_, here).data(), here);
            done += here;
            at_ += here;
        }
        position_ += bytes;
        return true;
    }
    bool skip(size_t bytes)
    {
        if (!fits(bytes)) {
            ok_ = false;
            return false;
        }
        const size_t here = std::min(bytes, block_.size() - at_);
        at_ += here;
        if (here < bytes) {
            file::seek_to(file_, static_cast<int>(bytes - here), 1);
        }
        position_ += bytes;
        return true;
    }
    [[nodiscard]] bool fits(uint64_t bytes) const { return ok_ && bytes <= size_ - position_; }
    [[nodiscard]] bool ok() const { return ok_; }
    void fail() { ok_ = false; }
    [[nodiscard]] size_t position() const { return position_; }

private:
    // (a scene is hundreds of thousands of small reads: a block of the file at a time, not a system call each)
    static constexpr size_t kBlockBytes = size_t{256} * 1024;
    bool next_block()
    {
        block_.resize(kBlockBytes);
        const int read = file::get_take_in(block_.data(), 1, static_cast<int>(block_.size()), file_);
        block_.resize(read > 0 ? static_cast<size_t>(read) : 0);
        at_ = 0;
        return !block_.empty();
    }

    file::Hdl file_;
    std::vector<uint8_t> block_; // the file's bytes read last...
    size_t at_ = 0;              // ... and the next of them to take
    size_t size_;
    size_t position_ = 0;
    bool ok_ = true;
};

} // namespace scene_format
