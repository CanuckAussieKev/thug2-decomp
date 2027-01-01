// NOT ORIGINAL - the Vulkan Gpu's formats (vulkan_formats.h).
#include "gpu_vulkan/vulkan_formats.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/rt_display.h"

namespace render::vulkan {

namespace {

constexpr uint32_t kBlockSide = 4;       // a BC / DXT block: 4x4 pixels
constexpr uint32_t kBc1BlockBytes = 8;   // DXT1
constexpr uint32_t kBc23BlockBytes = 16; // DXT3, DXT5
constexpr uint32_t kTexelBytes64 = 8; // (four 16-bit floats)
constexpr uint32_t kTexelBytes32 = 4;
constexpr uint32_t kTexelBytes16 = 2;
constexpr uint32_t kTexelBytes8 = 1;
constexpr uint32_t kOpaque = 0xFF000000U;
constexpr uint32_t kGreyStep = 0x00010101U; // one more in red, green and blue
// Direct3D 9's sampler values that gpu.h doesn't name (D3DTEXTUREADDRESS)
constexpr uint32_t kAddressMirror = 2;
constexpr uint32_t kAddressMirrorOnce = 5;
// a D3DCOLOR's alpha / colour bits, and the two thresholds of "nearest built-in border colour"
constexpr uint32_t kAlphaShift = 24;
constexpr uint32_t kHalf = 0x80;
constexpr uint32_t kChannelMask = 0xFF;
constexpr uint32_t kGreenShift = 8;
constexpr uint32_t kRedShift = 16;
constexpr uint32_t kSampleCounts = 64; // Vulkan's largest sample count

// 5- and 6-bit channels widened to the nearest 8-bit value (what sampling the 16-bit format reads, value / 31 or
// value / 63, as closely as 8 bits hold it; 0 and the largest value stay 0 and 255).
constexpr uint32_t kMask5 = 0x1F;
constexpr uint32_t kMask6 = 0x3F;
constexpr uint32_t kFull = 0xFF;
// where the channels of a 16-bit texel start
constexpr uint32_t kGreenAt = 5;
constexpr uint32_t kRedAt565 = 11;
constexpr uint32_t kRedAt1555 = 10;
constexpr uint32_t kAlphaAt1555 = 15;
constexpr uint8_t widen5(uint32_t value) { return static_cast<uint8_t>(((value * kFull) + (kMask5 / 2)) / kMask5); }
constexpr uint8_t widen6(uint32_t value) { return static_cast<uint8_t>(((value * kFull) + (kMask6 / 2)) / kMask6); }
constexpr uint32_t kByteBits = 8;

// One B8G8R8A8 texel written from its four channels.
void put_texel(std::span<uint8_t> texel, std::array<uint8_t, 4> bgra) { std::ranges::copy(bgra, texel.begin()); }

// A 16-bit word (little-endian) as B8G8R8A8.
std::array<uint8_t, 4> texel_565(uint32_t word)
{
    return {widen5(word & kMask5), widen6((word >> kGreenAt) & kMask6), widen5((word >> kRedAt565) & kMask5),
            static_cast<uint8_t>(kFull)};
}
std::array<uint8_t, 4> texel_1555(uint32_t word, bool alpha_bit)
{
    const bool opaque = !alpha_bit || (word >> kAlphaAt1555) != 0U;
    return {widen5(word & kMask5), widen5((word >> kGreenAt) & kMask5), widen5((word >> kRedAt1555) & kMask5),
            static_cast<uint8_t>(opaque ? kFull : 0)};
}

// DXT1 / DXT3 / DXT5 as BC1 (its RGBA variant: DXT1's one-bit alpha) / BC2 / BC3.
VkFormat block_format(uint32_t d3d_format)
{
    switch (d3d_format) {
    case gpu_value::kFormatDxt1:
        return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case gpu_value::kFormatDxt3:
        return VK_FORMAT_BC2_UNORM_BLOCK;
    default:
        return VK_FORMAT_BC3_UNORM_BLOCK;
    }
}

bool is_block_compressed(uint32_t d3d_format)
{
    return d3d_format == gpu_value::kFormatDxt1 || d3d_format == gpu_value::kFormatDxt3 ||
           d3d_format == gpu_value::kFormatDxt5;
}

} // namespace

std::optional<FormatPlan> plan_format(uint32_t d3d_format, const FormatSupport& support)
{
    switch (d3d_format) {
    case gpu_value::kFormatA8R8G8B8:
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM};
    case gpu_value::kFormatX8R8G8B8:
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM, .alpha_one = true};
    case gpu_value::kFormatR5G6B5:
        // (Direct3D's and Vulkan's R5G6B5 are the same word: red in the top five bits)
        if (support.r5g6b5) {
            return FormatPlan{.format = VK_FORMAT_R5G6B5_UNORM_PACK16};
        }
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM, .conversion = TexelConversion::kR5g6b5};
    case gpu_value::kFormatA1R5G5B5:
        if (support.a1r5g5b5) {
            return FormatPlan{.format = VK_FORMAT_A1R5G5B5_UNORM_PACK16};
        }
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM, .conversion = TexelConversion::kA1r5g5b5};
    case gpu_value::kFormatX1R5G5B5:
        if (support.a1r5g5b5) {
            return FormatPlan{.format = VK_FORMAT_A1R5G5B5_UNORM_PACK16, .alpha_one = true};
        }
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM, .conversion = TexelConversion::kX1r5g5b5};
    case gpu_value::kFormatP8:
        return FormatPlan{.format = VK_FORMAT_B8G8R8A8_UNORM, .conversion = TexelConversion::kPalette};
    case gpu_value::kFormatDxt1:
    case gpu_value::kFormatDxt3:
    case gpu_value::kFormatDxt5:
        if (!support.block_compressed) {
            return std::nullopt;
        }
        return FormatPlan{.format = block_format(d3d_format), .block_compressed = true};
    case gpu_value::kFormatD24S8:
    case gpu_value::kFormatD24X8:
        if (support.depth_stencil == VK_FORMAT_UNDEFINED) {
            return std::nullopt;
        }
        return FormatPlan{.format = support.depth_stencil,
                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT};
    case gpu_value::kFormatD16:
        return FormatPlan{.format = VK_FORMAT_D16_UNORM, .aspect = VK_IMAGE_ASPECT_DEPTH_BIT};
    // NOT ORIGINAL - HDR's floating-point targets (vulkan_hdr.h): the same 8 bytes a texel in both
    case gpu_value::kFormatA16B16G16R16F:
        return FormatPlan{.format = VK_FORMAT_R16G16B16A16_SFLOAT};
    case gpu_value::kFormatX16B16G16R16F:
        return FormatPlan{.format = VK_FORMAT_R16G16B16A16_SFLOAT, .alpha_one = true};
    default:
        return std::nullopt;
    }
}

