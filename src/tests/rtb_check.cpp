// NOT ORIGINAL - thug2_rtb_check.exe (red-team round RT-B): what a peer's data does in the game's handlers, shown
// offline with the game's own code - no socket, no window, no game data. Each case EXPECTS THE CURRENT (open)
// behaviour and prints "OPEN:" when it sees it; once a finding is fixed its case fails and is turned round.
//   1. RT-B-01: a face texture (message 0x7E) whose image header names a texel format wider than 32 bits makes
//      render::load_texture_memory copy past the texture's locked level (a fake Gpu keeps a guard after it).
//   2. RT-B-03: an empty / zero face image gives no texture (the precondition of the null read in begin_edit).
//   3. RT-B-02: a spin-model message's (0x76) sine power is a loop count in objects::bearing, run every draw.
//   4. RT-B-04 (only with --hang): an animation speed (0x41) of 1e20 never leaves AnimTimeline::next_time.
//   thug2_rtb_check [--hang]   (exit 0: every open finding still behaves as recorded)

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "tests/no_error_dialogs.h"
#include "engine/gfx/anim_controller.h"
#include "engine/gfx/gpu.h"
#include "engine/memory/manager.h"
#include "engine/objects/model_component.h"
#include "engine/sys/stopwatch.h"
#include "render_pc/bitmap_texture.h"

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

using namespace render;

// A texture of the fake Gpu: one level of width x height x 4 bytes (A8R8G8B8, as the loader makes it), then a guard.
constexpr std::size_t kGuardBytes = 0x10000;
constexpr uint8_t kGuardByte = 0xCD;
struct FakeTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> bytes; // the level, then the guard
    [[nodiscard]] std::size_t level_bytes() const { return static_cast<std::size_t>(width) * height * 4; }
};

FakeTexture* fake(GpuTexture* texture) { return reinterpret_cast<FakeTexture*>(texture); }

// Only textures do anything; everything else answers 0.
class FakeGpu final : public Gpu {
public:
    FakeGpu() = default;
    FakeGpu(const FakeGpu&) = delete;
    FakeGpu& operator=(const FakeGpu&) = delete;
    FakeGpu(FakeGpu&&) = delete;
    FakeGpu& operator=(FakeGpu&&) = delete;
    ~FakeGpu() = default;

    FakeTexture* last = nullptr;

    long create_texture(const GpuTextureDesc& desc, GpuTexture** texture) override
    {
        *texture = nullptr;
        if (desc.width == 0 || desc.height == 0 || desc.width > 16384 || desc.height > 16384) {
            return -1; // (as the Vulkan Gpu: no empty texture; larger than a device makes)
        }
        auto* made = new FakeTexture{.width = desc.width, .height = desc.height, .bytes = {}};
        made->bytes.assign(made->level_bytes() + kGuardBytes, kGuardByte);
        std::memset(made->bytes.data(), 0, made->level_bytes());
        last = made;
        *texture = reinterpret_cast<GpuTexture*>(made);
        return 0;
    }
    long lock_texture(GpuTexture* texture, uint32_t /*level*/, GpuLockedRect* locked, const GpuRect* /*area*/,
                      uint32_t /*flags*/) override
    {
        locked->pitch = static_cast<int32_t>(fake(texture)->width * 4);
        locked->bits = fake(texture)->bytes.data();
        return 0;
    }
    long unlock_texture(GpuTexture* /*texture*/, uint32_t /*level*/) override { return 0; }
    long texture_level_size(GpuTexture* texture, uint32_t /*level*/, GpuSize* size) override
    {
        size->width = fake(texture)->width;
        size->height = fake(texture)->height;
        return 0;
    }
    long texture_level_desc(GpuTexture* texture, uint32_t /*level*/, GpuLevelDesc* desc) override
    {
        desc->width = fake(texture)->width;
        desc->height = fake(texture)->height;
        desc->format = gpu_value::kFormatA8R8G8B8;
        return 0;
    }
    uint32_t texture_level_count(GpuTexture* /*texture*/) override { return 1; }
    uint32_t release_texture(GpuTexture* /*texture*/) override { return 0; } // (kept: the check reads it after)

