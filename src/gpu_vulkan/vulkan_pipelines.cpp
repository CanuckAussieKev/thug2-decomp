// NOT ORIGINAL - the Vulkan Gpu's pipelines and their caches (vulkan_pipelines.h).
#include "gpu_vulkan/vulkan_pipelines.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/layout_32bit.h"
#include "engine/file/disk.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/rt_cel.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_shaders.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/vulkan_draw_state.h"
#include "gpu_vulkan/vulkan_pipeline_count.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

// The 64-bit build keeps its caches in files of its own: the pipeline cache is the driver's data, and a 32-bit and a
// 64-bit driver are different binaries whose caches may carry the same device UUID in their headers; the shader file
// goes with it, so that each build's pair stays together. The 32-bit build's names are unchanged.
constexpr const char* kShaderFile =
    core::kPointers32Bit ? "thug2-decomp-vulkan-shaders.bin" : "thug2-decomp-vulkan-shaders-x64.bin";
constexpr const char* kPipelineFile =
    core::kPointers32Bit ? "thug2-decomp-vulkan-pipelines.bin" : "thug2-decomp-vulkan-pipelines-x64.bin";
// (round HITCH) the keys the levels' draws used (Pipelines::SceneKey), each with the run that last used it
constexpr const char* kKeyFile = core::kPointers32Bit ? "thug2-decomp-vulkan-keys.bin" : "thug2-decomp-vulkan-keys-x64.bin";
constexpr uint32_t kKeyFileMagic = 0x4B324854U; // "TH2K"
// (a key's bytes are the build's PipelineKey: a file written with another layout - its size in the header - is not
// read; a change of the key's meaning without one of its size bumps this)
constexpr uint32_t kKeyFileVersion = 1;
// The keys kept (a key is ~150 bytes: ~2.5 MB at most) - the newest runs' first - and the runs of a level whose keys are
// made ahead when it comes up (a key the level last used before them - other settings, other builds' keys - waits for
// a draw that wants it)
constexpr std::size_t kMostKeys = 16384;
constexpr uint32_t kKeyRunsMadeAhead = 4;
// The workers that make pipelines ahead: a few - the game's own threads, the driver's and the loading go on beside them
constexpr unsigned kMostWorkers = 3;
constexpr uint32_t kShaderFileMagic = 0x53324854U; // "TH2S"
constexpr uint32_t kShaderFileVersion = 2;
constexpr uint32_t kPipelineFileMagic = 0x50324854U; // "TH2P"
constexpr uint32_t kPipelineFileVersion = 2; // (round STUTTER: the list of the cache's parts - before, a blob a pipeline)
// The files' sizes are bounded (the freeze audit: they reached 90 + 44 MB): a save keeps the entries the newest runs
// used, up to these.
// (round QUITNET: 24 -> 32 MB - the ray-tracing passes' modules too; round STUTTER: 64 MB - Boston's ~760 modules alone
// are 33.5 MB, so every run of it dropped ~160 and compiled them again, 2.5 s of the workers' time under its cover)
constexpr std::size_t kShaderCacheBytes = 64U << 20U;
// (round STUTTER) the pipeline cache's parts in all, and the size at which the open part is closed and a new one begun
// (Boston's 850 pipelines: 32 MB of the device's cache data) - eight parts or so, the least recently used dropped whole
constexpr std::size_t kPipelineCacheBytes = 256U << 20U;
constexpr std::size_t kCachePartBytes = 32U << 20U;
constexpr std::size_t kMostPartIdentities = 1U << 20U; // (a sanity limit for the list's entries)
constexpr uint64_t kFnvOffset = 0xCBF29CE484222325ULL;
constexpr uint64_t kFnvPrime = 0x100000001B3ULL;
constexpr double kMegabyte = 1024.0 * 1024.0;
constexpr double kMillisecondsPerSecond = 1000.0;
constexpr double kSlowPipelineSeconds = 0.008; // a pipeline (its shaders compiled and made) slower than this: logged
constexpr double kSlowAheadSeconds = 2.0; // (round RR2: a worker's pipeline named in the log past this)
constexpr std::size_t kMostSpirvWords = 1U << 20U; // (a sanity limit for the file's entries)

uint64_t fnv1a(std::span<const uint8_t> bytes)
{
    uint64_t hash = kFnvOffset;
    for (const uint8_t byte : bytes) {
        hash = (hash ^ byte) * kFnvPrime;
    }
    return hash;
}

uint64_t text_hash(const std::string& text)
{
    const std::span<const char> chars(text);
    uint64_t hash = kFnvOffset;
    for (const char ch : chars) {
        hash = (hash ^ static_cast<uint8_t>(ch)) * kFnvPrime;
    }
    return hash;
}

double seconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// A whole file's bytes (empty when it isn't there).
std::vector<uint8_t> read_file(const std::string& path)
{
    std::vector<uint8_t> bytes;
    fs::DiskStream* const in = fs::disk().open_stream(path.c_str(), "rb", fs::StreamSharing::kAll);
    if (in == nullptr) {
        return bytes;
    }
    if (fs::disk().stream_seek(in, 0, SEEK_END) == 0) {
        const long size = fs::disk().stream_tell(in);
        if (size > 0 && fs::disk().stream_seek(in, 0, SEEK_SET) == 0) {
            bytes.resize(static_cast<std::size_t>(size));
            const std::size_t got = fs::disk().stream_read(in, bytes.data(), 1, bytes.size());
            bytes.resize(got);
        }
    }
    fs::disk().stream_close(in);
    return bytes;
}

// (the caches' saver, off the drawing thread) `bytes` written beside `path` and moved over it: a reader - the next
// start - never sees half a file. (The disk layer's calls hold no state of their own: a thread may make them.)
bool write_file_replacing(const std::string& path, std::span<const uint8_t> bytes)
{
    const std::string temporary = path + ".saving";
    fs::DiskStream* const out = fs::disk().open_stream(temporary.c_str(), "wb", fs::StreamSharing::kAll);
    if (out == nullptr) {
        return false;
    }
    const std::size_t written = fs::disk().stream_write(out, bytes.data(), 1, bytes.size());
    if (fs::disk().stream_close(out) != 0 || written != bytes.size()) {
        fs::disk().remove(temporary.c_str());
        return false;
    }
    return fs::disk().replace(temporary.c_str(), path.c_str(), false);
}

// (round STUTTER) A cache part's file: the pipeline file's name with the part's number before its extension.
std::string part_file(const std::string& folder, uint32_t id)
{
    const std::string name = kPipelineFile;
    const std::size_t dot = name.rfind('.');
    return folder + name.substr(0, dot) + "." + std::to_string(id) + name.substr(dot);
}

// (round STUTTER) Whether cache data is this device's and this driver's: the header every pipeline cache begins with
// (VkPipelineCacheHeaderVersionOne - its length, its version, the vendor, the device, the driver's cache UUID). The
// driver takes no other's data either (it would start empty), but a part whose data was refused would still list its
// pipelines.
bool cache_data_fits(std::span<const uint8_t> data, const VkPhysicalDeviceProperties& device)
{
    constexpr std::size_t kHeaderBytes = 16 + VK_UUID_SIZE;
    if (data.size() < kHeaderBytes) {
        return false;
    }
    std::array<uint32_t, 4> words{};
    std::memcpy(words.data(), data.data(), sizeof(words));
    return std::get<0>(words) >= kHeaderBytes && std::get<1>(words) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
           std::get<2>(words) == device.vendorID && std::get<3>(words) == device.deviceID &&
           std::memcmp(data.subspan(sizeof(words)).data(), std::data(device.pipelineCacheUUID), VK_UUID_SIZE) == 0;
}

// A little-endian reader over a file's bytes.
class Reader {
public:
    explicit Reader(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    template <typename T>
    bool read(T* value)
    {
        if (at_ + sizeof(T) > bytes_.size()) {
            return false;
        }
        std::memcpy(value, bytes_.subspan(at_, sizeof(T)).data(), sizeof(T));
        at_ += sizeof(T);
        return true;
    }
    bool read_words(std::size_t count, std::vector<uint32_t>* words)
    {
        const std::size_t size = count * sizeof(uint32_t);
        if (at_ + size > bytes_.size()) {
            return false;
        }
        words->resize(count);
        std::memcpy(words->data(), bytes_.subspan(at_, size).data(), size);
        at_ += size;
        return true;
    }

    bool read_bytes(std::size_t size, std::vector<uint8_t>* data)
    {
        if (at_ + size > bytes_.size()) {
            return false;
        }
        data->assign(bytes_.begin() + static_cast<std::ptrdiff_t>(at_),
                     bytes_.begin() + static_cast<std::ptrdiff_t>(at_ + size));
        at_ += size;
        return true;
    }

private:
    std::span<const uint8_t> bytes_;
    std::size_t at_ = 0;
};

template <typename T>
void append(std::vector<uint8_t>& out, const T& value)
{
    std::array<uint8_t, sizeof(T)> raw{};
    std::memcpy(raw.data(), &value, sizeof(T));
    out.insert(out.end(), raw.begin(), raw.end());
}

} // namespace

std::size_t PipelineKeyHash::operator()(const PipelineKey& key) const
{
    std::array<uint8_t, sizeof(PipelineKey)> raw{};
    std::memcpy(raw.data(), &key, sizeof(PipelineKey));
    return static_cast<std::size_t>(fnv1a(raw));
}

std::size_t PipelineKeyTableHash::operator()(const PipelineKey& key) const
{
    constexpr std::size_t kWords = (sizeof(PipelineKey) + sizeof(uint64_t) - 1) / sizeof(uint64_t);
    std::array<uint64_t, kWords> words{};
    std::memcpy(words.data(), &key, sizeof(PipelineKey));
    constexpr uint64_t kMix = 0x9E3779B97F4A7C15ULL;
    constexpr unsigned kFold = 29;
    uint64_t hash = sizeof(PipelineKey);
    for (const uint64_t word : words) {
        hash = (hash ^ word) * kMix;
        hash ^= hash >> kFold;
    }
    return static_cast<std::size_t>(hash);
}

