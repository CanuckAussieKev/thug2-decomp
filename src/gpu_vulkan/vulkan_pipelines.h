#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <volk.h>

#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/glsl_compiler.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"

// NOT ORIGINAL - the Vulkan Gpu's pipelines (vulkan_pipelines.cpp; docs/design/vulkan.md, V7): one per key - the
// fixed-function emulation's shaders (ff_key.h), the vertex format they read, the primitive's class, the fill mode, the
// blend and the colour write mask, and the attachments' formats and samples - made the first time a draw needs it and
// kept. What changes per draw without a new pipeline is dynamic state: the viewport and scissor, culling, the depth test
// and writes and their comparison, the depth bias, the blend factor, the primitive within its class and the vertex stride.
//
// The shaders are generated (ff_shaders.h) and compiled by glslang at run time; the SPIR-V is kept on disk by the hash
// of its GLSL (thug2-decomp-vulkan-shaders.bin), and the driver's pipeline cache beside it, in parts
// (thug2-decomp-vulkan-pipelines.bin lists them, thug2-decomp-vulkan-pipelines.<n>.bin holds each - CachePart below), so a
// second run of a level makes its pipelines from both. Both keep what the newest runs used, up to a size (a save drops
// the rest). The 64-bit build's files end in -x64 (an x86 driver's cache is never given to x64's).
//
// (round HITCH) A pipeline made while drawing stalls that frame (a traced key's shaders: ~3 200 lines, 35 - 200 ms the
// first time). What 2026 engines do about it, here:
//   - PSO precaching from recorded use (UE5's PSO precache with its recorded pipeline file cache): every key a level's
//     draws used is kept with the level's main scene (thug2-decomp-vulkan-keys.bin beside the others, bounded), and when
//     a level's scene comes up (set_scene - each frame, from its first frame under the loading screen) the keys its
//     last runs used are made ahead by worker threads - the loading screen stays over the level until they are made
//     (pending(); render_pc/load_cover.h). A key's pipeline comes from the shader and driver caches when they have it,
//     else it is compiled there - a new build's first play pays its compiles under the loading screen, in parallel.
//   - Background compiling with a fallback (UE5's asynchronous PSO creation, the "skip or fall back" draw): a key never
//     recorded meets its pipeline while drawing. A tracing key (kSurfaceSunTraced - the see-through fragments that
//     trace their own light) is then made by the workers (ready_or_made_ahead) and its draw takes the same key without
//     the traced bit meanwhile - the light those fragments have on a frame without the scene's tables, the engine's own
//     lower tier, never a missing or wrong draw; any other key is made at once, as before (it has no lower tier).
namespace render::vulkan {

// (added by the upscaler) The motion attachment's format (vulkan_motion.h): the move in 0 - 1 of the viewport (x, y),
// how much of the pixel a blended draw left (z).
inline constexpr VkFormat kMotionFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// (round RG) PipelineKey::motion of a blended draw that writes depth: the surface - its motion written, not its share
inline constexpr uint8_t kMotionSurface = 2;
// (round RRLAYER) PipelineKey::layer: kLayerOver - over Ray Reconstruction's transparency layer or the see-through
// surfaces' material over its guides (premultiplied "over", its alpha the coverage - vulkan_surface_light.h
// surface_light_guide_over); kLayerBehind - a see-through surface drawn in the colour, met in the transparency layer's
// order: what the layer holds so far (behind it) x (1 - its alpha), colour and coverage alike - an emitter's splat or a
// particle seen through a net.
inline constexpr uint8_t kLayerOver = 1;
inline constexpr uint8_t kLayerBehind = 2;

struct PipelineKey {
    ShaderKey shaders{};
    uint32_t colour_format = 0; // VkFormat
    uint32_t depth_format = 0;  // VkFormat; VK_FORMAT_UNDEFINED: no depth attachment
    uint8_t samples = 1;        // VkSampleCountFlagBits
    uint8_t topology_class = 2; // 0 points, 1 lines, 2 triangles
    uint8_t wireframe = 0;
    uint8_t blend = 0;          // D3DRS_ALPHABLENDENABLE
    uint8_t source_blend = 0;   // D3DBLEND
    uint8_t dest_blend = 0;
    uint8_t blend_operation = 0; // D3DBLENDOP
    uint8_t write_mask = 0;      // D3DRS_COLORWRITEENABLE (its bits are Vulkan's)
    // (added by the upscaler) The pass has the motion attachment (kMotionFormat) as its second colour attachment: the
    // pipeline has two; with the key's motion on the fragment shader writes it - the motion where the draw doesn't
    // blend or is the surface (kMotionSurface: a blended draw that writes depth), else only its alpha into z (the
    // largest kept).
    uint8_t motion = 0;
    // (round RG) Drawn into Ray Reconstruction's transparency layer (vulkan_surface_light.h surface_light_layer): its
    // alpha blended as the layer's coverage - premultiplied "over" - not as the colour's
    uint8_t layer = 0;
    // (round DECAL - vulkan_surface_light.h, the game's layers laid) The pass's two attachments are the decals' inputs
    // (colour_format each - SurfaceInputs::decals / layer), no depth: each blended over the last with DBuffer's blend (src
    // x 1 + dst x src alpha; alpha dst x src alpha) - the key's own blend states unused.
    uint8_t dbuffer = 0;
    uint8_t spare = 0;