    long get_render_state(GpuRenderState, uint32_t*) override { return 0; }
    long get_stage_state(uint32_t, GpuStageState, uint32_t*) override { return 0; }
    long get_sampler_state(uint32_t, GpuSamplerState, uint32_t*) override { return 0; }
    long get_transform(GpuTransform, float*) override { return 0; }
    long get_viewport(GpuViewport*) override { return 0; }
    long get_vertex_format(uint32_t*) override { return 0; }
    long get_pixel_shader(GpuPixelShader**) override { return 0; }
    long get_vertex_shader(GpuVertexShader**) override { return 0; }
    long get_indices(GpuIndexBuffer**) override { return 0; }
    long texture_surface(GpuTexture*, uint32_t, GpuSurface**) override { return 0; }
    long create_vertex_buffer(uint32_t, uint32_t, uint32_t, uint32_t, GpuVertexBuffer**) override { return 0; }
    long lock_vertex_buffer(GpuVertexBuffer*, uint32_t, uint32_t, void**, uint32_t) override { return 0; }
    long unlock_vertex_buffer(GpuVertexBuffer*) override { return 0; }
    uint32_t release_vertex_buffer(GpuVertexBuffer*) override { return 0; }
    uint32_t retain_vertex_buffer(GpuVertexBuffer*) override { return 0; }
    long create_index_buffer(uint32_t, uint32_t, uint32_t, uint32_t, GpuIndexBuffer**) override { return 0; }
    long lock_index_buffer(GpuIndexBuffer*, uint32_t, uint32_t, void**, uint32_t) override { return 0; }
    long unlock_index_buffer(GpuIndexBuffer*) override { return 0; }
    uint32_t release_index_buffer(GpuIndexBuffer*) override { return 0; }
    long create_render_target(const GpuSurfaceDesc&, GpuSurface**) override { return 0; }
    long create_depth_surface(const GpuSurfaceDesc&, GpuSurface**) override { return 0; }
    long create_offscreen_surface(uint32_t, uint32_t, uint32_t, uint32_t, GpuSurface**) override { return 0; }
    long set_render_target(uint32_t, GpuSurface*) override { return 0; }
    long set_depth_surface(GpuSurface*) override { return 0; }
    long render_target(uint32_t, GpuSurface**) override { return 0; }
    long depth_surface(GpuSurface**) override { return 0; }
    long copy_surface(GpuSurface*, const GpuRect*, GpuSurface*, const GpuRect*, uint32_t) override { return 0; }
    long read_render_target(GpuSurface*, GpuSurface*) override { return 0; }
    uint32_t release_surface(GpuSurface*) override { return 0; }
    long surface_desc(GpuSurface*, GpuSurfaceDesc*) override { return 0; }
    long lock_surface(GpuSurface*, GpuLockedRect*, const GpuRect*, uint32_t) override { return 0; }
    long unlock_surface(GpuSurface*) override { return 0; }
    long back_buffer(GpuSurface**) override { return 0; }
    long display_size(GpuSize*) override { return 0; }
    long read_front_buffer(GpuSurface*) override { return 0; }
    long create_pixel_shader(const char*, uint32_t, GpuPixelShader**) override { return 0; }
    uint32_t release_pixel_shader(GpuPixelShader*) override { return 0; }
    long create_occlusion_query(GpuQuery**) override { return 0; }
    long begin_query(GpuQuery*) override { return 0; }
    long end_query(GpuQuery*) override { return 0; }
    long query_result(GpuQuery*, void*, uint32_t, uint32_t) override { return 0; }
    uint32_t release_query(GpuQuery*) override { return 0; }
    long set_stream_source(uint32_t, GpuVertexBuffer*, uint32_t, uint32_t) override { return 0; }
    long set_indices(GpuIndexBuffer*) override { return 0; }
    long get_stream_source(uint32_t, GpuVertexBuffer**, uint32_t*, uint32_t*) override { return 0; }
    long draw(GpuPrimitive, uint32_t, uint32_t) override { return 0; }
    long draw_indexed(GpuPrimitive, int32_t, uint32_t, uint32_t, uint32_t, uint32_t) override { return 0; }
    long draw_from_memory(GpuPrimitive, uint32_t, const void*, uint32_t) override { return 0; }
    long draw_indexed_from_memory(GpuPrimitive, uint32_t, uint32_t, uint32_t, const void*, uint32_t, const void*, uint32_t) override { return 0; }
    long begin_scene() override { return 0; }
    long end_scene() override { return 0; }
    long clear(uint32_t, const GpuRect*, uint32_t, uint32_t, float, uint32_t) override { return 0; }
    long present() override { return 0; }
    void set_gamma_ramp(const GpuGammaRamp&) override {}
    long test_cooperative_level() override { return 0; }
    long send_render_state(GpuRenderState, uint32_t) override { return 0; }
    long send_stage_state(uint32_t, GpuStageState, uint32_t) override { return 0; }
    long send_sampler_state(uint32_t, GpuSamplerState, uint32_t) override { return 0; }
    long send_texture(uint32_t, GpuTexture*) override { return 0; }
    long send_vertex_format(uint32_t) override { return 0; }
    long send_pixel_shader(GpuPixelShader*) override { return 0; }
    long send_pixel_constants(uint32_t, const float*, uint32_t) override { return 0; }
    long send_vertex_shader(GpuVertexShader*) override { return 0; }
    long send_vertex_constants(uint32_t, const float*, uint32_t) override { return 0; }
    long send_material(const GpuMaterial&) override { return 0; }
    long send_light(uint32_t, const GpuLight&) override { return 0; }
    long send_light_enabled(uint32_t, bool) override { return 0; }
    long send_transform(GpuTransform, const float*) override { return 0; }
    long send_viewport(const GpuViewport&) override { return 0; }
    long send_save_state(void**) override { return 0; }
    long send_restore_state(void*) override { return 0; }
    uint32_t send_release_saved_state(void*) override { return 0; }
    long save_surface_jpeg(const char*, GpuSurface*) override { return 0; }
};