// (round TRAIN) The draws' set 0 bindings (push descriptors), the one definition the pipelines and the shader check
// (ff_shader_check) both lay out - the check had its own copy without the water's, the snow's, the paint's, the wet
// ground's and the emission map's bindings.
std::vector<VkDescriptorSetLayoutBinding> draw_set_bindings(bool ray_queries)
{
    constexpr std::size_t kWaterBindings = 5; // (NOT ORIGINAL - rt_water: kWaterUniformsBinding - kWaterWavesBinding)
    constexpr std::size_t kDetailBindings = 2; // (NOT ORIGINAL - rt_detail: kDetailUniformsBinding, kDetailMapBinding)
    constexpr std::size_t kSnowBindings = 2;   // (NOT ORIGINAL - snow: kSnowUniformsBinding, kSnowSkyBinding)
    constexpr std::size_t kPaintBindings = 3;  // (NOT ORIGINAL - paint: kPaintUniformsBinding - kPaintPlaceBinding)
    constexpr std::size_t kWetBindings = 2;    // (NOT ORIGINAL - rain: kWetUniformsBinding, kWetMapBinding)
    constexpr std::size_t kEmissionBindings = 1; // (NOT ORIGINAL - round SUBPIX: kEmissionMapBinding)
    std::array<VkDescriptorSetLayoutBinding, 2 + kStageCount + 4 + kWaterBindings + kDetailBindings + kSnowBindings +
                                                 kPaintBindings + kWetBindings + kEmissionBindings>
        bindings{};
    core::at(bindings, 0) = {.binding = kVertexUniformsBinding,
                             .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                             .descriptorCount = 1,
                             .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
                             .pImmutableSamplers = nullptr};
    core::at(bindings, 1) = {.binding = kFragmentUniformsBinding,
                             .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                             .descriptorCount = 1,
                             .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                             .pImmutableSamplers = nullptr};
    for (uint32_t stage = 0; stage < kStageCount; ++stage) {
        core::at(bindings, 2 + stage) = {.binding = kFirstTextureBinding + stage,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                         .pImmutableSamplers = nullptr};
    }
    // (NOT ORIGINAL - rt_pbr, vulkan_surface.h) the per-pixel lighting's block and surface map: pushed only for the keys
    // that read them, so the other draws' shaders and descriptors are as before
    core::at(bindings, 2 + kStageCount) = {.binding = kSurfaceUniformsBinding,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .pImmutableSamplers = nullptr};
    core::at(bindings, 3 + kStageCount) = {.binding = kSurfaceMapBinding,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .pImmutableSamplers = nullptr};
    // (added by cel shading - vulkan_cel.h) its block, and with ray queries the frame's scene: pushed only for the keys
    // that read them. The scene is the array's last (left out of a layout without ray queries).
    constexpr std::size_t kCelBlockSlot = 4 + kStageCount;
    constexpr std::size_t kWaterFirstSlot = kCelBlockSlot + 1;
    constexpr std::size_t kDetailFirstSlot = kWaterFirstSlot + kWaterBindings;
    constexpr std::size_t kSnowFirstSlot = kDetailFirstSlot + kDetailBindings;
    constexpr std::size_t kPaintFirstSlot = kSnowFirstSlot + kSnowBindings;
    constexpr std::size_t kWetFirstSlot = kPaintFirstSlot + kPaintBindings;
    constexpr std::size_t kEmissionSlot = kWetFirstSlot + kWetBindings;
    constexpr std::size_t kCelSceneSlot = kEmissionSlot + kEmissionBindings;
    static_assert(kCelSceneSlot + 1 == bindings.size(), "the scene is the last binding");
    core::at(bindings, kCelBlockSlot) = {.binding = kCelUniformsBinding,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .pImmutableSamplers = nullptr};
    core::at(bindings, kCelSceneSlot) = {.binding = kCelSceneBinding,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .pImmutableSamplers = nullptr};
    // (NOT ORIGINAL - rt_water, vulkan_water.h) the water's block, the copy behind it, the sky and the ripples: pushed only
    // for water draws. The block and the depth behind are the vertex shader's too (rt_water_geometry: the moving surface).
    for (uint32_t water = 0; water < kWaterBindings; ++water) {
        const uint32_t binding = kWaterUniformsBinding + water;
        const bool both = binding == kWaterUniformsBinding || binding == kWaterDepthBinding;
        core::at(bindings, kWaterFirstSlot + water) = {
            .binding = binding,
            .descriptorType = water == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = both ? VkShaderStageFlags{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT}
                               : VkShaderStageFlags{VK_SHADER_STAGE_FRAGMENT_BIT},
            .pImmutableSamplers = nullptr};
    }
    static_assert(kWaterWavesBinding == kWaterUniformsBinding + kWaterBindings - 1, "the water's bindings follow each other");
    // (NOT ORIGINAL - rt_detail / rt_delight, vulkan_detail.h) the detail layer's block and texture: pushed only for the
    // keys that read them
    core::at(bindings, kDetailFirstSlot) = {.binding = kDetailUniformsBinding,
                                            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                            .descriptorCount = 1,
                                            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                            .pImmutableSamplers = nullptr};
    core::at(bindings, kDetailFirstSlot + 1) = {.binding = kDetailMapBinding,
                                                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                .descriptorCount = 1,
                                                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                                .pImmutableSamplers = nullptr};
    // (NOT ORIGINAL - snow, vulkan_snow.h) the snow's block and the level's sky map: pushed only for the keys that read them
    core::at(bindings, kSnowFirstSlot) = {.binding = kSnowUniformsBinding,
                                          .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                          .descriptorCount = 1,
                                          .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                          .pImmutableSamplers = nullptr};
    core::at(bindings, kSnowFirstSlot + 1) = {.binding = kSnowSkyBinding,
                                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .descriptorCount = 1,
                                              .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                              .pImmutableSamplers = nullptr};
    // (NOT ORIGINAL - paint, vulkan_paint.h) the paint's block, its coats and places: pushed only for the keys that read them
    for (uint32_t paint = 0; paint < kPaintBindings; ++paint) {
        core::at(bindings, kPaintFirstSlot + paint) = {
            .binding = kPaintUniformsBinding + paint,
            .descriptorType = paint == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            .pImmutableSamplers = nullptr};
    }
    static_assert(kPaintPlaceBinding == kPaintUniformsBinding + kPaintBindings - 1, "the paint's bindings follow each other");
    // (NOT ORIGINAL - rain, vulkan_rain.h) the wet ground's block and the precipitation occlusion map: pushed only for the
    // keys that read them
    core::at(bindings, kWetFirstSlot) = {.binding = kWetUniformsBinding,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                         .pImmutableSamplers = nullptr};
    core::at(bindings, kWetFirstSlot + 1) = {.binding = kWetMapBinding,
                                             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                             .descriptorCount = 1,
                                             .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                             .pImmutableSamplers = nullptr};
    // (NOT ORIGINAL - round SUBPIX) a relit surface's emission map: pushed only for the keys that read it (kSurfaceRelit)
    core::at(bindings, kEmissionSlot) = {.binding = kEmissionMapBinding,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                         .pImmutableSamplers = nullptr};
    return {bindings.begin(), bindings.end() - (ray_queries ? 0 : 1)};
}

// (round TRAIN) Set 1's bindings: the view's light inputs (ff_uniforms.h kLightInputsSet).
std::vector<VkDescriptorSetLayoutBinding> light_set_bindings()
{
    std::array<VkDescriptorSetLayoutBinding, kLightInputCount> light_bindings{};
    for (uint32_t light = 0; light < kLightInputCount; ++light) {
        core::at(light_bindings, light) = {.binding = light,
                                           .descriptorType = light == kLightGuidesBinding ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                                          : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                           .pImmutableSamplers = nullptr};
    }
    return {light_bindings.begin(), light_bindings.end()};
}

bool Pipelines::init(VkDevice device, VkPhysicalDevice physical, const std::string& folder, bool ray_queries,
                     VkDescriptorSetLayout scene_materials)
{
    device_ = device;
    physical_ = physical;
    folder_ = folder;
    // (round BIND) the tracing fragments read the material table (set 2): none can be made without it
    ray_queries_ = ray_queries && scene_materials != VK_NULL_HANDLE;
    ray_queries = ray_queries_;
    const std::vector<VkDescriptorSetLayoutBinding> bindings = draw_set_bindings(ray_queries);
    const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                   .pNext = nullptr,
                                                   .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                   .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                   .pBindings = bindings.data()};
    if (vkCreateDescriptorSetLayout(device_, &set_info, nullptr, &set_layout_) != VK_SUCCESS) {
        return false;
    }
    // (NOT ORIGINAL - round V, vulkan_surface_light.h; round FL: a set of their own) the view's light inputs: set 1, one
    // descriptor set a view (vulkan_surface_light.cpp), bound for the keys that read them
    const std::vector<VkDescriptorSetLayoutBinding> light_bindings = light_set_bindings();
    const VkDescriptorSetLayoutCreateInfo light_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .bindingCount = kLightInputCount,
                                                     .pBindings = light_bindings.data()};
    if (vkCreateDescriptorSetLayout(device_, &light_info, nullptr, &light_set_layout_) != VK_SUCCESS) {
        return false;
    }
    static_assert(kLightInputsSet == 1, "the light inputs' set follows the draws' pushed set");
    // (NOT ORIGINAL - round BIND) set 2: the ray-tracing material table (vulkan_rt_materials.h - its own layout, bound
    // as the table's descriptor set) - the tracing fragments' rays read it (ff_uniforms.h kSceneMaterialsSet)
    static_assert(kSceneMaterialsSet == 2, "the material table's set follows the light inputs'");
    const std::array<VkDescriptorSetLayout, 3> set_layouts{set_layout_, light_set_layout_, scene_materials};
    const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                 .pNext = nullptr,
                                                 .flags = 0,
                                                 .setLayoutCount = ray_queries_ ? 3U : 2U,
                                                 .pSetLayouts = set_layouts.data(),
                                                 .pushConstantRangeCount = 0,
                                                 .pPushConstantRanges = nullptr};
    if (vkCreatePipelineLayout(device_, &layout_info, nullptr, &layout_) != VK_SUCCESS) {
        return false;
    }
    load(folder);
    set_spirv_store(this); // (round QUITNET: the ray-tracing passes' modules kept with the draws')
    start_workers(); // (round HITCH: the keys made ahead)
    if (last_first_scene_ != 0) {
        queue_scene(last_first_scene_); // (round FASTBOOT: most likely this run's first level too)
    }
    return true;
}

std::shared_ptr<const std::vector<uint32_t>> Pipelines::kept_spirv(uint64_t hash)
{
    const std::scoped_lock lock(mutex_);
    const auto kept = spirv_.find(hash);
    if (kept == spirv_.end() || !kept->second.words) {
        return nullptr;
    }
    ++stats_.shaders_from_disk;
    kept->second.used = generation_; // (kept in the next save: this run used it)
    return kept->second.words;
}

void Pipelines::keep_spirv(uint64_t hash, const std::vector<uint32_t>& words)
{
    const std::scoped_lock lock(mutex_);
    ++stats_.shaders_compiled;
    spirv_.insert_or_assign(hash, SpirvEntry{.words = std::make_shared<const std::vector<uint32_t>>(words), .used = generation_});
    dirty_ = true;
    shaders_changed_ = true;
}

