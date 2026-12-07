// NOT ORIGINAL - a received compressed message's stream expanded. See net_expand.h.

#include "engine/net/net_expand.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "engine/net/net_compress.h"
#include "engine/net/net_lzham.h"
#include "formats/lzss.h"
#include "base/core/checked_index.h"

namespace net {

namespace {

constexpr int kRunCode = 0x80;   // a code from it on: a run of (code & 0x7F) + 2 bytes
constexpr int kRunLengthMask = 0x7F;
constexpr int kShortestRun = 2;
constexpr uint8_t kMethodRle = 1;
constexpr uint8_t kMethodLzss = 2;
// The LZSS stream's flag byte: refilled every eight items; a match's length nibble.
constexpr unsigned kFlagsRefillMarker = 0x100;
constexpr unsigned kFlagsRefill = 0xFF00;
constexpr int kMatchLengthMask = 0x0F;
constexpr size_t kShortestMatch = 3;

// Whether a run-length stream ends exactly at its end (no code cut short).
bool rle_stream_fits(std::span<const uint8_t> stream)
{
    size_t at = 0;
    while (at < stream.size()) {
        const uint8_t code = core::at(stream, at++);
        const size_t bytes = code < kRunCode ? size_t{code} + 1 : 1; // a literal's bytes, or a run's one byte
        if (bytes > stream.size() - at) {
            return false;
        }
        at += bytes;
    }
    return true;
}

// Whether an LZSS stream ends at a whole item and expands to exactly `expected` bytes.
bool lzss_stream_fits(std::span<const uint8_t> stream, size_t expected)
{
    size_t at = 0;
    size_t expanded = 0;
    unsigned int flags = 0;
    for (;;) {
        flags >>= 1;
        if ((flags & kFlagsRefillMarker) == 0) {
            if (at == stream.size()) {
                return expanded == expected;
            }
            flags = core::at(stream, at++) | kFlagsRefill;
        }
        if (at == stream.size()) {
            return expanded == expected;
        }
        if ((flags & 1) != 0U) {
            ++at;
            ++expanded;
        } else {
            if (stream.size() - at < 2) {
                return false; // the original reads on past the end here
            }
            expanded += static_cast<size_t>(core::at(stream, at + 1) & kMatchLengthMask) + kShortestMatch;
            at += 2;
        }
        if (expanded > expected) {
            return false;
        }
    }
}

} // namespace

// 0x00454C20 (NOT ORIGINAL: the input is read only within its size - the original read on past a code cut short -
// and the output written only within *out_size and the span)
int rle_decompress(std::span<const uint8_t> input, std::span<uint8_t> output, int* out_size)
{
    const size_t room = std::min(output.size(), static_cast<size_t>(*out_size < 0 ? 0 : *out_size));
    size_t at = 0;
    size_t written = 0;
    while (at < input.size()) {
        const uint8_t code = core::at(input, at++);
        if (code < kRunCode) {
            // code + 1 bytes as they are
            const size_t count = size_t{code} + 1;
            if (count > input.size() - at || count > room - written) {
                return -1;
            }
            for (size_t i = 0; i < count; ++i) {
                core::at(output, written++) = core::at(input, at++);
            }
        } else {
            // one byte (code & 0x7F) + 2 times
            const size_t count = static_cast<size_t>(code & kRunLengthMask) + kShortestRun;
            if (at == input.size() || count > room - written) {
                return -1;
            }
            const uint8_t value = core::at(input, at++);
            for (size_t i = 0; i < count; ++i) {
                core::at(output, written++) = value;
            }
        }
    }
    *out_size = static_cast<int>(written);
    return 0;
}

bool expand_compressed(uint8_t method, std::span<const uint8_t> stream, std::span<uint8_t> out)
{
    switch (method) {
    case kMethodRle: {
        int size = static_cast<int>(out.size());
        return rle_stream_fits(stream) && rle_decompress(stream, out, &size) == 0 &&
               static_cast<size_t>(size) == out.size();
    }
    case kMethodLzss: {
        if (!lzss_stream_fits(stream, out.size())) {
            return false;
        }
        size_t unpacked = 0;
        return lzss::unpack(stream.data(), stream.size(), out.data(), out.size(), &unpacked) && unpacked == out.size();
    }
    case lzham::kMethod: {
        // THUGPRO's LZHAM (TP-R11), expanded into the header's size and no further
        size_t expanded = 0;
        return lzham::decompress(stream.data(), stream.size(), out.data(), out.size(), &expanded) &&
               expanded == out.size();
    }
    default:
        return false; // (the original used the buffer as it was, not expanded: uninitialised memory dispatched)
    }
}

} // namespace net
