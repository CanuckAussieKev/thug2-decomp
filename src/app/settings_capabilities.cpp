// NOT ORIGINAL - this machine's capabilities for the settings model (settings_capabilities.h).

#include "app/settings_capabilities.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/no_destroy.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_state.h"
#include "engine/file/data_overlay.h"
#include "engine/file/disk.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#ifdef THUG2_VULKAN
#include "gpu_vulkan/gpu_vulkan.h"
#endif

namespace app {

namespace {

constexpr std::string_view kKindsSuffix = ".kinds"; // (formats/material_kind_format.h)
constexpr int kDeepest = 4; // (Data\models\<group>\<model>\...: the deepest a texture dictionary lies)

// The files and folders of a folder (its listing's names, "." and ".." left out).
class Listing final : public fs::FoundVisitor {
public:
    bool found(const fs::Found& file) override
    {
        const std::string_view name(file.name);
        if (name != "." && name != "..") {
            (file.folder ? folders : files).emplace_back(name);
        }
        return true;
    }
    std::vector<std::string> folders;
    std::vector<std::string> files;
};

// Whether a file ending in `suffix` - a texture dictionary's material kinds (its name + ".kinds") - is in `folder` or
// below it, `depth` folders down: where tools/material_kinds writes them (Data\levels, Data\models and the data
// overlay's levels).
bool has_files(const std::string& folder, int depth, std::string_view suffix)
{
    Listing listing;
    if (!fs::disk().list((folder + "\\*").c_str(), listing)) {
        return false;
    }
    if (std::ranges::any_of(listing.files, [suffix](const std::string& file) { return file.ends_with(suffix); })) {
        return true;
    }
    return depth > 0 && std::ranges::any_of(listing.folders, [&folder, depth, suffix](const std::string& sub) {
               std::string path = folder;
               path += "\\";
               path += sub;
               return has_files(path, depth - 1, suffix);
           });
}

FoundCapabilities find(int device_index)
{
    FoundCapabilities found;
    config::Capabilities& caps = found.caps;
    constexpr size_t kPointer64 = 8;
    caps.x64 = sizeof(void*) == kPointer64;
#ifdef THUG2_VULKAN
    const render::vulkan::Usable usable = render::vulkan::usable(device_index);
    found.device = usable.device;
    found.device_id = usable.device_id;
    found.integrated = usable.integrated;
    found.memory_mb = usable.memory_mb;
    found.problem = usable.usable ? std::string() : usable.problem;
    caps.vulkan = usable.usable;
    caps.ray_queries = usable.usable && usable.ray_queries;
    caps.vendor = usable.vendor_id;
    caps.rtx = usable.vendor_id == config::kVendorNvidia ? config::rtx_series(usable.device) : 0;
    caps.gpu = usable.device;
    caps.device_id = usable.device_id;
    caps.integrated = usable.integrated;
    caps.memory_mb = usable.memory_mb;
#else
    (void)device_index;
    found.problem = "this build was made without the Vulkan library (THUG2_VULKAN)";
#endif
    const std::string game = build_info::executable_directory();
    // (said in the log, no capability: without them every surface is lit as painted - render_pc/material_kind_load.h. Round
    // GRIT: the levels' told apart from the models' - an install with the characters' alone lit every level surface as one
    // smooth material while this line said "found")
    const bool level_kinds = has_files(game + "Data\\levels", 1, kKindsSuffix) ||
                             has_files(frontend::data_overlay::get_folder() + "\\levels", 1, kKindsSuffix);
    const bool model_kinds = has_files(game + "Data\\models", kDeepest, kKindsSuffix);
    get_log("settings: capabilities - %s%s, ray tracing %s, %s, material kinds %s",
            caps.gpu.empty() ? "no Vulkan device" : caps.gpu.c_str(),
            caps.rtx > 0 ? (" (RTX " + std::to_string(caps.rtx) + " series)").c_str() : "",
            caps.ray_queries ? "possible" : "not possible", caps.x64 ? "64-bit" : "32-bit",
            level_kinds ? "found" : model_kinds ? "found for the models only - none for the levels" : "none");
    return found;
}

} // namespace

FoundCapabilities probe_capabilities(int device_index) { return find(device_index); }

const FoundCapabilities& find_capabilities()
{
    static core::NoDestroy<FoundCapabilities> state;
    static bool made = false;
    if (!made) {
        made = true;
        state.get() = find(build_info::get_int(build_info::kGraphics, "vulkan_device", -1));
        config::set_capabilities(state.get().caps);
    }
    return state.get();
}

} // namespace app