// A face image as a peer's 0x7E carries it (gfx::FaceSkin's image: 0x4420 bytes, the image header first).
constexpr std::size_t kFaceImageBytes = 0x4420;
std::vector<uint8_t> face_image(uint32_t width, uint32_t height, uint32_t format, uint16_t image_width,
                                uint16_t image_height, uint8_t fill)
{
    std::vector<uint8_t> bytes(kFaceImageBytes, fill);
    auto put32 = [&](std::size_t at, uint32_t value) { std::memcpy(&bytes[at], &value, 4); };
    auto put16 = [&](std::size_t at, uint16_t value) { std::memcpy(&bytes[at], &value, 2); };
    put32(0x00, 0);      // id
    put32(0x04, 0);
    put32(0x08, width);  // the texture's
    put32(0x0C, height);
    put32(0x10, format); // (0x80: "128 bits a texel")
    put32(0x14, 0);      // no HD marker
    put16(0x18, image_width);
    put16(0x1A, image_height);
    put32(0x1C, 0);
    return bytes;
}

// The guard bytes the loader wrote over (past the level).
std::size_t overwritten_guard(const FakeTexture& texture)
{
    std::size_t last = 0;
    for (std::size_t i = 0; i < kGuardBytes; ++i) {
        if (texture.bytes[texture.level_bytes() + i] != kGuardByte) {
            last = i + 1;
        }
    }
    return last;
}