void Pipelines::load_parts(const std::string& folder, uint32_t* newest)
{
    if (folder.empty() || device_ == nullptr || physical_ == nullptr || cold_shaders()) {
        return;
    }
    const std::vector<uint8_t> list_bytes = read_file(folder + kPipelineFile);
    Reader list(list_bytes);
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t generation = 0;
    uint32_t count = 0;
    if (!list.read(&magic) || !list.read(&version) || !list.read(&generation) || !list.read(&count) ||
        magic != kPipelineFileMagic || version != kPipelineFileVersion) {
        return; // (none yet, or an older build's file of blobs: written anew by the first save)
    }
    *newest = std::max(*newest, generation);
    std::vector<CachePart> listed;
    for (uint32_t entry = 0; entry < count; ++entry) {
        CachePart part;
        uint32_t identities = 0;
        uint64_t bytes = 0;
        if (!list.read(&part.id) || !list.read(&part.used) || !list.read(&bytes) || !list.read(&identities) ||
            identities > kMostPartIdentities) {
            break;
        }
        part.bytes = static_cast<std::size_t>(bytes);
        part.unread = true;
        part.identities.resize(identities);
        bool whole = true;
        for (uint64_t& identity : part.identities) {
            whole = whole && list.read(&identity);
        }
        if (!whole) {
            break;
        }
        next_part_ = std::max(next_part_, part.id + 1);
        listed.push_back(std::move(part));
    }
    // the parts the newest runs made pipelines from, up to the size; the others' files go
    std::ranges::stable_sort(listed, [](const CachePart& left, const CachePart& right) { return left.used > right.used; });
    std::size_t total = 0;
    std::size_t dropped = 0;
    for (CachePart& part : listed) {
        if (total + part.bytes <= kPipelineCacheBytes) {
            total += part.bytes;
            continue;
        }
        fs::disk().remove(part_file(folder, part.id).c_str());
        part.unread = false; // (marks it dropped, below)
        ++dropped;
        dirty_ = true; // (the list written without it)
    }
    std::erase_if(listed, [](const CachePart& part) { return !part.unread; });
    std::ranges::sort(listed, [](const CachePart& left, const CachePart& right) { return left.id < right.id; });
    std::size_t pipelines = 0;
    for (CachePart& part : listed) {
        for (const uint64_t identity : part.identities) {
            part_of_.insert_or_assign(identity, parts_.size());
        }
        pipelines += part.identities.size();
        parts_.push_back(std::move(part));
    }
    get_log("vulkan: the pipeline cache: %zu parts listed - %.1f MB, %zu pipelines; %zu parts dropped (not used by the newest "
            "runs within %zu MB)",
            parts_.size(), static_cast<double>(total) / kMegabyte, pipelines, dropped,
            static_cast<std::size_t>(static_cast<double>(kPipelineCacheBytes) / kMegabyte));
}

void Pipelines::read_part(std::size_t part)
{
    const std::scoped_lock reading(part_read_);
    uint32_t id = 0;
    {
        const std::scoped_lock lock(mutex_);
        if (!core::at(parts_, part).unread) {
            return; // (another thread read it meanwhile)
        }
        id = core::at(parts_, part).id;
    }
    const auto began = std::chrono::steady_clock::now();
    const std::string path = part_file(folder_, id);
    const std::vector<uint8_t> data = read_file(path);
    VkPhysicalDeviceProperties device{};
    vkGetPhysicalDeviceProperties(physical_, &device);
    VkPipelineCache cache = VK_NULL_HANDLE;
    const VkPipelineCacheCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                                         .pNext = nullptr,
                                         .flags = 0,
                                         .initialDataSize = data.size(),
                                         .pInitialData = data.data()};
    const bool taken =
        cache_data_fits(data, device) && vkCreatePipelineCache(device_, &info, nullptr, &cache) == VK_SUCCESS;
    std::size_t pipelines = 0;
    {
        const std::scoped_lock lock(mutex_);
        CachePart& read = core::at(parts_, part);
        read.unread = false;
        pipelines = read.identities.size();
        if (taken) {
            read.cache = cache;
        } else {
            // given up: its pipelines are made anew, in another part (this one counts as full - open_part_locked)
            for (const uint64_t identity : read.identities) {
                part_of_.erase(identity);
            }
            read.identities.clear();
            read.bytes = kCachePartBytes;
            dirty_ = true; // (the list written without it)
        }
    }
    if (taken) {
        get_log("vulkan: the pipeline cache's part %u read in %.0f ms - %.1f MB, %zu pipelines", id,
                seconds_since(began) * kMillisecondsPerSecond, static_cast<double>(data.size()) / kMegabyte, pipelines);
    } else {
        fs::disk().remove(path.c_str());
        get_log("vulkan: the pipeline cache's part %u given up (%zu bytes: not there, or another device's or driver's "
                "cache data) - its %zu pipelines are compiled again",
                id, data.size(), pipelines);
    }
}

std::size_t Pipelines::open_part_locked()
{
    if (!parts_.empty() && parts_.back().bytes < kCachePartBytes) {
        return parts_.size() - 1;
    }
    CachePart part;
    part.id = next_part_++;
    part.used = generation_;
    const VkPipelineCacheCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                                         .pNext = nullptr,
                                         .flags = 0,
                                         .initialDataSize = 0,
                                         .pInitialData = nullptr};
    // (a cold run - [debug] cold_shaders - keeps none: its modules are no other run's)
    if (cold_shaders() || vkCreatePipelineCache(device_, &info, nullptr, &part.cache) != VK_SUCCESS) {
        part.cache = VK_NULL_HANDLE; // (its pipelines made without a cache; nothing of it written)
    }
    parts_.push_back(std::move(part));
    return parts_.size() - 1;
}

uint64_t Pipelines::module_hash(VkShaderModule module) const
{
    const std::scoped_lock lock(mutex_);
    const auto found = module_hashes_.find(module);
    return found != module_hashes_.end() ? found->second : 0;
}

void Pipelines::load(const std::string& folder)
{
    uint32_t newest = 0;
    if (!folder.empty()) {
        const std::vector<uint8_t> shader_bytes = read_file(folder + kShaderFile);
        Reader reader(shader_bytes);
        uint32_t magic = 0;
        uint32_t version = 0;
        uint32_t generation = 0;
        uint32_t count = 0;
        if (reader.read(&magic) && reader.read(&version) && reader.read(&generation) && reader.read(&count) &&
            magic == kShaderFileMagic && version == kShaderFileVersion) {
            newest = std::max(newest, generation);
            for (uint32_t entry = 0; entry < count; ++entry) {
                uint64_t hash = 0;
                uint32_t used = 0;
                uint32_t words = 0;
                std::vector<uint32_t> spirv;
                if (!reader.read(&hash) || !reader.read(&used) || !reader.read(&words) || words > kMostSpirvWords ||
                    !reader.read_words(words, &spirv)) {
                    break;
                }
                spirv_.emplace(hash, SpirvEntry{.words = std::make_shared<const std::vector<uint32_t>>(std::move(spirv)),
                                                .used = used});
            }
        }
    }
    load_parts(folder, &newest);
    generation_ = newest + 1;
    // (round HITCH) the levels' keys: each kept when this build's device could make it (a ray query's only with ray
    // queries; the key as normalised keeps it - a stale key's shaders are never generated)
    if (!folder.empty()) {
        const std::vector<uint8_t> key_bytes = read_file(folder + kKeyFile);
        Reader reader(key_bytes);
        uint32_t magic = 0;
        uint32_t version = 0;
        uint32_t size = 0;
        uint32_t count = 0;
        if (reader.read(&magic) && reader.read(&version) && reader.read(&size) && reader.read(&count) &&
            magic == kKeyFileMagic && version == kKeyFileVersion && size == sizeof(PipelineKey)) {
            for (uint32_t entry = 0; entry < count && entry < kMostKeys; ++entry) {
                SceneKey key;
                uint32_t used = 0;
                if (!reader.read(&key.scene) || !reader.read(&used) || !reader.read(&key.key)) {
                    break;
                }
                if (makeable(key.key)) {
                    keys_.emplace(key, used);
                }
            }
            if (!reader.read(&last_first_scene_)) { // (round FASTBOOT: after the keys - an older file has none)
                last_first_scene_ = 0;
            }
        }
    }
}

