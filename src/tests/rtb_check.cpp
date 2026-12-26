// NOT ORIGINAL - thug2_rtb_check.exe (red-team round RT-B, turned round by round FIX-DATA): what a peer's data does in
// the game's own code, offline - no socket, no window, no game data. Each case now expects the FIXED behaviour (the
// open behaviour it recorded is in each case's text):
//   1. RT-B-01: a face image whose header names a format the loaders don't decode is refused (image_format::plan_image)
//      - a fake Gpu keeps a guard after each level; a CAS face and an odd-sized 8-bit image stay inside theirs.
//   2. RT-B-03: a texture whose image didn't load isn't edited through null (begin_edit / the face massage false, an
//      overlay without an image draws nothing).
//   3. RT-B-02 / RT-B-04: what the rules' bounds (0x76 sine power, 0x41 speed - wire/inbound_rules.cpp; their cases
//      are in thug2_netin_check) cost: a spin at power 32 is microseconds; next_time at speed 16 ends.
//   4. The STL's hardening is on: a span read past its end stops the program (a child run with --span-past).
//   thug2_rtb_check   (exit 0: every case held)

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "tests/no_error_dialogs.h"
#if defined(_WIN32)
#include <werapi.h>
#endif
#include "engine/gfx/anim_controller.h"
#include "engine/gfx/gpu.h"
#include "engine/memory/manager.h"
#include "engine/objects/model_component.h"
#include "engine/sys/stopwatch.h"
#include "engine/gfx/face_texture.h"
#include "render_pc/bitmap_texture.h"
#include "render_pc/pc_texture.h"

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
    // RT-B-01 (fixed, round FIX-DATA: image_format::plan_image): an image whose format the loaders don't decode
    // (0x80: "128 bits a texel") is refused - no texture made, nothing written past a level.
    struct Refused {
        uint32_t width, height, format;
        uint16_t image_width, image_height;
        const char* what;
    };
    for (const Refused& refused : {Refused{3, 1, 0x80, 3, 1, "format 0x80, 3x1 (36 bytes past the level before)"},
                                   Refused{7, 3, 0x2000, 7, 3, "format 0x2000, 7x3 (21 KiB past before)"},
                                   Refused{4, 4, 0x80, 4, 4, "format 0x80, 4x4 swizzled (192 bytes past before)"},
                                   Refused{0x10000, 1, 0, 1, 1, "a 65536-texel-wide texture"}}) {
        const std::vector<uint8_t> image =
            face_image(refused.width, refused.height, refused.format, refused.image_width, refused.image_height, 0x41);
        gpu_fake.last = nullptr;
        const TextureRef* texture = load_texture_memory(image.data(), image.size());
        const bool none = texture == nullptr && gpu_fake.last == nullptr;
        std::printf("%s: RT-B-01 face image %s: %s\n", none ? "FIXED" : "OPEN", refused.what,
                    none ? "refused, no texture made" : "loaded");
        check(none, std::string("RT-B-01: refused - ") + refused.what);
    }
    // Control: a valid 32-bit image writes nothing past its level.
    {
        const std::vector<uint8_t> image = face_image(3, 1, 0, 3, 1, 0x44);
        gpu_fake.last = nullptr;
        load_texture_memory(image.data(), image.size());
        check(gpu_fake.last != nullptr && overwritten_guard(*gpu_fake.last) == 0,
              "control: a 32-bit face image stays inside its level");
    }
    // A plain 8-bit image whose texel count isn't a multiple of 4 (the game's own ButtonsNgc is one): the palette's
    // expansion wrote the padding's texels past the level too (up to 3 x 4 bytes) - now no more than the level holds.
    {
        std::vector<uint8_t> image = face_image(3, 1, 0x13, 3, 1, 0x45);
        image.resize(0x20 + 0x400 + 4, 0x45);
        gpu_fake.last = nullptr;
        load_texture_memory(image.data(), image.size());
        check(gpu_fake.last != nullptr && overwritten_guard(*gpu_fake.last) == 0,
              "a plain 8-bit 3x1 image's padding stays inside its level");
    }
    // The CAS face itself (128 x 128, 8-bit with a palette, swizzled) loads inside its level.
    {
        std::vector<uint8_t> image = face_image(128, 128, 0x13, 128, 128, 0x46);
        gpu_fake.last = nullptr;
        TextureRef* texture = load_texture_memory(image.data(), image.size());
        check(texture != nullptr && gpu_fake.last != nullptr && overwritten_guard(*gpu_fake.last) == 0,
              "a CAS face loads inside its level");
    }
    // RT-B-03 (fixed): an all-zero image / one larger than its texture still loads no image (right), and a texture
    // whose image didn't load is no longer edited through null: begin_edit and the face massage say false, an overlay
    // without an image draws nothing.
    {
        const std::vector<uint8_t> zero(kFaceImageBytes, 0);
        const std::vector<uint8_t> larger = face_image(3, 1, 0, 3, 3, 0); // (plain: 9 texels into 3)
        check(load_texture_memory(zero.data(), zero.size()) == nullptr, "RT-B-03: no image for an all-zero face");
        check(load_texture_memory(larger.data(), larger.size()) == nullptr,
              "RT-B-03: no image for one larger than its texture");
        PcTexture broken;
        broken.load_memory(zero.data(), static_cast<uint32_t>(zero.size()), 0, 0, 0);
        const bool not_begun = !broken.begin_edit(false, false);
        gfx::FaceAnchors points{};
        gfx::fetch_stock_face_anchors(&points);
        gfx::change_face_anchors(&points);
        const bool not_massaged = !gfx::massage_face_texture(&broken, &points, 0, false, 0);
        // a real face edited, an overlay without an image drawn over it: nothing drawn, no null read
        const std::vector<uint8_t> image = face_image(128, 128, 0x13, 128, 128, 0x47);
        PcTexture face;
        face.load_memory(image.data(), static_cast<uint32_t>(image.size()), 0, 0, 0);
        const bool begun = face.begin_edit(false, false);
        const bool overlay_skipped = begun && !face.get_overlay(&broken, 0);
        if (begun) {
            face.end_edit();
        }
        std::printf("%s: RT-B-03 a face texture without an image: begin_edit %s, massage %s, as an overlay %s\n",
                    not_begun && not_massaged && overlay_skipped ? "FIXED" : "OPEN", not_begun ? "false" : "began",
                    not_massaged ? "false" : "ran", overlay_skipped ? "draws nothing" : "drawn");
        check(not_begun, "RT-B-03: begin_edit of a texture without an image is false");
        check(not_massaged, "RT-B-03: the face massage of a texture without an image is false");
        check(begun, "RT-B-03: a CAS face is edited");
        check(overlay_skipped, "RT-B-03: an overlay without an image draws nothing");
    }
}

