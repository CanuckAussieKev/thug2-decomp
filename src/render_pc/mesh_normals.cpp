// NOT ORIGINAL - (round RAMP1) the shading normals of scene meshes that have none (mesh_normals.h).
#include "render_pc/mesh_normals.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <ratio>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_state.h"
#include "engine/gfx/facade_relief.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/shade_normals.h"
#include "engine/gfx/smooth_tess.h"
#include "engine/gfx/surface_material.h"
#include "formats/scene_format.h"
#include "platform/run_log.h"
#include "render_pc/mesh_smoothing.h"
#include "render_pc/water_materials.h"

namespace render::mesh_normals {

namespace {

constexpr uint32_t kFvfPositionMask = 0x400E;
constexpr uint32_t kPositionBytes = 12;

// A mesh's normals and their stream; shared by the meshes that share its buffers.
struct Entry {
    std::vector<shade_normals::Vec3> normals;
    GpuVertexBuffer* stream = nullptr;
    bool refused = false; // the Gpu couldn't make the stream (not asked again until the device is reset)
};

// A mesh waiting for its scene's pass.
struct Waiting {
    const IndexBufferData* drawn = nullptr;
    uint32_t sector = 0;
    uint32_t vertex_count = 0;
    std::vector<relief::VertexSource> made; // the vertices after the shape's, each from earlier ones
};

struct Totals {
    uint32_t meshes = 0;   // handed to the scene's pass
    uint32_t taking = 0;
    uint32_t split = 0;    // had vertices repeated
    uint32_t repeated = 0; // vertices added
    uint32_t refused = 0;  // would pass 16 bits: left as they were
    uint32_t dropped = 0;  // a later pass made vertices without sources
    uint32_t vertices = 0; // the normals made
    double milliseconds = 0.0;
};

struct State {
    std::unordered_map<const IndexBufferData*, std::shared_ptr<Entry>> entries;
    std::vector<shade_normals::MeshShape> shapes;
    std::vector<Waiting> waiting;
    uint32_t sector = 0;
    Totals totals;
};
State& state()
{
    static State made;
    return made;
}

// (the settings model's running values: a change is put to use by loading the level again)
bool setting()
{
    static bool kept = true;
    static uint64_t seen = ~uint64_t{0};
    if (seen != config::running_refreshes()) {
        seen = config::running_refreshes();
        kept = config::running().on("rt_smooth_normals");
    }
    return kept;
}

void release(Entry& entry)
{
    if (entry.stream != nullptr) {
        gpu().release_vertex_buffer(entry.stream);
        entry.stream = nullptr;
    }
    entry.refused = false;
}

double since(std::chrono::steady_clock::time_point started)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}

} // namespace

bool on() { return setting(); }

namespace {
// The rule's options: the curves' bound as set.
shade_normals::Options options()
{
    shade_normals::Options made;
    made.most_gap = config::running().number("rt_smooth_normals_gap", shade_normals::kMostGap);
    return made;
}
} // namespace

