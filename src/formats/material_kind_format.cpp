// NOT ORIGINAL - material kinds' file (material_kind_format.h).
#include "formats/material_kind_format.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "formats/byte_stream.h"

namespace material_kind_format {

namespace {

constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ULL;
constexpr uint64_t kFnvPrime = 0x100000001b3ULL;
constexpr uint32_t kHighShift = 32;

} // namespace

uint64_t content_hash(std::span<const uint8_t> bytes)
{
    uint64_t hash = kFnvBasis;
    for (const uint8_t byte : bytes) {
        hash ^= byte;
        hash *= kFnvPrime;
    }
    return hash;
}

bool read_entries(std::span<const uint8_t> file, std::vector<Entry>* entries)
{
    entries->clear();
    util::ByteReader reader(file);
    const uint32_t magic = reader.u32();
    const uint32_t version = reader.u32();
    const uint32_t count = reader.u32();
    (void)reader.u32();
    if (!reader.ok() || magic != kMagic || version != kVersion ||
        static_cast<std::size_t>(count) > (file.size() - kHeaderSize) / kEntrySize) {
        return false;
    }
    std::vector<Entry> read;
    read.reserve(count);
    for (uint32_t index = 0; index < count; ++index) {
        Entry entry;
        entry.checksum = reader.u32();
        const uint32_t low = reader.u32();
        const uint32_t high = reader.u32();
        entry.content_hash = (static_cast<uint64_t>(high) << kHighShift) | low;
        entry.kind = reader.u8();
        entry.flags = reader.u8();
        entry.mean_albedo = reader.u8();
        (void)reader.u8();
        if (!reader.ok()) {
            return false;
        }
        read.push_back(entry);
    }
    *entries = std::move(read);
    return true;
}

std::vector<uint8_t> write_file(std::span<const Entry> entries)
{
    std::vector<uint8_t> file(kHeaderSize + (entries.size() * kEntrySize));
    util::ByteWriter writer(file);
    writer.u32(kMagic);
    writer.u32(kVersion);
    writer.u32(static_cast<uint32_t>(entries.size()));
    writer.u32(0);
    for (const Entry& entry : entries) {
        writer.u32(entry.checksum);
        writer.u32(static_cast<uint32_t>(entry.content_hash));
        writer.u32(static_cast<uint32_t>(entry.content_hash >> kHighShift));
        writer.u8(entry.kind);
        writer.u8(entry.flags);
        writer.u8(entry.mean_albedo);
        writer.u8(0);
    }
    return file;
}

float mean_albedo_of(uint8_t encoded)
{
    if (encoded == 0) {
        return 0.0F;
    }
    const double c = static_cast<double>(encoded) / 255.0;
    return static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
}

uint8_t mean_albedo_byte(float linear)
{
    const double l = std::clamp(static_cast<double>(linear), 0.0, 1.0);
    const double c = l <= 0.0031308 ? l * 12.92 : (1.055 * std::pow(l, 1.0 / 2.4)) - 0.055;
    return static_cast<uint8_t>(std::clamp(std::lround(c * 255.0), 1L, 255L));
}

const Entry* find(std::span<const Entry> entries, uint32_t checksum, uint64_t content_hash)
{
    for (const Entry& entry : entries) {
        if (entry.checksum == checksum && entry.content_hash == content_hash) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace material_kind_format
