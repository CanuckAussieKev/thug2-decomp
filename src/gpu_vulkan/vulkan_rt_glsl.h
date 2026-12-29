#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "gpu_vulkan/glsl_compiler.h"

// NOT ORIGINAL - GLSL for the ray-tracing work (vulkan_rt_glsl.cpp; docs/design/vulkan.md "Ray tracing"): what reads the
// material table (vulkan_rt_materials.h), traces ray queries or runs as a compute pass, compiled through glslang as
// glsl_compiler.h does, but for Vulkan 1.2 and SPIR-V 1.5 (descriptor indexing, scalar layout and ray queries are
// core there - the device has them when ray tracing is enabled). GLSL 4.60.
namespace render::vulkan {

enum class RtShaderStage : uint8_t {
    kVertex,
    kFragment,
    kCompute,
    kRayGen, // (round REGROUP - vulkan_ray_regroup.h)
};

// Compiles GLSL for Vulkan 1.2 / SPIR-V 1.5 - or, (round QUITNET) when the SPIR-V store (below) has the module compiled
// from the same text for the same stage, that module (as now for opacity micromaps: spirv_micromaps_declared), and a
// module compiled here is handed to the store. Thread-safe.
[[nodiscard]] CompiledShader compile_rt_glsl(RtShaderStage stage, std::string_view source);
// The compile itself, never through the store (a caller with a cache of its own: Pipelines::spirv_module).
[[nodiscard]] CompiledShader compile_rt_glsl_uncached(RtShaderStage stage, std::string_view source);

// (round QUITNET) Where compile_rt_glsl's modules are kept between runs. The ray-tracing work's passes (some 30: ReSTIR,
// the denoiser, the sky, the clouds, HDR, fog...) compile their GLSL the first time each runs - at start-up, all in the
// first view's first frames (~1.4 s of glslang on the drawing thread, under the cover). The fixed-function draws'
// modules were already kept on disk by their text's hash (the Pipelines' SPIR-V cache, thug2-decomp-vulkan-shaders.bin);
// the passes' go in the same cache, by the hash of their stage and text: one cache, one file, its size bound and its
// newest entries kept as before. The store is the device's Pipelines (set at its init, cleared at its shutdown).
class SpirvStore {
public:
    SpirvStore() = default;
    SpirvStore(const SpirvStore&) = delete;
    SpirvStore& operator=(const SpirvStore&) = delete;
    SpirvStore(SpirvStore&&) = delete;
    SpirvStore& operator=(SpirvStore&&) = delete;
    virtual ~SpirvStore() = default;
    // The module kept for `hash` (null: none).
    [[nodiscard]] virtual std::shared_ptr<const std::vector<uint32_t>> kept_spirv(uint64_t hash) = 0;
    // A module compiled for `hash`, to be kept.
    virtual void keep_spirv(uint64_t hash, const std::vector<uint32_t>& words) = 0;
};
// The store compile_rt_glsl uses (null: none - every module compiled). clear_spirv_store: no store, if it was `store`.
void set_spirv_store(SpirvStore* store);
// (round QUITNET) The time compile_rt_glsl_uncached has spent so far, any thread.
[[nodiscard]] double rt_glsl_compile_seconds();
void clear_spirv_store(SpirvStore* store);

// (round OM - opacity micromaps, vulkan_rt_micromaps.h) A shader that traverses an acceleration structure holding
// opacity micromaps must say so (Vulkan's "Ray Opacity Micromap": the SPIR-V capability RayTracingOpacityMicromapEXT of
// SPV_EXT_opacity_micromap); glslang (1.4.304) never declares it. While `declared` is set (the device was made with the
// extension - set before any shader is made, cleared when the device goes), compile_rt_glsl adds the capability and the
// extension to every module that uses ray queries; spirv_micromaps_declared() makes a module (one kept from an earlier
// run - the SPIR-V cache on disk) say so or not, as now. Thread-safe.
void set_micromaps_declared(bool declared);
[[nodiscard]] bool micromaps_declared();
void spirv_micromaps_declared(std::vector<uint32_t>* words, bool declared);

} // namespace render::vulkan