uint32_t d3d_pixel_bytes(uint32_t d3d_format)
{
    switch (d3d_format) {
    case gpu_value::kFormatA8R8G8B8:
    case gpu_value::kFormatX8R8G8B8:
    case gpu_value::kFormatD24S8:
    case gpu_value::kFormatD24X8:
        return kTexelBytes32;
    case gpu_value::kFormatR5G6B5:
    case gpu_value::kFormatA1R5G5B5:
    case gpu_value::kFormatX1R5G5B5:
    case gpu_value::kFormatD16:
        return kTexelBytes16;
    case gpu_value::kFormatP8:
        return kTexelBytes8;
    case gpu_value::kFormatA16B16G16R16F: // (NOT ORIGINAL - HDR)
    case gpu_value::kFormatX16B16G16R16F:
        return kTexelBytes64;
    default:
        return 0;
    }
}

uint32_t d3d_block_bytes(uint32_t d3d_format)
{
    if (d3d_format == gpu_value::kFormatDxt1) {
        return kBc1BlockBytes;
    }
    return is_block_compressed(d3d_format) ? kBc23BlockBytes : 0;
}

LevelLayout d3d_level_layout(uint32_t d3d_format, Extent extent)
{
    if (is_block_compressed(d3d_format)) {
        const uint32_t across = (extent.width + kBlockSide - 1) / kBlockSide;
        const uint32_t down = (extent.height + kBlockSide - 1) / kBlockSide;
        return {.pitch = across * d3d_block_bytes(d3d_format), .rows = down};
    }
    return {.pitch = extent.width * d3d_pixel_bytes(d3d_format), .rows = extent.height};
}

LevelLayout image_level_layout(const FormatPlan& plan, uint32_t d3d_format, Extent extent)
{
    if (plan.conversion == TexelConversion::kCopy) {
        return d3d_level_layout(d3d_format, extent);
    }
    return {.pitch = extent.width * kTexelBytes32, .rows = extent.height};
}

Extent level_extent(Extent top, uint32_t level)
{
    return {.width = std::max(top.width >> level, 1U), .height = std::max(top.height >> level, 1U)};
}

