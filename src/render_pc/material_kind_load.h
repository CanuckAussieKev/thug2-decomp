#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "engine/gfx/gpu_handles.h"
#include "formats/material_kind_format.h"

// NOT ORIGINAL - a texture dictionary's material kinds (formats/material_kind_format.h) read as the dictionary loads and
// attached to its textures (engine/gfx/material_kinds.h). Nothing is read while no backend takes them (Direct3D 9, the
// Vulkan Gpu with [Graphics] rt_pbr=0): the dictionary loaders then do as before.
namespace render {

class KindPack {
public:
    // The kinds beside the dictionary `name` ("<name>.kinds"), when a backend takes them and the file is there. A
    // level's dictionary without one (skies aside): all its textures are painted (said once in the log).
    explicit KindPack(const char* name);
    // Whether any texture can get a kind here (callers skip reading their texels when not).
    [[nodiscard]] bool active() const { return all_painted_ || !entries_.empty(); }
    // `texture`'s kind attached when the pack has one worked out from these texels (its first level as the dictionary
    // stores it); counted for the log.
    void attach(GpuTexture* texture, uint32_t checksum, std::span<const uint8_t> first_level);
    // One log line for the dictionary (the kinds attached, those whose texture has other texels now); none without a file.
    void report() const;

private:
    std::string name_;
    std::vector<material_kind_format::Entry> entries_;
    uint32_t attached_ = 0;
    uint32_t stale_ = 0;
    bool all_painted_ = false;
};

} // namespace render
