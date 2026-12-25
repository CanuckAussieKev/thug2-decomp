// NOT ORIGINAL - the level editor's surfaces (round EDCONTENT, F15). See level_editor_surfaces.h.

#include "editor/level_editor_surfaces.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_content_rules.h"
#include "editor/level_editor_faces.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_shared_coll.h"
#include "editor/level_editor_view.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/mesh_records.h"
#include "engine/gfx/render_device.h"
#include "engine/gfx/sector.h"
#include "engine/gfx/surface_material.h"
#include "engine/render/coll_tri.h"
#include "engine/script/param_struct.h"
#include "imgui.h"
#include "platform/run_log.h"

namespace frontend::level_editor::surfaces {
namespace {

namespace cr = content_rules;

constexpr int kHexBase = 16;

struct MeshKey {
    uint32_t sector = 0;
    uint16_t mesh = 0;
    auto operator<=>(const MeshKey&) const = default;
};

// A mesh as the level has it (kept the first time the editor changes it): its material and its vertex buffers' bytes.
struct Kept {
    const render::Geom* geom = nullptr;
    render::MeshData* mesh = nullptr;
    render::MaterialRef* material = nullptr;
    std::vector<std::vector<uint8_t>> buffers;
};

struct State {
    std::map<MeshKey, Kept> kept;
    std::map<MeshKey, cr::MeshSurface> now;      // (the meshes' edits; vacant ones taken out)
    std::map<faces::FaceKey, uint16_t> origins; // (a face's terrain as the level has it, noted before its first change)
    std::vector<std::function<void()>> queue;    // (what the Inspector asked for: done in tick_frame)
    // The Inspector's fields for the piece shown.
    uint32_t shown_sector = 0;
    int shown_mesh = -1; // (-1: all its meshes)
    cr::MeshSurface draft;
    int draft_material = -1;
};
State& state()
{
    static core::NoDestroy<State> value;
    return value.get();
}

render::Geom* geom_of_sector(uint32_t sector) { return scenery::sector_geometry(sector); }

// A sector's meshes as its scene file has them (content_rules::file_meshes: the geometry's meshes by load index, the
// ones the load made from another - grass layers - left out). Records and the bake count meshes so.
std::vector<render::MeshData*> file_meshes_of(uint32_t sector)
{
    const scenery::GeomMeshes meshes = scenery::meshes_of(geom_of_sector(sector));
    std::vector<uint16_t> indices;
    for (uint32_t i = 0; i < meshes.count; ++i) {
        const render::MeshData* mesh = meshes.at(i);
        indices.push_back(mesh ? mesh->load_index() : UINT16_MAX);
    }
    std::vector<render::MeshData*> out;
    for (const int at : cr::file_meshes(indices)) {
        out.push_back(meshes.at(static_cast<uint32_t>(at)));
    }
    return out;
}

render::MeshData* mesh_at(uint32_t sector, int mesh)
{
    const std::vector<render::MeshData*> meshes = file_meshes_of(sector);
    return mesh >= 0 && std::cmp_less(mesh, meshes.size()) ? core::at(meshes, static_cast<size_t>(mesh)) : nullptr;
}

// The kept copy of a mesh, made now if need be; null when the mesh isn't there (or isn't the one kept: another level).
Kept* kept_of(MeshKey key)
{
    render::MeshData* mesh = mesh_at(key.sector, key.mesh);
    if (!mesh) {
        return nullptr;
    }
    auto it = state().kept.find(key);
    if (it != state().kept.end()) {
        return it->second.mesh == mesh && it->second.geom == geom_of_sector(key.sector) ? &it->second : nullptr;
    }
    Kept kept;
    kept.geom = geom_of_sector(key.sector);
    kept.mesh = mesh;
    kept.material = mesh->material();
    for (int b = 0; b < mesh->vertex_buffer_count() && b < 3; ++b) {
        const render::VertexBufferData* buffer = core::at(mesh->vertex_buffers(), b);
        const size_t bytes = static_cast<size_t>(mesh->stride()) * mesh->vertex_count();
        if (!buffer || !buffer->data() || buffer->size() < bytes) {
            return nullptr;
        }
        kept.buffers.emplace_back(buffer->data(), buffer->data() + bytes);
    }
    return &state().kept.emplace(key, std::move(kept)).first->second;
}

// The materials the level's meshes use, by checksum (the first mesh found with each).
std::map<uint32_t, render::MaterialRef*> materials_now()
{
    std::map<uint32_t, render::MaterialRef*> found;
    scenery::for_each_level_sector(
        [](void* raw, uint32_t, render::WorldCell* sector) {
            auto* out = static_cast<std::map<uint32_t, render::MaterialRef*>*>(raw);
            const scenery::GeomMeshes meshes = scenery::meshes_of(static_cast<render::Geom*>(sector->geom_handle()));
            for (uint32_t i = 0; i < meshes.count; ++i) {
                const render::MeshData* mesh = meshes.at(i);
                if (mesh && mesh->material()) {
                    out->emplace(mesh->material()->checksum(), mesh->material());
                }
            }
        },
        &found);
    // (a mesh the editor changed: the level's own material counts too)
    for (const auto& [key, kept] : state().kept) {
        if (kept.material) {
            found.emplace(kept.material->checksum(), kept.material);
        }
    }
    return found;
}

// A mesh drawn as `surface` says, from the level's own (its kept copy).
bool put(const cr::MeshSurface& surface, std::string* message)
{
    const MeshKey key{.sector = surface.sector, .mesh = surface.mesh};
    Kept* kept = kept_of(key);
    if (!kept) {
        *message = "No such mesh";
        return false;
    }
    render::MaterialRef* material = kept->material;
    if (surface.material != 0U) {
        const auto materials = materials_now();
        auto it = materials.find(surface.material);
        if (it == materials.end()) {
            *message = "No such material in this level";
            return false;
        }
        material = it->second;
    }
    render::MeshData* mesh = kept->mesh;
    mesh->set_material(material);
    const uint32_t stride = mesh->stride();
    const int uv = mesh->uv_offset();
    const int colour = mesh->color_offset();
    for (size_t b = 0; b < kept->buffers.size(); ++b) {
        render::VertexBufferData* buffer = core::at(mesh->vertex_buffers(), static_cast<int>(b));
        const std::vector<uint8_t>& original = core::at(kept->buffers, b);
        std::memcpy(buffer->data(), original.data(), original.size());
        for (uint32_t v = 0; v < mesh->vertex_count(); ++v) {
            uint8_t* vertex = buffer->data() + (static_cast<size_t>(v) * stride);
            if (surface.has_uv && uv > 0 && static_cast<uint32_t>(uv) + 8 <= stride) {
                std::array<float, 2> st{};
                std::memcpy(st.data(), vertex + uv, 8);
                cr::apply_uv(surface.uv, &st[0], &st[1]);
                std::memcpy(vertex + uv, st.data(), 8);
            }
            if (surface.has_colour && colour > 0 && static_cast<uint32_t>(colour) + 4 <= stride) {
                uint32_t stored = 0;
                std::memcpy(&stored, vertex + colour, 4);
                stored = cr::apply_colour(surface.mode, surface.colour_rgba, stored);
                std::memcpy(vertex + colour, &stored, 4);
            }
        }
        render::device().upload_vertex_buffer(buffer);
    }
    if (cr::surface_vacant(surface)) {
        state().now.erase(key);
    } else {
        state().now[key] = surface;
    }
    return true;
}

// A face's terrain written (a taken face: in its companion); the level's noted first.
bool write_terrain(faces::FaceKey key, uint16_t terrain)
{
    const render::TriMeshSource* tri = faces::collision_of(key.checksum);
    if (!tri || key.face >= tri->tri_count()) {
        return false;
    }
    if (!state().origins.contains(key)) {
        uint16_t origin = 0;
        if (!terrain_of(key, &origin)) {
            return false;
        }
        state().origins[key] = origin;
    }
    if (!shared_collision::set_taken_terrain(tri, key.face, terrain)) {
        tri->set_face_terrain(key.face, terrain);
    }
    return true;
}

// The undo step: the faces' terrain and the meshes' surfaces as they were.
struct Step : ModuleStep {
    std::vector<std::pair<faces::FaceKey, uint16_t>> terrain;
    std::vector<cr::MeshSurface> meshes;
    void get_restore() override
    {
        for (const auto& [key, value] : terrain) {
            write_terrain(key, value);
        }
        std::string message;
        for (const cr::MeshSurface& surface : meshes) {
            put(surface, &message);
        }
        view::stale_cache();
    }
    [[nodiscard]] std::shared_ptr<ModuleStep> get_now() const override
    {
        auto now = std::make_shared<Step>();
        for (const auto& [key, value] : terrain) {
            uint16_t t = value;
            terrain_of(key, &t);
            now->terrain.emplace_back(key, t);
        }
        for (const cr::MeshSurface& surface : meshes) {
            now->meshes.push_back(surface_of(surface.sector, surface.mesh));
        }
        return now;
    }
};

std::vector<int> meshes_meant(uint32_t sector, int mesh, bool all)
{
    std::vector<int> out;
    if (all) {
        for (int i = 0; i < mesh_count(sector); ++i) {
            out.push_back(i);
        }
    } else if (mesh >= 0 && mesh < mesh_count(sector)) {
        out.push_back(mesh);
    }
    return out;
}

std::string hex8(uint32_t value)
{
    std::array<char, 16> text{};
    text::format_to(text, "%08X", value);
    return text.data();
}

bool same_name(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

bool parse_sector(const std::string& word, uint32_t* sector)
{
    if (word.size() == 8 && std::ranges::all_of(word, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
        *sector = static_cast<uint32_t>(std::strtoul(word.c_str(), nullptr, kHexBase));
    } else {
        *sector = checksums::hash_from_text(word.c_str());
    }
    return scenery::sector_of(*sector) != nullptr;
}

} // namespace

const std::vector<std::string>& terrain_names()
{
    static std::vector<std::string> names;
    if (names.empty()) {
        script::Array* types = script::fetch_list("Terrain_Types");
        for (uint32_t i = 0; types && i < types->extent(); ++i) {
            script::Struct* type = types->struct_at(i);
            const char* desc = nullptr;
            names.emplace_back(type && type->fetch_text(checksums::hash_from_text("desc"), &desc, 0) && desc ? desc : std::to_string(i));
        }
    }
    return names;
}

bool terrain_of(faces::FaceKey key, uint16_t* terrain)
{
    const render::TriMeshSource* tri = faces::collision_of(key.checksum);
    if (!tri || key.face >= tri->tri_count()) {
        return false;
    }
    if (!shared_collision::taken_terrain(tri, key.face, terrain)) {
        *terrain = tri->face_terrain(key.face);
    }
    return true;
}

bool set_terrain(uint16_t terrain)
{
    const std::vector<faces::FaceKey>& selection = faces::get_selection();
    auto before = std::make_shared<Step>();
    for (const faces::FaceKey& key : selection) {
        uint16_t now = 0;
        if (terrain_of(key, &now) && now != terrain) {
            before->terrain.emplace_back(key, now);
        }
    }
    if (before->terrain.empty()) {
        return false;
    }
    push_module_undo_labelled(before, "Set terrain");
    int count = 0;
    for (const auto& [key, old] : before->terrain) {
        count += write_terrain(key, terrain) ? 1 : 0;
    }
    view::stale_cache();
    const auto& names = terrain_names();
    const std::string name = terrain < names.size() ? core::at(names, terrain) : std::to_string(terrain);
    hud::get_message("Terrain " + name + " on " + std::to_string(count) + (count == 1 ? " face" : " faces"));
    get_log("level editor: terrain %u (%s) on %d faces", static_cast<unsigned>(terrain), name.c_str(), count);
    return true;
}

int mesh_count(uint32_t sector) { return static_cast<int>(file_meshes_of(sector).size()); }

cr::MeshSurface surface_of(uint32_t sector, int mesh)
{
    auto it = state().now.find({.sector = sector, .mesh = static_cast<uint16_t>(mesh)});
    if (it != state().now.end()) {
        return it->second;
    }
    cr::MeshSurface plain;
    plain.sector = sector;
    plain.mesh = static_cast<uint16_t>(mesh);
    return plain;
}

std::vector<uint32_t> level_materials()
{
    std::vector<uint32_t> out;
    for (const auto& [checksum, material] : materials_now()) {
        out.push_back(checksum);
    }
    return out;
}

bool set_surface(const cr::MeshSurface& surface, bool all, std::string* message)
{
    const std::vector<int> meshes = meshes_meant(surface.sector, surface.mesh, all);
    if (meshes.empty()) {
        *message = "No such mesh";
        return false;
    }
    auto before = std::make_shared<Step>();
    for (const int mesh : meshes) {
        before->meshes.push_back(surface_of(surface.sector, mesh));
    }
    push_module_undo_labelled(before, "Surface");
    bool ok = true;
    for (const int mesh : meshes) {
        cr::MeshSurface one = surface;
        one.mesh = static_cast<uint16_t>(mesh);
        ok = put(one, message) && ok;
    }
    get_log("level editor: surface of %s (%s): %s", nodes::caption(surface.sector).c_str(),
            all ? "all meshes" : ("mesh " + std::to_string(surface.mesh)).c_str(), cr::write_surface(surface).c_str());
    return ok;
}

bool home_piece(uint32_t sector)
{
    auto before = std::make_shared<Step>();
    for (const auto& [key, surface] : state().now) {
        if (key.sector == sector) {
            before->meshes.push_back(surface);
        }
    }
    for (const auto& [key, origin] : state().origins) {
        uint16_t now = origin;
        if (key.checksum == sector && terrain_of(key, &now) && now != origin) {
            before->terrain.emplace_back(key, now);
        }
    }
    if (before->meshes.empty() && before->terrain.empty()) {
        return false;
    }
    push_module_undo_labelled(before, "Surface back as the level has it");
    std::string message;
    for (const cr::MeshSurface& surface : before->meshes) {
        cr::MeshSurface plain;
        plain.sector = surface.sector;
        plain.mesh = surface.mesh;
        put(plain, &message);
    }
    for (const auto& [key, now] : before->terrain) {
        write_terrain(key, state().origins.at(key));
    }
    view::stale_cache();
    return true;
}

void prepare_all()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    layout::Extension extension;
    extension.keywords = {"faceterrain", "surface"};
    extension.capture = [] {
        std::vector<std::string> lines;
        std::map<uint32_t, cr::FaceTerrain> sectors;
        for (const auto& [key, origin] : state().origins) {
            uint16_t now = origin;
            if (terrain_of(key, &now) && now != origin) {
                sectors[key.checksum].sector = key.checksum;
                sectors[key.checksum].faces.emplace_back(key.face, now);
            }
        }
        for (const auto& [sector, faces_of] : sectors) {
            std::string text = cr::write_terrain({faces_of});
            text.pop_back();
            lines.push_back(text);
        }
        for (const auto& [key, surface] : state().now) {
            if (kept_of(key)) {
                std::string text = cr::write_surface(surface);
                text.pop_back();
                lines.push_back(text);
            }
        }
        return lines;
    };
    extension.apply = [](const std::vector<std::string>& lines) {
        int faces_set = 0;
        int meshes_set = 0;
        for (const std::string& line : lines) {
            std::istringstream in(line);
            std::string word;
            in >> word;
            std::string message;
            if (word == "faceterrain") {
                cr::FaceTerrain record;
                if (!cr::read_terrain(in, &record)) {
                    get_log("level editor: a layout's face terrain record isn't readable - skipped: %s", line.c_str());
                    continue;
                }
                for (const auto& [face, terrain] : record.faces) {
                    faces_set += write_terrain({.checksum = record.sector, .face = face}, terrain) ? 1 : 0;
                }
            } else {
                cr::MeshSurface record;
                if (!cr::read_surface(in, &record) || !put(record, &message)) {
                    get_log("level editor: a layout's surface record didn't go in (%s): %s", message.c_str(), line.c_str());
                    continue;
                }
                ++meshes_set;
            }
        }
        if (faces_set != 0 || meshes_set != 0) {
            get_log("level editor: surfaces in place - %d faces' terrain, %d meshes", faces_set, meshes_set);
        }
    };
    extension.reset = [] {
        // (the level as it shipped: every mesh and face put back - only those still the ones kept: on a new level the
        // old ones are gone with it and nothing is touched)
        std::string message;
        std::vector<MeshKey> keys;
        for (const auto& [key, surface] : state().now) {
            keys.push_back(key);
        }
        for (const MeshKey& key : keys) {
            if (kept_of(key)) {
                cr::MeshSurface plain;
                plain.sector = key.sector;
                plain.mesh = key.mesh;
                put(plain, &message);
            }
        }
        for (const auto& [key, origin] : state().origins) {
            const render::TriMeshSource* tri = faces::collision_of(key.checksum);
            if (tri && key.face < tri->tri_count()) {
                write_terrain(key, origin);
            }
        }
        state().kept.clear();
        state().now.clear();
        state().origins.clear();
        state().shown_sector = 0;
    };
    layout::add_extension(extension);
}

void tick_frame()
{
    std::vector<std::function<void()>> queue;
    queue.swap(state().queue);
    for (const auto& job : queue) {
        job();
    }
}

void inspector_section(ImFont* mono, ImFont* small_font)
{
    const SelectionIds selection = current_selection();
    const bool faces_selected = faces::has_selection();
    const bool one_piece = selection.sectors.size() == 1 && selection.objects.empty();
    if (!faces_selected && !one_piece) {
        return;
    }
    ImGui::Spacing();
    ImGui::Separator();
    if (!ImGui::CollapsingHeader(lang::tr("Surface###surfaces"), ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::PushFont(mono);
    if (faces_selected) {
        const auto& names = terrain_names();
        uint16_t first = 0;
        bool mixed = false;
        bool any = false;
        for (const faces::FaceKey& key : faces::get_selection()) {
            uint16_t t = 0;
            if (terrain_of(key, &t)) {
                mixed = mixed || (any && t != first);
                first = any ? first : t;
                any = true;
            }
        }
        const std::string shown = mixed ? lang::tr("Mixed") : (first < names.size() ? core::at(names, first) : std::to_string(first));
        if (ImGui::BeginCombo(lang::tr("Terrain"), shown.c_str())) {
            for (size_t i = 0; i < names.size(); ++i) {
                if (ImGui::Selectable(core::at(names, i).c_str(), !mixed && i == first)) {
                    state().queue.emplace_back([i] { set_terrain(static_cast<uint16_t>(i)); });
                }
            }
            ImGui::EndCombo();
        }
    }
    if (one_piece) {
        const uint32_t sector = selection.sectors.front();
        const int count = mesh_count(sector);
        if (state().shown_sector != sector) {
            state().shown_sector = sector;
            state().shown_mesh = -1;
            state().draft = surface_of(sector, 0);
            state().draft_material = -1;
        }
        const std::string mesh_label = state().shown_mesh < 0 ? lang::tr("All meshes") : lang::tr("Mesh") + std::string(" ") + std::to_string(state().shown_mesh + 1);
        if (ImGui::BeginCombo(lang::tr("Meshes"), mesh_label.c_str())) {
            if (ImGui::Selectable(lang::tr("All meshes"), state().shown_mesh < 0)) {
                state().shown_mesh = -1;
            }
            for (int i = 0; i < count; ++i) {
                const std::string label = lang::tr("Mesh") + std::string(" ") + std::to_string(i + 1);
                if (ImGui::Selectable(label.c_str(), state().shown_mesh == i)) {
                    state().shown_mesh = i;
                    state().draft = surface_of(sector, i);
                }
            }
            ImGui::EndCombo();
        }
        cr::MeshSurface& draft = state().draft;
        const std::vector<uint32_t> materials = level_materials();
        const std::string material_label = draft.material == 0U ? lang::tr("As the level has it") : nodes::caption(draft.material);
        if (ImGui::BeginCombo(lang::tr("Material"), material_label.c_str())) {
            if (ImGui::Selectable(lang::tr("As the level has it"), draft.material == 0U)) {
                draft.material = 0;
            }
            for (const uint32_t material : materials) {
                if (ImGui::Selectable(nodes::caption(material).c_str(), draft.material == material)) {
                    draft.material = material;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::Checkbox(lang::tr("Texture"), &draft.has_uv);
        if (draft.has_uv) {
            ImGui::DragFloat2(lang::tr("Offset"), &draft.uv.du, 0.01F);
            ImGui::DragFloat2(lang::tr("Scale"), &draft.uv.su, 0.01F, 0.01F, 100.0F);
            ImGui::DragFloat(lang::tr("Turn"), &draft.uv.degrees, 1.0F, -360.0F, 360.0F, "%.0f deg");
        }
        ImGui::Checkbox(lang::tr("Colour"), &draft.has_colour);
        if (draft.has_colour) {
            std::array<float, 4> rgba = {static_cast<float>((draft.colour_rgba >> 24U) & 0xFFU) / 255.0F,
                                         static_cast<float>((draft.colour_rgba >> 16U) & 0xFFU) / 255.0F,
                                         static_cast<float>((draft.colour_rgba >> 8U) & 0xFFU) / 255.0F,
                                         static_cast<float>(draft.colour_rgba & 0xFFU) / 255.0F};
            if (ImGui::ColorEdit4(lang::tr("Colour###surfacecolour"), rgba.data())) {
                auto byte = [](float f) { return static_cast<uint32_t>(std::clamp(f, 0.0F, 1.0F) * 255.0F + 0.5F); };
                draft.colour_rgba = (byte(rgba[0]) << 24U) | (byte(rgba[1]) << 16U) | (byte(rgba[2]) << 8U) | byte(rgba[3]);
            }
            int mode = draft.mode == cr::ColourMode::kPaint ? 1 : 0;
            ImGui::RadioButton(lang::tr("Tint"), &mode, 0);
            ImGui::SameLine();
            ImGui::RadioButton(lang::tr("Paint"), &mode, 1);
            draft.mode = mode == 1 ? cr::ColourMode::kPaint : cr::ColourMode::kTint;
        }
        if (ImGui::Button(lang::tr("Apply"))) {
            cr::MeshSurface applied = draft;
            applied.sector = sector;
            applied.mesh = static_cast<uint16_t>(std::max(state().shown_mesh, 0));
            const bool all = state().shown_mesh < 0;
            state().queue.emplace_back([applied, all] {
                std::string message;
                if (!set_surface(applied, all, &message)) {
                    hud::get_message(message);
                }
            });
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Home###surfacehome"))) {
            state().queue.emplace_back([sector] {
                if (!home_piece(sector)) {
                    hud::get_message("Surface already as the level has it");
                }
                state().shown_sector = 0;
            });
        }
    }
    ImGui::PopFont();
    static_cast<void>(small_font);
}

std::string automation(const std::vector<std::string>& words)
{
    // words: surface <verb> ...
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    if (verb == "terrain" && words.size() > 2) {
        // (the selected faces: a terrain by its name or index)
        const auto& names = terrain_names();
        uint16_t terrain = 0;
        bool found = false;
        for (size_t i = 0; i < names.size(); ++i) {
            if (same_name(core::at(names, i), words.at(2))) {
                terrain = static_cast<uint16_t>(i);
                found = true;
            }
        }
        if (!found && !words.at(2).empty() && std::isdigit(static_cast<unsigned char>(words.at(2).front())) != 0) {
            terrain = static_cast<uint16_t>(std::strtoul(words.at(2).c_str(), nullptr, 10));
            found = terrain < names.size();
        }
        if (!found) {
            return "error: no terrain " + words.at(2);
        }
        if (!faces::has_selection()) {
            return "error: no faces selected";
        }
        return set_terrain(terrain) ? "ok terrain " + core::at(names, terrain) : "ok unchanged";
    }
    if (verb == "faces" && words.size() > 2) {
        uint32_t sector = 0;
        if (!parse_sector(words.at(2), &sector) || !faces::select_piece(sector, false)) {
            return "error: no faces to select on " + words.at(2);
        }
        return "ok " + std::to_string(faces::get_selection().size()) + " faces";
    }
    if (verb == "show" && words.size() > 2) {
        uint32_t sector = 0;
        if (!parse_sector(words.at(2), &sector)) {
            return "error: no piece " + words.at(2);
        }
        std::string out = "ok meshes=" + std::to_string(mesh_count(sector));
        for (int i = 0; i < mesh_count(sector); ++i) {
            const render::MeshData* mesh = mesh_at(sector, i);
            out += " " + std::to_string(i) + ":" + hex8(mesh && mesh->material() ? mesh->material()->checksum() : 0U);
            const cr::MeshSurface surface = surface_of(sector, i);
            if (!cr::surface_vacant(surface)) {
                std::string record = cr::write_surface(surface);
                record.pop_back();
                out += "[" + record.substr(record.find(' ', 17) + 1) + "]";
            }
        }
        if (faces::collision_of(sector)) {
            uint16_t t = 0;
            if (terrain_of({.checksum = sector, .face = 0}, &t)) {
                out += " face0terrain=" + std::to_string(t);
            }
        }
        return out;
    }
    if ((verb == "mat" || verb == "uv" || verb == "col" || verb == "home") && words.size() > 2) {
        uint32_t sector = 0;
        if (!parse_sector(words.at(2), &sector)) {
            return "error: no piece " + words.at(2);
        }
        if (verb == "home") {
            return home_piece(sector) ? "ok" : "ok unchanged";
        }
        if (words.size() < 5) {
            return "error: surface " + verb + " <piece> <mesh|all> <value...>";
        }
        const bool all = words.at(3) == "all";
        const int mesh = all ? 0 : std::atoi(words.at(3).c_str());
        cr::MeshSurface surface = surface_of(sector, all ? 0 : mesh);
        surface.sector = sector;
        surface.mesh = static_cast<uint16_t>(mesh);
        if (verb == "mat") {
            uint32_t material = 0;
            if (words.at(4) != "none" && !fields::parse_name(words.at(4), &material)) {
                return "error: no material " + words.at(4);
            }
            surface.material = material;
        } else if (verb == "uv") {
            std::istringstream in(hex8(sector) + " 0 uv=" + words.at(4));
            cr::MeshSurface parsed;
            if (!cr::read_surface(in, &parsed)) {
                return "error: uv=<du>,<dv>,<su>,<sv>,<degrees>";
            }
            surface.has_uv = !cr::uv_identity(parsed.uv);
            surface.uv = parsed.uv;
        } else {
            std::istringstream in(hex8(sector) + " 0 col=" + words.at(4) + (words.size() > 5 && words.at(5) == "paint" ? " paint" : ""));
            cr::MeshSurface parsed;
            if (words.at(4) == "none") {
                surface.has_colour = false;
            } else if (!cr::read_surface(in, &parsed)) {
                return "error: col=<RRGGBBAA> [paint]";
            } else {
                surface.has_colour = true;
                surface.colour_rgba = parsed.colour_rgba;
                surface.mode = parsed.mode;
            }
        }
        std::string message;
        return set_surface(surface, all, &message) ? "ok" : "error: " + message;
    }
    return "error: surface terrain <name|index> | faces <piece> | show <piece> | mat|uv|col <piece> <mesh|all> <value> | home <piece>";
}

} // namespace frontend::level_editor::surfaces