namespace {

// What a save writes: the entries as they were when it was asked for (the data shared, never copied).
struct Snapshot {
    uint32_t generation = 1;
    std::vector<std::pair<uint64_t, Pipelines::SpirvEntry>> shaders;
    // (round BMXLOAD) false: no shader compiled since the file was written - it is left as it is. A key drawn for the
    // first time asked for a save every few seconds of play, and each wrote all 64 MB again.
    bool shaders_kept = true;
    // (round STUTTER) the cache's parts: each one's list entry, and its cache when its file is to be written again
    struct Part {
        uint32_t id = 0;
        uint32_t used = 0;
        uint64_t bytes = 0; // (its file's, when not written again)
        VkPipelineCache changed = VK_NULL_HANDLE;
        std::vector<uint64_t> identities;
    };
    VkDevice device = nullptr;
    std::vector<Part> parts;
    bool parts_kept = true; // (false: a cold run - [debug] cold_shaders - which read none: the list is left as it is)
    std::vector<std::pair<Pipelines::SceneKey, uint32_t>> keys; // (round HITCH)
    uint32_t first_scene = 0;                                   // (round FASTBOOT) the run's first level
};

// The newest entries (by `used`, this run's first) that fit in `cap` bytes.
template <typename Entry, typename Size>
void keep_newest(std::vector<std::pair<uint64_t, Entry>>* entries, std::size_t cap, Size size_of)
{
    std::ranges::stable_sort(*entries, [](const auto& left, const auto& right) { return left.second.used > right.second.used; });
    std::size_t total = 0;
    std::size_t keep = 0;
    for (const auto& [key, entry] : *entries) {
        total += size_of(entry);
        if (total > cap) {
            break;
        }
        ++keep;
    }
    entries->resize(keep);
}

// The caches written (off the drawing thread), each file beside its own and moved over it. (round STUTTER) What each
// part written came to (its number, its bytes) is returned: the open part is closed by its size.
std::vector<std::pair<uint32_t, std::size_t>> write_caches(Snapshot snapshot, const std::string& folder)
{
    const auto began = std::chrono::steady_clock::now();
    std::size_t bytes = 0;
    std::size_t dropped = 0;
    std::vector<std::pair<uint32_t, std::size_t>> written;
    if (snapshot.shaders_kept) {
        const std::size_t before = snapshot.shaders.size();
        keep_newest(&snapshot.shaders, kShaderCacheBytes,
                    [](const Pipelines::SpirvEntry& entry) { return entry.words->size() * sizeof(uint32_t); });
        dropped += before - snapshot.shaders.size();
        std::vector<uint8_t> file;
        append(file, kShaderFileMagic);
        append(file, kShaderFileVersion);
        append(file, snapshot.generation);
        append(file, static_cast<uint32_t>(snapshot.shaders.size()));
        for (const auto& [hash, entry] : snapshot.shaders) {
            append(file, hash);
            append(file, entry.used);
            append(file, static_cast<uint32_t>(entry.words->size()));
            const std::size_t at = file.size();
            file.resize(at + (entry.words->size() * sizeof(uint32_t)));
            std::memcpy(std::span(file).subspan(at).data(), entry.words->data(), entry.words->size() * sizeof(uint32_t));
        }
        if (write_file_replacing(folder + kShaderFile, file)) {
            bytes += file.size();
        }
    }
    if (snapshot.parts_kept) {
        // (round STUTTER) the parts that gained a pipeline: the driver's data read here (the workers may go on making
        // pipelines in the cache meanwhile - it is the driver's to guard), then the list of all the parts. A part whose
        // file couldn't be written is left out of the list: its pipelines are compiled again, into another.
        std::vector<uint8_t> list;
        append(list, kPipelineFileMagic);
        append(list, kPipelineFileVersion);
        append(list, snapshot.generation);
        const std::size_t count_at = list.size();
        append(list, uint32_t{0});
        uint32_t listed = 0;
        for (const Snapshot::Part& part : snapshot.parts) {
            if (part.changed != VK_NULL_HANDLE) {
                std::size_t size = 0;
                std::vector<uint8_t> data;
                bool ok = vkGetPipelineCacheData(snapshot.device, part.changed, &size, nullptr) == VK_SUCCESS && size > 0;
                if (ok) {
                    data.resize(size);
                    ok = vkGetPipelineCacheData(snapshot.device, part.changed, &size, data.data()) == VK_SUCCESS;
                    data.resize(size);
                }
                if (!ok || !write_file_replacing(part_file(folder, part.id), data)) {
                    continue;
                }
                bytes += data.size();
                written.emplace_back(part.id, data.size());
            }
            append(list, part.id);
            append(list, part.used);
            append(list, written.empty() || written.back().first != part.id ? part.bytes : uint64_t{written.back().second});
            append(list, static_cast<uint32_t>(part.identities.size()));
            for (const uint64_t identity : part.identities) {
                append(list, identity);
            }
            ++listed;
        }
        std::memcpy(std::span(list).subspan(count_at).data(), &listed, sizeof(listed));
        if (write_file_replacing(folder + kPipelineFile, list)) {
            bytes += list.size();
        }
    }
    {
        // (round HITCH) the newest runs' keys, up to kMostKeys
        std::ranges::stable_sort(snapshot.keys, [](const auto& left, const auto& right) { return left.second > right.second; });
        if (snapshot.keys.size() > kMostKeys) {
            dropped += snapshot.keys.size() - kMostKeys;
            snapshot.keys.resize(kMostKeys);
        }
        std::vector<uint8_t> file;
        append(file, kKeyFileMagic);
        append(file, kKeyFileVersion);
        append(file, static_cast<uint32_t>(sizeof(PipelineKey)));
        append(file, static_cast<uint32_t>(snapshot.keys.size()));
        for (const auto& [key, used] : snapshot.keys) {
            append(file, key.scene);
            append(file, used);
            append(file, key.key);
        }
        append(file, snapshot.first_scene);
        if (write_file_replacing(folder + kKeyFile, file)) {
            bytes += file.size();
        }
    }
    get_log("vulkan: the shader and pipeline caches saved (%.1f MB written - %zu of the pipeline cache's %zu parts; %zu "
            "entries dropped for the size) in %.0f ms, off the drawing thread",
            static_cast<double>(bytes) / kMegabyte, written.size(), snapshot.parts.size(), dropped,
            seconds_since(began) * kMillisecondsPerSecond);
    return written;
}

// (the freeze audit) The caches are saved off the drawing thread: a 128 MB write on it was a 9 s frame once (the disk
// busy, the file scanned). One save at a time - a save asked for meanwhile waits for the next time (still dirty); the
// entries are taken here as pointers (a few thousand), everything else is the saver's.
Snapshot take_snapshot(VkDevice device, bool with_shaders, uint32_t generation, uint32_t first_scene,
                       const std::unordered_map<uint64_t, Pipelines::SpirvEntry>& spirv, std::vector<Pipelines::CachePart>* parts,
                       const std::unordered_map<Pipelines::SceneKey, uint32_t, Pipelines::SceneKeyHash>& keys)
{
    Snapshot snapshot;
    snapshot.device = device;
    snapshot.parts_kept = !cold_shaders();
    snapshot.generation = generation;
    snapshot.first_scene = first_scene;
    snapshot.shaders_kept = with_shaders;
    snapshot.shaders.reserve(with_shaders ? spirv.size() : 0);
    for (const auto& [hash, entry] : spirv) {
        if (with_shaders && entry.words && !entry.words->empty()) {
            snapshot.shaders.emplace_back(hash, entry);
        }
    }
    // (round STUTTER: a part without a cache - none could be made, or its file was given up - has nothing to write and
    // isn't listed; one not read yet is listed as it was)
    for (Pipelines::CachePart& part : *parts) {
        if (part.cache == VK_NULL_HANDLE && !part.unread) {
            continue;
        }
        snapshot.parts.push_back({.id = part.id,
                                  .used = part.used,
                                  .bytes = part.bytes,
                                  .changed = part.changed ? part.cache : VK_NULL_HANDLE,
                                  .identities = part.identities});
        part.changed = false;
    }
    snapshot.keys.assign(keys.begin(), keys.end());
    return snapshot;
}

} // namespace

void Pipelines::save()
{
    const std::unique_lock lock(mutex_); // (round HITCH: the workers fill the caches)
    if (!dirty_ || folder_.empty() || device_ == nullptr || saving_.load()) {
        return;
    }
    dirty_ = false;
    if (saver_.joinable()) {
        saver_.join(); // (finished: saving_ is false)
    }
    saving_.store(true);
    saver_ = std::jthread([this, snapshot = take_snapshot(device_, shaders_changed_, generation_, first_scene_ != 0 ? first_scene_ : last_first_scene_, spirv_, &parts_, keys_)]() mutable {
        const std::vector<std::pair<uint32_t, std::size_t>> written = write_caches(std::move(snapshot), folder_);
        note_part_sizes(written);
        saving_.store(false);
    });
    shaders_changed_ = false;
}

void Pipelines::save_now()
{
    if (saver_.joinable()) {
        saver_.join();
    }
    const std::scoped_lock lock(mutex_);
    if (!dirty_ || folder_.empty() || device_ == nullptr) {
        return;
    }
    dirty_ = false;
    // (the last save writes the shaders whatever changed: which of them this run used)
    shaders_changed_ = false;
    write_caches(take_snapshot(device_, true, generation_, first_scene_ != 0 ? first_scene_ : last_first_scene_, spirv_, &parts_, keys_),
                 folder_);
}

void Pipelines::note_part_sizes(const std::vector<std::pair<uint32_t, std::size_t>>& written)
{
    const std::scoped_lock lock(mutex_);
    for (const auto& [id, bytes] : written) {
        const auto part = std::ranges::find(parts_, id, &CachePart::id);
        if (part != parts_.end()) {
            part->bytes = bytes;
        }
    }
}

void Pipelines::shutdown()
{
    if (device_ == nullptr) {
        return;
    }
    clear_spirv_store(this); // (round QUITNET)
    stop_workers(); // (round HITCH: what they were making finished - its pipeline kept below)
    save_now();     // (a save under way finished first)
    for (const auto& [key, made] : pipelines_) {
        if (made.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, made.pipeline, nullptr);
        }
    }
    for (const auto& [key, made] : finished_) {
        if (made.pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, made.pipeline, nullptr);
        }
    }
    finished_.clear();
    queue_.clear();
    waiting_.clear();
    keys_.clear();
    scene_ = 0;
    for (const auto& [key, module] : vertex_modules_) {
        if (module != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, module, nullptr);
        }
    }
    for (const auto& [key, module] : fragment_modules_) {
        if (module != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, module, nullptr);
        }
    }
    for (const auto& [key, pipeline] : screen_pipelines_) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, pipeline, nullptr);
        }
    }
    for (const auto& [key, module] : screen_modules_) {
        if (module != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, module, nullptr);
        }
    }
    screen_pipelines_.clear();
    screen_modules_.clear();
    pipelines_.clear();
    vertex_modules_.clear();
    fragment_modules_.clear();
    spirv_.clear();
    for (const CachePart& part : parts_) {
        if (part.cache != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(device_, part.cache, nullptr);
        }
    }
    parts_.clear();
    part_of_.clear();
    module_hashes_.clear();
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, layout_, nullptr);
    }
    if (set_layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
    }
    if (light_set_layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, light_set_layout_, nullptr);
    }
    layout_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE;
    light_set_layout_ = VK_NULL_HANDLE;
    device_ = nullptr;
    stats_ = {};
}

VkShaderModule Pipelines::spirv_module(ShaderStage stage, const std::string& source, std::string* error, bool ray_query)
{
    const uint64_t hash = text_hash(source);
    // (round HITCH: the workers make modules too - the table under the lock, the compile outside it; two threads that
    // compile the same text at once keep the first's)
    std::shared_ptr<const std::vector<uint32_t>> spirv;
    bool found = false;
    {
        const std::scoped_lock lock(mutex_);
        const auto kept = spirv_.find(hash);
        if (kept != spirv_.end()) {
            found = true;
            ++stats_.shaders_from_disk;
            kept->second.used = generation_; // (kept in the next save: this run used it; nothing is written for that alone)
            spirv = kept->second.words;
        }
    }
    if (!found) {
        const auto start = std::chrono::steady_clock::now();
        CompiledShader compiled =
            ray_query ? compile_rt_glsl_uncached(RtShaderStage::kFragment, source) : compile_glsl(stage, source);
        const double seconds = seconds_since(start);
        if (!compiled.ok && error != nullptr) {
            *error = compiled.log + "\n" + source;
        }
        const std::scoped_lock lock(mutex_);
        stats_.compile_seconds += seconds;
        ++stats_.shaders_compiled;
        auto kept = spirv_.find(hash);
        if (kept == spirv_.end()) {
            SpirvEntry entry;
            if (compiled.ok) {
                entry = SpirvEntry{.words = std::make_shared<const std::vector<uint32_t>>(std::move(compiled.spirv)),
                                   .used = generation_};
                dirty_ = true;
                shaders_changed_ = true;
            }
            kept = spirv_.emplace(hash, std::move(entry)).first;
        }
        spirv = kept->second.words;
    }
    VkShaderModule made = VK_NULL_HANDLE;
    if (spirv && !spirv->empty()) {
        // (round OM: a ray-query module kept on disk by an earlier run says it traverses opacity micromaps as this
        // device does - vulkan_rt_glsl.h)
        std::vector<uint32_t> declared;
        if (ray_query) {
            declared = *spirv;
            spirv_micromaps_declared(&declared, micromaps_declared());
        }
        const std::vector<uint32_t>& words = ray_query ? declared : *spirv;
        const VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                            .pNext = nullptr,
                                            .flags = 0,
                                            .codeSize = words.size() * sizeof(uint32_t),
                                            .pCode = words.data()};
        if (vkCreateShaderModule(device_, &info, nullptr, &made) != VK_SUCCESS) {
            made = VK_NULL_HANDLE;
        }
    }
    if (made != VK_NULL_HANDLE) {
        // (round STUTTER: the module's code for its pipelines' identities - the text's hash, and what was declared in it)
        const std::scoped_lock lock(mutex_);
        module_hashes_.insert_or_assign(made, hash ^ (ray_query && micromaps_declared() ? kFnvPrime : 0U));
    }
    return made;
}

