// NOT ORIGINAL - a level's relit data: see relit_data.h.
#include "engine/gfx/draft/relit_data.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"

namespace render::rt {

namespace {

constexpr uint64_t kFnvBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr std::size_t kVertexHalves = 11; // sun_baked, sky, bounce 3, tint 3, lamp 3
constexpr uint32_t kMostLamps = 1U << 20U;   // a level's lamps at most this many
constexpr uint32_t kMostVertices = 1U << 24U; // a mesh at most this many vertices
constexpr uint32_t kMostLinksPerVertex = 64U; // (round A3) a vertex's lamps at most this many on average
// (half floats)
constexpr uint32_t kFloatSign = 0x80000000U;
constexpr uint32_t kFloatAbs = 0x7FFFFFFFU;
constexpr uint32_t kFloatExpShift = 23;
constexpr uint32_t kFloatMantissa = 0x007FFFFFU;
constexpr int kFloatBias = 127;
constexpr int kHalfBias = 15;
constexpr int kHalfMaxExp = 30;
constexpr uint32_t kHalfMantissaBits = 10;
constexpr uint32_t kHalfMantissa = 0x3FFU;
constexpr uint32_t kHalfSignShift = 16;
constexpr uint16_t kHalfLargest = 0x7BFFU;
constexpr uint16_t kHalfSign = 0x8000U;
constexpr uint32_t kHalfExpMask = 0x1FU;
constexpr uint32_t kMantissaDrop = kFloatExpShift - kHalfMantissaBits; // 13

uint64_t fnv_bytes(uint64_t hash, std::span<const uint8_t> bytes)
{
    for (const uint8_t byte : bytes) {
        hash = (hash ^ byte) * kFnvPrime;
    }
    return hash;
}

template <typename T>
uint64_t fnv_value(uint64_t hash, const T& value)
{
    std::array<uint8_t, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(T));
    return fnv_bytes(hash, bytes);
}

class Writer {
public:
    template <typename T>
    void put(const T& value)
    {
        std::array<char, sizeof(T)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(T));
        text_.append(bytes.data(), bytes.size());
    }
    void put3(const std::array<float, 3>& value)
    {
        for (const float part : value) {
            put(part);
        }
    }
    void half(float value) { put(to_half(value)); }
    void half3(const Rgbf& value)
    {
        for (const float part : value) {
            half(part);
        }
    }
    [[nodiscard]] std::string& text() { return text_; }

private:
    std::string text_;
};

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}
    template <typename T>
    bool get(T* value)
    {
        if (at_ + sizeof(T) > text_.size()) {
            return false;
        }
        std::memcpy(value, text_.substr(at_, sizeof(T)).data(), sizeof(T));
        at_ += sizeof(T);
        return true;
    }
    bool get3(std::array<float, 3>* value)
    {
        return get(&std::get<0>(*value)) && get(&std::get<1>(*value)) && get(&std::get<2>(*value));
    }
    bool half(float* value)
    {
        uint16_t bits = 0;
        if (!get(&bits)) {
            return false;
        }
        *value = from_half(bits);
        return true;
    }
    bool half3(Rgbf* value)
    {
        return half(&std::get<0>(*value)) && half(&std::get<1>(*value)) && half(&std::get<2>(*value));
    }
    [[nodiscard]] bool done() const { return at_ == text_.size(); }

private:
    std::string_view text_;
    std::size_t at_ = 0;
};

// (round S) A file's recorded sun radius is this game's (the bake's exact constant written as a float: equal, but
// compared with room for the float's rounding)
bool same_sun(float radius) { return std::abs(radius - kRelitSunRadiusDegrees) < 1e-4F; }

} // namespace

const char* relit_verdict_name(RelitVerdict verdict)
{
    switch (verdict) {
    case RelitVerdict::kRelit:
        return "relit";
    case RelitVerdict::kRelitSunless:
        return "relit (no sun in the bake)";
    case RelitVerdict::kNoModel:
        return "the bake couldn't be taken apart";
    }
    return "?";
}