uint32_t full_chain_levels(Extent top)
{
    return static_cast<uint32_t>(std::bit_width(std::max({top.width, top.height, 1U})));
}

const std::array<uint32_t, kPaletteEntries>& p8_palette()
{
    static const std::array<uint32_t, kPaletteEntries> kPalette = [] {
        std::array<uint32_t, kPaletteEntries> grey{};
        uint32_t colour = kOpaque;
        for (uint32_t& entry : grey) {
            entry = colour;
            colour += kGreyStep;
        }
        return grey;
    }();
    return kPalette;
}

void convert_level(TexelConversion conversion, Extent extent, LevelLayout layout, std::span<const uint8_t> source,
                   std::span<uint8_t> texels)
{
    if (conversion == TexelConversion::kCopy) {
        // (the same bytes: Direct3D's rows are already tightly packed in the formats the Gpu makes)
        const auto bytes = std::min<std::size_t>({source.size(), texels.size(), layout.bytes()});
        std::ranges::copy(source.first(bytes), texels.begin());
        return;
    }
    const uint32_t source_bytes = conversion == TexelConversion::kPalette ? kTexelBytes8 : kTexelBytes16;
    const std::array<uint32_t, kPaletteEntries>& palette = p8_palette();
    for (uint32_t line = 0; line < extent.height; ++line) {
        const std::span<const uint8_t> row = source.subspan(static_cast<std::size_t>(line) * layout.pitch,
                                                            static_cast<std::size_t>(extent.width) * source_bytes);
        const std::span<uint8_t> out = texels.subspan(static_cast<std::size_t>(line) * extent.width * kTexelBytes32,
                                                      static_cast<std::size_t>(extent.width) * kTexelBytes32);
        for (uint32_t column = 0; column < extent.width; ++column) {
            const std::span<uint8_t> texel =
                out.subspan(static_cast<std::size_t>(column) * kTexelBytes32, kTexelBytes32);
            if (conversion == TexelConversion::kPalette) {
                const uint32_t colour = core::at(palette, core::at(row, column));
                put_texel(texel, {static_cast<uint8_t>(colour & kChannelMask),
                                  static_cast<uint8_t>((colour >> kGreenShift) & kChannelMask),
                                  static_cast<uint8_t>((colour >> kRedShift) & kChannelMask),
                                  static_cast<uint8_t>(colour >> kAlphaShift)});
                continue;
            }
            const uint32_t word = static_cast<uint32_t>(core::at(row, column * kTexelBytes16)) |
                                  (static_cast<uint32_t>(core::at(row, (column * kTexelBytes16) + 1)) << kByteBits);
            switch (conversion) {
            case TexelConversion::kR5g6b5:
                put_texel(texel, texel_565(word));
                break;
            case TexelConversion::kA1r5g5b5:
                put_texel(texel, texel_1555(word, true));
                break;
            case TexelConversion::kX1r5g5b5:
                put_texel(texel, texel_1555(word, false));
                break;
            case TexelConversion::kCopy:
            case TexelConversion::kPalette:
                break;
            }
        }
    }
}

