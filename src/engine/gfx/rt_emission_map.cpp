// NOT ORIGINAL - (round SUBPIX) a surface's emission map (rt_emission_map.h).
#include "engine/gfx/rt_emission_map.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <utility>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/draft/relit_data.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_lights.h"

namespace render::rt {

namespace {

constexpr float kByte = 1.0F / 255.0F;

// The texels of a row (or column) `from` texels long that the texel `at` of one `to` long covers, each with the share of
// it covered (the footprint [at x from / to, (at + 1) x from / to), in texels of the larger) - the box filter's weights.
std::vector<std::pair<uint32_t, double>> footprint(uint32_t at, uint32_t from, uint32_t to)
{
    std::vector<std::pair<uint32_t, double>> out;
    const double scale = static_cast<double>(from) / static_cast<double>(to);
    const double begin = static_cast<double>(at) * scale;
    const double end = static_cast<double>(at + 1) * scale;
    for (auto i = static_cast<uint32_t>(begin); i < from && static_cast<double>(i) < end; ++i) {
        const double covered = std::min(end, static_cast<double>(i) + 1.0) - std::max(begin, static_cast<double>(i));
        if (covered > 0.0) {
            out.emplace_back(i, covered / scale);
        }
    }
    return out;
}

EmissionLevel next_level(const EmissionLevel& above)
{
    EmissionLevel out;
    out.width = std::max(above.width / 2, 1U);
    out.height = std::max(above.height / 2, 1U);
    out.texels.assign(static_cast<std::size_t>(out.width) * out.height, std::array<float, 3>{});
    for (uint32_t y = 0; y < out.height; ++y) {
        const auto rows = footprint(y, above.height, out.height);
        for (uint32_t x = 0; x < out.width; ++x) {
            const auto columns = footprint(x, above.width, out.width);
            std::array<double, 3> sum{};
            for (const auto& [row, row_share] : rows) {
                for (const auto& [column, column_share] : columns) {
                    const std::array<float, 3>& texel =
                        core::at(above.texels, (static_cast<std::size_t>(row) * above.width) + column);
                    for (std::size_t k = 0; k < 3; ++k) {
                        core::at(sum, k) += row_share * column_share * static_cast<double>(core::at(texel, k));
                    }
                }
            }
            std::array<float, 3>& made = core::at(out.texels, (static_cast<std::size_t>(y) * out.width) + x);
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(made, k) = static_cast<float>(core::at(sum, k));
            }
        }
    }
    return out;
}

} // namespace

std::array<float, 3> emission_texel(const std::array<uint8_t, 4>& texel, uint32_t code)
{
    const std::array<float, 3> linear{linear_from_display(static_cast<float>(std::get<0>(texel)) * kByte),
                                      linear_from_display(static_cast<float>(std::get<1>(texel)) * kByte),
                                      linear_from_display(static_cast<float>(std::get<2>(texel)) * kByte)};
    const float alpha = static_cast<float>(std::get<3>(texel)) * kByte;
    return lamp_texel_coded(linear, alpha, code) ? linear : std::array<float, 3>{};
}

std::vector<EmissionLevel> emission_map(const texel::Image& image, uint32_t code)
{
    std::vector<EmissionLevel> levels;
    EmissionLevel first;
    if (image.empty() || image.width == 0 || image.height == 0 ||
        image.texels.size() < static_cast<std::size_t>(image.width) * image.height) {
        first.width = 1;
        first.height = 1;
        first.texels.push_back(emission_texel({255, 255, 255, 255}, code));
    } else {
        first.width = image.width;
        first.height = image.height;
        first.texels.reserve(static_cast<std::size_t>(image.width) * image.height);
        for (std::size_t i = 0; i < static_cast<std::size_t>(image.width) * image.height; ++i) {
            first.texels.push_back(emission_texel(core::at(image.texels, i), code));
        }
    }
    levels.push_back(std::move(first));
    while (levels.back().width > 1 || levels.back().height > 1) {
        levels.push_back(next_level(levels.back()));
    }
    return levels;
}

float emission_splat_share(float drawn_pixels)
{
    // (log-linear between the two areas: 1 at kSplatWholeAtMost, 0 at kSplatNoneAtLeast)
    if (!(drawn_pixels > kSplatWholeAtMost)) {
        return 1.0F;
    }
    return std::clamp(std::log2(kSplatNoneAtLeast / drawn_pixels) / std::log2(kSplatNoneAtLeast / kSplatWholeAtMost), 0.0F,
                      1.0F);
}

const char* emission_splat_glsl()
{
    static_assert(kSplatWholeAtMost == 2.0F && kSplatNoneAtLeast == 8.0F, "the GLSL twin's constants");
    return "// (round SUBPIX - engine/gfx/rt_emission_map.h emission_splat_share's twin)\n"
           "float emission_splat_share(float drawn_pixels)\n{\n"
           "    if (!(drawn_pixels > 2.0)) {\n        return 1.0;\n    }\n"
           "    return clamp(log2(8.0 / drawn_pixels) / log2(8.0 / 2.0), 0.0, 1.0);\n}\n";
}