uint16_t to_half(float value)
{
    const auto bits = std::bit_cast<uint32_t>(value);
    const auto sign = static_cast<uint16_t>((bits & kFloatSign) >> kHalfSignShift);
    const uint32_t magnitude = bits & kFloatAbs;
    if (!std::isfinite(value)) {
        return static_cast<uint16_t>(sign | kHalfLargest); // (no infinities or NaNs kept: the largest)
    }
    const int exponent = static_cast<int>(magnitude >> kFloatExpShift) - kFloatBias + kHalfBias;
    if (exponent > kHalfMaxExp) {
        return static_cast<uint16_t>(sign | kHalfLargest);
    }
    if (exponent <= 0) {
        // a subnormal half (or 0): the mantissa with its leading 1, shifted down, rounded to nearest even
        if (exponent < -static_cast<int>(kHalfMantissaBits)) {
            return sign;
        }
        const uint32_t mantissa = (magnitude & kFloatMantissa) | (kFloatMantissa + 1);
        const auto shift = static_cast<uint32_t>(kMantissaDrop + 1 - exponent);
        uint32_t half = mantissa >> shift;
        const uint32_t rest = mantissa & ((1U << shift) - 1);
        const uint32_t halfway = 1U << (shift - 1);
        if (rest > halfway || (rest == halfway && (half & 1U) != 0)) {
            ++half;
        }
        return static_cast<uint16_t>(sign | half);
    }
    uint32_t half = (static_cast<uint32_t>(exponent) << kHalfMantissaBits) | ((magnitude & kFloatMantissa) >> kMantissaDrop);
    const uint32_t rest = magnitude & ((1U << kMantissaDrop) - 1);
    const uint32_t halfway = 1U << (kMantissaDrop - 1);
    if (rest > halfway || (rest == halfway && (half & 1U) != 0)) {
        ++half; // (a carry into the exponent is right; past the largest it is held)
    }
    return static_cast<uint16_t>(sign | std::min<uint32_t>(half, kHalfLargest));
}

float from_half(uint16_t half)
{
    const uint32_t sign = (static_cast<uint32_t>(half) & kHalfSign) << kHalfSignShift;
    const uint32_t exponent = (static_cast<uint32_t>(half) >> kHalfMantissaBits) & kHalfExpMask;
    const uint32_t mantissa = static_cast<uint32_t>(half) & kHalfMantissa;
    if (exponent == 0) {
        const float value = std::ldexp(static_cast<float>(mantissa), 1 - kHalfBias - static_cast<int>(kHalfMantissaBits));
        return sign != 0 ? -value : value;
    }
    const uint32_t bits = sign | ((exponent + static_cast<uint32_t>(kFloatBias - kHalfBias)) << kFloatExpShift) |
                          (mantissa << kMantissaDrop);
    return std::bit_cast<float>(bits);
}

uint64_t relit_level_content(std::span<const uint64_t> meshes)
{
    std::vector<uint64_t> sorted(meshes.begin(), meshes.end());
    std::ranges::sort(sorted);
    uint64_t hash = fnv_value(kFnvBasis, kRelitDataVersion);
    for (const uint64_t mesh : sorted) {
        hash = fnv_value(hash, mesh);
    }
    return hash;
}

std::string relit_data_name(uint32_t scene) { return text::format("%08x.relit", scene); }

uint64_t relit_mesh_content(const RelitMesh& mesh)
{
    uint64_t hash = fnv_value(kFnvBasis, static_cast<uint64_t>(mesh.positions.size()));
    for (const Vec3& position : mesh.positions) {
        hash = fnv_value(hash, position);
    }
    hash = fnv_value(hash, static_cast<uint64_t>(mesh.triangles.size()));
    for (const std::array<uint32_t, 3>& triangle : mesh.triangles) {
        hash = fnv_value(hash, triangle);
    }
    for (const RelitMesh::Source& source : mesh.sources) {
        hash = fnv_value(hash, source.count);
        for (std::size_t corner = 0; corner < source.count && corner < source.from.size(); ++corner) {
            hash = fnv_value(hash, core::at(source.from, corner));
            hash = fnv_value(hash, core::at(source.weight, corner));
        }
    }
    return hash;
}

uint64_t relit_mesh_original(const RelitMesh& mesh)
{
    const std::size_t own = mesh.file_vertices > 0 ? std::min<std::size_t>(mesh.file_vertices, mesh.positions.size())
                                                   : mesh.positions.size();
    const std::vector<std::array<uint32_t, 3>>& triangles =
        mesh.file_vertices > 0 && !mesh.baked_triangles.empty() ? mesh.baked_triangles : mesh.triangles;
    uint64_t hash = fnv_value(kFnvBasis, static_cast<uint64_t>(own));
    for (std::size_t vi = 0; vi < own; ++vi) {
        hash = fnv_value(hash, core::at(mesh.positions, vi));
    }
    hash = fnv_value(hash, static_cast<uint64_t>(triangles.size()));
    for (const std::array<uint32_t, 3>& triangle : triangles) {
        hash = fnv_value(hash, triangle);
    }
    return hash;
}

