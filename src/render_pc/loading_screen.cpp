// The loading screen: see loading_screen.h.

#include "engine/gfx/engine_glue.h"
#include "render_pc/pc_engine.h"
#include "render_pc/loading_screen.h"
#include "engine/gfx/engine_sprite.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <array>
#include <iterator>

#include "engine/memory/mem.h"
#include "engine/gfx/engine_texture.h"
#include "render_pc/loading_bar.h"
#include "render_pc/load_cover.h"
#include "render_pc/pc_texture.h"
#include "render_pc/render_state.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "engine/sys/game_config.h"
#include "base/core/checked_index.h"
#include "base/maths/x87.h"
#include <string>
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/screen_2d.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/loading_dialog.h"
#include "render_pc/loading_dialog_panel.h"
#include "base/core/language.h"

namespace render {

using maths::X87;

constexpr float kHalf = 0.5F;
constexpr float kTickSeconds = 0.03F;
constexpr float kLoadSecondsScale = 0.6F;
constexpr int kLoadingTimerPeriod = 29; // milliseconds between redraws of the loading screen
constexpr std::size_t kPickedNameBytes = 0xC8;

namespace {

// The Windows calls, through the exe's imports (as device.cpp's timer: so a test can stand in for them alone).
void get_lock() { WaitForSingleObject(screen_2d().screen_mutex(), INFINITE); }
void get_unlock() { ReleaseMutex(screen_2d().screen_mutex()); }
UINT start_timer(UINT delay, LPTIMECALLBACK callback) { return timeSetEvent(delay, 0, callback, 0, TIME_PERIODIC); }
void stop_timer(UINT timer) { timeKillEvent(timer); }

// NOT ORIGINAL grouping - loading_screen.cpp's state (the original's globals). Made on first use, never destroyed
// (loading_screen_state()).
struct LoadingScreenState {
    std::unique_ptr<render::BillboardQuad> loading_screen_sprite_; // (nothing in this build sets it)
    std::string picture_name_; // the picture loaded
};

LoadingScreenState& loading_screen_state()
{
    static core::NoDestroy<LoadingScreenState> state;
    return state.get();
}

// The picture (a texture holder, 0x14 bytes: 0x004C7ED0; its texture at +0x10, through one more pointer with flag 1
// of +0x08) and the loading screen's other sprite.

// The picture's name (a std::string in the original too: its assign at 0x004B7880 / 0x004B7750).
const char* picture_name() { return loading_screen_state().picture_name_.c_str(); }
void set_picture_name(const char* text) { loading_screen_state().picture_name_ = text; }

// NOT ORIGINAL - the level select's loading pictures (tools/pipeline menu_level/loading_select.ts): a level whose
// loading_screen is "loadscrn_sel_<load>__<the original picture>" shows the level select's picture (16:9, text-free);
// [features] level_select_loading_screens=0 loads the original picture named after the "__" instead.
constexpr auto kSelectPrefix = std::to_array("loadscrn_sel_");
constexpr float kSelectAspect = 16.0F / 9.0F;
// NOT ORIGINAL grouping - the level-select picture. Made on first use, never destroyed (select_picture()).
struct SelectPicture {
    bool select_picture_ = false; // the picture up is one of those (drawn cover-fitted, with no bar over it)
    X87 pushed_seconds_ = 0.0; // how long it has been pushed in on
    std::chrono::steady_clock::time_point last_drawn_;
};

SelectPicture& select_picture()
{
    static core::NoDestroy<SelectPicture> state;
    return state.get();
}

bool is_select_name(const char* name) { return std::strncmp(name, kSelectPrefix.data(), sizeof(kSelectPrefix) - 1) == 0; }
bool select_enabled()
{
    static build_info::LiveInt on{"features", "level_select_loading_screens", 1}; // (round CS: read again after the game writes the settings file - build_info::LiveInt)
    return on.on();
}
// "loadscrn_sel_load_bo__loadscrn_boston" -> "loadscrn_boston" (a name without the "__" is left as it is)
const char* original_of(const char* name)
{
    const char* mark = std::strstr(name, "__");
    return mark ? std::next(mark, 2) : name;
}

// The push-in: how much nearer the picture is in the end, and the seconds it takes to get some two thirds of the way (it
// slows down but never stands still: a slow load has no end to it).
constexpr double kPushShare = 0.10;
constexpr double kPushSeconds = 6.0;
constexpr double kMostPushStep = 0.05; // (not drawn for longer than this: it goes on from where it was seen)

// The share of the picture seen, about its middle.
float push_in()
{
    SelectPicture& own = select_picture();
    const auto now = std::chrono::steady_clock::now();
    own.pushed_seconds_ += std::min(std::chrono::duration<double>(now - own.last_drawn_).count(), kMostPushStep);
    own.last_drawn_ = now;
    return static_cast<float>(1.0 / (1.0 + (kPushShare * (1.0 - maths::x87fn::exp(-own.pushed_seconds_ / kPushSeconds)))));
}

struct PictureVertex {
    float x, y, z, rhw;
    uint32_t colour; // (its alpha: the picture's opacity)
    float u, v;
};
constexpr std::size_t kPictureVertexBytes = 0x1C;

static_assert(sizeof(PictureVertex) == kPictureVertexBytes, "the original's vertex, and a colour");

} // namespace

// 0x004B6CD0
void draw_loading_screen_picture(float opacity)
{
    if (!screen_2d().loading_screen_picture()) {
        return;
    }
    get_lock();
    gpu().set_stage_state(0, GpuStageState::kColourOp, gpu_value::kOpSelectArg1);
    gpu().set_stage_state(0, GpuStageState::kAlphaOp, gpu_value::kOpSelectArg1);
    gpu().set_stage_state(0, GpuStageState::kColourArg1, gpu_value::kArgTexture);
    gpu().set_stage_state(0, GpuStageState::kAlphaArg1, gpu_value::kArgDiffuse); // (the original: its texture's, not used)
    uint32_t min_filter = 0;
    gpu().get_sampler_state(0, GpuSamplerState::kMinFilter, &min_filter);
    gpu().set_sampler_state(0, GpuSamplerState::kMagFilter, gpu_value::kFilterLinear);
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, gpu_value::kFilterLinear);
    change_phase(RenderStateId::kAddressMode0, kClampBothWays); // (clamped both ways)
    change_phase(RenderStateId::kLighting, 0);
    set_pixel_shader(nullptr, nullptr);
    set_vertex_format(kFvfXyzRhw | kFvfDiffuse | kFvfTex1);
    choose_blend_mode(opacity < 1.0F ? kBlendModeAlpha : 0);
    set_texture(0, nullptr); // (the original passes a third 0, here and below)
    set_texture(0, image_of(screen_2d().loading_screen_picture().get())->texture); // (and its palette)
    auto width = static_cast<float>(renderer().back_buffer_width());
    auto height = static_cast<float>(renderer().back_buffer_height());
    // (not original: the level select's pictures are 16:9 and cover the screen - the overflow of another shape cut off
    // evenly - where the original's are stretched)
    float u0 = 0.0F;
    float u1 = 1.0F;
    float v0 = 0.0F;
    float v1 = 1.0F;
    if (select_picture().select_picture_ && width > 0.0F && height > 0.0F) {
        const float aspect = width / height;
        if (aspect < kSelectAspect) {
            u0 = (1.0F - (aspect / kSelectAspect)) * kHalf;
            u1 = 1.0F - u0;
        } else {
            v0 = (1.0F - (kSelectAspect / aspect)) * kHalf;
            v1 = 1.0F - v0;
        }
        const float seen = push_in();
        const auto nearer = [seen](float at) { return kHalf + ((at - kHalf) * seen); };
        u0 = nearer(u0);
        u1 = nearer(u1);
        v0 = nearer(v0);
        v1 = nearer(v1);
    }
    constexpr float kMostByte = 255.0F;
    constexpr int kAlphaShift = 24;
    constexpr uint32_t kWhite = 0x00FFFFFFU;
    const uint32_t colour = (static_cast<uint32_t>(std::clamp(opacity, 0.0F, 1.0F) * kMostByte) << kAlphaShift) | kWhite;
    const std::array<PictureVertex, 4> quad = {{
        {.x = 0.0F, .y = 0.0F, .z = 0.0F, .rhw = 1.0F, .colour = colour, .u = u0, .v = v1},
        {.x = 0.0F, .y = height, .z = 0.0F, .rhw = 1.0F, .colour = colour, .u = u0, .v = v0},
        {.x = width, .y = 0.0F, .z = 0.0F, .rhw = 1.0F, .colour = colour, .u = u1, .v = v1},
        {.x = width, .y = height, .z = 0.0F, .rhw = 1.0F, .colour = colour, .u = u1, .v = v0},
    }};
    gpu().draw_from_memory(GpuPrimitive::kTriangleStrip, 2, quad.data(), sizeof(PictureVertex));
    set_texture(0, nullptr);
    gpu().set_stage_state(0, GpuStageState::kAlphaArg1, gpu_value::kArgTexture);
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, min_filter);
    get_unlock();
}