VkShaderModule Pipelines::module(bool vertex, const ShaderKey& key, std::string* error)
{
    {
        const std::scoped_lock lock(mutex_);
        if (vertex) {
            const auto found = vertex_modules_.find(key.vertex);
            if (found != vertex_modules_.end()) {
                return found->second;
            }
        } else {
            const auto found = fragment_modules_.find(key.fragment);
            if (found != fragment_modules_.end()) {
                return found->second;
            }
        }
    }
    const std::string source = vertex ? vertex_shader_glsl(key.vertex) : fragment_shader_glsl(key.fragment);
    // (added by cel shading) a fragment shader with ray queries needs SPIR-V 1.4 (the ray-tracing work's compiler);
    // none on a device without them
    const bool ray_query = !vertex && (key.fragment.surface & kSurfaceSunTraced) != 0U; // (round W: the snow's reach the map's)
    if (ray_query && !ray_queries_) {
        if (error != nullptr) {
            *error = "a ray query on a device without ray tracing";
        }
        const std::scoped_lock lock(mutex_);
        fragment_modules_.emplace(key.fragment, VK_NULL_HANDLE);
        return VK_NULL_HANDLE;
    }
    const VkShaderModule made =
        spirv_module(vertex ? ShaderStage::kVertex : ShaderStage::kFragment, source, error, ray_query);
    const std::scoped_lock lock(mutex_);
    // (round HITCH: another thread may have made the same module meanwhile - the first kept, this one destroyed)
    VkShaderModule kept = made;
    if (vertex) {
        kept = vertex_modules_.emplace(key.vertex, made).first->second;
    } else {
        kept = fragment_modules_.emplace(key.fragment, made).first->second;
    }
    if (made != VK_NULL_HANDLE && made != kept) {
        vkDestroyShaderModule(device_, made, nullptr);
    }
    return kept;
}

bool Pipelines::make_graphics(const VkGraphicsPipelineCreateInfo& info, uint64_t identity, VkPipeline* made, bool* put_off)
{
    // (Vulkan 1.3's creation feedback - the draws need 1.3: whether the cache had it.)
    VkPipelineCreationFeedback whole{};
    VkPipelineCreationFeedbackCreateInfo feedback{.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,
                                                  .pNext = info.pNext,
                                                  .pPipelineCreationFeedback = &whole,
                                                  .pipelineStageCreationFeedbackCount = 0,
                                                  .pPipelineStageCreationFeedbacks = nullptr};
    VkGraphicsPipelineCreateInfo chained = info;
    chained.pNext = &feedback;
    // (round STUTTER) the part that lists the pipeline, else the open one (CachePart)
    //
    // A pipeline no part lists is compiled by the device. Those with a fallback (has_fallback) take it seconds each, and
    // on the measured driver three of them compiled side by side take twice the processor time of the three in turn
    // (Boston with every cache empty: ~280 s of the workers' time against ~140 s for the same ~670 pipelines in the same
    // minute), which the thread that draws pays for (its recording 11.2 - 11.5 ms a present against 9.9 - 10.6; 6.7 -
    // 7.5 with no compile). So those compile one at a time: a second one is put off, and its worker goes on with what
    // needs no such compile - the quick keys without a fallback, which a draw would wait for, and the pipelines the
    // parts hold. The drawing thread's own are never put off.
    VkPipelineCache cache = VK_NULL_HANDLE;
    std::size_t part = 0;
    bool listed = false;
    bool in_turn = false;
    for (bool found_part = false; !found_part;) {
        bool unread = false;
        {
            const std::scoped_lock lock(mutex_);
            const auto found = part_of_.find(identity);
            listed = found != part_of_.end();
            part = listed ? found->second : open_part_locked();
            unread = core::at(parts_, part).unread;
            if (!unread) {
                if (put_off != nullptr && !listed) {
                    if (compiling_) {
                        *put_off = true;
                        *made = VK_NULL_HANDLE;
                        return false;
                    }
                    compiling_ = true;
                    in_turn = true;
                }
                cache = core::at(parts_, part).cache;
                found_part = true;
            }
        }
        if (unread) {
            read_part(part); // (its data, or the part given up - then looked up again: no longer listed)
        }
    }
    const auto start = std::chrono::steady_clock::now();
    const bool ok = vkCreateGraphicsPipelines(device_, cache, 1, &chained, nullptr, made) == VK_SUCCESS;
    const double seconds = seconds_since(start);
    if (!ok) {
        *made = VK_NULL_HANDLE;
    }
    const bool told = ok && (whole.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) != 0U;
    const bool from_cache = told && (whole.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0U;
    {
        const std::scoped_lock lock(mutex_);
        if (in_turn) {
            compiling_ = false;
            work_ready_.notify_all(); // (the keys put off for it)
        }
        stats_.pipeline_seconds += seconds;
        if (ok) {
            ++(from_cache ? stats_.from_parts : stats_.not_from_parts);
        }
        if (ok && cache != VK_NULL_HANDLE) {
            CachePart& kept = core::at(parts_, part);
            if (kept.used != generation_) {
                kept.used = generation_; // (kept by the next load: this run made a pipeline from it)
                dirty_ = true;
            }
            if (!listed && part_of_.emplace(identity, part).second) {
                kept.identities.push_back(identity);
            }
            // (made anew in it - one it listed too, when the device says the cache didn't have it after all: written
            // again; a device that says nothing isn't taken to mean that, or every run would write every part)
            if (!listed || (told && !from_cache)) {
                kept.changed = true;
                dirty_ = true;
            }
        }
    }
    return ok;
}

VkPipeline Pipelines::pipeline(const PipelineKey& key, std::string* error)
{
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        if (found->second.recorded_scene != scene_) { // (round HITCH: this level's draws use it too)
            found->second.recorded_scene = scene_;
            record(key);
        }
        return found->second.pipeline;
    }
    return made_or_make(key, error);
}

