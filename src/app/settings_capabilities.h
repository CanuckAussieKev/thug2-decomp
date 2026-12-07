#pragma once

// NOT ORIGINAL - this machine's capabilities for the settings model (engine/config/settings_model.h Capabilities): the
// Vulkan device the game would draw with (its probe - asked before the window, whatever renderer the ini picks, so the
// Options screen knows what switching would bring), the build (64-bit), and the data in the game folder (surface maps
// made by tools/pbr_maps, the detail-material library, the texture sets installed). Found once at start-up.

#include <cstdint>
#include <string>

#include "engine/config/settings_model.h"

namespace app {

struct FoundCapabilities {
    config::Capabilities caps;
    std::string device;  // the Vulkan device's name (empty: none)
    std::string problem; // why Vulkan can't draw here (empty when it can)
    // (round SETTINGS1 - the settings recommendation's: engine/config/settings_recommend.h)
    uint32_t device_id = 0;  // the device's PCI device id
    bool integrated = false; // an integrated GPU
    uint64_t memory_mb = 0;  // its largest device-local memory heap, in MiB
};

// Found and handed to the settings model (config::set_capabilities); asked again later, the first answer.
const FoundCapabilities& find_capabilities();
// (round SETTINGS1) The same, found now for the Vulkan device `device_index` (-1: the one the game would pick) and not
// handed to the settings model - -recommend-settings' (app/recommend_settings.h), for another ini's vulkan_device.
FoundCapabilities probe_capabilities(int device_index);

} // namespace app