    bool operator==(const PipelineKey&) const = default;
};
static_assert(std::has_unique_object_representations_v<PipelineKey>, "PipelineKey is hashed as bytes");

struct PipelineKeyHash {
    std::size_t operator()(const PipelineKey& key) const;
};
// (round CPU) The pipelines' table's hash: the key's bytes eight at a time - every draw looks its pipeline up.
// (PipelineKeyHash, a byte at a time, stays the pipeline's identity in the pipeline cache's files.)
struct PipelineKeyTableHash {
    std::size_t operator()(const PipelineKey& key) const;
};

// Counts and times, for the log.
struct PipelineStats {
    std::size_t pipelines = 0;
    std::size_t shaders_compiled = 0; // by glslang this run
    std::size_t shaders_from_disk = 0;
    std::size_t refused = 0;
    double compile_seconds = 0.0;  // glslang
    double pipeline_seconds = 0.0; // vkCreateGraphicsPipelines
    // (round HITCH) the pipelines made while drawing (a frame waited for each) and their time; those made ahead by the
    // workers; the tracing draws drawn without their traced bit while theirs was made
    std::size_t made_drawing = 0;
    double drawing_seconds = 0.0;
    std::size_t made_ahead = 0;
    std::size_t fallbacks = 0;
    // (round STUTTER) the pipelines the cache kept between runs had (the device says so: none of its compiling), and
    // those it didn't have - compiled by the device, or made from its own disk cache
    std::size_t from_parts = 0;
    std::size_t not_from_parts = 0;
};

// (round HITCH) Whether a draw of these shaders can be drawn without its own pipeline meanwhile - a see-through draw
// whose fragments trace their own light: the same key without the traced bit (vulkan_draws.cpp). (round STUTTER) These
// are also the pipelines that take the device seconds to compile (Boston's: 2 - 10 s each, the others 60 - 100 ms).
[[nodiscard]] constexpr bool has_fallback(const FragmentKey& fragment)
{
    return (fragment.surface & kSurfaceSunTraced) != 0U && (fragment.surface & kSurfaceCel) == 0U;
}

// (round TRAIN) The draws' set 0 bindings (the scene's with ray queries) and set 1's (the view's light inputs): one
// definition for the pipelines' layout and the shader check's.
[[nodiscard]] std::vector<VkDescriptorSetLayoutBinding> draw_set_bindings(bool ray_queries);
[[nodiscard]] std::vector<VkDescriptorSetLayoutBinding> light_set_bindings();

// (round QUITNET) Also the ray-tracing passes' SPIR-V store (vulkan_rt_glsl.h SpirvStore): their modules kept in the same
// cache and file as the draws', from init to shutdown.
class Pipelines final : public SpirvStore {
public:
    Pipelines() = default;
    Pipelines(const Pipelines&) = delete;
    Pipelines& operator=(const Pipelines&) = delete;
    Pipelines(Pipelines&&) = delete;
    Pipelines& operator=(Pipelines&&) = delete;
    ~Pipelines() override { stop_workers(); } // (round HITCH: the workers wait for work - told to stop and joined)

    // (round QUITNET) SpirvStore: a pass's module by its key (vulkan_rt_glsl.cpp store_key), counted as the draws' are
    [[nodiscard]] std::shared_ptr<const std::vector<uint32_t>> kept_spirv(uint64_t hash) override;
    void keep_spirv(uint64_t hash, const std::vector<uint32_t>& words) override;