bool relit_data_for_geometry(const RelitMesh& mesh, const RelitDataMesh& data, RelitDataMesh* out)
{
    const std::size_t count = mesh.positions.size();
    const std::size_t own = mesh.file_vertices > 0 ? std::min<std::size_t>(mesh.file_vertices, count) : count;
    const std::size_t data_own = data.file_vertices > 0 ? data.file_vertices : data.vertices.size();
    if (data_own != own || data.vertices.size() < own || mesh.made.size() != count - own) {
        return false;
    }
    for (std::size_t k = 0; k < mesh.made.size(); ++k) {
        const RelitMesh::Source& source = core::at(mesh.made, k);
        if (source.count == 0) {
            return false;
        }
        for (std::size_t c = 0; c < source.count && c < source.from.size(); ++c) {
            if (core::at(source.from, c) >= own + k) {
                return false; // (made from a later vertex: not blended in order)
            }
        }
    }
    RelitDataMesh made{.content = data.content, .original = data.original, .file_vertices = static_cast<uint32_t>(own)};
    made.vertices.assign(data.vertices.begin(), data.vertices.begin() + static_cast<std::ptrdiff_t>(own));
    made.vertices.resize(count);
    const bool linked = data.links.first.size() == data.vertices.size() + 1;
    // each vertex's lamp links as lamp -> weight (the file's from the data, the made ones blended in order)
    std::vector<std::vector<RelitLampLink>> links(linked ? count : 0);
    for (std::size_t vi = 0; vi < links.size() && vi < own; ++vi) {
        for (uint32_t li = core::at(data.links.first, vi); li < core::at(data.links.first, vi + 1); ++li) {
            core::at(links, vi).push_back(core::at(data.links.links, li));
        }
    }
    // a vertex of a lamp's surface: its lamp (UINT32_MAX none)
    std::vector<uint32_t> lamp_of(count, UINT32_MAX);
    for (const RelitEmitting& emitting : data.emitting) {
        if (emitting.vertex < own) {
            core::at(lamp_of, emitting.vertex) = emitting.lamp;
        }
    }
    for (std::size_t vi = own; vi < count; ++vi) {
        const RelitMesh::Source& source = core::at(mesh.made, vi - own);
        RelitVertex blended;
        uint32_t lamp = UINT32_MAX;
        bool one_lamp = true;
        std::vector<RelitLampLink> joined;
        for (std::size_t c = 0; c < source.count && c < source.from.size(); ++c) {
            const float w = core::at(source.weight, c);
            if (!(w > 0.0F)) {
                continue;
            }
            const uint32_t from = core::at(source.from, c);
            const RelitVertex& stored = core::at(made.vertices, from);
            blended.sun_baked += stored.sun_baked * w;
            blended.sky += stored.sky * w;
            blended.bounce = plus(blended.bounce, scaled(stored.bounce, w));
            blended.tint = plus(blended.tint, scaled(stored.tint, w));
            blended.lamp = plus(blended.lamp, scaled(stored.lamp, w));
            const uint32_t its = core::at(lamp_of, from);
            one_lamp = one_lamp && its != UINT32_MAX && (lamp == UINT32_MAX || lamp == its);
            lamp = its;
            if (linked) {
                for (const RelitLampLink& link : core::at(links, from)) {
                    const auto same = std::ranges::find(joined, link.lamp, &RelitLampLink::lamp);
                    if (same != joined.end()) {
                        same->weight += link.weight * w;
                    } else {
                        joined.push_back({.lamp = link.lamp, .weight = link.weight * w});
                    }
                }
            }
        }
        blended.sun = blended.sun_baked;
        core::at(made.vertices, vi) = blended;
        core::at(lamp_of, vi) = one_lamp ? lamp : UINT32_MAX;
        if (linked) {
            core::at(links, vi) = std::move(joined);
        }
    }
    if (linked) {
        made.links.first.assign(count + 1, 0);
        for (std::size_t vi = 0; vi < count; ++vi) {
            made.links.links.insert(made.links.links.end(), core::at(links, vi).begin(), core::at(links, vi).end());
            core::at(made.links.first, vi + 1) = static_cast<uint32_t>(made.links.links.size());
        }
    }
    for (std::size_t vi = 0; vi < count; ++vi) {
        if (core::at(lamp_of, vi) != UINT32_MAX) {
            made.emitting.push_back({.vertex = static_cast<uint32_t>(vi), .lamp = core::at(lamp_of, vi)});
        }
    }
    *out = std::move(made);
    return true;
}