// 0x004B6F10
void hide_loading_screen()
{
    get_lock();
    load_cover::screen_hidden(); // (not original: the loading screen kept over the level's first frames - load_cover.h)
    gpu().set_render_state(GpuRenderState::kFogEnable, renderer().fog_active());
    if (renderer().loading_bar_timer() != 0U) {
        stop_timer(renderer().loading_bar_timer());
        renderer().set_loading_bar_timer(0);
    }
    loading_dialog_panel::hide(); // (not original: the editor mode's loading dialog - loading_dialog_panel.h)
    engine_parts().set_loading_screen_up(false);
    get_unlock();
}

// 0x004B6F70
void free_loading_screen_sprite()
{
    get_lock();
    gpu().set_render_state(GpuRenderState::kFogEnable, renderer().fog_active());
    memory::destroy_then_clear(loading_screen_state().loading_screen_sprite_); // (the engine's delete through slot 0)
    get_unlock();
}

// 0x004B7400
void show_progress_bar(float seconds)
{
    screen_2d().set_elapsed_seconds(0.0F);                                                        // elapsed
    screen_2d().tick_seconds() = kTickSeconds;                                                    // a tick's seconds (0x3CF5C28F)
    screen_2d().total_seconds() = static_cast<float>(X87(seconds) * kLoadSecondsScale); // (0x006463C4)
    update_loading_bar_colors();
    if (renderer().loading_bar_timer() == 0U) {
        renderer().set_loading_bar_timer(start_timer(kLoadingTimerPeriod, &draw_loading_screen_frame));
    }
}