    // The set layout (push descriptors: the two uniform blocks and the stages' textures), the pipeline layout, and the
    // caches read from the files in `folder` (ending in a separator; empty: none kept).
    // (added by cel shading) `ray_queries`: the device has ray tracing - the layout gets the scene's binding
    // (kCelSceneBinding) and fragment shaders that trace (kSurfaceSunTraced) can be made.
    // (round BIND) `scene_materials`: the ray-tracing material table's set layout (vulkan_rt_materials.h), set 2 of the
    // layout with ray queries (ff_uniforms.h kSceneMaterialsSet) - without it no fragment shader that traces is made.
    bool init(VkDevice device, VkPhysicalDevice physical, const std::string& folder, bool ray_queries = false,
              VkDescriptorSetLayout scene_materials = VK_NULL_HANDLE);
    // (round SKIN2) whether fragment shaders that trace can be made (init's `ray_queries`)
    [[nodiscard]] bool ray_queries() const { return ray_queries_; }
    // (round CACHED) The scene whose draws pipeline() records the keys of now (set_scene; 0: none).
    [[nodiscard]] uint32_t scene() const { return scene_; }
    // The caches written and everything destroyed (the device idle).
    void shutdown();
    // The caches written to disk (when something new was made since the last time) - by a thread of their own, never
    // the drawing thread's time: one save at a time (one asked for meanwhile waits for the next call).
    void save();
    // The same on this thread, a save under way finished first (the end: shutdown).
    void save_now();

    [[nodiscard]] VkPipelineLayout layout() const { return layout_; }
    // (NOT ORIGINAL - round FL) set 1's layout: the view's light inputs (ff_uniforms.h kLightInputsSet), a descriptor set a
    // view - vulkan_surface_light.cpp allocates them
    [[nodiscard]] VkDescriptorSetLayout light_set_layout() const { return light_set_layout_; }
    // The key's pipeline (made the first time); VK_NULL_HANDLE when its shaders don't compile or the driver refuses it
    // (reported once through `error`).
    VkPipeline pipeline(const PipelineKey& key, std::string* error);
    // (round HITCH) The key's pipeline when it is made (the same as pipeline's), else VK_NULL_HANDLE - its making handed to
    // the workers (once): the caller draws its fallback meanwhile (counted in stats().fallbacks).
    VkPipeline ready_or_made_ahead(const PipelineKey& key);
    // (round HITCH2) false: ready_or_made_ahead makes the pipeline at once (never a fallback) - a render that must be exact
    // (the check programs; the device's default) waits for its pipelines. The game turns it on (Choices
    // background_pipelines): its frames meet the workers' pipelines under the loading screen (pending()) or fall back.
    void set_background_tracing(bool on) { background_tracing_ = on; }
    // (round HITCH) The level's main scene the frame draws (rt_light_world.h level_scene; 0: none): the keys the draws
    // use are recorded with it, and a new one's recorded keys are handed to the workers.
    void set_scene(uint32_t scene);
    // (round HITCH) The keys handed to the workers and not made yet.
    [[nodiscard]] std::size_t pending() const;
    [[nodiscard]] PipelineStats stats() const;
    // A full-screen pass's pipeline (made the first time): a triangle covering the target from three vertices without
    // a vertex buffer, `fragment` (GLSL using this layout's bindings; its input v_uv runs 0 - 1 over the target) for each
    // pixel, no blending and no depth, into one single-sampled target of `colour_format`; the viewport and scissor
    // dynamic. VK_NULL_HANDLE when it doesn't compile or the driver refuses it (reported through `error`).
    VkPipeline screen_pass(VkFormat colour_format, const std::string& fragment, std::string* error);
    // The UI's pipeline (made the first time; vulkan_ui_backend.cpp draws Dear ImGui's draw lists with it): triangles of
    // ImGui's vertices (a position and texture coordinates as two floats each, a colour as four bytes - red first; 20
    // bytes), each position mapped by the vertex uniform block's first vec4 (xy scale, zw offset) to the target, the
    // colour times t0 (binding kFirstTextureBinding), alpha-blended over the target as ImGui's Direct3D 9 backend does
    // (colour: source alpha / one minus it; alpha: one / one minus source alpha), no culling, no depth test or writes;
    // into the attachments of the open pass (`colour_format`, `depth_format` - VK_FORMAT_UNDEFINED: none - and
    // `samples`); the viewport and scissor dynamic. VK_NULL_HANDLE when it doesn't compile or the driver refuses it.
    VkPipeline ui_pass(VkFormat colour_format, VkFormat depth_format, uint32_t samples, std::string* error);
    // The UI's vertex (ImDrawVert's): its size, and where its texture coordinates and colour are.
    static constexpr uint32_t kUiVertexBytes = 20;
    static constexpr uint32_t kUiUvOffset = 8;
    static constexpr uint32_t kUiColourOffset = 16;

