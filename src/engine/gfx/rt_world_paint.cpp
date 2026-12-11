#include "engine/gfx/rt_world_paint.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_display.h"

// NOT ORIGINAL - (round WORLDPAINT) the world's paint rule: rt_world_paint.h.
namespace render::rt {

namespace {

constexpr float kWhite = 1.0F / 3.0F;
constexpr float kLumaRed = 0.2126F; // Rec. 709 luminance
constexpr float kLumaGreen = 0.7152F;
constexpr float kLumaBlue = 0.0722F;
constexpr float kDegrees = 57.29577951308232F;
constexpr uint32_t kByteMask = 0xFFU;
constexpr float kByte = 1.0F / 255.0F;

std::array<float, 3> bytes_of(uint32_t colour)
{
    return {static_cast<float>((colour >> 16U) & kByteMask), static_cast<float>((colour >> 8U) & kByteMask),
            static_cast<float>(colour & kByteMask)};
}

float largest(const std::array<float, 3>& c) { return std::max({c[0], c[1], c[2]}); }

struct Bounds {
    std::array<float, 3> least{};
    std::array<float, 3> most{};
};

bool within(const Bounds& b, const std::array<float, 3>& p, float margin)
{
    for (std::size_t k = 0; k < 3; ++k) {
        if (p[k] < b.least[k] - margin || p[k] > b.most[k] + margin) {
            return false;
        }
    }
    return true;
}

float box_distance(const Bounds& b, const std::array<float, 3>& p)
{
    float sum = 0.0F;
    for (std::size_t k = 0; k < 3; ++k) {
        const float d = std::max({b.least[k] - p[k], 0.0F, p[k] - b.most[k]});
        sum += d * d;
    }
    return std::sqrt(sum);
}

struct UnionFind {
    std::vector<uint32_t> parent;
    explicit UnionFind(std::size_t count) : parent(count) { std::iota(parent.begin(), parent.end(), 0U); }
    uint32_t find(uint32_t x)
    {
        while (core::at(parent, x) != x) {
            core::at(parent, x) = core::at(parent, core::at(parent, x));
            x = core::at(parent, x);
        }
        return x;
    }
    void join(uint32_t a, uint32_t b) { core::at(parent, find(a)) = find(b); }
};

// A vertex of the level for the surroundings: where it is, its chromaticity, its material.
struct AroundVertex {
    std::array<float, 3> at{};
    PaintChroma chroma{};
    uint32_t material = 0;
};

struct CellKey {
    int32_t x = 0;
    int32_t y = 0;
    int32_t z = 0;
    bool operator==(const CellKey&) const = default;
};
struct CellHash {
    std::size_t operator()(const CellKey& k) const
    {
        return (static_cast<std::size_t>(static_cast<uint32_t>(k.x)) * 73856093U) ^
               (static_cast<std::size_t>(static_cast<uint32_t>(k.y)) * 19349663U) ^
               (static_cast<std::size_t>(static_cast<uint32_t>(k.z)) * 83492791U);
    }
};
CellKey cell_of(const std::array<float, 3>& p, float size)
{
    return {static_cast<int32_t>(std::floor(p[0] / size)), static_cast<int32_t>(std::floor(p[1] / size)),
            static_cast<int32_t>(std::floor(p[2] / size))};
}

// The angle (degrees) between two chromaticities' directions from white.
float hue_angle(const PaintChroma& a, const PaintChroma& b)
{
    const float ax = a[0] - kWhite;
    const float ay = a[1] - kWhite;
    const float bx = b[0] - kWhite;
    const float by = b[1] - kWhite;
    const float la = std::hypot(ax, ay);
    const float lb = std::hypot(bx, by);
    if (!(la > 0.0F) || !(lb > 0.0F)) {
        return 180.0F;
    }
    return std::acos(std::clamp(((ax * bx) + (ay * by)) / (la * lb), -1.0F, 1.0F)) * kDegrees;
}

std::array<float, 3> minus(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
std::array<float, 3> cross(const std::array<float, 3>& a, const std::array<float, 3>& b)
{
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}
float length(const std::array<float, 3>& a) { return std::sqrt((a[0] * a[0]) + (a[1] * a[1]) + (a[2] * a[2])); }

// (round WORLDPAINT2) The level's water surfaces by where they are over the ground (x, z cells of kPaintSurroundings):
// whether a point lies under one - a water triangle straight above it, higher there by more than kPaintWaterGap.
class WaterAbove {
public:
    void add(const std::array<float, 3>& a, const std::array<float, 3>& b, const std::array<float, 3>& c)
    {
        const float area = ((b[0] - a[0]) * (c[2] - a[2])) - ((c[0] - a[0]) * (b[2] - a[2]));
        const std::array<float, 3> n = cross(minus(b, a), minus(c, a));
        const float twice_area = length(n);
        if (!(std::fabs(area) > kLeastArea) || !(std::fabs(n[1]) >= kPaintWaterFacingUp * twice_area)) {
            return; // (not facing up: a waterfall's face, a dome's side - no water over anything)
        }
        const auto index = static_cast<uint32_t>(triangles_.size());
        triangles_.push_back({a, b, c});
        const int32_t x0 = cell(std::min({a[0], b[0], c[0]}));
        const int32_t x1 = cell(std::max({a[0], b[0], c[0]}));
        const int32_t z0 = cell(std::min({a[2], b[2], c[2]}));
        const int32_t z1 = cell(std::max({a[2], b[2], c[2]}));
        for (int32_t x = x0; x <= x1; ++x) {
            for (int32_t z = z0; z <= z1; ++z) {
                cells_[{x, 0, z}].push_back(index);
            }
        }
    }
    [[nodiscard]] bool empty() const { return triangles_.empty(); }
    [[nodiscard]] bool under(const std::array<float, 3>& p) const
    {
        const auto at = cells_.find({cell(p[0]), 0, cell(p[2])});
        if (at == cells_.end()) {
            return false;
        }
        for (const uint32_t index : at->second) {
            const std::array<std::array<float, 3>, 3>& t = core::at(triangles_, index);
            // barycentric in the ground plane (x, z); the water's height there
            const float d = ((t[1][0] - t[0][0]) * (t[2][2] - t[0][2])) - ((t[2][0] - t[0][0]) * (t[1][2] - t[0][2]));
            const float u = (((p[0] - t[0][0]) * (t[2][2] - t[0][2])) - ((t[2][0] - t[0][0]) * (p[2] - t[0][2]))) / d;
            const float v = (((t[1][0] - t[0][0]) * (p[2] - t[0][2])) - ((p[0] - t[0][0]) * (t[1][2] - t[0][2]))) / d;
            if (u < 0.0F || v < 0.0F || u + v > 1.0F) {
                continue;
            }
            const float height = t[0][1] + (u * (t[1][1] - t[0][1])) + (v * (t[2][1] - t[0][1]));
            if (height > p[1] + kPaintWaterGap && height <= p[1] + kPaintWaterDepth) {
                return true;
            }
        }
        return false;
    }

private:
    static constexpr float kLeastArea = 1.0e-3F;
    static int32_t cell(float v) { return static_cast<int32_t>(std::floor(v / kPaintSurroundings)); }
    std::vector<std::array<std::array<float, 3>, 3>> triangles_;
    std::unordered_map<CellKey, std::vector<uint32_t>, CellHash> cells_;
};

} // namespace

bool paint_chroma(const std::array<float, 3>& rgb, PaintChroma* out)
{
    const float most = largest(rgb);
    if (!(most > 0.0F)) {
        *out = {kWhite, kWhite};
        return false;
    }
    const std::array<float, 3> linear{linear_from_display(rgb[0] / most), linear_from_display(rgb[1] / most),
                                      linear_from_display(rgb[2] / most)};
    *out = paint_chroma_of_linear(linear);
    return true;
}

PaintChroma paint_chroma_of_linear(const std::array<float, 3>& linear)
{
    const float sum = linear[0] + linear[1] + linear[2];
    if (!(sum > 0.0F)) {
        return {kWhite, kWhite};
    }
    return {linear[0] / sum, linear[1] / sum};
}

float paint_distance(const PaintChroma& a, const PaintChroma& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

float paint_texture_chroma(std::span<const std::array<uint8_t, 3>> texels)
{
    double sum = 0.0;
    double weights = 0.0;
    for (const auto& t : texels) {
        const std::array<float, 3> c{static_cast<float>(t[0]), static_cast<float>(t[1]), static_cast<float>(t[2])};
        PaintChroma chroma{};
        if (!paint_chroma(c, &chroma)) {
            continue;
        }
        const double w = (kLumaRed * linear_from_display(c[0] * kByte)) + (kLumaGreen * linear_from_display(c[1] * kByte)) +
                         (kLumaBlue * linear_from_display(c[2] * kByte));
        sum += paint_distance(chroma, {kWhite, kWhite}) * w;
        weights += w;
    }
    return weights > 0.0 ? static_cast<float>(sum / weights) : 0.0F;
}

std::array<float, 3> paint_texel(const std::array<float, 3>& texel, const std::array<float, 3>& cd)
{
    const float most = largest(cd);
    if (!(most > 0.0F)) {
        return texel;
    }
    const std::array<float, 3> paint{linear_from_display(cd[0] / most), linear_from_display(cd[1] / most),
                                     linear_from_display(cd[2] / most)};
    const float luma = (kLumaRed * paint[0]) + (kLumaGreen * paint[1]) + (kLumaBlue * paint[2]);
    if (!(luma > 0.0F)) {
        return texel;
    }
    std::array<float, 3> painted{texel[0] * paint[0] / luma, texel[1] * paint[1] / luma, texel[2] * paint[2] / luma};
    const float top = largest(painted);
    if (top > 1.0F) {
        for (float& c : painted) {
            c /= top;
        }
    }
    return painted;
}

void decide_world_paint(std::span<const PaintMesh> meshes, std::span<const PaintLamp> lamps,
                        std::vector<std::vector<uint8_t>>* out, std::vector<PaintRegion>* regions)
{
    out->assign(meshes.size(), {});
    if (regions != nullptr) {
        regions->clear();
    }
    // every vertex's chromaticity (known: bright enough to have a hue), a mesh at a time
    std::vector<std::vector<PaintChroma>> chroma(meshes.size());
    std::vector<std::vector<uint8_t>> known(meshes.size());
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const PaintMesh& mesh = core::at(meshes, mi);
        const std::size_t count = std::min(mesh.positions.size(), mesh.colours.size());
        core::at(chroma, mi).assign(count, PaintChroma{kWhite, kWhite});
        core::at(known, mi).assign(count, 0);
        for (std::size_t vi = 0; vi < count; ++vi) {
            const std::array<float, 3> c = bytes_of(core::at(mesh.colours, vi));
            if (largest(c) >= kPaintLeastByte && paint_chroma(c, &core::at(core::at(chroma, mi), vi))) {
                core::at(core::at(known, mi), vi) = 1;
            }
        }
    }
    // the surroundings: every known vertex of the level in cells of kPaintSurroundings
    std::unordered_map<CellKey, std::vector<AroundVertex>, CellHash> cells;
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const PaintMesh& mesh = core::at(meshes, mi);
        for (std::size_t vi = 0; vi < core::at(known, mi).size(); ++vi) {
            if (core::at(core::at(known, mi), vi) != 0) {
                const std::array<float, 3>& p = core::at(mesh.positions, vi);
                cells[cell_of(p, kPaintSurroundings)].push_back(
                    {.at = p, .chroma = core::at(core::at(chroma, mi), vi), .material = mesh.material});
            }
        }
    }
    WaterAbove water;
    for (const PaintMesh& mesh : meshes) {
        if (!mesh.water) {
            continue;
        }
        for (const std::array<uint32_t, 3>& t : mesh.triangles) {
            if (t[0] < mesh.positions.size() && t[1] < mesh.positions.size() && t[2] < mesh.positions.size()) {
                water.add(core::at(mesh.positions, t[0]), core::at(mesh.positions, t[1]), core::at(mesh.positions, t[2]));
            }
        }
    }
    std::vector<PaintChroma> lamp_chroma;
    lamp_chroma.reserve(lamps.size());
    for (const PaintLamp& lamp : lamps) {
        lamp_chroma.push_back(paint_chroma_of_linear(lamp.linear));
    }
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const PaintMesh& mesh = core::at(meshes, mi);
        const std::size_t count = core::at(known, mi).size();
        std::vector<uint8_t>& paint = core::at(*out, mi);
        if (count == 0 || mesh.water || !mesh.surface || !mesh.textured_known || mesh.texture_chroma > kPaintTextureMostChroma) {
            continue;
        }
        const std::vector<PaintChroma>& colour = core::at(chroma, mi);
        const std::vector<uint8_t>& bright = core::at(known, mi);
        // the regions: a triangle's corners joined; corners at the same place whose colours are one paint (or one too dark
        // to tell) joined
        UnionFind joined(count);
        std::vector<uint8_t> used(count, 0);
        for (const std::array<uint32_t, 3>& t : mesh.triangles) {
            if (t[0] >= count || t[1] >= count || t[2] >= count || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
                continue; // (a strip's joining triangle: no face)
            }
            joined.join(t[0], t[1]);
            joined.join(t[1], t[2]);
            core::at(used, t[0]) = core::at(used, t[1]) = core::at(used, t[2]) = 1;
        }
        std::unordered_map<CellKey, std::vector<uint32_t>, CellHash> places;
        for (uint32_t vi = 0; vi < count; ++vi) {
            if (core::at(used, vi) == 0) {
                continue;
            }
            std::vector<uint32_t>& same = places[cell_of(core::at(mesh.positions, vi), kPaintWeld)];
            for (const uint32_t other : same) {
                const bool dark = core::at(bright, vi) == 0 || core::at(bright, other) == 0;
                if (dark || paint_distance(core::at(colour, vi), core::at(colour, other)) <= kPaintSameColour) {
                    joined.join(vi, other);
                }
            }
            same.push_back(vi);
        }
        std::unordered_map<uint32_t, std::size_t> region_of;
        std::vector<PaintRegion> found;
        for (uint32_t vi = 0; vi < count; ++vi) {
            if (core::at(used, vi) == 0) {
                continue;
            }
            const uint32_t root = joined.find(vi);
            const auto [at, made] = region_of.try_emplace(root, found.size());
            if (made) {
                found.push_back({.mesh = mi});
            }
            core::at(found, at->second).vertices.push_back(vi);
        }
        // each region's largest triangle: where a camera looks at it (PaintRegion::aim)
        std::vector<float> largest_area(found.size(), 0.0F);
        for (const std::array<uint32_t, 3>& t : mesh.triangles) {
            if (t[0] >= count || t[1] >= count || t[2] >= count || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
                continue;
            }
            const std::size_t ri = region_of.at(joined.find(t[0]));
            const std::array<float, 3>& a = core::at(mesh.positions, t[0]);
            const std::array<float, 3>& b = core::at(mesh.positions, t[1]);
            const std::array<float, 3>& c = core::at(mesh.positions, t[2]);
            const std::array<float, 3> n = cross(minus(b, a), minus(c, a));
            const float twice_area = length(n);
            if (!(twice_area > core::at(largest_area, ri))) {
                continue;
            }
            core::at(largest_area, ri) = twice_area;
            PaintRegion& region = core::at(found, ri);
            const float perimeter = length(minus(b, a)) + length(minus(c, b)) + length(minus(a, c));
            region.aim = {(a[0] + b[0] + c[0]) / 3.0F, (a[1] + b[1] + c[1]) / 3.0F, (a[2] + b[2] + c[2]) / 3.0F};
            region.aim_normal = {n[0] / twice_area, n[1] / twice_area, n[2] / twice_area};
            region.aim_radius = perimeter > 0.0F ? twice_area / perimeter : 0.0F;
        }
        for (PaintRegion& region : found) {
            Bounds bounds{.least = core::at(mesh.positions, region.vertices.front()),
                          .most = core::at(mesh.positions, region.vertices.front())};
            double r = 0.0;
            double g = 0.0;
            double weights = 0.0;
            std::array<double, 3> bytes{};
            for (const uint32_t vi : region.vertices) {
                const std::array<float, 3>& p = core::at(mesh.positions, vi);
                for (std::size_t k = 0; k < 3; ++k) {
                    bounds.least[k] = std::min(bounds.least[k], p[k]);
                    bounds.most[k] = std::max(bounds.most[k], p[k]);
                }
                const std::array<float, 3> c = bytes_of(core::at(mesh.colours, vi));
                for (std::size_t k = 0; k < 3; ++k) {
                    bytes[k] += c[k];
                }
                if (core::at(bright, vi) != 0) {
                    const double w = largest(c);
                    r += core::at(colour, vi)[0] * w;
                    g += core::at(colour, vi)[1] * w;
                    weights += w;
                }
            }
            region.least = bounds.least;
            region.most = bounds.most;
            for (std::size_t k = 0; k < 3; ++k) {
                region.mean_bytes[k] = static_cast<float>(bytes[k] / static_cast<double>(region.vertices.size()));
            }
            if (!(weights > 0.0)) {
                continue; // (no corner bright enough to have a hue: can't tell - light)
            }
            region.mean = {static_cast<float>(r / weights), static_cast<float>(g / weights)};
            for (const uint32_t vi : region.vertices) {
                if (core::at(bright, vi) != 0) {
                    region.spread = std::max(region.spread, paint_distance(core::at(colour, vi), region.mean));
                }
            }
            region.saturation = paint_distance(region.mean, {kWhite, kWhite});
            if (region.spread > kPaintSameColour || region.saturation < kPaintLeastSaturation) {
                continue;
            }
            // rare around it: the other materials' vertices within kPaintSurroundings of its bounds, not touching it
            std::size_t around = 0;
            std::size_t alike = 0;
            const CellKey from = cell_of(bounds.least, kPaintSurroundings);
            const CellKey to = cell_of(bounds.most, kPaintSurroundings);
            for (int32_t x = from.x - 1; x <= to.x + 1; ++x) {
                for (int32_t y = from.y - 1; y <= to.y + 1; ++y) {
                    for (int32_t z = from.z - 1; z <= to.z + 1; ++z) {
                        const auto cell = cells.find({x, y, z});
                        if (cell == cells.end()) {
                            continue;
                        }
                        for (const AroundVertex& v : cell->second) {
                            if (v.material == mesh.material || !within(bounds, v.at, kPaintSurroundings) ||
                                within(bounds, v.at, kPaintTouch)) {
                                continue;
                            }
                            ++around;
                            alike += paint_distance(v.chroma, region.mean) <= kPaintSameColour ? 1U : 0U;
                        }
                    }
                }
            }
            region.share = around > 0 ? static_cast<float>(static_cast<double>(alike) / static_cast<double>(around)) : 0.0F;
            // a lamp's light: a coloured lamp near, of its hue - not its own fixture
            for (std::size_t li = 0; li < lamps.size() && !region.lamp_lit; ++li) {
                const PaintChroma& lc = core::at(lamp_chroma, li);
                if (paint_distance(lc, {kWhite, kWhite}) < kPaintLampLeastSaturation ||
                    hue_angle(lc, region.mean) > kPaintLampHue) {
                    continue;
                }
                float nearest = INFINITY;
                bool fixture = false;
                for (const std::array<float, 3>& p : core::at(lamps, li).points) {
                    fixture = fixture || within(bounds, p, kPaintTouch);
                    nearest = std::min(nearest, box_distance(bounds, p));
                }
                region.lamp_lit = !fixture && nearest <= kPaintLampReach;
            }
            // in water: at least half its corners under the level's water
            if (!water.empty()) {
                std::size_t under = 0;
                for (const uint32_t vi : region.vertices) {
                    under += water.under(core::at(mesh.positions, vi)) ? 1U : 0U;
                }
                region.in_water = 2 * under >= region.vertices.size();
            }
            region.paint = region.share < kPaintRareShare && !region.lamp_lit && !region.in_water;
            if (region.paint) {
                if (paint.empty()) {
                    paint.assign(count, 0);
                }
                for (const uint32_t vi : region.vertices) {
                    core::at(paint, vi) = 1;
                }
            }
            if (regions != nullptr) {
                regions->push_back(region);
            }
        }
    }
}

} // namespace render::rt