std::array<float, 3> emission_mean(const EmissionLevel& level)
{
    std::array<double, 3> sum{};
    for (const std::array<float, 3>& texel : level.texels) {
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(sum, k) += static_cast<double>(core::at(texel, k));
        }
    }
    const double count = std::max<double>(static_cast<double>(level.texels.size()), 1.0);
    return {static_cast<float>(std::get<0>(sum) / count), static_cast<float>(std::get<1>(sum) / count),
            static_cast<float>(std::get<2>(sum) / count)};
}

EmissionArea::EmissionArea(const EmissionLevel& level)
{
    const std::size_t count = static_cast<std::size_t>(level.width) * level.height;
    if (count == 0 || level.texels.size() < count) {
        return;
    }
    width_ = level.width;
    height_ = level.height;
    whole_ = emission_mean(level);
    before_.reserve((static_cast<std::size_t>(width_) + 1) * height_);
    for (uint32_t y = 0; y < height_; ++y) {
        Sum sum{};
        before_.push_back(sum);
        for (uint32_t x = 0; x < width_; ++x) {
            const std::array<float, 3>& texel = core::at(level.texels, (static_cast<std::size_t>(y) * width_) + x);
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(sum, k) += static_cast<double>(core::at(texel, k));
            }
            before_.push_back(sum);
        }
    }
}

EmissionArea::Sum EmissionArea::up_to(uint32_t row, double u) const
{
    const double repeats = std::floor(u);
    const double texels = (u - repeats) * static_cast<double>(width_);
    const uint32_t x = std::min(static_cast<uint32_t>(texels), width_ - 1);
    const double into = texels - static_cast<double>(x);
    const std::size_t first = static_cast<std::size_t>(row) * (static_cast<std::size_t>(width_) + 1);
    const Sum& here = core::at(before_, first + x);
    const Sum& next = core::at(before_, first + x + 1);
    const Sum& whole = core::at(before_, first + width_);
    Sum out{};
    for (std::size_t k = 0; k < 3; ++k) {
        const double part = core::at(here, k) + (into * (core::at(next, k) - core::at(here, k)));
        core::at(out, k) = ((repeats * core::at(whole, k)) + part) / static_cast<double>(width_);
    }
    return out;
}

EmissionArea::Sum EmissionArea::mean_of_points(const std::array<std::array<double, 2>, 3>& at) const
{
    const auto& [p, q, r] = at;
    double longest = 0.0; // (texels)
    for (const auto& [from, to] : {std::pair{p, q}, std::pair{q, r}, std::pair{r, p}}) {
        longest = std::max({longest, std::fabs(to[0] - from[0]) * static_cast<double>(width_),
                            std::fabs(to[1] - from[1]) * static_cast<double>(height_)});
    }
    constexpr double kFewest = 8.0;
    constexpr double kMost = 512.0;
    const auto side = static_cast<uint32_t>(std::clamp(std::ceil(longest * 2.0), kFewest, kMost));
    Sum sum{};
    for (uint32_t i = 0; i < side; ++i) {
        for (uint32_t j = 0; i + j < side; ++j) {
            const double b = (static_cast<double>(i) + (1.0 / 3.0)) / static_cast<double>(side);
            const double c = (static_cast<double>(j) + (1.0 / 3.0)) / static_cast<double>(side);
            const double a = 1.0 - b - c;
            const double u = (a * p[0]) + (b * q[0]) + (c * r[0]);
            const double v = (a * p[1]) + (b * q[1]) + (c * r[1]);
            const auto x = std::min(static_cast<uint32_t>((u - std::floor(u)) * static_cast<double>(width_)), width_ - 1);
            const auto y = std::min(static_cast<uint32_t>((v - std::floor(v)) * static_cast<double>(height_)), height_ - 1);
            const std::size_t texel = (static_cast<std::size_t>(y) * (static_cast<std::size_t>(width_) + 1)) + x;
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(sum, k) += core::at(core::at(before_, texel + 1), k) - core::at(core::at(before_, texel), k);
            }
        }
    }
    const double count = 0.5 * static_cast<double>(side) * (static_cast<double>(side) + 1.0);
    for (double& channel : sum) {
        channel /= count;
    }
    return sum;
}

