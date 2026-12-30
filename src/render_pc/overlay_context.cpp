// NOT ORIGINAL - an ImGui context of its own for a panel drawn over the game (overlay_context.h).
#include "render_pc/overlay_context.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>

#include "engine/ui/ui_backend.h"
#include "engine/ui/ui_fonts.h"
#include "platform/run_log.h"
#include "platform/sdl_window.h"

namespace render {

namespace {
constexpr float kBaseHeight = 720.0F; // (the sizes are for a 720-line window)
constexpr float kFontPixels = 15.0F;
} // namespace

bool begin_overlay(OverlayContext* overlay, const char* who, ImGuiContext** previous)
{
    *previous = ImGui::GetCurrentContext();
    if (overlay->context == nullptr) {
        if (overlay->failed) {
            return false;
        }
        overlay->context = ImGui::CreateContext();
        ImGui::SetCurrentContext(overlay->context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        int height = 0;
        if (SDL_Window* window = sys::sdl_window()) {
            SDL_GetWindowSize(window, nullptr, &height);
        }
        overlay->scale = std::max(1.0F, static_cast<float>(height) / kBaseHeight);
        const frontend::ui_fonts::CompressedFont font = frontend::ui_fonts::inter_semi_bold();
        io.Fonts->AddFontFromMemoryCompressedTTF(font.data, font.size, kFontPixels * overlay->scale);
        io.Fonts->Build();
        ImGui::StyleColorsDark();
        ImGui::GetStyle().ScaleAllSizes(overlay->scale);
        if (!frontend::ui_backend::prepare_all()) {
            ImGui::DestroyContext(overlay->context);
            overlay->context = nullptr;
            overlay->failed = true;
            ImGui::SetCurrentContext(*previous);
            get_log("%s: ImGui couldn't start on the game's window / device - no panel", who);
            return false;
        }
    }
    ImGui::SetCurrentContext(overlay->context);
    return true;
}

} // namespace render
