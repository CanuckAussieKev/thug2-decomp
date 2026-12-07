// NOT ORIGINAL - a script structure's bytes checked before they are read. See struct_buffer_format.h.

#include "formats/struct_buffer_format.h"

#include "formats/byte_stream.h"

namespace struct_buffer_format {

namespace {

constexpr size_t kWordBytes = 4;
constexpr size_t kPairBytes = 8;
constexpr size_t kVectorBytes = 12;
constexpr size_t kArrayHeaderBytes = 3; // the kind and the count: the least an array element takes

struct Walk {
    util::ByteReader reader;
    const CheckLimits& limits;
    uint32_t containers = 0;
    uint32_t pairs = 0;
    uint32_t vectors = 0;
    CheckResult result = CheckResult::kOk;

    bool fail(CheckResult why)
    {
        if (result == CheckResult::kOk) {
            result = why;
        }
        return false;
    }
    bool skip(size_t count) { return reader.skip(count) || fail(CheckResult::kCutShort); }
    bool text() { return reader.c_string() != nullptr || fail(CheckResult::kCutShort); }
    bool count_container()
    {
        return ++containers <= limits.max_containers || fail(CheckResult::kTooMany);
    }

    bool name(uint8_t type)
    {
        if ((type & kShortNameFlag) != 0) {
            const uint8_t index = reader.u8();
            return !reader.ok() ? fail(CheckResult::kCutShort) : (index < limits.short_names || fail(CheckResult::kBadName));
        }
        if ((type & kMediumNameFlag) != 0) {
            const uint16_t index = reader.u16();
            return !reader.ok() ? fail(CheckResult::kCutShort) : (index < limits.medium_names || fail(CheckResult::kBadName));
        }
        return skip(kWordBytes);
    }

    bool structure(uint32_t depth)
    {
        if (depth > limits.max_depth) {
            return fail(CheckResult::kTooDeep);
        }
        for (;;) {
            if (reader.remaining() == 0) {
                return limits.end_terminates || fail(CheckResult::kCutShort);
            }
            const uint8_t type = reader.u8();
            if (type == 0) {
                return true;
            }
            if (!name(type) || !value(static_cast<StoredType>(type & kTypeBits), depth)) {
                return false;
            }
        }
    }

    bool value(StoredType type, uint32_t depth)
    {
        switch (type) {
        case StoredType::kInteger:
        case StoredType::kFloat:
        case StoredType::kName:
            return skip(kWordBytes);
        case StoredType::kString:
        case StoredType::kInlineText:
            return text();
        case StoredType::kPair:
            return (++pairs <= limits.max_pairs || fail(CheckResult::kTooMany)) && skip(kPairBytes);
        case StoredType::kVector:
            return (++vectors <= limits.max_vectors || fail(CheckResult::kTooMany)) && skip(kVectorBytes);
        case StoredType::kStruct:
            return count_container() && structure(depth + 1);
        case StoredType::kArray:
            return count_container() && array(depth + 1);
        case StoredType::kSignedByte:
        case StoredType::kUnsignedByte:
            return skip(1);
        case StoredType::kSignedShort:
        case StoredType::kUnsignedShort:
            return skip(2);
        case StoredType::kZeroInteger:
        case StoredType::kZeroFloat:
            return true;
        }
        return true; // (another type: the reader takes the name only)
    }

    bool array(uint32_t depth)
    {
        if (depth > limits.max_depth) {
            return fail(CheckResult::kTooDeep);
        }
        const auto kind = static_cast<StoredType>(reader.u8());
        const uint32_t count = reader.u16();
        if (!reader.ok()) {
            return fail(CheckResult::kCutShort);
        }
        if (count == 0) {
            return true;
        }
        // (every element must be in the bytes: the reader makes all `count` of them)
        size_t least = 0;
        switch (kind) {
        case StoredType::kInteger:
        case StoredType::kName:
        case StoredType::kFloat:
            least = kWordBytes;
            break;
        case StoredType::kString:
        case StoredType::kInlineText:
        case StoredType::kStruct:
            least = 1;
            break;
        case StoredType::kPair:
            least = kPairBytes;
            break;
        case StoredType::kVector:
            least = kVectorBytes;
            break;
        case StoredType::kArray:
            least = kArrayHeaderBytes;
            break;
        default:
            return fail(CheckResult::kBadArray);
        }
        if (reader.remaining() / least < count) {
            return fail(CheckResult::kCutShort);
        }
        for (uint32_t i = 0; i < count; ++i) {
            bool fine = true;
            switch (kind) {
            case StoredType::kString:
            case StoredType::kInlineText:
                fine = text();
                break;
            case StoredType::kStruct:
                fine = count_container() && structure(depth + 1);
                if (fine && reader.remaining() == 0 && i + 1 < count) {
                    fine = fail(CheckResult::kCutShort); // (ended by the end: the next elements aren't there)
                }
                break;
            case StoredType::kArray:
                fine = count_container() && array(depth + 1);
                break;
            case StoredType::kPair:
                fine = (++pairs <= limits.max_pairs || fail(CheckResult::kTooMany)) && skip(least);
                break;
            case StoredType::kVector:
                fine = (++vectors <= limits.max_vectors || fail(CheckResult::kTooMany)) && skip(least);
                break;
            default:
                fine = skip(least);
                break;
            }
            if (!fine) {
                return false;
            }
        }
        return true;
    }
};

} // namespace

const char* result_text(CheckResult result)
{
    switch (result) {
    case CheckResult::kOk:
        return "ok";
    case CheckResult::kCutShort:
        return "cut short";
    case CheckResult::kBadName:
        return "a name index past its list";
    case CheckResult::kBadArray:
        return "an array of an unknown kind";
    case CheckResult::kTooDeep:
        return "nested too deep";
    case CheckResult::kTooMany:
        return "too many values";
    }
    return "?";
}

CheckResult check_struct_buffer(std::span<const uint8_t> bytes, const CheckLimits& limits, size_t* used)
{
    Walk walk{.reader = util::ByteReader(bytes), .limits = limits};
    walk.structure(0);
    if (used) {
        *used = walk.reader.position();
    }
    return walk.result;
}

CheckResult check_array_buffer(std::span<const uint8_t> bytes, const CheckLimits& limits, size_t* used)
{
    Walk walk{.reader = util::ByteReader(bytes), .limits = limits};
    walk.array(0);
    if (used) {
        *used = walk.reader.position();
    }
    return walk.result;
}

} // namespace struct_buffer_format