namespace {

constexpr uint32_t kTexelsPerBlock = kBlockSide * kBlockSide;
constexpr uint32_t kNibble = 0xF;
constexpr uint32_t kNibbleScale = 17;      // (a 4-bit alpha widened: 15 is 255)
constexpr uint32_t kBc1Transparent = 3;    // (a three-colour block's index 3: transparent black)
constexpr uint32_t kBc3IndexBits = 3;
constexpr uint32_t kBc3IndexMask = 0x7;
constexpr uint32_t kBc3EightSteps = 7;     // (alpha0 > alpha1: six values between, sevenths)
constexpr uint32_t kBc3SixSteps = 5;       // (alpha0 <= alpha1: four between, fifths; then 0 and 255)
constexpr uint32_t kBc3Zero = 6;
constexpr uint32_t kBc3Full = 7;
constexpr std::size_t kBc3IndexBytes = 6;  // (48 bits of indices after the two alphas)
constexpr std::size_t kBc1IndexAt = 4;     // (a colour block's indices after its two colours)

// The alpha a DXT5 block's index stands for (alpha0 / alpha1 the block's two).
uint32_t bc3_alpha(uint32_t alpha0, uint32_t alpha1, uint32_t index)
{
    if (index == 0) {
        return alpha0;
    }
    if (index == 1) {
        return alpha1;
    }
    if (alpha0 > alpha1) {
        return ((alpha0 * (kBc3EightSteps + 1 - index)) + (alpha1 * (index - 1))) / kBc3EightSteps;
    }
    if (index == kBc3Zero) {
        return 0;
    }
    if (index == kBc3Full) {
        return kFull;
    }
    return ((alpha0 * (kBc3SixSteps + 1 - index)) + (alpha1 * (index - 1))) / kBc3SixSteps;
}

// Each texel's alpha (0 - 255) of a block, its 16 in rows of 4.
std::array<uint32_t, kTexelsPerBlock> block_alphas(uint32_t d3d_format, std::span<const uint8_t> block)
{
    const auto byte = [&block](std::size_t at) { return uint32_t{core::at(block, at)}; };
    std::array<uint32_t, kTexelsPerBlock> alphas{};
    alphas.fill(kFull);
    if (d3d_format == gpu_value::kFormatDxt1) {
        const uint32_t colour0 = byte(0) | (byte(1) << kByteBits);
        const uint32_t colour1 = byte(2) | (byte(3) << kByteBits);
        if (colour0 > colour1) {
            return alphas; // (the four-colour mode: no transparent index)
        }
        const uint32_t indices = byte(kBc1IndexAt) | (byte(kBc1IndexAt + 1) << kByteBits) |
                                 (byte(kBc1IndexAt + 2) << (2 * kByteBits)) | (byte(kBc1IndexAt + 3) << (3 * kByteBits));
        for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
            core::at(alphas, texel) = ((indices >> (2 * texel)) & 3U) == kBc1Transparent ? 0U : kFull;
        }
        return alphas;
    }
    if (d3d_format == gpu_value::kFormatDxt3) {
        for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
            core::at(alphas, texel) = ((byte(texel / 2) >> ((texel % 2) * 4)) & kNibble) * kNibbleScale;
        }
        return alphas;
    }
    const uint32_t alpha0 = byte(0);
    const uint32_t alpha1 = byte(1);
    uint64_t indices = 0;
    for (std::size_t k = 0; k < kBc3IndexBytes; ++k) {
        indices |= uint64_t{byte(2 + k)} << (kByteBits * k);
    }
    for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
        const auto index = static_cast<uint32_t>((indices >> (kBc3IndexBits * texel)) & kBc3IndexMask);
        core::at(alphas, texel) = bc3_alpha(alpha0, alpha1, index);
    }
    return alphas;
}

void count_alpha(LevelAlpha* out, uint32_t alpha)
{
    out->least = std::min(out->least, alpha);
    out->texels += 1;
    out->below += alpha < kFull ? 1U : 0U;
    out->below_half += alpha < kHalf ? 1U : 0U;
    out->partial += alpha > kAlphaClear && alpha < kAlphaSolid ? 1U : 0U;
}

} // namespace