VkPipeline Pipelines::make(const PipelineKey& key, std::string* error, bool drawing, bool* put_off)
{
    const auto began = std::chrono::steady_clock::now();
    const VkShaderModule vertex = module(true, key.shaders, error);
    const VkShaderModule fragment = module(false, key.shaders, error);
    VkPipeline made = VK_NULL_HANDLE;
    if (vertex != VK_NULL_HANDLE && fragment != VK_NULL_HANDLE) {
        const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vertex,
             .pName = "main",
             .pSpecializationInfo = nullptr},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = fragment,
             .pName = "main",
             .pSpecializationInfo = nullptr},
        }};
        const VertexLayout layout = vertex_layout(key.shaders.vertex.fvf);
        // (the upscaler's motion: binding 1 - the vertices of the frame before, the same layout - its position)
        const bool motion_input = key.shaders.vertex.motion != 0U;
        // (round LD2: the light store at binding 2 - its flags and its emission, light_store.h; the flags alone for a draw
        // that only asks whether its mesh is hidden)
        const bool cel_words = (key.shaders.vertex.surface & kVertexCelStream) != 0U;
        const bool relit_colour = (key.shaders.vertex.surface & kVertexRelitColour) != 0U;
        const bool cel_input = cel_words || relit_colour;
        // (round RAMP1: a mesh's shading normals at binding 3 - three floats a vertex, at the normal's location, which a
        // vertex format without a normal leaves free)
        const bool normal_input = (key.shaders.vertex.surface & kVertexNormalStream) != 0U &&
                                  (key.shaders.vertex.fvf & kFvfNormal) == 0U;
        constexpr uint32_t kNormalBytes = 12;
        std::array<VkVertexInputBindingDescription, 4> bindings{};
        uint32_t binding_count = 0; // (the descriptions needn't be in order of binding)
        core::at(bindings, binding_count++) = {.binding = 0, .stride = layout.bytes, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        if (motion_input) {
            core::at(bindings, binding_count++) = {.binding = 1, .stride = layout.bytes, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        }
        if (cel_input) {
            core::at(bindings, binding_count++) = {
                .binding = kCelStreamBinding, .stride = rt::kStoreBytes, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        }
        if (normal_input) {
            core::at(bindings, binding_count++) = {
                .binding = kNormalStreamBinding, .stride = kNormalBytes, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        }
        std::array<VkVertexInputAttributeDescription, kMostAttributes + 8> attributes{};
        std::copy_n(layout.attributes.begin(), layout.count, attributes.begin());
        uint32_t attribute_count = layout.count;
        if (motion_input) {
            core::at(attributes, attribute_count++) = {
                .location = kPreviousPositionLocation, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0};
        }
        // (the emission RGB9E5, read as uint and decoded in the shader; the flags a D3DCOLOR)
        if (cel_words) {
            core::at(attributes, attribute_count++) = {.location = kCelEmitLocation,
                                                       .binding = kCelStreamBinding,
                                                       .format = VK_FORMAT_R32_UINT,
                                                       .offset = rt::kStoreEmitWord * 4};
            // (round WORLDPAINT3: the paint word, a D3DCOLOR - engine/gfx/rt_world_paint.h paint_word)
            core::at(attributes, attribute_count++) = {.location = kWorldPaintLocation,
                                                       .binding = kCelStreamBinding,
                                                       .format = VK_FORMAT_B8G8R8A8_UNORM,
                                                       .offset = rt::kStorePaintWord * 4};
        }
        if (cel_input) {
            core::at(attributes, attribute_count++) = {.location = kCelFlagsLocation,
                                                       .binding = kCelStreamBinding,
                                                       .format = VK_FORMAT_B8G8R8A8_UNORM,
                                                       .offset = rt::kStoreFlagsWord * 4};
        }
        if (normal_input) {
            core::at(attributes, attribute_count++) = {.location = kNormalLocation,
                                                       .binding = kNormalStreamBinding,
                                                       .format = VK_FORMAT_R32G32B32_SFLOAT,
                                                       .offset = 0};
        }
        const VkPipelineVertexInputStateCreateInfo input{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .vertexBindingDescriptionCount = binding_count,
            .pVertexBindingDescriptions = bindings.data(),
            .vertexAttributeDescriptionCount = attribute_count,
            .pVertexAttributeDescriptions = attributes.data()};
        constexpr std::array<VkPrimitiveTopology, 3> kClassTopology{
            VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        const VkPipelineInputAssemblyStateCreateInfo assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .topology = core::at(kClassTopology, std::min<std::size_t>(key.topology_class, 2)),
            .primitiveRestartEnable = VK_FALSE};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                         .pNext = nullptr,
                                                         .flags = 0,
                                                         .viewportCount = 1,
                                                         .pViewports = nullptr,
                                                         .scissorCount = 1,
                                                         .pScissors = nullptr};
        const VkPipelineRasterizationStateCreateInfo raster{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .depthClampEnable = VK_FALSE,
            .rasterizerDiscardEnable = VK_FALSE,
            .polygonMode = key.wireframe != 0 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_CLOCKWISE,
            .depthBiasEnable = VK_TRUE,
            .depthBiasConstantFactor = 0.0F,
            .depthBiasClamp = 0.0F,
            .depthBiasSlopeFactor = 0.0F,
            .lineWidth = 1.0F};
        const VkPipelineMultisampleStateCreateInfo multisample{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .rasterizationSamples = static_cast<VkSampleCountFlagBits>(key.samples),
            .sampleShadingEnable = VK_FALSE,
            .minSampleShading = 0.0F,
            .pSampleMask = nullptr,
            .alphaToCoverageEnable = VK_FALSE,
            .alphaToOneEnable = VK_FALSE};
        const VkPipelineDepthStencilStateCreateInfo depth{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .depthTestEnable = VK_TRUE,
            .depthWriteEnable = VK_TRUE,
            .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
            .depthBoundsTestEnable = VK_FALSE,
            .stencilTestEnable = VK_FALSE,
            .front = {},
            .back = {},
            .minDepthBounds = 0.0F,
            .maxDepthBounds = 1.0F};
        const VkBlendFactor source = blend_factor(key.source_blend);
        const VkBlendFactor dest = blend_factor(key.dest_blend);
        const VkBlendOp operation = blend_op(key.blend_operation);
        // (round RG - PipelineKey::layer) into Ray Reconstruction's transparency layer the alpha is how much of what is
        // behind the layer hides: what the draw keeps of it (its destination factor) x the layer's, plus the rest of what
        // it hides (1 - kept: the source's alpha x one for an alpha blend; nothing for added light)
        const bool layer = key.layer != 0U && key.blend != 0U;
        const VkBlendFactor alpha_source =
            !layer ? source : (dest == VK_BLEND_FACTOR_ONE ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE);
        // (round RRLAYER - kLayerBehind, vulkan_surface_light.h) a see-through surface drawn in the colour, met in the
        // layer's order: what the layer holds behind it x (1 - its alpha), its premultiplied colour and coverage alike
        const bool behind = layer && key.layer == kLayerBehind;
        const VkPipelineColorBlendAttachmentState blend_attachment{
            .blendEnable = key.blend != 0 ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = behind ? VK_BLEND_FACTOR_ZERO : source,
            .dstColorBlendFactor = behind ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : dest,
            .colorBlendOp = behind ? VK_BLEND_OP_ADD : operation,
            .srcAlphaBlendFactor = behind ? VK_BLEND_FACTOR_ZERO : alpha_source,
            .dstAlphaBlendFactor = behind ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : dest,
            .alphaBlendOp = layer ? VK_BLEND_OP_ADD : operation,
            .colorWriteMask = key.write_mask};
        // (the upscaler's motion attachment, vulkan_motion.h: a draw that doesn't blend writes its motion (x, y) - what
        // is seen through a blended draw keeps its own -, a blended one only its share of the pixel (z, the largest);
        // a draw without the motion bit (pre-transformed) nothing)
        // (round DENOISE2) a surface's motion: x, y and w - the point's depth in the view the frame before; a kept draw's
        // depth prepass (FragmentKey::light kLightDepthOnly: no colour) writes it too, so the motion of what the light
        // inputs are made for is there before the denoiser runs (vulkan_denoise.h)
        const bool motion_shader = key.motion != 0U && key.shaders.fragment.motion != 0U;
        const bool prepass = (key.shaders.fragment.light & kLightDepthOnly) != 0U;
        VkColorComponentFlags motion_mask = 0;
        if (motion_shader && (key.write_mask != 0U || prepass)) {
            motion_mask = key.blend != 0U && key.motion != kMotionSurface
                              ? VkColorComponentFlags{VK_COLOR_COMPONENT_B_BIT}
                              : VkColorComponentFlags{VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                      VK_COLOR_COMPONENT_A_BIT};
            // (round DENOISE2) rt_water's own share of the reactive mask: what of its light its motion doesn't carry
            if (key.shaders.fragment.water != 0U && !prepass) {
                motion_mask |= VK_COLOR_COMPONENT_B_BIT;
            }
        }
        std::array<VkPipelineColorBlendAttachmentState, 2> blend_attachments{{
            blend_attachment,
            {.blendEnable = key.blend != 0U && key.motion != kMotionSurface ? VK_TRUE : VK_FALSE,
             .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
             .dstColorBlendFactor = VK_BLEND_FACTOR_ONE,
             .colorBlendOp = VK_BLEND_OP_MAX,
             .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
             .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
             .alphaBlendOp = VK_BLEND_OP_MAX,
             .colorWriteMask = motion_mask},
        }};
        // (round DECAL - PipelineKey::dbuffer) the decals' two inputs, each layer over the last as the decals' pass lays
        // its marks (vulkan_scatter.cpp): the base's weight a product, the layers' premultiplied values a sum over it
        if (key.dbuffer != 0U) {
            for (VkPipelineColorBlendAttachmentState& over : blend_attachments) {
                over = {.blendEnable = VK_TRUE,
                        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
                        .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
                        .colorBlendOp = VK_BLEND_OP_ADD,
                        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
                        .dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
                        .alphaBlendOp = VK_BLEND_OP_ADD,
                        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                          VK_COLOR_COMPONENT_A_BIT};
            }
        }
        const uint32_t attachment_count = key.motion != 0U || key.dbuffer != 0U ? 2U : 1U;
        const VkPipelineColorBlendStateCreateInfo blend{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                        .pNext = nullptr,
                                                        .flags = 0,
                                                        .logicOpEnable = VK_FALSE,
                                                        .logicOp = VK_LOGIC_OP_COPY,
                                                        .attachmentCount = attachment_count,
                                                        .pAttachments = blend_attachments.data(),
                                                        .blendConstants = {}};
        constexpr std::array<VkDynamicState, 11> kDynamic{
            VK_DYNAMIC_STATE_VIEWPORT,           VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_CULL_MODE,          VK_DYNAMIC_STATE_FRONT_FACE,
            VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
            VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
            VK_DYNAMIC_STATE_DEPTH_BIAS,         VK_DYNAMIC_STATE_BLEND_CONSTANTS,
            VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE};
        const VkPipelineDynamicStateCreateInfo dynamic{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = 0,
                                                       .dynamicStateCount = static_cast<uint32_t>(kDynamic.size()),
                                                       .pDynamicStates = kDynamic.data()};
        const std::array<VkFormat, 2> colour_formats{static_cast<VkFormat>(key.colour_format),
                                                     key.dbuffer != 0U ? static_cast<VkFormat>(key.colour_format) : kMotionFormat};
        const VkPipelineRenderingCreateInfo rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                      .pNext = nullptr,
                                                      .viewMask = 0,
                                                      .colorAttachmentCount = attachment_count,
                                                      .pColorAttachmentFormats = colour_formats.data(),
                                                      .depthAttachmentFormat = static_cast<VkFormat>(key.depth_format),
                                                      .stencilAttachmentFormat = VK_FORMAT_UNDEFINED};
        const VkGraphicsPipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                                .pNext = &rendering,
                                                .flags = 0,
                                                .stageCount = static_cast<uint32_t>(stages.size()),
                                                .pStages = stages.data(),
                                                .pVertexInputState = &input,
                                                .pInputAssemblyState = &assembly,
                                                .pTessellationState = nullptr,
                                                .pViewportState = &viewport,
                                                .pRasterizationState = &raster,
                                                .pMultisampleState = &multisample,
                                                .pDepthStencilState = &depth,
                                                .pColorBlendState = &blend,
                                                .pDynamicState = &dynamic,
                                                .layout = layout_,
                                                .renderPass = VK_NULL_HANDLE,
                                                .subpass = 0,
                                                .basePipelineHandle = VK_NULL_HANDLE,
                                                .basePipelineIndex = -1};
        // (round STUTTER: the key and its modules' code - another build's shaders for the same key are another pipeline)
        constexpr unsigned kTurn = 23;
        const uint64_t identity = static_cast<uint64_t>(PipelineKeyHash{}(key)) ^ (module_hash(vertex) * kFnvPrime) ^
                                  std::rotl(module_hash(fragment), kTurn);
        const bool ok = make_graphics(info, identity, &made, put_off);
        if (put_off != nullptr && *put_off) {
            return VK_NULL_HANDLE; // (not made and not counted: the worker's again later)
        }
        if (!ok && error != nullptr && error->empty()) {
            *error = "vkCreateGraphicsPipelines refused it";
        }
    }
    const double seconds = seconds_since(began);
    unsigned so_far = 0;
    {
        const std::scoped_lock lock(mutex_);
        if (made == VK_NULL_HANDLE) {
            ++stats_.refused;
        } else {
            ++stats_.pipelines;
        }
        if (drawing) {
            ++stats_.made_drawing;
            stats_.drawing_seconds += seconds;
        } else {
            ++stats_.made_ahead;
        }
        so_far = static_cast<unsigned>(stats_.pipelines);
    }
    // (a pipeline made while drawing stalls that frame: the slow ones named - their fragment key - with what they took)
    if (drawing && seconds > kSlowPipelineSeconds) {
        get_log("vulkan: a pipeline took %.0f ms to make (%s; %u made so far)", seconds * 1000.0,
                describe(key.shaders.fragment).c_str(), so_far);
    }
    // (round RR2) ... and a worker's that took seconds: its draws kept their fallback that long (the device's compile of a
    // traced fragment shader the disk cache doesn't hold yet)
    if (!drawing && seconds > kSlowAheadSeconds) {
        get_log("vulkan: a pipeline made ahead took %.1f s (%s; %u made so far)", seconds,
                describe(key.shaders.fragment).c_str(), so_far);
    }
    return made;
}

