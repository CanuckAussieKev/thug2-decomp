// NOT ORIGINAL - a texture dictionary's material kinds (material_kind_load.h).
#include "render_pc/material_kind_load.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "engine/file/file_load.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/material_kinds.h"
#include "engine/gfx/rt_material_table.h"
#include "formats/material_kind_format.h"
#include "platform/run_log.h"

namespace render {

namespace {

namespace mkf = material_kind_format;

constexpr const char* kSuffix = ".kinds";
constexpr uint32_t kLargestFile = 16U * 1024U * 1024U;

// A level's world or object dictionary (its skies have no kinds: they aren't lit).
bool level_dictionary(const char* name)
{
    std::string lower(name);
    std::ranges::transform(lower, lower.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return (lower.starts_with("levels\\") || lower.find("\\levels\\") != std::string::npos) &&
           lower.find("_sky") == std::string::npos;
}

std::vector<uint8_t> read_file(const std::string& name)
{
    std::vector<uint8_t> bytes;
    file::Hdl handle = file::unseal(name.c_str(), "rb");
    if (handle == nullptr) {
        return bytes;
    }
    const uint32_t size = file::get_file_size(handle);
    if (size > 0 && size <= kLargestFile) {
        bytes.resize(size);
        if (file::get_take_in(bytes.data(), static_cast<int>(size), 1, handle) != static_cast<int>(size)) {
            bytes.clear();
        }
    }
    file::shut(handle);
    return bytes;
}

rt::MaterialKind kind_of(uint8_t number)
{
    return number < rt::kMaterialKindCount ? static_cast<rt::MaterialKind>(number) : rt::MaterialKind::kPainted;
}

} // namespace

KindPack::KindPack(const char* name)
{
    if (surface::material_kinds() == nullptr || name == nullptr) {
        return;
    }
    name_ = std::string(name) + kSuffix;
    if (!file::is_present(name_.c_str())) {
        if (level_dictionary(name)) {
            all_painted_ = true;
            get_log("material kinds: %s - none: its surfaces are all lit as one painted material "
                    "(tools/material_kinds/material_kinds.ts make)",
                    name_.c_str());
        }
        return;
    }
    if (!mkf::read_entries(read_file(name_), &entries_)) {
        get_log("material kinds: %s isn't a material-kinds file (or is damaged) - not used", name_.c_str());
        entries_.clear();
        all_painted_ = level_dictionary(name);
    }
}

void KindPack::attach(GpuTexture* texture, uint32_t checksum, std::span<const uint8_t> first_level)
{
    surface::MaterialKinds* const kinds = surface::material_kinds();
    if (!active() || kinds == nullptr || texture == nullptr) {
        return;
    }
    if (all_painted_) {
        kinds->attach(texture, {});
        return;
    }
    const mkf::Entry* const entry = mkf::find(entries_, checksum, mkf::content_hash(first_level));
    if (entry == nullptr) {
        stale_ += std::ranges::any_of(entries_, [&](const mkf::Entry& other) { return other.checksum == checksum; }) ? 1U : 0U;
        return;
    }
    kinds->attach(texture, {.kind = kind_of(entry->kind),
                            .model = (entry->flags & mkf::kFlagModel) != 0U,
                            .strands_u = (entry->flags & mkf::kFlagStrandsU) != 0U,
                            .mean_albedo = mkf::mean_albedo_of(entry->mean_albedo)});
    ++attached_;
}

void KindPack::report() const
{
    if (entries_.empty()) {
        return;
    }
    get_log("material kinds: %s - %u of %zu attached%s", name_.c_str(), attached_, entries_.size(),
            stale_ != 0 ? " (some textures' texels aren't those the kinds were made from: make them again)" : "");
}

} // namespace render