std::optional<LevelAlpha> level_alpha(uint32_t d3d_format, Extent extent, std::span<const uint8_t> source)
{
    LevelAlpha out;
    // (round CUTEDGE) each tile's alphas added up, and its texels
    const std::size_t across = (extent.width + kAlphaTile - 1) / kAlphaTile;
    std::vector<std::array<uint32_t, 2>> tiles;
    const auto count_at = [&out, &tiles, across](uint32_t x, uint32_t y, uint32_t alpha) {
        count_alpha(&out, alpha);
        std::array<uint32_t, 2>& tile = core::at(tiles, ((y / kAlphaTile) * across) + (x / kAlphaTile));
        std::get<0>(tile) += alpha;
        std::get<1>(tile) += 1;
    };
    const auto count_tiles = [&out, &tiles] {
        for (const auto& [sum, texels] : tiles) {
            out.tiles += 1;
            out.partial_tiles += sum > kAlphaClear * texels && sum < kAlphaSolid * texels ? 1U : 0U;
        }
    };
    switch (d3d_format) {
    case gpu_value::kFormatX8R8G8B8:
    case gpu_value::kFormatR5G6B5:
    case gpu_value::kFormatX1R5G5B5:
    case gpu_value::kFormatP8:
        out.texels = extent.width * extent.height;
        return out;
    default:
        break;
    }
    const LevelLayout layout = d3d_level_layout(d3d_format, extent);
    if (layout.bytes() == 0 || source.size() < layout.bytes()) {
        return std::nullopt;
    }
    tiles.resize(across * ((extent.height + kAlphaTile - 1) / kAlphaTile));
    if (is_block_compressed(d3d_format)) {
        const uint32_t block_bytes = d3d_block_bytes(d3d_format);
        for (uint32_t row = 0; row < layout.rows; ++row) {
            for (uint32_t column = 0; column * kBlockSide < extent.width; ++column) {
                const std::array<uint32_t, kTexelsPerBlock> alphas = block_alphas(
                    d3d_format,
                    source.subspan((static_cast<std::size_t>(row) * layout.pitch) + (std::size_t{column} * block_bytes),
                                   block_bytes));
                // (only the block's texels inside the level)
                const uint32_t wide = std::min(kBlockSide, extent.width - (column * kBlockSide));
                const uint32_t tall = std::min(kBlockSide, extent.height - (row * kBlockSide));
                for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
                    if ((texel % kBlockSide) < wide && (texel / kBlockSide) < tall) {
                        count_at((column * kBlockSide) + (texel % kBlockSide), (row * kBlockSide) + (texel / kBlockSide),
                                 core::at(alphas, texel));
                    }
                }
            }
        }
        count_tiles();
        return out;
    }
    if (d3d_format != gpu_value::kFormatA8R8G8B8 && d3d_format != gpu_value::kFormatA1R5G5B5) {
        return std::nullopt;
    }
    const uint32_t texel_bytes = d3d_pixel_bytes(d3d_format);
    for (uint32_t line = 0; line < extent.height; ++line) {
        const std::span<const uint8_t> row =
            source.subspan(static_cast<std::size_t>(line) * layout.pitch, std::size_t{extent.width} * texel_bytes);
        for (uint32_t column = 0; column < extent.width; ++column) {
            const uint32_t alpha =
                d3d_format == gpu_value::kFormatA8R8G8B8
                    ? uint32_t{core::at(row, (std::size_t{column} * kTexelBytes32) + 3)}
                    : ((core::at(row, (std::size_t{column} * kTexelBytes16) + 1) & kHalf) != 0U ? kFull : 0U); // (A1)
            count_at(column, line, alpha);
        }
    }
    count_tiles();
    return out;
}

namespace {

// A DXT block's texels (b, g, r, a), its 16 in rows of 4: the colour block's two RGB565 ends and what lies between them
// (two steps of a third - or, DXT1 with its first end not above its second, a half and transparent black).
std::array<std::array<uint8_t, 4>, kTexelsPerBlock> block_texels(uint32_t d3d_format, std::span<const uint8_t> block)
{
    const std::array<uint32_t, kTexelsPerBlock> alphas = block_alphas(d3d_format, block);
    const std::span<const uint8_t> colours = block.last(kBc1BlockBytes);
    const auto word = [&colours](std::size_t at) {
        return uint32_t{core::at(colours, at)} | (uint32_t{core::at(colours, at + 1)} << kByteBits);
    };
    const bool four = d3d_format != gpu_value::kFormatDxt1 || word(0) > word(2);
    const std::array<uint8_t, 4> first = texel_565(word(0));
    const std::array<uint8_t, 4> second = texel_565(word(2));
    std::array<std::array<uint8_t, 4>, 4> ends{first, second, {}, {}};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const uint32_t from = core::at(first, channel);
        const uint32_t to = core::at(second, channel);
        core::at(core::at(ends, 2), channel) = static_cast<uint8_t>(four ? ((2 * from) + to) / 3 : (from + to) / 2);
        core::at(core::at(ends, 3), channel) = static_cast<uint8_t>(four ? (from + (2 * to)) / 3 : 0);
    }
    const uint32_t indices = word(kBc1IndexAt) | (word(kBc1IndexAt + 2) << (2 * kByteBits));
    std::array<std::array<uint8_t, 4>, kTexelsPerBlock> texels{};
    for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
        core::at(texels, texel) = core::at(ends, (indices >> (2 * texel)) & 3U);
        core::at(core::at(texels, texel), 3) = static_cast<uint8_t>(core::at(alphas, texel));
    }
    return texels;
}

} // namespace