void check_face_image(FakeGpu& gpu_fake)
{
    // RT-B-01: 3 x 1 texels (not powers of two: "plain"), format 0x80 -> 16 bytes a texel: 48 bytes copied into 12.
    {
        const std::vector<uint8_t> image = face_image(3, 1, 0x80, 3, 1, 0x41);
        gpu_fake.last = nullptr;
        TextureRef* texture = load_texture_memory(image.data(), image.size());
        check(texture != nullptr && gpu_fake.last != nullptr, "RT-B-01: the face image loads (a texture made)");
        if (gpu_fake.last) {
            const std::size_t past = overwritten_guard(*gpu_fake.last);
            std::printf("OPEN: RT-B-01 face image format 0x80, 3x1: level %zu bytes, %zu bytes written past it "
                        "(peer bytes 0x%02X)\n",
                        gpu_fake.last->level_bytes(), past, gpu_fake.last->bytes[gpu_fake.last->level_bytes()]);
            check(past == 36, "RT-B-01 (open): 36 bytes past the 12-byte level");
        }
    }
    // The same, larger: 0x2000 bits a texel (1 KiB), 7 x 3 -> 21 KiB copied into 84 bytes (the peer's 0x43E0 bytes,
    // then zeros).
    {
        const std::vector<uint8_t> image = face_image(7, 3, 0x2000, 7, 3, 0x42);
        gpu_fake.last = nullptr;
        load_texture_memory(image.data(), image.size());
        if (gpu_fake.last) {
            const std::size_t past = overwritten_guard(*gpu_fake.last);
            std::printf("OPEN: RT-B-01 face image format 0x2000, 7x3: level %zu bytes, %zu bytes written past it\n",
                        gpu_fake.last->level_bytes(), past);
            check(past > 0x4000, "RT-B-01 (open): kilobytes past the level");
        }
    }
    // Swizzled (powers of two): 4 x 4 at 0x80 bits -> unswizzle writes 256 bytes into a 64-byte level.
    {
        const std::vector<uint8_t> image = face_image(4, 4, 0x80, 4, 4, 0x43);
        gpu_fake.last = nullptr;
        load_texture_memory(image.data(), image.size());
        if (gpu_fake.last) {
            const std::size_t past = overwritten_guard(*gpu_fake.last);
            std::printf("OPEN: RT-B-01 face image format 0x80, 4x4 swizzled: level %zu bytes, %zu bytes written past it\n",
                        gpu_fake.last->level_bytes(), past);
            check(past > 0, "RT-B-01 (open): the swizzled path writes past the level too");
        }
    }
    // Control: a valid 32-bit image writes nothing past its level.
    {
        const std::vector<uint8_t> image = face_image(3, 1, 0, 3, 1, 0x44);
        gpu_fake.last = nullptr;
        load_texture_memory(image.data(), image.size());
        check(gpu_fake.last != nullptr && overwritten_guard(*gpu_fake.last) == 0,
              "control: a 32-bit face image stays inside its level");
    }
    // RT-B-03: an all-zero image (and one whose image is larger than its texture) gives no texture: replace_face_texture
    // then hands begin_edit a texture without a TextureRef and it reads through null.
    {
        const std::vector<uint8_t> zero(kFaceImageBytes, 0);
        const bool none = load_texture_memory(zero.data(), zero.size()) == nullptr;
        const std::vector<uint8_t> larger = face_image(3, 1, 0, 3, 3, 0); // (plain: 9 texels into 3)
        const bool none_larger = load_texture_memory(larger.data(), larger.size()) == nullptr;
        if (none && none_larger) {
            std::printf("OPEN: RT-B-03 a zero / oversized face image gives no texture (null TextureRef to begin_edit)\n");
        }
        check(none, "RT-B-03 (open): no texture for an all-zero face image");
        check(none_larger, "RT-B-03 (open): no texture for a face image larger than its texture");
    }
}

// RT-B-02: the spin's sine power is the number of squarings in objects::bearing (every draw of the model).
double seconds_for_power(int power)
{
    objects::ModelSpin spin{};
    spin.period_ = 2147483647.0F; // (the message's i32 period, ms: 24 days)
    spin.outset_ = frame_clock::get_time();
    spin.base_ = 0.0F;
    spin.range_ = 360.0F;
    spin.power_ = power;
    spin.flag_bits_ = objects::kModelSpinOn | objects::kModelSpinRealTime;
    const auto start = std::chrono::steady_clock::now();
    volatile double angle = objects::bearing(spin);
    (void)angle;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void check_spin_power()
{
    const double small = seconds_for_power(1 << 22);
    const double large = seconds_for_power(1 << 25);
    const double per_step = large / static_cast<double>(1 << 25);
    const double at_max = per_step * 2147483647.0;
    std::printf("OPEN: RT-B-02 spin power 2^22: %.3f s, 2^25: %.3f s -> INT_MAX: about %.1f s per spin per draw "
                "(3 axes x 6 spins a skater)\n",
                small, large, at_max);
    check(large > small * 4, "RT-B-02 (open): the cost grows with the power the peer sends");
}

// RT-B-04: a speed of 1e20 (0x41's float as sent) in a cycling animation: the wrap loop never ends.
void check_anim_speed_hang()
{
    static std::atomic<bool> done{false};
    std::thread runner([] {
        static gfx::AnimTimeline timeline;
        timeline.play_anim(0x12345678, 0.0F, 1.0F, gfx::AnimTimeline::kCycle, 0.0F, 1e20F);
        (void)timeline.next_time();
        done = true;
    });
    runner.detach();
    std::this_thread::sleep_for(std::chrono::seconds(3));
    if (!done) {
        std::printf("OPEN: RT-B-04 AnimTimeline::next_time with speed 1e20 still looping after 3 s (hang)\n");
    }
    check(!done, "RT-B-04 (open): the wrap loop doesn't end");
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    bool hang = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hang") == 0) {
            hang = true;
        }
    }
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    static FakeGpu gpu_fake;
    install_gpu(gpu_fake);
    check_face_image(gpu_fake);
    check_spin_power();
    if (hang) {
        check_anim_speed_hang();
    }
    std::printf("rtb check: %d checks, %d failed\n", g_checks, g_failures);
    std::fflush(stdout);
    std::_Exit(g_failures == 0 ? 0 : 1); // (a hung thread may still be running)
}