std::string write_relit_data(const RelitLevelData& data)
{
    Writer out;
    out.put(kRelitDataMagic);
    out.put(kRelitDataVersion);
    out.put(data.sun_radius);
    out.put(data.scene);
    out.put(data.content);
    out.put(static_cast<uint32_t>(data.verdict));
    out.put(data.sky_rays);
    out.put(data.sun_rays);
    out.put(data.lamps);
    out.put(data.sun_margin);
    out.put(data.model_margin);
    out.put(data.facing);
    // the baked sun
    const BakedSun& sun = data.sun;
    out.put(static_cast<uint32_t>(sun.found ? 1 : 0));
    out.put3(sun.toward);
    out.put(sun.confidence);
    out.put(static_cast<uint32_t>(sun.ground_known ? 1 : 0));
    out.put(sun.ground);
    // the model
    const RelitModel& model = data.model;
    out.put(static_cast<uint32_t>(model.valid ? 1 : 0));
    out.put(static_cast<uint32_t>(model.sunless ? 1 : 0));
    out.put3(model.toward);
    out.put3(model.sun);
    out.put3(model.sky);
    out.put(model.albedo_scale);
    out.put(model.daylight_ratio);
    out.put(model.lamp_exposure);
    out.put3(model.bounce);
    out.put3(model.lamps);
    out.put(model.error);
    out.put(static_cast<uint64_t>(model.vertices));
    out.put(model.sun_needed);
    // the lamps
    out.put(static_cast<uint32_t>(data.lamp_list.size()));
    for (const RelitLamp& lamp : data.lamp_list) {
        out.put3(lamp.position);
        out.put(lamp.size);
        out.put3(lamp.light);
        out.put(lamp.core);
        out.put(lamp.reach);
        out.put(static_cast<uint32_t>(lamp.shape));
        out.put3(lamp.axis);
        out.put(lamp.half_length);
        out.put(lamp.candela);
        out.put(lamp.lumens);
        out.put(lamp.kelvin);
        out.put(static_cast<uint32_t>(lamp.solved ? 1 : 0));
        out.put(static_cast<uint32_t>(lamp.kind));
        out.put(lamp.switch_sky);
        out.put(static_cast<uint32_t>(lamp.source)); // (round L)
        out.put(static_cast<uint32_t>(lamp.fixture));
        out.put(lamp.area);
        out.put(lamp.luminance);
        out.put(lamp.game_light); // (v17)
    }
    // the emissive triangles
    out.put(static_cast<uint32_t>(data.emissive.size()));
    for (const RelitEmissive& triangle : data.emissive) {
        for (const Vec3& corner : triangle.corners) {
            out.put3(corner);
        }
        out.put3(triangle.radiance);
        out.put(triangle.lamp);
    }
    // the meshes
    out.put(static_cast<uint32_t>(data.meshes.size()));
    for (const RelitDataMesh& mesh : data.meshes) {
        out.put(mesh.content);
        out.put(mesh.original); // (v18)
        out.put(mesh.file_vertices);
        out.put(static_cast<uint32_t>(mesh.vertices.size()));
        for (const RelitVertex& vertex : mesh.vertices) {
            out.half(vertex.sun_baked);
            out.half(vertex.sky);
            out.half3(vertex.bounce);
            out.half3(vertex.tint);
            out.half3(vertex.lamp);
        }
        // (round A3) the lamp links: per vertex its count, then each lamp and weight (half); its emitting vertices
        const bool linked = mesh.links.first.size() == mesh.vertices.size() + 1;
        out.put(static_cast<uint32_t>(linked ? mesh.links.links.size() : 0U));
        if (linked && !mesh.links.links.empty()) {
            for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi) {
                out.put(static_cast<uint16_t>(core::at(mesh.links.first, vi + 1) - core::at(mesh.links.first, vi)));
            }
            for (const RelitLampLink& link : mesh.links.links) {
                out.put(link.lamp);
                out.half(link.weight);
            }
        }
        out.put(static_cast<uint32_t>(mesh.emitting.size()));
        for (const RelitEmitting& emitting : mesh.emitting) {
            out.put(emitting.vertex);
            out.put(emitting.lamp);
        }
    }
    static_assert(kVertexHalves == 11);
    return std::move(out.text());
}