// RT-B-02 (fixed by the rule: 0x76's sine power within -32..32 - netin_check's cases): what that bound costs a draw.
double seconds_for_power(int power)
{
    objects::ModelSpin spin{};
    spin.period_ = 10000.0F; // (the rule's longest: 10 s)
    spin.outset_ = frame_clock::get_time();
    spin.base_ = 0.0F;
    spin.range_ = 360.0F;
    spin.power_ = power;
    spin.flag_bits_ = objects::kModelSpinOn | objects::kModelSpinRealTime;
    const auto start = std::chrono::steady_clock::now();
    volatile double angle = objects::bearing(spin).value();
    (void)angle;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void check_spin_power()
{
    const double at_bound = seconds_for_power(32);
    std::printf("FIXED: RT-B-02 spin power at the rule's bound (32): %.6f ms a spin (INT_MAX was ~1.2 s - refused now)\n",
                at_bound * 1000.0);
    check(at_bound < 0.001, "RT-B-02: a spin at the rule's sine power costs nothing");
}

// RT-B-04 (fixed by the rule: 0x41's speed finite and within +-16 - netin_check's cases): next_time at the bound ends.
void check_anim_speed_bound()
{
    static std::atomic<bool> done{false};
    std::thread runner([] {
        static gfx::AnimTimeline timeline;
        timeline.play_anim(0x12345678, 0.0F, 1.0F, gfx::AnimTimeline::kCycle, 0.0F, 16.0F);
        for (int frame = 0; frame < 600; ++frame) {
            (void)timeline.next_time();
        }
        done = true;
    });
    runner.detach();
    for (int wait = 0; wait < 300 && !done; ++wait) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::printf("%s: RT-B-04 AnimTimeline::next_time at the rule's bound (speed 16): %s\n", done ? "FIXED" : "OPEN",
                done ? "600 frames played" : "still looping after 3 s");
    check(done, "RT-B-04: next_time at speed 16 ends");
}

// STL hardening (round FIX-DATA: _MSVC_STL_HARDENING / _GLIBCXX_ASSERTIONS in every build): a span read past its
// end stops the program (a fast fail) instead of reading past - run in a child (--span-past).
void span_past()
{
#if defined(_WIN32)
    // (no "stopped working" window for the fast fail: it ends this child only)
    WerSetFlags(WER_FAULT_REPORTING_NO_UI);
#endif
    std::array<int, 4> four{};
    const std::span<int> span(four);
    volatile size_t at = 6;
    std::printf("read %d\n", span.subspan(at, 1)[0]); // (the hardened STL stops here)
}

void check_stl_hardening(const char* self)
{
    const std::string command = std::string("\"\"") + self + "\" --span-past >nul 2>&1\"";
    const int code = std::system(command.c_str());
    // (a fast fail ends the child with STATUS_STACK_BUFFER_OVERRUN; a read that went on exits 0)
    std::printf("%s: STL hardening - a span read past its end: child exit 0x%08X\n", code != 0 ? "ON" : "OFF",
                static_cast<unsigned>(code));
    check(code != 0, "STL hardening: std::span::subspan past the end stops the program");
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--span-past") == 0) {
            span_past();
            return 0;
        }
    }
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    static FakeGpu gpu_fake;
    install_gpu(gpu_fake);
    check_face_image(gpu_fake);
    check_spin_power();
    check_anim_speed_bound();
    check_stl_hardening(argv[0]);
    std::printf("rtb check: %d checks, %d failed\n", g_checks, g_failures);
    std::fflush(stdout);
    std::_Exit(g_failures == 0 ? 0 : 1); // (a hung thread may still be running)
}
