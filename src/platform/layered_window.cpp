// NOT ORIGINAL - a window of our own over the game's: see layered_window.h.
#include "platform/layered_window.h"

#include <cstddef>
#include <cstdint>
#include <windows.h>

namespace layered_window {

Canvas::Canvas(int width, int height) : width_(width), height_(height)
{
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    context_ = CreateCompatibleDC(nullptr);
    bitmap_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (context_ != nullptr && bitmap_ != nullptr) {
        before_ = SelectObject(context_, bitmap_);
        pixels_ = {static_cast<uint32_t*>(bits), static_cast<std::size_t>(width) * static_cast<std::size_t>(height)};
    }
}

Canvas::~Canvas()
{
    if (before_ != nullptr) {
        SelectObject(context_, before_);
    }
    DeleteObject(bitmap_);
    DeleteDC(context_);
}

bool client_area(HWND game, RECT* out)
{
    POINT corner{};
    if (IsWindow(game) == 0 || IsIconic(game) != 0 || IsWindowVisible(game) == 0 || GetClientRect(game, out) == 0 ||
        ClientToScreen(game, &corner) == 0 || out->right <= 0 || out->bottom <= 0) {
        return false;
    }
    OffsetRect(out, corner.x, corner.y);
    return true;
}

HWND make(HWND game, const wchar_t* name)
{
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = name;
    RegisterClassExW(&window_class);
    // (the game's window its owner: it stays right over it, below whatever is over that, and goes with it)
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, name, L"", WS_POPUP, 0, 0, 1,
                           1, game, nullptr, window_class.hInstance, nullptr);
}

void put_over(HWND window, HWND game)
{
    HWND above = GetWindow(game, GW_HWNDPREV);
    SetWindowPos(window, above != nullptr && above != window ? above : HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
}

void show(HWND window, const Canvas& canvas, const RECT& area, BYTE alpha, Alpha kind)
{
    const POINT at{.x = area.left, .y = area.top};
    const POINT from{};
    const SIZE size{.cx = canvas.width(), .cy = canvas.height()};
    const BLENDFUNCTION blend{.BlendOp = AC_SRC_OVER,
                              .BlendFlags = 0,
                              .SourceConstantAlpha = alpha,
                              .AlphaFormat = static_cast<BYTE>(kind == Alpha::kPixel ? AC_SRC_ALPHA : 0)};
    UPDATELAYEREDWINDOWINFO update{};
    update.cbSize = sizeof(update);
    update.pptDst = &at;
    update.psize = &size;
    update.hdcSrc = canvas.context();
    update.pptSrc = &from;
    update.pblend = &blend;
    update.dwFlags = ULW_ALPHA;
    UpdateLayeredWindowIndirect(window, &update);
}

} // namespace layered_window