bool read_relit_data(std::string_view bytes, RelitLevelData* out, std::string* why)
{
    const auto fail = [why](const char* text) {
        if (why != nullptr) {
            *why = text;
        }
        return false;
    };
    Reader in(bytes);
    RelitLevelData data;
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t verdict = 0;
    if (!in.get(&magic) || magic != kRelitDataMagic) {
        return fail("not a relit data file");
    }
    if (!in.get(&version) || version < kRelitDataOldestRead || version > kRelitDataVersion) {
        return fail("made by another version of the relit bake - out of date");
    }
    const bool original_keys = version >= 18; // (round LV: v17 files have none)
    if (!in.get(&data.sun_radius) || !same_sun(data.sun_radius)) {
        return fail("made with another sun's size - out of date");
    }
    if (!in.get(&data.scene) || !in.get(&data.content) || !in.get(&verdict) || !in.get(&data.sky_rays) ||
        !in.get(&data.sun_rays) || !in.get(&data.lamps) || !in.get(&data.sun_margin) || !in.get(&data.model_margin) ||
        !in.get(&data.facing)) {
        return fail("cut short");
    }
    if (verdict > static_cast<uint32_t>(RelitVerdict::kNoModel)) {
        return fail("an unknown verdict");
    }
    data.verdict = static_cast<RelitVerdict>(verdict);
    BakedSun& sun = data.sun;
    uint32_t found = 0;
    uint32_t ground_known = 0;
    if (!in.get(&found) || !in.get3(&sun.toward) || !in.get(&sun.confidence) || !in.get(&ground_known) ||
        !in.get(&sun.ground)) {
        return fail("cut short (the baked sun)");
    }
    sun.found = found != 0;
    sun.ground_known = ground_known != 0;
    RelitModel& model = data.model;
    uint32_t valid = 0;
    uint32_t sunless = 0;
    uint64_t vertices = 0;
    if (!in.get(&valid) || !in.get(&sunless) || !in.get3(&model.toward) || !in.get3(&model.sun) ||
        !in.get3(&model.sky) || !in.get(&model.albedo_scale) || !in.get(&model.daylight_ratio) || !in.get(&model.lamp_exposure) || !in.get3(&model.bounce) ||
        !in.get3(&model.lamps) || !in.get(&model.error) || !in.get(&vertices) || !in.get(&model.sun_needed)) {
        return fail("cut short (the model)");
    }
    model.valid = valid != 0;
    model.sunless = sunless != 0;
    model.vertices = static_cast<std::size_t>(vertices);
    uint32_t lamps = 0;
    if (!in.get(&lamps) || lamps > kMostLamps) {
        return fail("cut short (the lamps)");
    }
    data.lamp_list.resize(lamps);
    for (RelitLamp& lamp : data.lamp_list) {
        uint32_t shape = 0;
        uint32_t solved = 0;
        uint32_t kind = 0;
        uint32_t source = 0;
        uint32_t fixture = 0;
        if (!in.get3(&lamp.position) || !in.get(&lamp.size) || !in.get3(&lamp.light) || !in.get(&lamp.core) ||
            !in.get(&lamp.reach) || !in.get(&shape) || !in.get3(&lamp.axis) || !in.get(&lamp.half_length) ||
            !in.get(&lamp.candela) || !in.get(&lamp.lumens) || !in.get(&lamp.kelvin) || !in.get(&solved) ||
            !in.get(&kind) || !in.get(&lamp.switch_sky) || !in.get(&source) || !in.get(&fixture) ||
            !in.get(&lamp.area) || !in.get(&lamp.luminance) || !in.get(&lamp.game_light) || source > 255U || fixture > 255U ||
            shape > static_cast<uint32_t>(EmitterShape::kLine) ||
            kind > static_cast<uint32_t>(EmitterKind::kTextured)) {
            return fail("cut short (a lamp)");
        }
        lamp.shape = static_cast<EmitterShape>(shape);
        lamp.kind = static_cast<EmitterKind>(kind);
        lamp.solved = solved != 0;
        lamp.source = static_cast<uint8_t>(source);
        lamp.fixture = static_cast<uint8_t>(fixture);
    }
    uint32_t emissive = 0;
    if (!in.get(&emissive) || emissive > kMostVertices) {
        return fail("cut short (the emissive triangles)");
    }
    data.emissive.resize(emissive);
    for (RelitEmissive& triangle : data.emissive) {
        if (!in.get3(&core::at(triangle.corners, 0)) || !in.get3(&core::at(triangle.corners, 1)) ||
            !in.get3(&core::at(triangle.corners, 2)) || !in.get3(&triangle.radiance) || !in.get(&triangle.lamp)) {
            return fail("cut short (an emissive triangle)");
        }
    }
    uint32_t meshes = 0;
    if (!in.get(&meshes)) {
        return fail("cut short (the meshes)");
    }
    data.meshes.resize(meshes);
    for (RelitDataMesh& mesh : data.meshes) {
        uint32_t count = 0;
        if (!in.get(&mesh.content) || (original_keys && (!in.get(&mesh.original) || !in.get(&mesh.file_vertices))) ||
            !in.get(&count) || count > kMostVertices || mesh.file_vertices > count) {
            return fail("cut short (a mesh)");
        }
        mesh.vertices.resize(count);
        for (RelitVertex& vertex : mesh.vertices) {
            if (!in.half(&vertex.sun_baked) || !in.half(&vertex.sky) || !in.half3(&vertex.bounce) ||
                !in.half3(&vertex.tint) || !in.half3(&vertex.lamp)) {
                return fail("cut short (a mesh's vertices)");
            }
            vertex.sun = vertex.sun_baked;
        }
        uint32_t links = 0;
        if (!in.get(&links) || links > kMostVertices * kMostLinksPerVertex) {
            return fail("cut short (a mesh's lamp links)");
        }
        if (links > 0) {
            mesh.links.first.assign(count + 1, 0);
            for (uint32_t vi = 0; vi < count; ++vi) {
                uint16_t here = 0;
                if (!in.get(&here)) {
                    return fail("cut short (a mesh's lamp links)");
                }
                core::at(mesh.links.first, vi + 1) = core::at(mesh.links.first, vi) + here;
            }
            if (mesh.links.first.back() != links) {
                return fail("a mesh's lamp links don't add up");
            }
            mesh.links.links.resize(links);
            for (RelitLampLink& link : mesh.links.links) {
                if (!in.get(&link.lamp) || !in.half(&link.weight) || link.lamp >= lamps) {
                    return fail("cut short (a lamp link)");
                }
            }
        }
        uint32_t emitting = 0;
        if (!in.get(&emitting) || emitting > count) {
            return fail("cut short (a mesh's emitting vertices)");
        }
        mesh.emitting.resize(emitting);
        for (RelitEmitting& one : mesh.emitting) {
            if (!in.get(&one.vertex) || !in.get(&one.lamp) || one.vertex >= count || one.lamp >= lamps) {
                return fail("cut short (an emitting vertex)");
            }
        }
    }
    if (!in.done()) {
        return fail("bytes after its end");
    }
    *out = std::move(data);
    return true;
}