// 0x004B78B0
void show_loading_screen(const char* name, bool keep, bool black)
{
    get_lock();
    // Not original: a level select picture's name (the load script added "_story" / "_classic" to it in those modes,
    // as to the original picture's): off, the original picture it ends with; on, the picture without the suffix.
    std::array<char, kPickedNameBytes> picked{};
    if (!keep && !black && is_select_name(name)) {
        if (!select_enabled()) {
            name = original_of(name);
        } else {
            text::format_to(picked, "%s", name);
            for (const char* suffix : {"_story", "_classic"}) {
                const size_t length = std::strlen(picked.data());
                const size_t tail = std::strlen(suffix);
                if (length > tail && std::string_view(picked.data(), length).ends_with(suffix)) {
                    core::at(picked, length - tail) = '\0';
                }
            }
            name = picked.data();
        }
    }
    gpu().set_render_state(GpuRenderState::kFogEnable, 0);
    engine_parts().set_loading_screen_up(false);
    // Not original - the editor mode: no picture, no bar, the editor's loading dialog in their place
    // (engine/gfx/loading_dialog.h). A kept frame (a cutscene's) stays as the original keeps it.
    if (!keep && gfx::loading_dialog::replaces_loading_screens()) {
        select_picture().select_picture_ = false;
        loading_dialog_panel::show();
        load_cover::screen_shown(false, false, true); // (not original: nothing to cover after it - load_cover.h)
        engine_parts().set_loading_screen_up(true);
        get_unlock();
        return;
    }
    if (!keep) {
        if (black) {
            select_picture().select_picture_ = false;
            gpu().clear(0, nullptr, gpu_value::kClearTarget, 0, 1.0F, 0);
        } else {
            if (screen_2d().loading_screen_picture()) {
                if (std::strcmp(picture_name(), name) != 0) {
                    memory::destroy_then_clear(screen_2d().loading_screen_picture());
                    set_picture_name(name);
                }
            }
            memory::let_go(screen_2d().loading_screen_picture()); // (one of the same name is left, as the original leaves it)
            screen_2d().loading_screen_picture() = std::make_unique<render::PcTexture>();
            // the language's picture: French "fr/<name>", German "gr/<name>"
            std::array<char, kPickedNameBytes> localised{};
            const char* file = name;
            const int language = game_config::get_language();
            if (language == 3 && !is_select_name(name)) { // (no text on a level select picture: one for all languages)
                text::format_to(localised, "fr/%s", name);
                file = localised.data();
            } else if (language == core::kLanguageGerman && !is_select_name(name)) {
                text::format_to(localised, "gr/%s", name);
                file = localised.data();
            }
            // (no check: a failed allocation calls through null, as the original)
            const bool loaded = screen_2d().loading_screen_picture()->load_by_name(file, 1, 1);
            if (!loaded) {
                get_unlock();
                return;
            }
            select_picture().select_picture_ = is_select_name(name);
            select_picture().pushed_seconds_ = 0.0;
            select_picture().last_drawn_ = std::chrono::steady_clock::now();
            load_cover::picture_coming(); // (not original: a board wipe over the last picture - load_cover.h)
            gpu().begin_scene();
            draw_loading_screen_picture();
            gpu().end_scene();
        }
        gpu().present();
    }
    // Not original - (round FEHOME3) a frame kept is the picture: nothing is drawn over it - a loading bar's timer still
    // running from a screen before (its picture, its bar) stopped. Original behaviour: the timer went on drawing over it.
    if (keep && renderer().loading_bar_timer() != 0U) {
        stop_timer(renderer().loading_bar_timer());
        renderer().set_loading_bar_timer(0);
    }
    load_cover::screen_shown(keep, black, false); // (not original: kept over the level's first frames - load_cover.h)
    engine_parts().set_loading_screen_up(true);
    get_unlock();
}

bool select_picture_up() { return select_picture().select_picture_; }

} // namespace render