std::optional<std::array<float, 4>> level_mean(uint32_t d3d_format, Extent extent, std::span<const uint8_t> source)
{
    const LevelLayout layout = d3d_level_layout(d3d_format, extent);
    if (layout.bytes() == 0 || source.size() < layout.bytes()) {
        return std::nullopt;
    }
    std::array<double, 4> sum{}; // (b, g, r in linear light, a)
    const auto add = [&sum](const std::array<uint8_t, 4>& bgra) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
            const double value = static_cast<double>(core::at(bgra, channel)) / kFull;
            core::at(sum, channel) += channel < 3 ? rt::linear_from_display(value) : value;
        }
    };
    if (is_block_compressed(d3d_format)) {
        const uint32_t block_bytes = d3d_block_bytes(d3d_format);
        for (uint32_t row = 0; row < layout.rows; ++row) {
            for (uint32_t column = 0; column * kBlockSide < extent.width; ++column) {
                const std::array<std::array<uint8_t, 4>, kTexelsPerBlock> texels =
                    block_texels(d3d_format, source.subspan((static_cast<std::size_t>(row) * layout.pitch) +
                                                                (std::size_t{column} * block_bytes),
                                                            block_bytes));
                for (uint32_t texel = 0; texel < kTexelsPerBlock; ++texel) {
                    if ((column * kBlockSide) + (texel % kBlockSide) < extent.width &&
                        (row * kBlockSide) + (texel / kBlockSide) < extent.height) {
                        add(core::at(texels, texel));
                    }
                }
            }
        }
    } else {
        const uint32_t texel_bytes = d3d_pixel_bytes(d3d_format);
        for (uint32_t line = 0; line < extent.height; ++line) {
            const std::span<const uint8_t> texels =
                source.subspan(static_cast<std::size_t>(line) * layout.pitch, std::size_t{extent.width} * texel_bytes);
            for (std::size_t at = 0; at < texels.size(); at += texel_bytes) {
                const uint32_t word =
                    texel_bytes == kTexelBytes16
                        ? uint32_t{core::at(texels, at)} | (uint32_t{core::at(texels, at + 1)} << kByteBits)
                        : 0U;
                switch (d3d_format) {
                case gpu_value::kFormatA8R8G8B8:
                case gpu_value::kFormatX8R8G8B8:
                    add({core::at(texels, at), core::at(texels, at + 1), core::at(texels, at + 2),
                         d3d_format == gpu_value::kFormatA8R8G8B8 ? core::at(texels, at + 3) : uint8_t{kFull}});
                    break;
                case gpu_value::kFormatR5G6B5:
                    add(texel_565(word));
                    break;
                case gpu_value::kFormatA1R5G5B5:
                case gpu_value::kFormatX1R5G5B5:
                    add(texel_1555(word, d3d_format == gpu_value::kFormatA1R5G5B5));
                    break;
                default:
                    return std::nullopt;
                }
            }
        }
    }
    const double texels = static_cast<double>(extent.width) * extent.height;
    const auto colour = [&sum, texels](std::size_t channel) {
        return static_cast<float>(rt::display_from_linear(core::at(sum, channel) / texels));
    };
    return std::array<float, 4>{colour(2), colour(1), colour(0), static_cast<float>(core::at(sum, 3) / texels)};
}

std::optional<bool> level_alpha_opaque(uint32_t d3d_format, Extent extent, std::span<const uint8_t> source)
{
    const std::optional<LevelAlpha> alpha = level_alpha(d3d_format, extent, source);
    if (!alpha) {
        return std::nullopt;
    }
    return alpha->below == 0;
}

VkFilter filter_of(uint32_t d3d_filter)
{
    return d3d_filter >= gpu_value::kFilterLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

VkSamplerMipmapMode mip_mode_of(uint32_t d3d_filter)
{
    return d3d_filter >= gpu_value::kFilterLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
}

VkSamplerAddressMode address_of(uint32_t d3d_address)
{
    switch (d3d_address) {
    case kAddressMirror:
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case gpu_value::kAddressClamp:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case gpu_value::kAddressBorder:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case kAddressMirrorOnce:
        // (core in Vulkan 1.2; the context asks for 1.3 where the loader has it - the game never uses it)
        return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    case gpu_value::kAddressWrap:
    default:
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

VkBorderColor border_of(uint32_t d3d_colour)
{
    if ((d3d_colour >> kAlphaShift) < kHalf) {
        return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    }
    const uint32_t sum = (d3d_colour & kChannelMask) + ((d3d_colour >> kGreenShift) & kChannelMask) +
                         ((d3d_colour >> kRedShift) & kChannelMask);
    return sum >= 3 * kHalf ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
}

VkSampleCountFlagBits samples_of(uint32_t d3d_samples)
{
    if (d3d_samples <= 1 || d3d_samples > kSampleCounts) {
        return VK_SAMPLE_COUNT_1_BIT;
    }
    return static_cast<VkSampleCountFlagBits>(std::bit_floor(d3d_samples));
}

} // namespace render::vulkan