bool read_relit_head(std::string_view bytes, RelitLevelHead* out)
{
    Reader in(bytes);
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t verdict = 0;
    RelitLevelData data; // (the fields before the sun, read as read_relit_data reads them)
    if (!in.get(&magic) || magic != kRelitDataMagic || !in.get(&version)) {
        return false;
    }
    float sun_radius = 0.0F;
    if (version < kRelitDataOldestRead || version > kRelitDataVersion || !in.get(&sun_radius) || !same_sun(sun_radius)) {
        *out = RelitLevelHead{.stale = true};
        return true; // (a relit data file - out of date)
    }
    if (!in.get(&data.scene) || !in.get(&data.content) || !in.get(&verdict) || !in.get(&data.sky_rays) ||
        !in.get(&data.sun_rays) || !in.get(&data.lamps) || !in.get(&data.sun_margin) || !in.get(&data.model_margin) ||
        !in.get(&data.facing) || verdict > static_cast<uint32_t>(RelitVerdict::kNoModel)) {
        return false;
    }
    uint32_t found = 0;
    RelitLevelHead head{.scene = data.scene, .verdict = static_cast<RelitVerdict>(verdict)};
    if (!in.get(&found) || !in.get3(&head.toward)) {
        return false;
    }
    head.sun_found = found != 0;
    *out = head;
    return true;
}

bool relit_data_stale(std::string_view bytes)
{
    Reader in(bytes);
    uint32_t magic = 0;
    uint32_t version = 0;
    float sun_radius = 0.0F;
    if (!in.get(&magic) || magic != kRelitDataMagic || !in.get(&version)) {
        return false;
    }
    return version < kRelitDataOldestRead || version > kRelitDataVersion || !in.get(&sun_radius) || !same_sun(sun_radius);
}

} // namespace render::rt
