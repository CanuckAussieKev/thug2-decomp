#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOT ORIGINAL - material kinds: what each of the game's own textures shows (asphalt, brick, wood, skin...), worked out
// offline from its name, its use and its texels (tools/material_kinds) for the Vulkan renderer's per-pixel lighting
// ([Graphics] rt_pbr; docs/design/vulkan.md "Per-pixel lighting and material kinds"). The kind picks a row of the
// material table (engine/gfx/rt_material_table.h: one roughness, one F0 for the whole material); nothing here changes a
// texel. One file beside each texture dictionary - the dictionary's name with ".kinds" added ("levels/bo/bo.tex.xbx" ->
// "levels/bo/bo.tex.xbx.kinds") - with an entry for each of its textures the generator could tell (it leaves out text,
// decals, UI pictures and lamps).
//
// The file (little-endian): u32 magic "T2MK", u32 version (1), u32 count, u32 reserved (0); then `count` entries of
// 16 bytes:
//   u32 the texture's checksum (as in the dictionary)
//   u64 the texture's content hash: content_hash() of its first level's bytes as the dictionary stores them - a kind
//       is used only for the texels it was worked out from (a texture a mod replaced keeps none)
//   u8 the kind (rt::MaterialKind's number; one the engine doesn't know reads as painted)
//   u8 flags (kFlag*)
//   u8 the texture's texels' mean albedo - the linear luminance of its opaque texels, sRGB-encoded as a byte
//      (mean_albedo_of); 0: not measured
//   u8 reserved (0)
namespace material_kind_format {

inline constexpr uint32_t kMagic = 0x4B4D3254U; // "T2MK"
inline constexpr uint32_t kVersion = 1;
inline constexpr std::size_t kHeaderSize = 16;
inline constexpr std::size_t kEntrySize = 16;

// An entry's flags: a character model's texture; hair whose strands run along u (else along v).
inline constexpr uint8_t kFlagModel = 0x01;
inline constexpr uint8_t kFlagStrandsU = 0x02;

struct Entry {
    uint32_t checksum = 0;
    uint64_t content_hash = 0;
    uint8_t kind = 0;
    uint8_t flags = 0;
    uint8_t mean_albedo = 0;
    bool operator==(const Entry&) const = default;
};

// 64-bit FNV-1a of `bytes` (offset basis 0xcbf29ce484222325, prime 0x100000001b3) - the content hash.
[[nodiscard]] uint64_t content_hash(std::span<const uint8_t> bytes);

// The file's entries; false (and none) if it isn't one, is of another version, or is shorter than its count says. A
// file with no entries is valid.
[[nodiscard]] bool read_entries(std::span<const uint8_t> file, std::vector<Entry>* entries);

// The file made from entries (tests; the generator writes the same bytes from TypeScript).
[[nodiscard]] std::vector<uint8_t> write_file(std::span<const Entry> entries);

// (round MATALB) An entry's mean albedo byte as the linear albedo it encodes (the sRGB transfer function decoded); 0 for
// 0 - not measured.
[[nodiscard]] float mean_albedo_of(uint8_t encoded);
// ... and a linear mean albedo (0 - 1) as the byte (at least 1: a measured mean is never "not measured").
[[nodiscard]] uint8_t mean_albedo_byte(float linear);

// The texture's entry in `entries` (by checksum and content hash), or null.
[[nodiscard]] const Entry* find(std::span<const Entry> entries, uint32_t checksum, uint64_t content_hash);

} // namespace material_kind_format