    // The caches kept between runs, each entry with the run (generation_) that last used it: a save keeps the newest
    // up to a size (kShaderCacheBytes / kPipelineCacheBytes), so they never grow without limit. The data is shared
    // (the saver's snapshot copies the pointers, not the megabytes).
    struct SpirvEntry {
        std::shared_ptr<const std::vector<uint32_t>> words; // (empty: it didn't compile)
        uint32_t used = 0;
    };
    // (round STUTTER) A part of the pipeline cache kept between runs: one of the driver's caches, holding the pipelines
    // first made while it was the open part (the newest, until it is full - kCachePartBytes), with those pipelines'
    // identities and the run that last made one from it. A pipeline is made from the part that lists it, a new one in
    // the open part; a save writes the parts that gained a pipeline, and a load keeps the parts the newest runs used
    // up to kPipelineCacheBytes - a part nothing is made from any more (an older build's shaders) goes whole. A part's
    // data is read when the first pipeline is made from it (by the thread that makes it - a worker's, for a level's
    // keys made ahead): a run pays for the parts of the levels it plays, in time and in memory.
    // Before, each pipeline had a cache of its own, to be kept or dropped one by one: the device's cache data for one
    // pipeline alone is ~2.1 MB whatever the pipeline (Boston's 850 take 1.8 GB so, 32 MB in one cache), and the file's
    // 40 MB held 19 of a level's ~2 000 - every run made its pipelines from the device's own disk cache or compiled them.
    struct CachePart {
        uint32_t id = 0;   // its file's number
        uint32_t used = 0; // the run (generation_) that last made a pipeline from it
        VkPipelineCache cache = VK_NULL_HANDLE;
        std::vector<uint64_t> identities; // the pipelines made in it
        std::size_t bytes = 0;            // its data's size when last written
        bool changed = false;             // a pipeline added since its file was written
        bool unread = false;              // its file not read yet (cache: none until then)
    };
    // (round HITCH) A key a level's draws used: the level's main scene and the key, with the run that last used it.
    struct SceneKey {
        uint32_t scene = 0;
        PipelineKey key{};
        bool operator==(const SceneKey&) const = default;
    };
    struct SceneKeyHash {
        std::size_t operator()(const SceneKey& key) const;
    };

private:
    // (round HITCH) The key's pipeline made (any thread: the caches under mutex_, the compiles and the driver's work
    // outside it); `drawing`: on the drawing thread (counted and, when slow, logged - a frame waited for it).
    // (round STUTTER) `put_off`: a worker's key with a fallback - set, and nothing made, when the device would have to
    // compile it while another such compile runs (make_graphics).
    VkPipeline make(const PipelineKey& key, std::string* error, bool drawing, bool* put_off = nullptr);
    // (round HITCH) A key made by the workers taken into pipelines_ (true), or made here (a key still waiting in the
    // queue taken out of it) or waited for (one a worker is making) - the drawing thread's miss.
    VkPipeline made_or_make(const PipelineKey& key, std::string* error);
    void record(const PipelineKey& key);
    bool background_tracing_ = false; // (set_background_tracing)
    // (round HITCH) whether a key read from the file can be made on this device (its shaders supported - never generated
    // from bits the generator does not read -, a ray query only where there are ray queries)
    [[nodiscard]] bool makeable(const PipelineKey& key) const;
    void queue_scene(uint32_t scene); // (a level's recorded keys handed to the workers)
    void start_workers();
    void stop_workers();
    void work();
    VkShaderModule module(bool vertex, const ShaderKey& key, std::string* error);
    // GLSL's module: its SPIR-V from the disk cache or compiled; VK_NULL_HANDLE when it doesn't compile.
    VkShaderModule spirv_module(ShaderStage stage, const std::string& source, std::string* error, bool ray_query = false);
    // vkCreateGraphicsPipelines through the cache part that lists the pipeline (`identity`: a hash of what the pipeline
    // is made of, its modules' code with it), else the open part, timed; the part marked to be saved when it gained it.
    // (round STUTTER) `put_off`: given for a worker's pipeline with a fallback - when the parts don't list it (the device
    // compiles it) and another such compile runs (compiling_), it is set and nothing is made: the worker takes it up
    // again after that one (held_) and makes what the parts hold meanwhile.
    bool make_graphics(const VkGraphicsPipelineCreateInfo& info, uint64_t identity, VkPipeline* made, bool* put_off = nullptr);
    void load(const std::string& folder);
    // (round STUTTER) the cache parts: their list read; a part's data read before its first use (the device's and the
    // driver's own only - else the part is given up: its pipelines no longer listed, its file gone); the open one found
    // or made (mutex_ held); each module's code hash for the pipelines' identities
    void load_parts(const std::string& folder, uint32_t* newest);
    void read_part(std::size_t part);
    std::size_t open_part_locked();
    [[nodiscard]] uint64_t module_hash(VkShaderModule module) const;
    void note_part_sizes(const std::vector<std::pair<uint32_t, std::size_t>>& written); // (the saver's: each part's bytes)

