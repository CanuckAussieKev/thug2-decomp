#pragma once

struct ImGuiContext;

// NOT ORIGINAL - an ImGui context of its own for a panel drawn over the game (the Lights mode's in photo mode, the Look
// panel's): made at its first frame, in our font at the window's size.
namespace render {

struct OverlayContext {
    ImGuiContext* context = nullptr;
    bool failed = false;
    float scale = 1.0F;
};

// The context made if it isn't yet and set current; `previous`: the one that was. False: ImGui couldn't start here (told
// once in the log as `who`'s), the previous one still current.
bool begin_overlay(OverlayContext* overlay, const char* who, ImGuiContext** previous);

} // namespace render
