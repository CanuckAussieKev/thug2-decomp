// NOT ORIGINAL - the light files' draft tool: the level's relit data matched with the world (see relit_draft_world.h).
#include "render_pc/draft/relit_draft_world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/draft/relit_data.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "render_pc/geom.h"
#include "render_pc/mesh_smoothing.h"
#include "render_pc/sub_mesh.h"

namespace render::relit_draft_world {

namespace {

// The level's relit data, read once a level.
struct LevelData {
    uint32_t level = 0;
    bool read = false;
    bool found = false;
    std::string why;
    rt::RelitLevelData data;
    std::unordered_map<uint64_t, std::size_t> by_content;
    std::unordered_map<uint64_t, std::size_t> by_original; // (round LV: a key two meshes share left out)
};

struct Entry {
    const MeshRef* mesh = nullptr;
    const void* object = nullptr;
    std::array<float, 16> to_world{};
    BakeMesh read;
    std::size_t data_mesh = SIZE_MAX;
    std::shared_ptr<const rt::RelitDataMesh> for_geometry; // (round LV: made for its own vertices from the file's mesh)
    uint64_t listed = 0;
};

struct State {
    LevelData data;
    std::unordered_map<const VertexBufferData*, Entry> entries;
    std::vector<const VertexBufferData*> order;
    uint64_t listing = 0;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

const LevelData& level_data(uint32_t level)
{
    LevelData& data = state().data;
    if (data.read && data.level == level) {
        return data;
    }
    data = LevelData{};
    data.level = level;
    data.read = true;
    const std::string path = text::format("%s%s\\%s", build_info::executable_directory(), rt::kRelitDataFolder,
                                          rt::relit_data_name(level).c_str());
    std::string bytes;
    if (level == 0) {
        data.why = "no level";
    } else if (!fs::read_text(path, &bytes)) {
        data.why = "none built";
    } else if (rt::relit_data_stale(bytes)) {
        data.why = "made by an older relit bake - out of date";
    } else if (!rt::read_relit_data(bytes, &data.data, &data.why)) {
        data.why = "unreadable: " + data.why;
    } else if (data.data.scene != level) {
        data.why = "made for another scene";
    } else {
        data.found = true;
        std::unordered_map<uint64_t, std::size_t> originals;
        for (std::size_t mi = 0; mi < data.data.meshes.size(); ++mi) {
            const rt::RelitDataMesh& mesh = core::at(data.data.meshes, mi);
            data.by_content.emplace(mesh.content, mi);
            if (mesh.original != 0) {
                originals[mesh.original] += 1;
                data.by_original.emplace(mesh.original, mi);
            }
        }
        for (const auto& [key, meshes] : originals) {
            if (meshes > 1) {
                data.by_original.erase(key); // (one file mesh made into several: none of them by it)
            }
        }
    }
    get_log("lights draft: level %08x - its relit data %s: %s (%zu meshes, %zu lamps)", level, path.c_str(),
            data.found ? "read" : data.why.c_str(), data.data.meshes.size(), data.data.lamp_list.size());
    return data;
}

// A source list (relief's, smoothing's) as the relit mesh keeps it.
template <typename From> void copy_sources(std::span<const From> from, std::vector<rt::RelitMesh::Source>* out)
{
    out->resize(from.size());
    for (std::size_t k = 0; k < from.size(); ++k) {
        rt::RelitMesh::Source& to = core::at(*out, k);
        to.count = core::at(from, k).count;
        for (std::size_t corner = 0; corner < core::at(from, k).from.size(); ++corner) {
            core::at(to.from, corner) = core::at(core::at(from, k).from, corner);
            core::at(to.weight, corner) = core::at(core::at(from, k).weight, corner);
        }
    }
}

} // namespace

bool read_world_mesh(const WorldMesh& world, BakeMesh* out)
{
    rt_light_world::ReadMesh read;
    if (!rt_light_world::read_mesh(world, &read)) {
        return false;
    }
    const MeshRef* mesh = world.mesh;
    const auto count = static_cast<uint32_t>(read.positions.size());
    BakeMesh made;
    rt::RelitMesh& relit = made.mesh;
    relit.id = world.id;
    relit.two_sided = read.two_sided;
    relit.colours = read.colours;
    made.animated = read.animated;
    // (added by building relief) a relieved mesh's made vertices take the flat wall's light: their sources, the last of
    // its vertices
    const std::span<const relief::VertexSource> relieved = mesh_smoothing::sources_of(core::at(mesh->index_buffers(), 0));
    if (!relieved.empty() && relieved.size() <= count && mesh->vertex_count() == count) {
        std::vector<rt::RelitMesh::Source> sources;
        copy_sources(relieved, &sources);
        relit.sources.resize(count);
        std::copy(sources.begin(), sources.end(), relit.sources.begin() + (count - relieved.size()));
    }
    // (round LV) the mesh as the level's file gives it: its own vertices and every vertex the load's passes made
    if (const mesh_smoothing::MadeVertices file = mesh_smoothing::made_of(core::at(mesh->index_buffers(), 0));
        file.original > 0 && file.original < count && file.made.size() == count - file.original &&
        mesh->vertex_count() == count) {
        relit.file_vertices = file.original;
        copy_sources(std::span<const relief::VertexSource>(file.made), &relit.made);
    }
    // (the bake's evidence - rt_relit.h RelitMesh::baked_triangles) the file's strip over its original vertices
    const std::span<const uint16_t> original = mesh_smoothing::original_strip(core::at(mesh->index_buffers(), 0));
    if (original.size() >= 3) {
        uint32_t highest = 0;
        bool fits = true;
        for (const uint16_t corner : original) {
            highest = std::max<uint32_t>(highest, corner);
            fits = fits && corner < count;
        }
        if (fits) {
            relit.baked_triangles.reserve(original.size() - 2);
            for (std::size_t tt = 0; tt + 2 < original.size(); ++tt) {
                std::array<uint32_t, 3> corners{core::at(original, tt), core::at(original, tt + 1), core::at(original, tt + 2)};
                if ((tt % 2) == 1) {
                    std::swap(std::get<0>(corners), std::get<1>(corners));
                }
                relit.baked_triangles.push_back(corners);
            }
            relit.baked_vertices = highest + 1;
        }
    }
    const auto take = [&relit](const rt_light_world::ReadMesh& from) {
        relit.positions.assign(from.positions.begin(), from.positions.end());
        relit.normals.assign(from.normals.begin(), from.normals.end());
        relit.triangles = from.triangles;
    };
    take(read);
    // (round P10) an object's mesh read where it stands; its content in its own space first (its model)
    if (world.object != nullptr) {
        made.model = rt::relit_mesh_content(relit);
        if (rt_light_world::place_object(world.to_world, &read)) {
            for (std::array<uint32_t, 3>& triangle : relit.baked_triangles) {
                std::swap(std::get<0>(triangle), std::get<1>(triangle));
            }
        }
        take(read);
    }
    made.content = rt::relit_mesh_content(relit);
    made.original = rt::relit_mesh_original(relit);
    made.card = world.glow;
    made.blended = world.blended && !rt::baked_shadow_mesh(world.blended, world.surface, read.colours);
    made.object = world.object != nullptr;
    *out = std::move(made);
    return true;
}

bool draft_wanted()
{
    static build_info::LiveInt draft{"debug", "lights_draft", 0};
    static build_info::LiveInt inventory{"debug", "lamp_inventory", 0};
    return draft.on() || inventory.on();
}

void update(std::span<const WorldMesh> world, bool stable)
{
    State& st = state();
    if (!draft_wanted() || !stable) {
        return;
    }
    const uint32_t level = rt_light_world::level_scene();
    if (level != st.data.level) {
        st.entries.clear();
        st.order.clear();
    }
    const LevelData& data = level_data(level);
    st.order.clear();
    ++st.listing;
    if (!data.found) {
        return;
    }
    for (const WorldMesh& mesh : world) {
        if (mesh.mesh == nullptr || mesh.geometry == nullptr || mesh.source == nullptr) {
            continue;
        }
        auto found = st.entries.find(mesh.source);
        if (found != st.entries.end() &&
            (found->second.mesh != mesh.mesh || found->second.object != mesh.object || found->second.to_world != mesh.to_world)) {
            st.entries.erase(found);
            found = st.entries.end();
        }
        if (found == st.entries.end()) {
            Entry entry{.mesh = mesh.mesh, .object = mesh.object, .to_world = mesh.to_world};
            if (!read_world_mesh(mesh, &entry.read)) {
                continue;
            }
            // its mesh in the data: by its content, else (round LV) the same file mesh in data made with other geometry
            // settings, its vertices made for this one's
            if (const auto by_content = data.by_content.find(entry.read.content);
                by_content != data.by_content.end() &&
                core::at(data.data.meshes, by_content->second).vertices.size() == entry.read.mesh.positions.size()) {
                entry.data_mesh = by_content->second;
            } else if (const auto by_file = data.by_original.find(entry.read.original); by_file != data.by_original.end()) {
                rt::RelitDataMesh for_geometry;
                if (rt::relit_data_for_geometry(entry.read.mesh, core::at(data.data.meshes, by_file->second), &for_geometry)) {
                    entry.for_geometry = std::make_shared<const rt::RelitDataMesh>(std::move(for_geometry));
                }
            }
            found = st.entries.emplace(mesh.source, std::move(entry)).first;
        }
        if (found->second.listed != st.listing) {
            found->second.listed = st.listing;
            st.order.push_back(mesh.source);
        }
    }
}

const rt::RelitLevelData* inventory_meshes(std::vector<InventoryMesh>* out)
{
    const State& st = state();
    out->clear();
    if (!st.data.found || st.data.level != rt_light_world::level_scene()) {
        return nullptr;
    }
    for (const VertexBufferData* buffer : st.order) {
        const Entry& entry = st.entries.at(buffer);
        const rt::RelitDataMesh* mesh = entry.for_geometry != nullptr ? entry.for_geometry.get()
                                        : entry.data_mesh < st.data.data.meshes.size()
                                            ? &core::at(st.data.data.meshes, entry.data_mesh)
                                            : nullptr;
        if (mesh == nullptr) {
            continue;
        }
        out->push_back({.mesh = entry.mesh,
                        .object = entry.object,
                        .read = &entry.read.mesh,
                        .data = mesh,
                        .glow_card = entry.read.card});
    }
    return &st.data.data;
}

} // namespace render::relit_draft_world