    VkDevice device_ = nullptr;
    VkPhysicalDevice physical_ = nullptr; // (round STUTTER: whose cache data a part's file must be)
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout light_set_layout_ = VK_NULL_HANDLE; // (round FL)
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::string folder_;
    // (round HITCH) the drawing thread's table: each pipeline with the scene it was last recorded for
    struct Made {
        VkPipeline pipeline = VK_NULL_HANDLE;
        uint32_t recorded_scene = 0;
    };
    std::unordered_map<PipelineKey, Made, PipelineKeyTableHash> pipelines_;
    // (round HITCH) what the workers share with the drawing thread - mutex_ guards it and the caches below (the module
    // tables, spirv_, parts_, keys_, stats_, dirty_)
    mutable std::mutex mutex_;
    std::condition_variable work_ready_;
    std::condition_variable work_done_;
    // (round STUTTER) the queues, taken in this order: the keys of a level's last runs whose draws have no fallback
    // (queue_ - a draw of one not made yet waits for it on the drawing thread, and they are quick to make), the keys a
    // draw is falling back for now (asked_ - each once, wanted_), the keys put off for a compile that has ended since
    // (held_ - while one runs they stay), then the level's other keys (later_ - draws that may come, with a fallback).
    // A key in any that is no longer in waiting_ (made on the drawing thread meanwhile) or is in making_ (a worker has
    // it) is passed over when it comes up.
    std::deque<PipelineKey> queue_;
    std::deque<PipelineKey> asked_;
    std::deque<PipelineKey> held_;
    std::deque<PipelineKey> later_;
    std::unordered_set<PipelineKey, PipelineKeyTableHash> wanted_;
    std::unordered_set<PipelineKey, PipelineKeyTableHash> waiting_; // (queued or being made)
    std::unordered_set<PipelineKey, PipelineKeyTableHash> making_;  // (a worker is making it)
    bool compiling_ = false; // (round STUTTER) a worker's pipeline with a fallback is being compiled by the device
    struct Finished {
        VkPipeline pipeline = VK_NULL_HANDLE;
        std::string error;
    };
    std::unordered_map<PipelineKey, Finished, PipelineKeyTableHash> finished_;
    std::vector<std::jthread> workers_;
    bool stopping_ = false;
    std::unordered_map<SceneKey, uint32_t, SceneKeyHash> keys_; // (round HITCH) the recorded keys, each with its last run
    uint32_t first_scene_ = 0;      // (round FASTBOOT) the first level this run drew ...
    uint32_t last_first_scene_ = 0; // ... and the last run's: its pipelines are begun as soon as the device is there
    uint32_t scene_ = 0;
    std::unordered_map<VertexKey, VkShaderModule, VertexKeyHash> vertex_modules_;
    std::unordered_map<FragmentKey, VkShaderModule, FragmentKeyHash> fragment_modules_;
    std::unordered_map<uint64_t, VkShaderModule> screen_modules_; // by the GLSL's hash
    std::unordered_map<uint64_t, VkPipeline> screen_pipelines_;   // by the fragment's hash and the format (and the UI's)
    std::unordered_map<uint64_t, SpirvEntry> spirv_;       // by the GLSL's hash
    // (round STUTTER) the cache parts, oldest first (the last one open), and the part that lists each identity
    std::vector<CachePart> parts_;
    std::unordered_map<uint64_t, std::size_t> part_of_;
    uint32_t next_part_ = 1;
    std::mutex part_read_; // (one part's file read at a time; never taken with mutex_ held)
    std::unordered_map<VkShaderModule, uint64_t> module_hashes_; // each module's code (its GLSL's hash)
    uint32_t generation_ = 1;                              // this run's number (the files' last + 1)
    bool dirty_ = false;
    bool shaders_changed_ = false; // (round BMXLOAD) a shader compiled since the shader file was last written (with dirty_)
    std::jthread saver_;             // (the last save's thread - joined when it goes)
    std::atomic<bool> saving_{false}; // (a save under way)
    bool ray_queries_ = false; // (added by cel shading)
    PipelineStats stats_;
};

} // namespace render::vulkan