// --- (round HITCH) the keys made ahead ------------------------------------------------------------------------------

std::size_t Pipelines::SceneKeyHash::operator()(const SceneKey& key) const
{
    static_assert(std::has_unique_object_representations_v<SceneKey>, "SceneKey is hashed as bytes");
    std::array<uint8_t, sizeof(SceneKey)> raw{};
    std::memcpy(raw.data(), &key, sizeof(SceneKey));
    return static_cast<std::size_t>(fnv1a(raw));
}

bool Pipelines::makeable(const PipelineKey& key) const
{
    const bool traced = (key.shaders.fragment.surface & kSurfaceSunTraced) != 0U;
    return supported(key.shaders, nullptr) && (!traced || ray_queries_) && key.topology_class <= 2 &&
           (key.samples == 1 || key.samples == 2 || key.samples == 4 || key.samples == 8);
}

VkPipeline Pipelines::made_or_make(const PipelineKey& key, std::string* error)
{
    bool taken = false;
    Finished finished;
    {
        std::unique_lock lock(mutex_);
        if (waiting_.contains(key)) {
            // (a worker is making it: what is left of its work is less than all of it here - (round STUTTER) unless
            // the worker puts it off after all)
            work_done_.wait(lock, [this, &key] { return finished_.contains(key) || !making_.contains(key); });
            if (!finished_.contains(key)) {
                waiting_.erase(key); // (not started: made here, below - the workers pass it over in their queues)
            }
        }
        const auto done = finished_.find(key);
        if (done != finished_.end()) {
            finished = std::move(done->second);
            finished_.erase(done);
            taken = true;
        }
    }
    if (!taken) {
        finished.pipeline = make(key, &finished.error, true);
    }
    if (finished.pipeline == VK_NULL_HANDLE && error != nullptr && error->empty()) {
        *error = finished.error;
    }
    pipelines_.emplace(key, Made{.pipeline = finished.pipeline, .recorded_scene = scene_});
    record(key);
    return finished.pipeline;
}

VkPipeline Pipelines::ready_or_made_ahead(const PipelineKey& key)
{
    if (!background_tracing_) {
        std::string error;
        return pipeline(key, &error); // (exact frames: the draw waits for its own light's pipeline)
    }
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        if (found->second.recorded_scene != scene_) {
            found->second.recorded_scene = scene_;
            record(key);
        }
        return found->second.pipeline;
    }
    {
        const std::scoped_lock lock(mutex_);
        const auto done = finished_.find(key);
        if (done == finished_.end()) {
            // handed to the workers ((round STUTTER) a draw is falling back for it now: before the keys made ahead for
            // draws that may come - asked_; one already waiting in later_ is passed over there once made)
            if (!workers_.empty() && wanted_.insert(key).second) {
                waiting_.insert(key);
                asked_.push_back(key);
                work_ready_.notify_one();
            }
            ++stats_.fallbacks;
            return VK_NULL_HANDLE;
        }
    }
    std::string error;
    const VkPipeline made = made_or_make(key, &error); // (made: taken over)
    if (made == VK_NULL_HANDLE) {
        // (round RR2) said once a key: before, a pipeline the workers couldn't make was only counted (refused) - its
        // draws kept their fallback for good without a word
        get_log("vulkan: a pipeline made ahead couldn't be made (%s) - its draws keep their fallback: %s / %s", error.c_str(),
                describe(key.shaders.vertex).c_str(), describe(key.shaders.fragment).c_str());
    }
    return made;
}

void Pipelines::record(const PipelineKey& key)
{
    if (scene_ == 0) {
        return; // (no level's scene: the front end's loading, a scene not made yet)
    }
    const std::scoped_lock lock(mutex_);
    uint32_t& used = keys_[SceneKey{.scene = scene_, .key = key}];
    if (used != generation_) {
        used = generation_;
        dirty_ = true;
    }
}

void Pipelines::set_scene(uint32_t scene)
{
    if (scene == scene_) {
        return;
    }
    scene_ = scene;
    if (scene == 0) {
        return;
    }
    if (first_scene_ == 0) { // (round FASTBOOT) the run's first level
        const std::scoped_lock lock(mutex_);
        first_scene_ = scene;
        if (scene != last_first_scene_) {
            dirty_ = true;
            // (not the one the last run began with: what was begun for that and isn't started is dropped)
            for (const PipelineKey& key : queue_) {
                if (!making_.contains(key)) {
                    waiting_.erase(key);
                }
            }
            queue_.clear();
            for (const PipelineKey& key : later_) {
                // (one a draw is falling back for stays waiting: asked_ or held_ has it too)
                if (!making_.contains(key) && !wanted_.contains(key)) {
                    waiting_.erase(key);
                }
            }
            later_.clear();
        }
    }
    queue_scene(scene);
}

void Pipelines::queue_scene(uint32_t scene)
{
    start_workers();
    const std::scoped_lock lock(mutex_);
    // the keys this scene's last kKeyRunsMadeAhead runs used (its runs: the distinct runs its keys were last used in)
    std::vector<uint32_t> runs;
    for (const auto& [key, used] : keys_) {
        if (key.scene == scene && std::ranges::find(runs, used) == runs.end()) {
            runs.push_back(used);
        }
    }
    std::ranges::sort(runs, std::greater<>());
    const uint32_t oldest = runs.size() > kKeyRunsMadeAhead ? runs[kKeyRunsMadeAhead - 1] : 0;
    // (round STUTTER) the keys without a fallback first, the others after the keys draws ask for meanwhile (queue_)
    std::size_t queued = 0;
    for (const auto& [key, used] : keys_) {
        if (key.scene == scene && used >= oldest && !workers_.empty() && !pipelines_.contains(key.key) &&
            !finished_.contains(key.key) && waiting_.insert(key.key).second) {
            (has_fallback(key.key.shaders.fragment) ? later_ : queue_).push_back(key.key);
            ++queued;
        }
    }
    if (queued > 0) {
        work_ready_.notify_all();
    }
    if (queued > 0) {
        get_log("vulkan: the level's scene %08x: %zu pipelines its last runs drew made ahead by %zu threads", scene, queued,
                workers_.size());
    }
}

std::size_t Pipelines::pending() const
{
    const std::scoped_lock lock(mutex_);
    return waiting_.size();
}

PipelineStats Pipelines::stats() const
{
    const std::scoped_lock lock(mutex_);
    return stats_;
}

void Pipelines::start_workers()
{
    if (!workers_.empty() || device_ == nullptr) {
        return;
    }
    const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 4U, 1U, kMostWorkers);
    stopping_ = false;
    for (unsigned i = 0; i < threads; ++i) {
        workers_.emplace_back([this] { work(); });
    }
}

void Pipelines::stop_workers()
{
    {
        const std::scoped_lock lock(mutex_);
        stopping_ = true;
        queue_.clear(); // (not started: dropped; the one being made is finished)
        asked_.clear();
        held_.clear();
        later_.clear();
        wanted_.clear();
    }
    work_ready_.notify_all();
    workers_.clear(); // (each joined)
    const std::scoped_lock lock(mutex_);
    waiting_.clear();
    stopping_ = false;
}

void Pipelines::work()
{
    for (;;) {
        PipelineKey key;
        {
            std::unique_lock lock(mutex_);
            // (round STUTTER) the next key to make, by the queues' order (vulkan_pipelines.h); a key the drawing thread made
            // meanwhile (no longer waiting) or another worker has (making_) is passed over
            bool found = false;
            while (!found) {
                const auto held_ready = [this] { return !held_.empty() && !compiling_; };
                work_ready_.wait(lock, [this, held_ready] {
                    return stopping_ || !queue_.empty() || !asked_.empty() || !later_.empty() || held_ready();
                });
                if (stopping_) {
                    return;
                }
                std::deque<PipelineKey>* from = &later_;
                if (!queue_.empty()) {
                    from = &queue_;
                } else if (!asked_.empty()) {
                    from = &asked_;
                } else if (held_ready()) {
                    from = &held_;
                }
                key = from->front();
                from->pop_front();
                found = waiting_.contains(key) && making_.insert(key).second;
            }
        }
        Finished finished;
        bool put_off = false;
        finished.pipeline = make(key, &finished.error, false, has_fallback(key.shaders.fragment) ? &put_off : nullptr);
        if (put_off) {
            {
                const std::scoped_lock lock(mutex_);
                making_.erase(key);
                held_.push_back(key); // (still waiting_: taken up again when the compile running now has ended)
            }
            work_done_.notify_all(); // (the drawing thread, if it waits for this key: it makes it itself)
            continue;
        }
        {
            const std::scoped_lock lock(mutex_);
            making_.erase(key);
            waiting_.erase(key);
            wanted_.erase(key);
            finished_.insert_or_assign(key, std::move(finished));
        }
        work_done_.notify_all();
    }
}

namespace {

// The full-screen passes' vertex shader: the triangle (-1,-1) (3,-1) (-1,3), its texture coordinates 0 - 2 (0 - 1 over
// the target).
constexpr const char* kScreenPassVertex = R"(#version 450
layout(location = 0) out vec2 v_uv;
void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    v_uv = corner;
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

} // namespace

