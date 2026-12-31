// NOT ORIGINAL - thug2_format_check's checks of the material-kinds files (format_check_kinds.h).

#include "tests/format_check_kinds.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/enum_ops.h"
#include "base/core/format.h"
#include "engine/gfx/rt_material_table.h"
#include "formats/material_kind_format.h"

namespace format_check_kinds {

namespace {

namespace mkf = material_kind_format;

// FNV-1a 64's published test values.
constexpr uint64_t kHashOfEmpty = 0xcbf29ce484222325ULL;
constexpr uint64_t kHashOfA = 0xaf63dc4c8601ec8cULL;
constexpr uint64_t kHashOfFoobar = 0x85944171f73967e8ULL;
// The sample (tools/material_kinds/kinds_file.test.ts writes the same and compares its bytes' hash with this one).
constexpr uint32_t kSampleChecksum = 0x1234ABCDU;
constexpr uint64_t kSampleContent = 0x0102030405060708ULL;
constexpr uint8_t kSampleMean = 137; // (0.25 linear, sRGB-encoded)
constexpr uint32_t kSecondChecksum = 0xFEEDF00DU;
constexpr uint64_t kSecondContent = 0xA0B0C0D0E0F00010ULL;
constexpr uint64_t kSampleFileHash = 0xc789180b2d9974a2ULL; // (the file's own content_hash, as written)
constexpr std::size_t kCountOffset = 8;    // (the header's u32 count)
constexpr uint8_t kTooMany = 0xFF;

int& failures()
{
    static int failures{0};
    return failures;
}

void check(bool condition, const std::string& what)
{
    if (!condition) {
        ++failures();
        text::print("  FAIL %s\n", what.c_str());
    }
}

constexpr uint8_t number_of(render::rt::MaterialKind kind) { return static_cast<uint8_t>(core::to_underlying(kind)); }

std::array<mkf::Entry, 2> sample_entries()
{
    return {{{.checksum = kSampleChecksum,
              .content_hash = kSampleContent,
              .kind = number_of(render::rt::MaterialKind::kConcreteSmooth),
              .mean_albedo = kSampleMean},
             {.checksum = kSecondChecksum,
              .content_hash = kSecondContent,
              .kind = number_of(render::rt::MaterialKind::kHair),
              .flags = mkf::kFlagModel | mkf::kFlagStrandsU}}};
}

std::vector<uint8_t> sample_file() { return mkf::write_file(sample_entries()); }

std::vector<uint8_t> bytes_of(std::string_view text) { return {text.begin(), text.end()}; }

void check_hash()
{
    check(mkf::content_hash({}) == kHashOfEmpty, "content hash: empty");
    check(mkf::content_hash(bytes_of("a")) == kHashOfA, "content hash: \"a\"");
    check(mkf::content_hash(bytes_of("foobar")) == kHashOfFoobar, "content hash: \"foobar\"");
}

void check_round_trip()
{
    const std::vector<uint8_t> file = sample_file();
    check(file.size() == mkf::kHeaderSize + (2 * mkf::kEntrySize), "written: the header and two entries");
    check(mkf::content_hash(file) == kSampleFileHash,
          text::format("written: the TypeScript writer's bytes (hash %016llx)",
                       static_cast<unsigned long long>(mkf::content_hash(file))));
    std::vector<mkf::Entry> entries;
    check(mkf::read_entries(file, &entries) && std::ranges::equal(entries, sample_entries()), "read back: the two entries");
    if (entries.size() != 2) {
        return;
    }
    check(mkf::find(entries, kSecondChecksum, kSecondContent) == &entries.back(), "find: by checksum and content");
    check(mkf::find(entries, kSecondChecksum, kSampleContent) == nullptr, "find: another content isn't the kind's");
    std::vector<mkf::Entry> none;
    check(mkf::read_entries(mkf::write_file({}), &none) && none.empty(), "an empty file is valid");
    // (round MATALB) the mean albedo byte: 0.25 linear is byte 137 (kinds_file.test.ts's meanAlbedoByte); 0 is "not
    // measured"; a measured mean never 0
    check(mkf::mean_albedo_byte(0.25F) == kSampleMean && std::abs(mkf::mean_albedo_of(kSampleMean) - 0.25F) < 0.002F &&
              mkf::mean_albedo_of(0) == 0.0F && mkf::mean_albedo_byte(1.0e-6F) == 1 && mkf::mean_albedo_byte(1.0F) == 255,
          text::format("the mean albedo byte (0.25 as %u, decoded %.4f; 0 not measured)",
                       unsigned{mkf::mean_albedo_byte(0.25F)}, static_cast<double>(mkf::mean_albedo_of(kSampleMean))));
}

void check_refused()
{
    std::vector<mkf::Entry> entries;
    std::vector<uint8_t> file = sample_file();
    std::vector<uint8_t> cut(file.begin(), file.end() - 1);
    check(!mkf::read_entries(cut, &entries) && entries.empty(), "refused: an entry cut short");
    std::vector<uint8_t> magic = file;
    magic.front() = 0;
    check(!mkf::read_entries(magic, &entries), "refused: another magic");
    std::vector<uint8_t> version = file;
    core::at(version, 4) = 2;
    check(!mkf::read_entries(version, &entries), "refused: another version");
    std::vector<uint8_t> count = file;
    core::at(count, kCountOffset) = kTooMany;
    check(!mkf::read_entries(count, &entries), "refused: more entries than the file holds");
    check(!mkf::read_entries({}, &entries), "refused: nothing");
}

} // namespace

int run()
{
    text::print("material-kinds files\n");
    check_hash();
    check_round_trip();
    check_refused();
    return failures();
}

} // namespace format_check_kinds