Pending begin(scene_format::MeshBody* body, uint32_t fvf, const MaterialRef* material, bool dynamic,
              std::vector<relief::VertexSource>* made)
{
    Pending pending;
    // (a mesh whose positions are not the file's - skinned, bone-scaled - is no part of the scene's surface here)
    if (!on() || body == nullptr || fvf == 0 || (fvf & kFvfPositionMask) != kFvfXyz || body->stride < kPositionBytes ||
        !body->scaled.empty() || core::at(body->index_counts, 0) < 3 || !scene_format::vertices_fit(*body, body->stride)) {
        return pending;
    }
    tess::VertexLayout layout;
    const bool takes = material != nullptr && !dynamic && !body->has_vertex_bytes && (fvf & kFvfNormal) == 0U &&
                       mesh_smoothing::layout_of(fvf, *body, &layout) && !water_materials::is_water(material);
    const auto started = std::chrono::steady_clock::now();
    // the levels of detail the body has, the first first
    std::vector<std::span<const uint16_t>> strips;
    std::vector<std::size_t> level_of;
    for (std::size_t level = 0; level < body->indices.size(); ++level) {
        const uint16_t count = core::at(body->index_counts, level);
        if (count != 0 && count <= core::at(body->indices, level).size()) {
            strips.emplace_back(core::at(body->indices, level).data(), count);
            level_of.push_back(level);
        }
    }
    if (level_of.empty() || level_of.front() != 0) {
        return pending;
    }
    const shade_normals::Split split = shade_normals::analyse(body->vertices, body->vertex_count, body->stride, strips,
                                                              takes, options(), &pending.shape);
    Totals& sum = state().totals;
    sum.milliseconds += since(started);
    if (pending.shape.triangles.empty()) {
        return pending;
    }
    pending.known = true;
    pending.file_vertices = body->vertex_count;
    sum.refused += split.refused ? 1U : 0U;
    if (!split.changed) {
        return pending;
    }
    ++sum.split;
    sum.repeated += split.vertex_count - body->vertex_count;
    pending.file_strip.assign(core::at(strips, 0).begin(), core::at(strips, 0).end());
    if (made != nullptr) {
        for (const uint16_t source : split.sources) {
            made->push_back({.from = {source, 0, 0}, .weight = {1.0F, 0.0F, 0.0F}, .count = 1});
        }
    }
    body->vertices = split.vertices;
    body->vertex_count = static_cast<uint16_t>(split.vertex_count);
    for (std::size_t at = 0; at < level_of.size(); ++at) {
        const std::size_t level = core::at(level_of, at);
        core::at(body->indices, level) = core::at(split.strips, at);
        core::at(body->index_counts, level) = static_cast<uint16_t>(core::at(split.strips, at).size());
    }
    return pending;
}

void end(Pending pending, const IndexBufferData* drawn, uint32_t vertex_count, std::span<const relief::VertexSource> made,
         bool whole)
{
    if (!pending.known || drawn == nullptr) {
        return;
    }
    State& st = state();
    Waiting waiting{.drawn = drawn, .sector = st.sector, .vertex_count = vertex_count, .made = {}};
    const auto own = static_cast<uint32_t>(pending.shape.positions.size());
    if (pending.shape.takes && vertex_count != own) {
        // the vertices the later passes made: each from earlier ones, or the mesh can't be given normals
        const uint32_t before = own - pending.file_vertices; // (the copies: first in the list)
        if (whole && vertex_count > own && made.size() == vertex_count - pending.file_vertices) {
            waiting.made.assign(made.begin() + static_cast<std::ptrdiff_t>(before), made.end());
        } else {
            pending.shape.takes = false;
            ++st.totals.dropped;
        }
    }
    st.shapes.push_back(std::move(pending.shape));
    st.waiting.push_back(std::move(waiting));
}

void next_sector() { ++state().sector; }

void finish_scene(bool hierarchy)
{
    State& st = state();
    st.sector = 0;
    if (st.shapes.empty()) {
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t mesh = 0; mesh < st.shapes.size(); ++mesh) {
        // (a scene with a hierarchy: each sector's vertices are in its own node's space)
        core::at(st.shapes, mesh).space = hierarchy ? core::at(st.waiting, mesh).sector : 0;
    }
    std::vector<std::vector<shade_normals::Vec3>> normals =
        shade_normals::scene_normals(st.shapes, options());
    for (std::size_t mesh = 0; mesh < st.shapes.size(); ++mesh) {
        ++st.totals.meshes;
        if (!core::at(st.shapes, mesh).takes) {
            continue;
        }
        const Waiting& waiting = core::at(st.waiting, mesh);
        std::vector<shade_normals::Vec3>& mine = core::at(normals, mesh);
        // a made vertex's normal: its sources' blended (tessellation's points, relief's: the same whatever made them)
        const std::size_t first = mine.size();
        mine.resize(waiting.vertex_count);
        for (std::size_t at = first; at < mine.size() && at - first < waiting.made.size(); ++at) {
            const relief::VertexSource& source = core::at(waiting.made, at - first);
            shade_normals::Vec3 sum{};
            for (std::size_t k = 0; k < source.count && k < source.from.size(); ++k) {
                if (core::at(source.from, k) < at) {
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        core::at(sum, axis) += core::at(core::at(mine, core::at(source.from, k)), axis) * core::at(source.weight, k);
                    }
                }
            }
            const float length = std::sqrt((core::at(sum, 0) * core::at(sum, 0)) + (core::at(sum, 1) * core::at(sum, 1)) +
                                           (core::at(sum, 2) * core::at(sum, 2)));
            if (length > 0.0F && std::isfinite(length)) {
                core::at(mine, at) = {core::at(sum, 0) / length, core::at(sum, 1) / length, core::at(sum, 2) / length};
            }
        }
        ++st.totals.taking;
        st.totals.vertices += static_cast<uint32_t>(mine.size());
        auto entry = std::make_shared<Entry>();
        entry->normals = std::move(mine);
        if (const auto old = st.entries.find(waiting.drawn); old != st.entries.end() && old->second.use_count() == 1) {
            release(*old->second);
        }
        st.entries[waiting.drawn] = std::move(entry);
    }
    st.shapes.clear();
    st.waiting.clear();
    st.totals.milliseconds += since(started);
}