VkPipeline Pipelines::screen_pass(VkFormat colour_format, const std::string& fragment, std::string* error)
{
    const uint64_t key = text_hash(fragment) ^ (static_cast<uint64_t>(colour_format) * kFnvPrime);
    const auto found = screen_pipelines_.find(key);
    if (found != screen_pipelines_.end()) {
        return found->second;
    }
    const auto module_of = [this, error](ShaderStage stage, const std::string& source) {
        const uint64_t hash = text_hash(source);
        const auto kept = screen_modules_.find(hash);
        if (kept != screen_modules_.end()) {
            return kept->second;
        }
        const VkShaderModule made = spirv_module(stage, source, error);
        screen_modules_.emplace(hash, made);
        return made;
    };
    const VkShaderModule vertex = module_of(ShaderStage::kVertex, kScreenPassVertex);
    const VkShaderModule pixel = module_of(ShaderStage::kFragment, fragment);
    VkPipeline made = VK_NULL_HANDLE;
    if (vertex != VK_NULL_HANDLE && pixel != VK_NULL_HANDLE) {
        const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vertex,
             .pName = "main",
             .pSpecializationInfo = nullptr},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = pixel,
             .pName = "main",
             .pSpecializationInfo = nullptr},
        }};
        const VkPipelineVertexInputStateCreateInfo input{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                                                         .pNext = nullptr,
                                                         .flags = 0,
                                                         .vertexBindingDescriptionCount = 0,
                                                         .pVertexBindingDescriptions = nullptr,
                                                         .vertexAttributeDescriptionCount = 0,
                                                         .pVertexAttributeDescriptions = nullptr};
        const VkPipelineInputAssemblyStateCreateInfo assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .primitiveRestartEnable = VK_FALSE};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                         .pNext = nullptr,
                                                         .flags = 0,
                                                         .viewportCount = 1,
                                                         .pViewports = nullptr,
                                                         .scissorCount = 1,
                                                         .pScissors = nullptr};
        const VkPipelineRasterizationStateCreateInfo raster{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .depthClampEnable = VK_FALSE,
            .rasterizerDiscardEnable = VK_FALSE,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_CLOCKWISE,
            .depthBiasEnable = VK_FALSE,
            .depthBiasConstantFactor = 0.0F,
            .depthBiasClamp = 0.0F,
            .depthBiasSlopeFactor = 0.0F,
            .lineWidth = 1.0F};
        const VkPipelineMultisampleStateCreateInfo multisample{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
            .sampleShadingEnable = VK_FALSE,
            .minSampleShading = 0.0F,
            .pSampleMask = nullptr,
            .alphaToCoverageEnable = VK_FALSE,
            .alphaToOneEnable = VK_FALSE};
        const VkPipelineColorBlendAttachmentState blend_attachment{
            .blendEnable = VK_FALSE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ZERO,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                              VK_COLOR_COMPONENT_A_BIT};
        const VkPipelineColorBlendStateCreateInfo blend{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                        .pNext = nullptr,
                                                        .flags = 0,
                                                        .logicOpEnable = VK_FALSE,
                                                        .logicOp = VK_LOGIC_OP_COPY,
                                                        .attachmentCount = 1,
                                                        .pAttachments = &blend_attachment,
                                                        .blendConstants = {}};
        constexpr std::array<VkDynamicState, 2> kDynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dynamic{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = 0,
                                                       .dynamicStateCount = static_cast<uint32_t>(kDynamic.size()),
                                                       .pDynamicStates = kDynamic.data()};
        const VkPipelineRenderingCreateInfo rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                      .pNext = nullptr,
                                                      .viewMask = 0,
                                                      .colorAttachmentCount = 1,
                                                      .pColorAttachmentFormats = &colour_format,
                                                      .depthAttachmentFormat = VK_FORMAT_UNDEFINED,
                                                      .stencilAttachmentFormat = VK_FORMAT_UNDEFINED};
        const VkGraphicsPipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                                .pNext = &rendering,
                                                .flags = 0,
                                                .stageCount = static_cast<uint32_t>(stages.size()),
                                                .pStages = stages.data(),
                                                .pVertexInputState = &input,
                                                .pInputAssemblyState = &assembly,
                                                .pTessellationState = nullptr,
                                                .pViewportState = &viewport,
                                                .pRasterizationState = &raster,
                                                .pMultisampleState = &multisample,
                                                .pDepthStencilState = nullptr,
                                                .pColorBlendState = &blend,
                                                .pDynamicState = &dynamic,
                                                .layout = layout_,
                                                .renderPass = VK_NULL_HANDLE,
                                                .subpass = 0,
                                                .basePipelineHandle = VK_NULL_HANDLE,
                                                .basePipelineIndex = -1};
        if (!make_graphics(info, key, &made) && error != nullptr && error->empty()) {
            *error = "vkCreateGraphicsPipelines refused it";
        }
    }
    {
        const std::scoped_lock lock(mutex_); // (round HITCH: the workers count too)
        if (made == VK_NULL_HANDLE) {
            ++stats_.refused;
        } else {
            ++stats_.pipelines;
        }
    }
    screen_pipelines_.emplace(key, made);
    return made;
}

namespace {

// The UI's shaders (Pipelines::ui_pass): ImGui's vertices to the target through the vertex block's scale and offset;
// each pixel the vertex colour times the texture, as ImGui's own backends draw.
static_assert(kVertexUniformsBinding == 0 && kFirstTextureBinding == 2, "the UI's shaders name the bindings");
constexpr const char* kUiVertex = R"(#version 450
layout(set = 0, binding = 0, std140) uniform Ui { vec4 scale_offset; } ui;
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_colour;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_colour;
void main()
{
    v_uv = a_uv;
    v_colour = a_colour;
    gl_Position = vec4(a_position * ui.scale_offset.xy + ui.scale_offset.zw, 0.0, 1.0);
}
)";
constexpr const char* kUiFragment = R"(#version 450
layout(set = 0, binding = 2) uniform sampler2D t0;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_colour;
layout(location = 0) out vec4 o_colour;
void main()
{
    o_colour = v_colour * texture(t0, v_uv);
}
)";

} // namespace

VkPipeline Pipelines::ui_pass(VkFormat colour_format, VkFormat depth_format, uint32_t samples, std::string* error)
{
    const std::string vertex_source = kUiVertex;
    const std::string fragment_source = kUiFragment;
    const uint64_t key = (text_hash(fragment_source) ^ (static_cast<uint64_t>(colour_format) * kFnvPrime) ^
                          (static_cast<uint64_t>(depth_format) * kFnvPrime * kFnvPrime)) +
                         samples;
    const auto found = screen_pipelines_.find(key);
    if (found != screen_pipelines_.end()) {
        return found->second;
    }
    const auto module_of = [this, error](ShaderStage stage, const std::string& source) {
        const uint64_t hash = text_hash(source);
        const auto kept = screen_modules_.find(hash);
        if (kept != screen_modules_.end()) {
            return kept->second;
        }
        const VkShaderModule made = spirv_module(stage, source, error);
        screen_modules_.emplace(hash, made);
        return made;
    };
    const VkShaderModule vertex = module_of(ShaderStage::kVertex, vertex_source);
    const VkShaderModule pixel = module_of(ShaderStage::kFragment, fragment_source);
    VkPipeline made = VK_NULL_HANDLE;
    if (vertex != VK_NULL_HANDLE && pixel != VK_NULL_HANDLE) {
        const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vertex,
             .pName = "main",
             .pSpecializationInfo = nullptr},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr,
             .flags = 0,
             .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = pixel,
             .pName = "main",
             .pSpecializationInfo = nullptr},
        }};
        const VkVertexInputBindingDescription binding{
            .binding = 0, .stride = kUiVertexBytes, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array<VkVertexInputAttributeDescription, 3> attributes{{
            {.location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 0},
            {.location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = kUiUvOffset},
            {.location = 2, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = kUiColourOffset},
        }};
        const VkPipelineVertexInputStateCreateInfo input{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .vertexBindingDescriptionCount = 1,
            .pVertexBindingDescriptions = &binding,
            .vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()),
            .pVertexAttributeDescriptions = attributes.data()};
        const VkPipelineInputAssemblyStateCreateInfo assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .primitiveRestartEnable = VK_FALSE};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                         .pNext = nullptr,
                                                         .flags = 0,
                                                         .viewportCount = 1,
                                                         .pViewports = nullptr,
                                                         .scissorCount = 1,
                                                         .pScissors = nullptr};
        const VkPipelineRasterizationStateCreateInfo raster{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .depthClampEnable = VK_FALSE,
            .rasterizerDiscardEnable = VK_FALSE,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_CLOCKWISE,
            .depthBiasEnable = VK_FALSE,
            .depthBiasConstantFactor = 0.0F,
            .depthBiasClamp = 0.0F,
            .depthBiasSlopeFactor = 0.0F,
            .lineWidth = 1.0F};
        const VkPipelineMultisampleStateCreateInfo multisample{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .rasterizationSamples = static_cast<VkSampleCountFlagBits>(samples),
            .sampleShadingEnable = VK_FALSE,
            .minSampleShading = 0.0F,
            .pSampleMask = nullptr,
            .alphaToCoverageEnable = VK_FALSE,
            .alphaToOneEnable = VK_FALSE};
        const VkPipelineDepthStencilStateCreateInfo depth{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .depthTestEnable = VK_FALSE,
            .depthWriteEnable = VK_FALSE,
            .depthCompareOp = VK_COMPARE_OP_ALWAYS,
            .depthBoundsTestEnable = VK_FALSE,
            .stencilTestEnable = VK_FALSE,
            .front = {},
            .back = {},
            .minDepthBounds = 0.0F,
            .maxDepthBounds = 1.0F};
        const VkPipelineColorBlendAttachmentState blend_attachment{
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                              VK_COLOR_COMPONENT_A_BIT};
        const VkPipelineColorBlendStateCreateInfo blend{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                        .pNext = nullptr,
                                                        .flags = 0,
                                                        .logicOpEnable = VK_FALSE,
                                                        .logicOp = VK_LOGIC_OP_COPY,
                                                        .attachmentCount = 1,
                                                        .pAttachments = &blend_attachment,
                                                        .blendConstants = {}};
        constexpr std::array<VkDynamicState, 2> kDynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dynamic{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = 0,
                                                       .dynamicStateCount = static_cast<uint32_t>(kDynamic.size()),
                                                       .pDynamicStates = kDynamic.data()};
        const VkPipelineRenderingCreateInfo rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                      .pNext = nullptr,
                                                      .viewMask = 0,
                                                      .colorAttachmentCount = 1,
                                                      .pColorAttachmentFormats = &colour_format,
                                                      .depthAttachmentFormat = depth_format,
                                                      .stencilAttachmentFormat = VK_FORMAT_UNDEFINED};
        const VkGraphicsPipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                                .pNext = &rendering,
                                                .flags = 0,
                                                .stageCount = static_cast<uint32_t>(stages.size()),
                                                .pStages = stages.data(),
                                                .pVertexInputState = &input,
                                                .pInputAssemblyState = &assembly,
                                                .pTessellationState = nullptr,
                                                .pViewportState = &viewport,
                                                .pRasterizationState = &raster,
                                                .pMultisampleState = &multisample,
                                                .pDepthStencilState = &depth,
                                                .pColorBlendState = &blend,
                                                .pDynamicState = &dynamic,
                                                .layout = layout_,
                                                .renderPass = VK_NULL_HANDLE,
                                                .subpass = 0,
                                                .basePipelineHandle = VK_NULL_HANDLE,
                                                .basePipelineIndex = -1};
        if (!make_graphics(info, key, &made) && error != nullptr && error->empty()) {
            *error = "vkCreateGraphicsPipelines refused it";
        }
    }
    {
        const std::scoped_lock lock(mutex_); // (round HITCH: the workers count too)
        if (made == VK_NULL_HANDLE) {
            ++stats_.refused;
        } else {
            ++stats_.pipelines;
        }
    }
    screen_pipelines_.emplace(key, made);
    return made;
}

} // namespace render::vulkan
