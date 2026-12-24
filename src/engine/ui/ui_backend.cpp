// NOT ORIGINAL - our ImGui UI layers' backend (ours). See ui_backend.h: the editor's and the new front
// end's way to the installed render::UiBackend (engine/gfx/ui_backend.h), which holds ImGui's platform and renderer
// backends; here only what is the UI's own - whether a context is started, the log, the draw data scaled to the back
// buffer.

#include "engine/ui/ui_backend.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/packed_colour.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/ui_backend.h"
#include "engine/ui/ui_probe.h"
#include "engine/ui/ui_viewports.h"
#include "engine/file/disk_files.h"
#include "imgui.h"
#include "stb_image.h"
#include "platform/run_log.h"
#include "platform/sdl_window.h"

namespace frontend::ui_backend {

namespace {

// Whether the backends are started for the current ImGui context: each context (the editor's, the new front end's -
// frontend/new_frontend.h) has its own backend data, which the backends keep in its IO.
bool context_ready()
{
    return (ImGui::GetCurrentContext() != nullptr) && ImGui::GetIO().BackendRendererUserData != nullptr;
}
bool& failed_logged()
{
    static bool failed_logged{};
    return failed_logged;
}

} // namespace

namespace {

std::string& failure()
{
    static std::string text;
    return text;
}

} // namespace

bool prepare_all()
{
    if (context_ready()) {
        failure().clear();
        return true;
    }
    SDL_Window* window = sys::sdl_window();
    const render::UiStart started = window ? render::ui_backend().start(window) : render::UiStart::kNoDevice;
    if (!window || started == render::UiStart::kNoDevice) {
        if (!failed_logged()) {
            get_log("level editor UI: no %s yet", window ? "device" : "window");
        }
        failed_logged() = true;
        failure() = window ? "The graphics device isn't ready" : "The game window isn't open";
        return false;
    }
    if (started == render::UiStart::kWindowRefused) {
        get_log("level editor UI: ImGui's SDL3 backend refused the window");
        failure() = "The game window refused the panels";
        return false;
    }
    if (started == render::UiStart::kDeviceRefused) {
        get_log("level editor UI: ImGui's renderer backend (%s) refused the device", render::ui_backend().describe());
        failure() = std::string("The renderer (") + render::ui_backend().describe() + ") refused the panels";
        return false;
    }
    get_log("level editor UI: Dear ImGui %s on %s", ImGui::GetVersion(), render::ui_backend().describe());
    failure().clear();
    return true;
}

const std::string& start_failure() { return failure(); }

bool get_ready() { return context_ready(); }

bool process_event(const SDL_Event* event)
{
    // (an event without the source's own - one kept for later, or made by the test automation's probe, which feeds Dear
    // ImGui itself: nothing to hand on)
    if (event == nullptr || !context_ready()) {
        return false;
    }
    SDL_Event copy{}; // (with platform windows: the mouse in the game window's space - ui_viewports.h)
    return render::ui_backend().process_event(viewports::for_platform(event, &copy));
}

void new_frame()
{
    render::ui_backend().new_frame();
    viewports::after_frame_start();
    ui_probe::begin_frame(ImGui::GetCurrentContext()); // (the automation channel's - ui_probe.h; nothing otherwise)
}

bool enable_viewports() { return context_ready() && viewports::enable(); }

namespace {

// The main viewport's draw data drawn, scaled from the window's pixels to the back buffer's.
void draw_main(ImDrawData* data)
{
    if (!data || !data->Valid) {
        return;
    }
    // Window pixels -> back buffer pixels (the same unless the window shows a back buffer of another size).
    int back_width = 0;
    int back_height = 0;
    back_buffer_size({.width = &back_width, .height = &back_height});
    if (back_width <= 0 || back_height <= 0 || data->DisplaySize.x <= 0.0F || data->DisplaySize.y <= 0.0F) {
        return;
    }
    const float sx = static_cast<float>(back_width) / data->DisplaySize.x;
    const float sy = static_cast<float>(back_height) / data->DisplaySize.y;
    if (sx != 1.0F || sy != 1.0F) {
        for (ImDrawList* list : data->CmdLists) {
            for (ImDrawVert& vertex : list->VtxBuffer) {
                vertex.pos.x *= sx;
                vertex.pos.y *= sy;
            }
            for (ImDrawCmd& command : list->CmdBuffer) {
                command.ClipRect = ImVec4(command.ClipRect.x * sx, command.ClipRect.y * sy, command.ClipRect.z * sx,
                                          command.ClipRect.w * sy);
            }
        }
        data->DisplaySize = ImVec2(static_cast<float>(back_width), static_cast<float>(back_height));
    }
    render::ui_backend().render_draw_data(data);
}

} // namespace

void render()
{
    if (!context_ready()) {
        return;
    }
    draw_main(ImGui::GetDrawData());
    viewports::render_windows(); // (the panels dragged out of the window, each in its own - ui_viewports.h)
}

void invalidate_device_objects()
{
    if (context_ready()) {
        render::ui_backend().invalidate_device_objects();
    }
    // (the picture is in the default pool: it must go before a reset; made again when next drawn)
    free_offscreen();
    free_atlas(); // (the thumbnails' atlas too: its cells drawn again - level_editor_thumbs.h)
}

void invalidate_context_objects()
{
    if (context_ready()) {
        render::ui_backend().invalidate_device_objects();
    }
}

uint64_t create_texture(int width, int height, PixelLayout format, const void* data, RowLayout row_layout)
{
    return render::ui_backend().create_texture(width, height, format, data, row_layout);
}

void release_texture(uint64_t id) { render::ui_backend().release_texture(id); }

Picture load_png(const std::string& path, int widest)
{
    std::string bytes;
    if (!fs::read_text(path, &bytes) || bytes.empty() || bytes.size() > static_cast<size_t>(INT32_MAX)) {
        return {};
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* const decoded = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                                   static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (decoded == nullptr) {
        return {};
    }
    const std::span<const uint8_t> rgba(decoded, static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    int shrink = 1;
    while (widest > 0 && width / shrink > widest && width / (shrink * 2) > 0 && height / (shrink * 2) > 0) {
        shrink *= 2;
    }
    const int out_width = width / shrink;
    const int out_height = height / shrink;
    std::vector<uint8_t> bgra(static_cast<size_t>(out_width) * static_cast<size_t>(out_height) * 4);
    for (int y = 0; y < out_height; ++y) {
        for (int x = 0; x < out_width; ++x) {
            std::array<uint32_t, 4> sum{};
            for (int dy = 0; dy < shrink; ++dy) {
                for (int dx = 0; dx < shrink; ++dx) {
                    const size_t at = ((static_cast<size_t>((y * shrink) + dy) * static_cast<size_t>(width)) +
                                       static_cast<size_t>((x * shrink) + dx)) * 4;
                    for (size_t c = 0; c < 4; ++c) {
                        core::at(sum, c) += core::at(rgba, at + c);
                    }
                }
            }
            const auto count = static_cast<uint32_t>(shrink * shrink);
            const size_t out = ((static_cast<size_t>(y) * static_cast<size_t>(out_width)) + static_cast<size_t>(x)) * 4;
            core::at(bgra, out + 0) = static_cast<uint8_t>(core::at(sum, 2) / count); // (B G R A)
            core::at(bgra, out + 1) = static_cast<uint8_t>(core::at(sum, 1) / count);
            core::at(bgra, out + 2) = static_cast<uint8_t>(core::at(sum, 0) / count);
            core::at(bgra, out + 3) = static_cast<uint8_t>(core::at(sum, 3) / count);
        }
    }
    stbi_image_free(decoded);
    Picture picture;
    picture.texture = create_texture(out_width, out_height, PixelLayout::kBgra32, bgra.data(),
                                     {.row_bytes_ = out_width * 4, .rows = out_height});
    picture.width = static_cast<float>(out_width);
    picture.height = static_cast<float>(out_height);
    picture.bottom_up = false;
    return picture;
}

void window_size(int* width, int* height)
{
    *width = *height = 0;
    if (SDL_Window* window = sys::sdl_window()) {
        SDL_GetWindowSize(window, width, height);
    }
}

std::string window_title()
{
    SDL_Window* window = sys::sdl_window();
    const char* title = window ? SDL_GetWindowTitle(window) : nullptr;
    return title ? title : "";
}

void set_window_title(const std::string& title)
{
    if (SDL_Window* window = sys::sdl_window()) {
        SDL_SetWindowTitle(window, title.c_str());
    }
}

void back_buffer_size(SizeOut size)
{
    auto* const width = size.width;
    auto* const height = size.height;
    *width = render::renderer().back_buffer_width();
    *height = render::renderer().back_buffer_height();
}

bool begin_offscreen(int size, colour::Packed argb_colour) { return render::ui_backend().begin_offscreen(size, argb_colour); }

void end_offscreen() { render::ui_backend().end_offscreen(); }

uint64_t offscreen_texture() { return render::ui_backend().offscreen_texture(); }

void free_offscreen() { render::ui_backend().free_offscreen(); }

bool begin_atlas_cell(int atlas_size, int x, int y, int size, colour::Packed argb_colour)
{
    return render::ui_backend().begin_atlas_cell(atlas_size, x, y, size, argb_colour);
}

void end_atlas_cell() { render::ui_backend().end_atlas_cell(); }

uint64_t atlas_texture() { return render::ui_backend().atlas_texture(); }

uint32_t atlas_generation() { return render::ui_backend().atlas_generation(); }

void free_atlas() { render::ui_backend().free_atlas(); }

} // namespace frontend::ui_backend
