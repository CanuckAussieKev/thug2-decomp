#pragma once

#include <cstddef>
#include <cstdint>

#include "base/core/layout_32bit.h"
#include "engine/gfx/engine_mesh.h"

// The PC mesh (Nx engine): a model's geometry - its scene and hierarchy - and its skin data, the strip breaks a
// skinned model's triangles need ("<name>.cas.xbx" for "<name>.skin.xbx", or the same data in memory): a version, a
// bone count from version 2 on, then 12-byte records sorted by their second word (SceneRef::break_strips' records).
namespace render {

struct SceneRef;
struct PcScene;

// A strip break (16 bytes: the file's 12 and a word cleared): a mask, mesh << 16 | an index, two more indices.
struct StripBreak {
    uint32_t mask;
    uint32_t mesh_and_index_;
    uint32_t indices;
    uint32_t strip_index_;
};
constexpr std::size_t kStripBreakBytes = 0x10;

static_assert(sizeof(StripBreak) == kStripBreakBytes, "layout must match the original");

// 0x004B7AF0 (Ghidra never made it: qsort's comparison): by the records' second word.
int compare_strip_breaks(const void* a, const void* b);

constexpr std::size_t kPcMeshSceneOffset = 0xC8; // (0xC4 / 0xC8 in the original: the engine's SubMesh has one more
constexpr std::size_t kPcMeshBytes = 0xCC;       // word of ours, skin_version_)

// The PC mesh (0xC8 bytes, vtable 0x0064A490; the engine's SubMesh - its hierarchy the scene's, SHierarchyNode).
class PcMesh final : public SubMesh {
public:
    PcMesh(const PcMesh&) = delete;
    PcMesh& operator=(const PcMesh&) = delete;
    // 0x004B7B30
    PcMesh() = default;
    // 0x004B7D50: for a model file: a "skin" one has its skin file (".cas.xbx" in place of ".skin.xbx", lower case)
    // loaded.
    explicit PcMesh(const char* name);
    // 0x004B7E30 (0x004B7F00 the scalar deleting destructor): the breaks freed, the scene unloaded (with its
    // collision), then the engine's.
    ~PcMesh() override;

    // The fields other code reads and sets.
    [[nodiscard]] StripBreak* breaks() const { return breaks_; }
    void set_breaks(StripBreak* value) { breaks_ = value; }
    [[nodiscard]] uint32_t break_count() const { return break_count_; }
    void set_break_count(uint32_t value) { break_count_ = value; }
    [[nodiscard]] PcScene* scene() const { return scene_; }

private:
    StripBreak* breaks_{};    // +0xC0 (the original's +0xBC; each of these one word on)
    uint32_t break_count_{}; // +0xC4
    PcScene* scene_{};        // +0xC8: the scene loaded with it (a model file's)

public:

    // 0x004B7B50: the skin file read (opened "rb"). Whether it had breaks.
    bool load_skin_file(const char* name);
    // 0x004B7C60: the same from memory (`size` bytes; scene_format.h's skin).
    bool load_skin_from_memory(const uint8_t* data, size_t size);
    // 0x004B7EB0: load_skin_from_memory when there is data.
    void load_skin(const uint8_t* data, size_t size);
    // 0x004B7ED0: its scene, and the scene's hierarchy.
    void choose_scene(PcScene* scene);
private:
    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(PcMesh, scene_) == kPcMeshSceneOffset && sizeof(PcMesh) == kPcMeshBytes),
                      "layout must match the original");
    }
};

} // namespace render
