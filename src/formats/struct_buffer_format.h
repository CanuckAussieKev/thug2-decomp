#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// NOT ORIGINAL (the format is the original's) - a script structure written to bytes (engine/script/struct_buffer.h
// writes and reads it; network messages and saves carry it): for each component a type byte - the low six bits the
// stored type, bit 7 when the name follows as a one-byte index into the short names (a global array of checksums),
// bit 6 a two-byte index into the medium names, else a four-byte name -, then the value: integers by size, floats,
// strings with their NUL, pairs / vectors as their floats, structures recursively (ended by a zero type byte),
// arrays as their element kind (u8), a two-byte count and the elements. A zero type byte ends a structure.
//
// check_struct_buffer walks such a buffer without building anything, for data that comes from outside (another
// player's appearance, a remote script's parameters, created goals): what the reader would make of it must exist in
// the bytes - a name index within its list, a string ended inside the buffer, every array element there (the
// reader makes all `count` elements, past the end too) and no array of a kind the writer never writes -, and stays
// within the given limits.
namespace struct_buffer_format {

// What a component is stored as (the low six bits of its type byte).
enum class StoredType : uint8_t {
    kInteger = 1,
    kFloat = 2,
    kString = 3,
    kInlineText = 4,
    kPair = 5,
    kVector = 6,
    kStruct = 10,
    kArray = 12,
    kName = 13,
    kSignedByte = 0x0E,
    kSignedShort = 0x0F,
    kUnsignedByte = 0x10,
    kUnsignedShort = 0x11,
    kZeroInteger = 0x12,
    kZeroFloat = 0x13,
};
constexpr uint8_t kShortNameFlag = 0x80;
constexpr uint8_t kMediumNameFlag = 0x40;
constexpr uint8_t kTypeBits = 0x3F;

struct CheckLimits {
    uint32_t short_names = 0;   // the short names' count (an index must be below it)
    uint32_t medium_names = 0;  // the medium names'
    uint32_t max_depth = 16;    // structures / arrays inside each other
    uint32_t max_containers = 1024; // structures and arrays made, in all
    uint32_t max_pairs = 128;
    uint32_t max_vectors = 512;
    bool end_terminates = true; // the buffer's end reads as the zero type byte (a buffer zero-padded by its reader)
};

enum class CheckResult : uint8_t {
    kOk,
    kCutShort,     // a value, name or element past the end
    kBadName,      // a name index past its list
    kBadArray,     // an array of a kind never written, with elements
    kTooDeep,
    kTooMany,      // containers, pairs or vectors past the limits
};
const char* result_text(CheckResult result);

// Whether `bytes` is a structure the reader can take whole (see above); `used` (if given) gets the bytes it takes.
CheckResult check_struct_buffer(std::span<const uint8_t> bytes, const CheckLimits& limits, size_t* used = nullptr);
// The same for an array written alone (its kind, count and elements).
CheckResult check_array_buffer(std::span<const uint8_t> bytes, const CheckLimits& limits, size_t* used = nullptr);

} // namespace struct_buffer_format