void log_totals(const char* scene)
{
    Totals& sum = state().totals;
    if (sum.taking != 0 || sum.refused != 0 || sum.dropped != 0) {
        get_log("rt_smooth_normals: %s - %u of %u meshes given normals (%u vertices); %u had vertices repeated at hard "
                "edges (+%u), %u left flat (past 16 bits), %u left flat (vertices made without sources); %.1f ms",
                scene != nullptr ? scene : "(scene)", sum.taking, sum.meshes, sum.vertices, sum.split, sum.repeated,
                sum.refused, sum.dropped, sum.milliseconds);
    }
    sum = Totals{};
}

std::span<const shade_normals::Vec3> normals_of(const IndexBufferData* drawn)
{
    const State& st = state();
    if (st.entries.empty()) {
        return {};
    }
    const auto found = st.entries.find(drawn);
    return found == st.entries.end() ? std::span<const shade_normals::Vec3>{}
                                     : std::span<const shade_normals::Vec3>(found->second->normals);
}

GpuVertexBuffer* stream_of(const IndexBufferData* drawn)
{
    State& st = state();
    if (st.entries.empty()) {
        return nullptr;
    }
    const auto found = st.entries.find(drawn);
    if (found == st.entries.end()) {
        return nullptr;
    }
    Entry& entry = *found->second;
    if (entry.stream != nullptr || entry.refused || entry.normals.empty() || !gpu().takes_normal_streams()) {
        return entry.stream;
    }
    const auto bytes = static_cast<uint32_t>(entry.normals.size() * sizeof(shade_normals::Vec3));
    void* locked = nullptr;
    if (gpu().create_vertex_buffer(bytes, gpu_value::kUsageWriteOnly, 0, gpu_value::kPoolDefault, &entry.stream) < 0 ||
        entry.stream == nullptr) {
        entry.stream = nullptr;
        entry.refused = true;
        return nullptr;
    }
    if (gpu().lock_vertex_buffer(entry.stream, 0, 0, &locked, 0) < 0 || locked == nullptr) {
        release(entry);
        entry.refused = true;
        return nullptr;
    }
    std::memcpy(locked, entry.normals.data(), bytes);
    gpu().unlock_vertex_buffer(entry.stream);
    return entry.stream;
}

void copy(const IndexBufferData* from, const IndexBufferData* to)
{
    State& st = state();
    if (st.entries.empty() || to == nullptr) {
        return;
    }
    if (const auto found = st.entries.find(from); found != st.entries.end()) {
        std::shared_ptr<Entry> shared = found->second;
        st.entries[to] = std::move(shared);
    }
}

void forget(const IndexBufferData* drawn)
{
    State& st = state();
    if (st.entries.empty()) {
        return;
    }
    if (const auto found = st.entries.find(drawn); found != st.entries.end()) {
        if (found->second.use_count() == 1) {
            release(*found->second);
        }
        st.entries.erase(found);
    }
}

void release_streams()
{
    for (auto& [drawn, entry] : state().entries) {
        release(*entry);
    }
}

} // namespace render::mesh_normals