std::array<float, 3> EmissionArea::mean_over(const std::array<std::array<float, 2>, 3>& uvs) const
{
    constexpr double kFarthest = 65536.0; // (texture sizes from 0: past it a float holds no place within a texel)
    std::array<std::array<double, 2>, 3> at{};
    for (std::size_t k = 0; k < 3; ++k) {
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const auto value = static_cast<double>(core::at(core::at(uvs, k), axis));
            if (!(std::fabs(value) < kFarthest)) {
                return whole_;
            }
            core::at(core::at(at, k), axis) = value;
        }
    }
    if (before_.empty()) {
        return whole_;
    }
    std::ranges::sort(at, {}, [](const std::array<double, 2>& p) { return p[1]; });
    const auto& [low, middle, high] = at;
    const auto rows = static_cast<double>(height_);
    // (the triangle's width where it is widest - at the middle corner - and its height, in texels)
    const double tall = high[1] - low[1];
    const double long_side = tall > 0.0 ? low[0] + ((high[0] - low[0]) * (middle[1] - low[1]) / tall) : low[0];
    const double wide = std::fabs(middle[0] - long_side);
    constexpr double kLeastTexels = 1.0e-3;
    Sum sum{};
    double area = 0.0;
    if (tall * rows > kLeastTexels && wide * static_cast<double>(width_) > kLeastTexels) {
        // Each row of texels it crosses, in strips that end at the middle corner: a strip's span at its mid height.
        constexpr uint32_t kStrips = 4;
        const auto strip = [&](double from, double to, uint32_t row) {
            for (uint32_t s = 0; s < kStrips; ++s) {
                const double step = (to - from) / static_cast<double>(kStrips);
                const double v = from + ((static_cast<double>(s) + 0.5) * step);
                const double one = low[0] + ((high[0] - low[0]) * (v - low[1]) / tall);
                const double other = v < middle[1]
                                         ? low[0] + ((middle[0] - low[0]) * (v - low[1]) / (middle[1] - low[1]))
                                         : middle[0] + ((high[0] - middle[0]) * (v - middle[1]) / (high[1] - middle[1]));
                const Sum begin = up_to(row, std::min(one, other));
                const Sum end = up_to(row, std::max(one, other));
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(sum, k) += (core::at(end, k) - core::at(begin, k)) * step;
                }
                area += std::fabs(other - one) * step;
            }
        };
        const auto last = static_cast<int64_t>(std::ceil(high[1] * rows));
        for (auto r = static_cast<int64_t>(std::floor(low[1] * rows)); r < last; ++r) {
            const double from = std::max(static_cast<double>(r) / rows, low[1]);
            const double to = std::min(static_cast<double>(r + 1) / rows, high[1]);
            const auto tall_texels = static_cast<int64_t>(height_);
            const auto row = static_cast<uint32_t>(((r % tall_texels) + tall_texels) % tall_texels);
            const double split = std::clamp(middle[1], from, to);
            if (split > from) {
                strip(from, split, row);
            }
            if (to > split) {
                strip(split, to, row);
            }
        }
    }
    if (area > 0.0) {
        for (double& channel : sum) {
            channel /= area;
        }
    } else {
        sum = mean_of_points(at);
    }
    return {static_cast<float>(std::get<0>(sum)), static_cast<float>(std::get<1>(sum)), static_cast<float>(std::get<2>(sum))};
}

// (round SUBPIX) An emission map's levels as a texture of the Gpu's: four halves a texel (R G B, 1), every level written.
GpuTexture* emission_map_texture(Gpu& gpu, const std::vector<EmissionLevel>& levels)
{
    if (levels.empty()) {
        return nullptr;
    }
    GpuTexture* texture = nullptr;
    const GpuTextureDesc desc{.width = levels.front().width,
                              .height = levels.front().height,
                              .levels = static_cast<uint32_t>(levels.size()),
                              .usage = 0,
                              .format = gpu_value::kFormatA16B16G16R16F,
                              .pool = gpu_value::kPoolManaged};
    if (gpu.create_texture(desc, &texture) != gpu_value::kResultOk || texture == nullptr) {
        return nullptr;
    }
    constexpr std::size_t kHalves = 4;
    const uint16_t one = to_half(1.0F);
    for (std::size_t level = 0; level < levels.size(); ++level) {
        const EmissionLevel& made = core::at(levels, level);
        GpuLockedRect locked;
        if (gpu.lock_texture(texture, static_cast<uint32_t>(level), &locked, nullptr, 0) != gpu_value::kResultOk ||
            locked.bits == nullptr || locked.pitch <= 0) {
            gpu.release_texture(texture);
            return nullptr;
        }
        auto* const bytes = static_cast<uint8_t*>(locked.bits);
        std::vector<uint16_t> row(static_cast<std::size_t>(made.width) * kHalves);
        for (uint32_t y = 0; y < made.height; ++y) {
            for (uint32_t x = 0; x < made.width; ++x) {
                const std::array<float, 3>& texel = core::at(made.texels, (static_cast<std::size_t>(y) * made.width) + x);
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(row, (x * kHalves) + k) = to_half(core::at(texel, k));
                }
                core::at(row, (x * kHalves) + 3) = one;
            }
            std::memcpy(bytes + (static_cast<std::size_t>(y) * static_cast<uint32_t>(locked.pitch)), row.data(),
                        row.size() * sizeof(uint16_t));
        }
        gpu.unlock_texture(texture, static_cast<uint32_t>(level));
    }
    return texture;
}

} // namespace render::rt
