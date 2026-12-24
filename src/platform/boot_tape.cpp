// NOT ORIGINAL - the start-up animation's scene: see boot_tape.h.
#include "platform/utf8_text.h"
#include "platform/boot_tape.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <objidl.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

// (gdiplus.h names min and max bare; the project builds with NOMINMAX)
namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

#include "base/core/checked_index.h"

namespace boot_splash {

namespace {

namespace gp = Gdiplus;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDesignHeight = 720.0F; // (the window's height is this many of the room's units at zoom 1)

// --- the timing (seconds) ---------------------------------------------------------------------------------------------
constexpr float kLiftFrom = 0.06F;   // the tape off the stack
constexpr float kCarryFrom = 0.22F;  // across to the recorder
constexpr float kCarryTime = 0.42F;
constexpr float kSinkFrom = 0.64F;   // into its slot
constexpr float kSinkTime = 0.18F;
constexpr float kLoadingFrom = 0.6F; // the recorder's display
constexpr float kPlayFrom = 0.85F;
constexpr float kSnowFrom = 0.9F;    // the television: the blue picture until then
constexpr float kNameFrom = 1.08F;
constexpr float kFollowFrom = 0.2F;  // the camera: after the tape,
constexpr float kFollowTime = 0.5F;
constexpr float kPushFrom = 0.82F;   // then into the television
constexpr float kPushTime = 0.83F;
constexpr float kClipsFrom = 3.5F;   // a slow start-up: a clip of skating behind the name every so often
constexpr float kClipsEvery = 2.4F;
constexpr float kClipTime = 0.9F;
constexpr float kCutTime = 0.07F;    // (snow at a clip's start and end)

// --- the room (its own units) -----------------------------------------------------------------------------------------
constexpr float kRoomLeft = -160.0F;
constexpr float kRoomTop = -20.0F;
constexpr float kRoomWidth = 1580.0F;
constexpr float kRoomHeight = 790.0F;
constexpr float kTableTop = 640.0F;
constexpr float kSetLeft = 640.0F; // the television
constexpr float kSetTop = 70.0F;
constexpr float kSetWidth = 560.0F;
constexpr float kScreenLeft = kSetLeft + (kSetWidth * 0.07F);
constexpr float kScreenTop = kSetTop + (kSetWidth * 0.06F);
constexpr float kScreenWidth = kSetWidth * 0.86F;
constexpr float kScreenHeight = kSetWidth * 0.602F;
constexpr float kScreenCorner = kSetWidth * 0.045F;
constexpr float kDeckLeft = 610.0F; // the recorder, drawn 1160 x 200 at a scale
constexpr float kDeckTop = 505.0F;
constexpr float kDeckScale = 0.55F;
constexpr float kSlotX = kDeckLeft + (390.0F * kDeckScale); // (its slot's middle)
constexpr float kSlotY = kDeckTop + (92.0F * kDeckScale);
constexpr float kStackX = 290.0F; // the stack: the lowest tape's middle, and one tape up from another
constexpr float kStackY = 600.0F;
constexpr float kStackStep = 73.0F;
constexpr float kStackScale = 0.6F;
constexpr float kTapeWidth = 620.0F; // a tape's edge, drawn at a scale
constexpr float kTapeHeight = 120.0F;

// The television's picture in its own units.
constexpr float kPictureWidth = 800.0F;
constexpr float kPictureHeight = 560.0F;

uint32_t hash(uint32_t x, uint32_t y)
{
    uint32_t h = (x * 0x9E3779B1U) ^ (y * 0x85EBCA77U);
    h = (h ^ (h >> 15U)) * 0xC2B2AE3DU;
    return h ^ (h >> 13U);
}

// A fixed pseudo-random number (0 - 1) for a place.
float noise(uint32_t x, uint32_t y) { return static_cast<float>(hash(x, y) & 0xFFFFU) / 65535.0F; }

float clamp01(float v) { return std::clamp(v, 0.0F, 1.0F); }

// Slow, fast, slow: 0 -> 1.
float ease(float t)
{
    const float u = clamp01(t);
    return u * u * (3.0F - (2.0F * u));
}

float blend(float from, float to, float t) { return from + ((to - from) * t); }

// `v` brought round into 0 - `length`.
float around(float v, float length)
{
    const float left = std::fmod(v, length);
    return left < 0.0F ? left + length : left;
}

gp::Color colour(uint32_t rgb, int alpha = 255)
{
    return {static_cast<BYTE>(alpha), static_cast<BYTE>(rgb >> 16U), static_cast<BYTE>(rgb >> 8U), static_cast<BYTE>(rgb)};
}

// --- pictures in memory -----------------------------------------------------------------------------------------------

struct Picture {
    int width = 0;
    int height = 0;
    std::vector<uint32_t> pixels;

    Picture() = default;
    Picture(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {}
    [[nodiscard]] std::span<uint32_t> row(int y)
    {
        const auto across = static_cast<std::size_t>(width);
        return std::span(pixels).subspan(static_cast<std::size_t>(y) * across, across);
    }
};

// GDI+ on a picture's own pixels.
class Painter {
public:
    explicit Painter(Picture* picture)
        : bitmap_(picture->width, picture->height, picture->width * 4, PixelFormat32bppRGB,
                  static_cast<BYTE*>(static_cast<void*>(picture->pixels.data()))),
          graphics_(&bitmap_)
    {
        graphics_.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        graphics_.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    }
    [[nodiscard]] gp::Graphics* graphics() { return &graphics_; }

private:
    gp::Bitmap bitmap_;
    gp::Graphics graphics_;
};

// What `draw` draws round (0, 0), put at `at`, turned and scaled.
template <typename Draw>
void placed(gp::Graphics* g, gp::PointF at, float degrees, float scale, Draw draw)
{
    const gp::GraphicsState kept = g->Save();
    g->TranslateTransform(at.X, at.Y);
    g->RotateTransform(degrees);
    g->ScaleTransform(scale, scale);
    draw();
    g->Restore(kept);
}

void fill(gp::Graphics* g, uint32_t rgb, const gp::RectF& box, int alpha = 255)
{
    const gp::SolidBrush brush(colour(rgb, alpha));
    g->FillRectangle(&brush, box);
}

void fill_round(gp::Graphics* g, uint32_t rgb, const gp::RectF& box, float radius)
{
    const float across = radius * 2.0F;
    gp::GraphicsPath path;
    path.AddArc(box.X, box.Y, across, across, 180.0F, 90.0F);
    path.AddArc(box.GetRight() - across, box.Y, across, across, 270.0F, 90.0F);
    path.AddArc(box.GetRight() - across, box.GetBottom() - across, across, across, 0.0F, 90.0F);
    path.AddArc(box.X, box.GetBottom() - across, across, across, 90.0F, 90.0F);
    path.CloseFigure();
    const gp::SolidBrush brush(colour(rgb));
    g->FillPath(&brush, &path);
}

void fill_disc(gp::Graphics* g, uint32_t rgb, gp::PointF middle, float radius)
{
    const gp::SolidBrush brush(colour(rgb));
    g->FillEllipse(&brush, middle.X - radius, middle.Y - radius, radius * 2.0F, radius * 2.0F);
}

void stroke(gp::Graphics* g, uint32_t rgb, float width, std::span<const gp::PointF> points)
{
    gp::Pen pen(colour(rgb), width);
    pen.SetStartCap(gp::LineCapRound);
    pen.SetEndCap(gp::LineCapRound);
    pen.SetLineJoin(gp::LineJoinRound);
    g->DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
}

// --- words ------------------------------------------------------------------------------------------------------------

// A file's bytes ({} if it can't be read). Read through a handle of its own, closed at once.
std::vector<std::byte> file_bytes(const std::string& file)
{
    std::vector<std::byte> bytes;
    HANDLE handle = CreateFileW(platform::wide(file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return bytes;
    }
    LARGE_INTEGER size{};
    constexpr LONGLONG kMostBytes = 64LL * 1024 * 1024; // (a font file; anything bigger isn't one)
    if (GetFileSizeEx(handle, &size) != 0 && size.QuadPart > 0 && size.QuadPart < kMostBytes) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        if (ReadFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) == 0 || read != bytes.size()) {
            bytes.clear();
        }
    }
    CloseHandle(handle);
    return bytes;
}

// A font's family - from a file, or one of the exe's own resources (app/start_up.rc) - or Windows' `fallback`.
class Face {
public:
    // (the file's bytes, not the file: GDI+'s AddFontFile keeps the file open while the collection lives - the data
    // overlay's frontend\fonts could then not be moved, as the level editor's import does while the game runs)
    Face(const std::string& file, const wchar_t* fallback) : file_(file.empty() ? std::vector<std::byte>() : file_bytes(file))
    {
        take(!file_.empty() && fonts_.AddMemoryFont(file_.data(), static_cast<INT>(file_.size())) == gp::Ok, fallback);
    }
    Face(const wchar_t* resource, const wchar_t* fallback)
    {
        HMODULE exe = GetModuleHandleW(nullptr);
        HRSRC found = FindResourceW(exe, resource, MAKEINTRESOURCEW(10)); // (10: RT_RCDATA)
        HGLOBAL loaded = found != nullptr ? LoadResource(exe, found) : nullptr;
        const void* bytes = loaded != nullptr ? LockResource(loaded) : nullptr;
        take(bytes != nullptr && fonts_.AddMemoryFont(bytes, static_cast<INT>(SizeofResource(exe, found))) == gp::Ok, fallback);
    }
    [[nodiscard]] const gp::FontFamily* family() const { return named_ ? named_.get() : &family_; }

private:
    void take(bool added, const wchar_t* fallback)
    {
        int count = 0;
        if (added) {
            fonts_.GetFamilies(1, &family_, &count);
        }
        if (count == 0) {
            named_ = std::make_unique<gp::FontFamily>(fallback);
        }
    }

    std::vector<std::byte> file_; // (before fonts_: the collection reads it while it lives)
    gp::PrivateFontCollection fonts_;
    gp::FontFamily family_;
    std::unique_ptr<gp::FontFamily> named_;
};

// Words in a face, `size` high.
struct Words {
    const wchar_t* text;
    float size;
    uint32_t rgb;
};

// Their box's middle at `at`.
void write(gp::Graphics* g, const Face& face, const Words& words, gp::PointF at)
{
    const gp::FontFamily* family = face.family();
    const INT style = family->IsStyleAvailable(gp::FontStyleRegular) != 0 ? gp::FontStyleRegular : gp::FontStyleBold;
    gp::GraphicsPath path;
    path.AddString(words.text, -1, family, style, words.size, gp::PointF(0.0F, 0.0F), gp::StringFormat::GenericTypographic());
    gp::RectF box;
    path.GetBounds(&box);
    const gp::Matrix middle(1.0F, 0.0F, 0.0F, 1.0F, at.X - (box.X + (box.Width / 2.0F)), at.Y - (box.Y + (box.Height / 2.0F)));
    path.Transform(&middle);
    const gp::SolidBrush brush(colour(words.rgb));
    g->FillPath(&brush, &path);
}

// The recorder's and the television's own letters: 5 x 7 dots, a row a byte (the leftmost dot 0x10).
struct DotLetter {
    char letter;
    std::array<uint8_t, 7> rows;
};
constexpr std::array<DotLetter, 22> kDotLetters{{
    {.letter = '0', .rows = {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {.letter = '1', .rows = {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {.letter = '2', .rows = {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
    {.letter = '3', .rows = {0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E}},
    {.letter = '4', .rows = {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {.letter = '5', .rows = {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {.letter = '6', .rows = {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {.letter = '7', .rows = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {.letter = '8', .rows = {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {.letter = '9', .rows = {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {.letter = ':', .rows = {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}},
    {.letter = 'A', .rows = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {.letter = 'D', .rows = {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {.letter = 'E', .rows = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {.letter = 'G', .rows = {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {.letter = 'I', .rows = {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {.letter = 'L', .rows = {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {.letter = 'N', .rows = {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {.letter = 'O', .rows = {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {.letter = 'P', .rows = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {.letter = 'V', .rows = {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {.letter = 'Y', .rows = {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
}};

// `words` in dots `dot` wide, their middle at `at`.
void write_dots(gp::Graphics* g, std::string_view words, float dot, gp::PointF at, uint32_t rgb)
{
    constexpr float kAdvance = 6.0F;
    constexpr float kLit = 0.94F; // (of a dot's width)
    const gp::SolidBrush brush(colour(rgb));
    float x = at.X - (((static_cast<float>(words.size()) * kAdvance) - 1.0F) * dot / 2.0F);
    for (const char letter : words) {
        const auto found = std::ranges::find(kDotLetters, letter, &DotLetter::letter);
        if (found != kDotLetters.end()) {
            float y = at.Y - (3.5F * dot);
            for (const uint8_t row : found->rows) {
                for (unsigned column = 0; column < 5; ++column) {
                    if ((row & (0x10U >> column)) != 0U) {
                        g->FillRectangle(&brush, x + (static_cast<float>(column) * dot), y, dot * kLit, dot * kLit);
                    }
                }
                y += dot;
            }
        }
        x += kAdvance * dot;
    }
}

// --- the things in the room -------------------------------------------------------------------------------------------

struct Label {
    const wchar_t* words;
    uint32_t stripe;
    float size = 58.0F;
};

// A tape's edge with its label round (0, 0), 620 x 120; `dark` (0 - 1) of it in the shadow of the slot.
void draw_tape(gp::Graphics* g, const Face& marker, const Label& label, float dark = 0.0F)
{
    fill_round(g, 0x17171A, {-310.0F, -60.0F, kTapeWidth, kTapeHeight}, 8.0F);
    fill(g, 0x29292D, {-296.0F, -44.0F, 34.0F, 88.0F});
    fill(g, 0x29292D, {262.0F, -44.0F, 34.0F, 88.0F});
    fill(g, 0xF4EFDF, {-250.0F, -42.0F, 500.0F, 84.0F});
    fill(g, label.stripe, {-250.0F, -42.0F, 500.0F, 10.0F});
    fill(g, 0x3C5AA0, {-250.0F, 26.0F, 500.0F, 2.0F}, 90);
    write(g, marker, {.text = label.words, .size = label.size, .rgb = 0x1B1B5E}, {0.0F, 3.0F});
    if (dark > 0.0F) {
        fill(g, 0x000000, {-312.0F, -62.0F, 624.0F, 124.0F}, static_cast<int>(dark * 255.0F));
    }
}

constexpr Label kOurs{.words = L"THUG2 & Extras", .stripe = 0xD2372B};

// The stack, from the table up, each knocked a little out of line.
struct Stacked {
    Label label;
    float aside;
    float degrees;
};
constexpr std::array<Stacked, 7> kStack{{
    {.label = {.words = L"PROVING GROUND", .stripe = 0xC9CBD0, .size = 45.0F}, .aside = 6.0F, .degrees = -0.8F},
    {.label = {.words = L"P8", .stripe = 0x5FE0D0}, .aside = -8.0F, .degrees = 0.6F},
    {.label = {.words = L"THAW", .stripe = 0xF2C230}, .aside = 11.0F, .degrees = -0.5F},
    {.label = {.words = L"THUG", .stripe = 0x2FD38A}, .aside = -4.0F, .degrees = 0.9F},
    {.label = {.words = L"THPS4", .stripe = 0xFF6B3D}, .aside = -15.0F, .degrees = -0.6F},
    {.label = {.words = L"THPS3", .stripe = 0x3DB7FF}, .aside = -12.0F, .degrees = 0.4F},
    {.label = {.words = L"THPS2", .stripe = 0xFF4F9A}, .aside = 9.0F, .degrees = 0.8F},
}};

void draw_flyer(gp::Graphics* g, const Face& display, const Words& words, uint32_t paper)
{
    fill(g, paper, {-58.0F, -78.0F, 116.0F, 156.0F});
    write(g, display, words, {0.0F, -38.0F});
    fill(g, words.rgb, {-40.0F, 0.0F, 80.0F, 50.0F});
}

// The room's wall: flat blue with a painted wall's grain.
void paint_wall(Picture* room)
{
    constexpr uint32_t kWall = 0x243E59U;
    uint32_t place = 0;
    std::ranges::generate(room->pixels, [&place] { return kWall + ((hash(place++, 5) & 7U) * 0x010101U); });
}

void draw_television(gp::Graphics* g)
{
    constexpr float kTall = kSetWidth * 0.762F;
    constexpr float kRim = kSetWidth * 0.02F;
    constexpr float kRound = kSetWidth * 0.04F;
    fill(g, 0x000000, {kSetLeft + 12.0F, kSetTop + 14.0F, kSetWidth, kTall}, 90);
    fill_round(g, 0x1B1B1E, {kSetLeft, kSetTop, kSetWidth, kTall}, kRound);
    fill_round(g, 0x0A0A0B, {kScreenLeft - kRim, kScreenTop - kRim, kScreenWidth + (kRim * 2.0F), kScreenHeight + (kRim * 2.0F)}, kRound);
    const float knobs = kSetTop + kTall - (kSetWidth * 0.037F);
    for (const float along : {0.8F, 0.855F, 0.91F}) {
        fill_disc(g, 0x8D8D90, {kSetLeft + (kSetWidth * along), knobs}, kSetWidth * 0.014F);
    }
    fill_disc(g, 0xFF3B2F, {kSetLeft + (kSetWidth * 0.09F), knobs}, kSetWidth * 0.007F);
    // the picture it has until the tape plays (from then on a frame puts its picture in: screen_row)
    fill_round(g, 0x1626C4, {kScreenLeft, kScreenTop, kScreenWidth, kScreenHeight}, kScreenCorner);
    write_dots(g, "VIDEO 1", 2.6F, {kScreenLeft + kScreenWidth - 80.0F, kScreenTop + 36.0F}, 0xF6F6EE);
    for (float y = kScreenTop; y < kScreenTop + kScreenHeight; y += 3.0F) {
        fill(g, 0x000000, {kScreenLeft, y, kScreenWidth, 1.2F}, 50);
    }
}

void draw_recorder(gp::Graphics* g)
{
    placed(g, {kDeckLeft, kDeckTop}, 0.0F, kDeckScale, [g] {
        fill(g, 0x000000, {14.0F, 14.0F, 1160.0F, 200.0F}, 90);
        fill_round(g, 0x37373A, {0.0F, 0.0F, 1160.0F, 200.0F}, 10.0F);
        fill(g, 0xFFFFFF, {0.0F, 0.0F, 1160.0F, 8.0F}, 30);
        fill(g, 0x050505, {72.0F, 28.0F, 636.0F, 128.0F});
    });
}

// The recorder's display and the keys under it (the second is play).
void draw_display(gp::Graphics* g, std::string_view words, bool playing)
{
    placed(g, {kDeckLeft, kDeckTop}, 0.0F, kDeckScale, [&] {
        fill(g, 0x08170F, {752.0F, 34.0F, 350.0F, 84.0F});
        write_dots(g, words, 4.7F, {927.0F, 76.0F}, 0x5DFFB0);
        for (int key = 0; key < 5; ++key) {
            fill(g, playing && key == 1 ? 0xE8E8DF : 0x7A7A7E, {754.0F + (static_cast<float>(key) * 72.0F), 138.0F, 60.0F, 24.0F});
        }
    });
}

// Drawing in the room's units on its picture.
void to_room(gp::Graphics* g, float density)
{
    g->ScaleTransform(density, density);
    g->TranslateTransform(-kRoomLeft, -kRoomTop);
}

void paint_room(Picture* room, float density, const Face& display, const Face& marker)
{
    paint_wall(room);
    Painter painter(room);
    gp::Graphics* g = painter.graphics();
    to_room(g, density);
    constexpr uint32_t kInk = 0x15151A;
    constexpr float kHead = 44.0F;
    placed(g, {88.0F, 188.0F}, -2.0F, 1.0F, [&] { draw_flyer(g, display, {.text = L"SKATE", .size = kHead, .rgb = kInk}, 0xE8E2D0); });
    placed(g, {545.0F, 235.0F}, 1.5F, 1.0F, [&] { draw_flyer(g, display, {.text = L"SPOT", .size = kHead, .rgb = 0xEEEEEE}, 0x111114); });
    placed(g, {1275.0F, 200.0F}, 3.0F, 1.0F, [&] { draw_flyer(g, display, {.text = L"GRIND", .size = kHead, .rgb = kInk}, 0xFF5FA2); });
    placed(g, {1290.0F, 420.0F}, -4.0F, 1.0F, [&] { draw_flyer(g, display, {.text = L"DIY", .size = kHead, .rgb = kInk}, 0xF2E205); });
    fill(g, 0x4A3220, {kRoomLeft, kTableTop, kRoomWidth, kRoomHeight});
    fill(g, 0xFFFFFF, {kRoomLeft, kTableTop, kRoomWidth, 8.0F}, 30);
    draw_television(g);
    draw_recorder(g);
    float y = kStackY;
    for (const Stacked& tape : kStack) {
        placed(g, {kStackX + tape.aside, y}, tape.degrees, kStackScale, [&] { draw_tape(g, marker, tape.label); });
        y -= kStackStep;
    }
}

// --- the television's pictures ----------------------------------------------------------------------------------------

// The name as light to be added to what is behind it: its three colours a little apart.
Picture name_picture(float scale, const Face& display)
{
    Picture mask(static_cast<int>(kPictureWidth * scale), static_cast<int>(kPictureHeight * scale));
    {
        Painter painter(&mask);
        painter.graphics()->ScaleTransform(scale, scale);
        write(painter.graphics(), display, {.text = L"THUG2", .size = 300.0F, .rgb = 0xFFFFFF}, {400.0F, 243.0F});
        write(painter.graphics(), display, {.text = L"& EXTRAS", .size = 84.0F, .rgb = 0xFFFFFF}, {540.0F, 444.0F});
    }
    constexpr std::array<std::array<uint32_t, 3>, 3> kLights{{{0xF0, 0x30, 0x40}, {0x20, 0xE0, 0x70}, {0x30, 0x50, 0xFF}}};
    const int apart = std::max(1, static_cast<int>(std::lround(7.0F * scale)));
    Picture out(mask.width, mask.height);
    for (int y = 0; y < mask.height; ++y) {
        const std::span<const uint32_t> from = mask.row(y);
        const std::span<uint32_t> to = out.row(y);
        if (std::ranges::all_of(from, [](uint32_t pixel) { return (pixel & 0xFFU) == 0U; })) {
            continue;
        }
        for (int x = 0; x < mask.width; ++x) {
            std::array<uint32_t, 3> sum{};
            int at = x + apart;
            for (const std::array<uint32_t, 3>& light : kLights) {
                const uint32_t covered = at >= 0 && at < mask.width ? core::at(from, at) & 0xFFU : 0U;
                std::ranges::transform(sum, light, sum.begin(), [covered](uint32_t had, uint32_t full) { return had + (full * covered / 255U); });
                at -= apart;
            }
            uint32_t pixel = 0;
            for (const uint32_t channel : sum) {
                pixel = (pixel << 8U) | std::min(channel, 255U);
            }
            core::at(to, x) = pixel;
        }
    }
    return out;
}

// A skater going by, `u` 0 - 1 of the way: a kickflip in the middle of it.
struct Pose {
    float height = 0.0F;
    float crouch = 0.0F;
    float arms = 0.25F; // (0 down - 1 up)
    float degrees = 0.0F;
    float flip = 0.0F;
    float off_board = 0.0F;
};

Pose pose_at(float u)
{
    constexpr float kPop = 0.2F;
    constexpr float kLand = 0.8F;
    if (u <= kPop || u >= kLand) {
        const float gathered = clamp01(1.0F - (std::abs(u - 0.12F) / 0.14F)) * 0.8F;
        const float landed = clamp01(1.0F - (std::abs(u - 0.86F) / 0.14F)) * 0.9F;
        return {.crouch = gathered + landed};
    }
    const float air = (u - kPop) / (kLand - kPop);
    const float arc = std::sin(air * kPi);
    return {.height = arc * 190.0F,
            .crouch = blend(0.5F, 1.0F, arc),
            .arms = arc,
            .degrees = -14.0F * std::cos(air * kPi) * (1.0F - (air * 0.4F)),
            .flip = clamp01((air - 0.12F) / 0.6F) * 2.0F * kPi,
            .off_board = air > 0.1F && air < 0.75F ? 26.0F : 0.0F};
}

void draw_board(gp::Graphics* g, uint32_t deck, float flip)
{
    const float upright = std::cos(flip);
    const float wide = (std::abs(std::sin(flip)) * 30.0F) + 7.0F;
    const float kick = 17.0F * upright;
    const std::array<gp::PointF, 4> edge{{{-88.0F, -kick}, {-60.0F, 0.0F}, {60.0F, 0.0F}, {88.0F, -kick}}};
    stroke(g, deck, wide, edge);
    for (const float x : {-45.0F, 45.0F}) {
        fill_disc(g, 0xF2EFE8, {x, 13.0F * upright}, 9.0F);
        fill_disc(g, 0x0A0A0A, {x, 13.0F * upright}, 3.0F);
    }
}

// In silhouette, the board's wheels near (0, 0).
void draw_skater(gp::Graphics* g, const Pose& pose, uint32_t ink)
{
    const float feet = -22.0F - pose.off_board;
    const gp::PointF hip(-10.0F, feet - blend(118.0F, 66.0F, pose.crouch));
    const gp::PointF shoulders(blend(2.0F, 26.0F, pose.crouch), hip.Y - blend(84.0F, 68.0F, pose.crouch));
    const gp::PointF head(shoulders.X + blend(4.0F, 18.0F, pose.crouch), shoulders.Y - 42.0F);
    placed(g, {0.0F, -14.0F}, 0.0F, 1.0F, [&] { draw_board(g, ink, pose.flip); });
    for (const float side : {-1.0F, 1.0F}) {
        const gp::PointF foot(side * 46.0F, feet);
        const gp::PointF knee(((hip.X + foot.X) / 2.0F) + (side * blend(6.0F, 38.0F, pose.crouch)) + 10.0F,
                              ((hip.Y + foot.Y) / 2.0F) - (12.0F * pose.crouch));
        const std::array<gp::PointF, 3> leg{hip, knee, foot};
        stroke(g, ink, 31.0F, leg);
        const std::array<gp::PointF, 2> shoe{{{foot.X - 10.0F, foot.Y + 5.0F}, {foot.X + 22.0F, foot.Y + 5.0F}}};
        stroke(g, ink, 14.0F, shoe);
        const float reach = blend(62.0F, -46.0F, pose.arms) * (side < 0.0F ? 1.0F : 0.6F);
        const std::array<gp::PointF, 3> arm{
            {shoulders, {shoulders.X + (side * 46.0F), shoulders.Y + blend(30.0F, -4.0F, pose.arms)}, {shoulders.X + (side * 86.0F), shoulders.Y + reach}}};
        stroke(g, ink, 20.0F, arm);
    }
    const std::array<gp::PointF, 2> back{hip, shoulders};
    stroke(g, ink, 52.0F, back);
    fill_disc(g, ink, head, 22.0F);
    fill(g, ink, {head.X - 40.0F, head.Y - 9.0F, 30.0F, 7.0F}); // (the cap's peak, worn backwards)
}

// A clip of skating: the skater going by a low sun and a skyline, dark enough for the name over it.
void paint_clip(Picture* clip, float time, uint32_t sky)
{
    constexpr uint32_t kInk = 0x0C070C;
    constexpr uint32_t kCity = 0x180C12;
    Painter painter(clip);
    gp::Graphics* g = painter.graphics();
    g->ScaleTransform(static_cast<float>(clip->width) / kPictureWidth, static_cast<float>(clip->height) / kPictureHeight);
    fill(g, sky, {0.0F, 0.0F, kPictureWidth, kPictureHeight});
    const gp::SolidBrush sun(colour(0xFFF0D2, 80));
    g->FillEllipse(&sun, 440.0F, 110.0F, 240.0F, 240.0F);
    fill(g, kCity, {0.0F, 470.0F, kPictureWidth, 90.0F});
    for (uint32_t i = 0; i < 6; ++i) {
        const float x = around((static_cast<float>(i) * 170.0F) - (time * 240.0F), 1020.0F) - 150.0F;
        fill(g, kCity, {x, 330.0F - (noise(i, 2) * 110.0F), 90.0F, 200.0F});
    }
    const float by = around(time * 0.6F, 1.0F);
    const Pose pose = pose_at(by);
    placed(g, {blend(-60.0F, 860.0F, by), 478.0F - pose.height}, pose.degrees, 1.15F, [&] { draw_skater(g, pose, kInk); });
}

// --- a frame's rows ---------------------------------------------------------------------------------------------------

constexpr uint32_t kRedBlue = 0xFF00FFU;
constexpr uint32_t kGreen = 0x00FF00U;

// `f` of 256 from `p` to `q`.
uint32_t mixed(uint32_t p, uint32_t q, uint32_t f)
{
    const uint32_t rb = ((((p & kRedBlue) * (256U - f)) + ((q & kRedBlue) * f)) >> 8U) & kRedBlue;
    const uint32_t g = ((((p & kGreen) * (256U - f)) + ((q & kGreen) * f)) >> 8U) & kGreen;
    return rb | g;
}

// `f` of 256 of `p`.
uint32_t dimmed(uint32_t p, uint32_t f)
{
    return ((((p & kRedBlue) * f) >> 8U) & kRedBlue) | ((((p & kGreen) * f) >> 8U) & kGreen);
}

// Each channel of `p` and `q` added, no further than full.
uint32_t lit(uint32_t p, uint32_t q)
{
    const uint32_t rb = (p & kRedBlue) + (q & kRedBlue);
    const uint32_t g = (p & kGreen) + (q & kGreen);
    const uint32_t rb_over = (rb & 0x1000100U) - ((rb & 0x1000100U) >> 8U);
    const uint32_t g_over = (g & 0x10000U) - ((g & 0x10000U) >> 8U);
    return ((rb | rb_over) & kRedBlue) | ((g | g_over) & kGreen);
}

constexpr int kFraction = 16; // (places in a picture: 16 bits of fraction)

int fixed(float v) { return static_cast<int>(v * 65536.0F); }

// A row across a picture: where it starts (the picture's pixels) and its step for a pixel of the window.
struct Across {
    float x = 0.0F;
    float y = 0.0F;
    float step = 1.0F;

    [[nodiscard]] Across times(float scale) const { return {.x = x * scale, .y = y * scale, .step = step * scale}; }
};

// `out` from `from` along `across`, smoothed both ways. `blended`: room for a row of the picture.
void sample_row(Picture* from, const Across& across, std::vector<uint32_t>* blended, std::span<uint32_t> out)
{
    if (out.empty()) {
        return;
    }
    const float y = std::clamp(across.y - 0.5F, 0.0F, static_cast<float>(from->height - 1));
    const int row = static_cast<int>(y);
    const auto down = static_cast<uint32_t>((y - static_cast<float>(row)) * 256.0F);
    const auto in_row = [from](float x) { return std::clamp(static_cast<int>(std::floor(x)), 0, from->width - 1); };
    const int first = in_row(across.x - 1.0F);
    const int last = in_row(across.x + (across.step * static_cast<float>(out.size())) + 2.0F);
    const auto count = static_cast<std::size_t>(last - first + 1);
    const auto part = [&](int of) { return from->row(std::min(of, from->height - 1)).subspan(static_cast<std::size_t>(first), count); };
    blended->resize(count + 1);
    std::ranges::transform(part(row), part(row + 1), blended->begin(), [down](uint32_t p, uint32_t q) { return mixed(p, q, down); });
    core::at(*blended, count) = core::at(*blended, count - 1);
    const std::span<const uint32_t> line(*blended);
    const int step = fixed(across.step);
    const int furthest = (static_cast<int>(count) << kFraction) - 1;
    int at = fixed(across.x - 0.5F - static_cast<float>(first));
    for (uint32_t& pixel : out) {
        const int here = std::clamp(at, 0, furthest);
        const int texel = here >> kFraction;
        pixel = mixed(core::at(line, texel), core::at(line, texel + 1), static_cast<uint32_t>(here >> 8) & 0xFFU);
        at += step;
    }
}

constexpr int kSnowSize = 256; // (a power of two: places in it wrap)
constexpr int kGrainRows = 64;

struct Camera {
    float x = 0.0F;
    float y = 0.0F;
    float zoom = 1.0F;
};

enum class Programme : uint8_t {
    kBlue, // (painted in the room)
    kSnow,
    kName,
    kClip, // the name over a clip of skating
};

Programme programme_at(float time)
{
    if (time < kSnowFrom) {
        return Programme::kBlue;
    }
    if (time < kNameFrom) {
        return Programme::kSnow;
    }
    if (time < kClipsFrom) {
        return Programme::kName;
    }
    const float turn = around(time - kClipsFrom, kClipsEvery);
    if (turn < kCutTime || (turn >= kClipTime && turn < kClipTime + kCutTime)) {
        return Programme::kSnow;
    }
    return turn < kClipTime ? Programme::kClip : Programme::kName;
}

// How far (design units) the tape's damage pulls the window's row at `y` aside; `band`: where its band of damage is.
float pulled(float y, float time, float band)
{
    constexpr float kWorn = 0.6F;
    constexpr float kTorn = 692.0F; // (the bottom lines, where the heads change over)
    const auto tick = static_cast<uint32_t>(time * 24.0F);
    if (y >= kTorn) {
        const auto line = static_cast<uint32_t>((y - kTorn) / 7.0F);
        return 18.0F + (static_cast<float>(line) * 16.0F) + (noise(tick, line + 20) * 20.0F);
    }
    if (y >= band && y < band + 50.0F) {
        return 16.0F * kWorn;
    }
    for (uint32_t i = 0; i < 3; ++i) {
        const float from = noise(tick, i + 4) * 660.0F;
        if (noise(tick, i) > 0.55F && y >= from && y < from + 6.0F + (noise(tick, i + 8) * 26.0F)) {
            return (noise(tick, i + 12) - 0.5F) * 26.0F * kWorn;
        }
    }
    return 0.0F;
}

} // namespace

// --- the scene --------------------------------------------------------------------------------------------------------

struct TapeScene::Parts {
    Parts(int w, int h, const std::string& display_font)
        : width(w), height(h), unit(static_cast<float>(h) / kDesignHeight), display(display_font, L"Impact"),
          marker(L"BOOT_MARKER_FONT", L"Segoe Print")
    {
        constexpr float kFiner = 1.25F; // (between the widest view's needs and the nearest's)
        constexpr float kFinest = 2.5F;
        constexpr float kFinestName = 2.0F;
        density = std::min(unit * kFiner, kFinest);
        clean = Picture(static_cast<int>(kRoomWidth * density), static_cast<int>(kRoomHeight * density));
        paint_room(&clean, density, display, marker);
        room = clean;
        name = name_picture(std::clamp(static_cast<float>(w) / kPictureWidth, 1.0F, kFinestName), display);
        uint32_t place = 0;
        std::ranges::generate(snow.pixels, [&place] { return hash(place++, 77) & 0xFFU; });
        grain = Picture(w + kSnowSize, kGrainRows);
        std::ranges::generate(grain.pixels, [&place] { return (hash(place++, 78) & 0xFU) * 0x010101U; });
    }

    int width;
    int height;
    float unit; // (the window's pixels a design unit)
    Face display;
    Face marker;
    float density = 1.0F; // (the room's pixels a unit)
    Picture clean;        // the room without the tape that moves
    Picture room;         // and with it
    Picture name;
    Picture clip{400, 280};
    Picture snow{kSnowSize, kSnowSize}; // (grey levels)
    Picture grain;                      // (what is added to a row, at a place of its own each time)
    std::string shown = "-";            // what the recorder's display says now
    RECT moved{};                       // where in `room` the tape was last drawn
    bool in_slot = false;
    std::vector<uint32_t> blended; // (a row's working space)
    std::vector<uint32_t> behind;
    std::vector<uint32_t> shade;

    void put_back(const RECT& area)
    {
        const auto first = static_cast<std::size_t>(area.left);
        const auto count = static_cast<std::size_t>(area.right - area.left);
        for (int y = area.top; y < area.bottom; ++y) {
            std::ranges::copy(clean.row(y).subspan(first, count), room.row(y).subspan(first, count).begin());
        }
    }

    // A box in the room's units, as pixels of its picture.
    [[nodiscard]] RECT pixels_of(const gp::RectF& box) const
    {
        const auto across = [this](float x) { return std::clamp(static_cast<int>((x - kRoomLeft) * density), 0, room.width); };
        const auto down = [this](float y) { return std::clamp(static_cast<int>((y - kRoomTop) * density), 0, room.height); };
        return {.left = across(box.X), .top = down(box.Y), .right = across(box.GetRight()), .bottom = down(box.GetBottom())};
    }

    void set_display(float time)
    {
        std::string words;
        if (time >= kPlayFrom) {
            const int seconds = std::min(static_cast<int>(time - kPlayFrom), 59);
            words = std::string("PLAY 0:00:") + (seconds < 10 ? "0" : "") + std::to_string(seconds);
        } else if (time >= kLoadingFrom) {
            words = "LOADING";
        } else if (time < 0.5F) {
            words = "12:00"; // (never set, as ever)
        }
        if (words == shown) {
            return;
        }
        shown = words;
        {
            Painter painter(&clean);
            to_room(painter.graphics(), density);
            draw_display(painter.graphics(), shown, time >= kPlayFrom);
        }
        put_back(pixels_of({kDeckLeft + (740.0F * kDeckScale), kDeckTop, 400.0F * kDeckScale, 180.0F * kDeckScale}));
    }

    // Our tape where it is at `time`: on the stack, on its way, in the slot - and left there.
    void move_tape(float time)
    {
        if (in_slot) {
            return;
        }
        constexpr float kOnTop = kStackY - (kStackStep * static_cast<float>(kStack.size()));
        constexpr float kHalfWide = (kTapeWidth * kStackScale / 2.0F) + 10.0F; // (with its turn)
        constexpr float kHalfHigh = (kTapeHeight * kStackScale / 2.0F) + 14.0F;
        const float lift = ease((time - kLiftFrom) / 0.16F) * 16.0F;
        const float carried = ease((time - kCarryFrom) / kCarryTime);
        const float sunk = clamp01((time - kSinkFrom) / kSinkTime);
        const gp::PointF at(blend(kStackX, kSlotX, carried), blend(kOnTop - lift, kSlotY, carried));
        const float scale = blend(kStackScale, kDeckScale, carried) * blend(1.0F, 0.94F, sunk);
        put_back(moved);
        Painter painter(&room);
        gp::Graphics* g = painter.graphics();
        to_room(g, density);
        if (sunk > 0.0F) { // (only what the slot's mouth shows of it)
            g->SetClip(gp::RectF(kDeckLeft + (72.0F * kDeckScale), kDeckTop + (28.0F * kDeckScale), 636.0F * kDeckScale, 128.0F * kDeckScale));
        }
        placed(g, at, -0.11F * lift * (1.0F - carried), scale, [&] { draw_tape(g, marker, kOurs, sunk * 0.55F); });
        moved = pixels_of({at.X - kHalfWide, at.Y - kHalfHigh, kHalfWide * 2.0F, kHalfHigh * 2.0F});
        in_slot = sunk >= 1.0F;
    }

    // From the stack, after the tape, into the television: its screen over the whole window - or, in a window so wide
    // that the name would be cut off, as near as keeps it whole.
    [[nodiscard]] Camera camera_at(float time) const
    {
        constexpr float kNear = 1.5F;
        constexpr float kMargin = 1.01F;
        constexpr float kNameShare = 0.74F; // (of the screen's height: the name and the air round it)
        const float wide = static_cast<float>(width) / unit;
        const float filled = std::max(wide / kScreenWidth, kDesignHeight / kScreenHeight) * kMargin;
        const Camera stack{.x = 427.0F, .y = 280.0F, .zoom = kNear};
        const Camera recorder{.x = 820.0F, .y = 480.0F, .zoom = kNear};
        const Camera screen{.x = kScreenLeft + (kScreenWidth / 2.0F),
                            .y = kScreenTop + (kScreenHeight / 2.0F) + 13.0F,
                            .zoom = std::min(filled, kDesignHeight / (kScreenHeight * kNameShare))};
        const float after = ease((time - kFollowFrom) / kFollowTime);
        const float in = ease((time - kPushFrom) / kPushTime);
        const float back = std::sin(after * kPi) * 0.22F * (1.0F - in); // (a little back on the way across)
        return {.x = blend(blend(stack.x, recorder.x, after), screen.x, in),
                .y = blend(blend(stack.y, recorder.y, after), screen.y, in),
                .zoom = blend(blend(stack.zoom, recorder.zoom, after), screen.zoom, in) - back};
    }

    void snow_row(float time, const Across& across, std::span<uint32_t> out)
    {
        constexpr float kFleck = 0.4F; // (one is 2.5 of the picture's units)
        const auto tick = static_cast<uint32_t>(time * 30.0F);
        const uint32_t down = static_cast<uint32_t>(across.y * kFleck) + (hash(tick, 1) & 0xFFU);
        const std::span<const uint32_t> flecks = snow.row(static_cast<int>(down % static_cast<uint32_t>(kSnowSize)));
        int at = fixed((across.x * kFleck) + static_cast<float>(hash(tick, 2) & 0xFFU));
        const int step = fixed(across.step * kFleck);
        for (uint32_t& pixel : out) {
            pixel = core::at(flecks, (at >> kFraction) & (kSnowSize - 1)) * 0x010101U;
            at += step;
        }
    }

    // The colour bars a worn tape drifts with, behind the name.
    void bars_row(float time, const Across& across)
    {
        constexpr float kRound = 1150.0F;
        constexpr float kBar = 115.0F;
        float at = around(across.x + (time * 130.0F), kRound);
        for (std::size_t i = 0; i < behind.size();) {
            const auto bar = static_cast<uint32_t>(at / kBar);
            const uint32_t tinted = bar % 4U == 1U ? 0x1F2430U : 0x281E20U;
            const float left = (static_cast<float>(bar + 1U) * kBar) - at;
            const std::size_t run = std::min(static_cast<std::size_t>(left / across.step) + 1, behind.size() - i);
            std::ranges::fill(std::span(behind).subspan(i, run), bar % 2U == 0U ? 0x14161CU : tinted);
            i += run;
            at = around(at + (static_cast<float>(run) * across.step), kRound);
        }
    }

    // A row of the television's picture: `across` in the picture's units.
    void screen_row(Programme programme, float time, const Across& across, std::span<uint32_t> out)
    {
        if (programme == Programme::kSnow) {
            snow_row(time, across, out);
            return;
        }
        behind.resize(out.size());
        if (programme == Programme::kClip) {
            sample_row(&clip, across.times(static_cast<float>(clip.width) / kPictureWidth), &blended, behind);
        } else {
            bars_row(time, across);
        }
        const float shiver = (noise(static_cast<uint32_t>(time * 20.0F), 3) - 0.5F) * 5.0F;
        const Across shivered{.x = across.x - shiver, .y = across.y, .step = across.step};
        sample_row(&name, shivered.times(static_cast<float>(name.width) / kPictureWidth), &blended, out);
        // a brighter band going up it
        const float band = kPictureHeight - around(time * 230.0F, 680.0F);
        const uint32_t glow = across.y >= band && across.y < band + 44.0F ? 0x1E1E1EU : 0U;
        std::ranges::transform(out, behind, out.begin(), [glow](uint32_t p, uint32_t q) { return lit(lit(p, q), glow); });
    }

    // The corners' shade across the window, `edges` (0 - 1) of it.
    void set_shade(float edges)
    {
        shade.resize(static_cast<std::size_t>(width));
        float place = 0.5F;
        for (uint32_t& across : shade) {
            const float from_middle = (place / static_cast<float>(width)) - 0.5F;
            across = static_cast<uint32_t>(256.0F * (1.0F - (edges * from_middle * from_middle * 1.4F)));
            place += 1.0F;
        }
    }

    // Scan lines (in the television), the corners' shade and the film's grain over the window's row `y`.
    void finish_row(int y, float time, float edges, std::span<uint32_t> row)
    {
        const auto tick = static_cast<uint32_t>(time * 24.0F);
        const float at = static_cast<float>(y) / unit;
        const float from_middle = (at / kDesignHeight) - 0.5F;
        const float line = edges <= 0.0F && std::fmod(at, 4.0F) < 1.7F ? 0.8F : 1.0F;
        const auto bright = static_cast<uint32_t>(240.0F * line * (1.0F - (edges * from_middle * from_middle * 1.6F)));
        std::ranges::transform(row, shade, row.begin(), [bright](uint32_t p, uint32_t across) { return dimmed(p, (bright * across) >> 8U); });
        const uint32_t place = hash(tick, static_cast<uint32_t>(y));
        const std::span<const uint32_t> grains = grain.row(static_cast<int>(place % static_cast<uint32_t>(kGrainRows)));
        std::ranges::transform(row, grains.subspan((place >> 8U) % static_cast<uint32_t>(kSnowSize), row.size()), row.begin(), std::plus<>());
    }

    // White scratches where the tape's band of damage is.
    void scratch(float time, float band, std::span<uint32_t> pixels) const
    {
        const uint32_t tick = static_cast<uint32_t>(time * 24.0F) * 50U;
        const int thick = std::max(1, static_cast<int>(2.2F * unit));
        for (uint32_t i = 0; i < 46; ++i) {
            const int top = static_cast<int>((band + (noise(i, 5) * 52.0F)) * unit);
            const int left = static_cast<int>((noise(i + tick, 3) * static_cast<float>(width)) - (100.0F * unit));
            const int right = std::min(width, left + static_cast<int>((30.0F + (noise(i, 6) * 230.0F)) * unit));
            const int from = std::max(left, 0);
            if (from >= right) {
                continue;
            }
            const auto strength = static_cast<uint32_t>(noise(i + tick, 2) * 115.0F);
            for (int y = std::max(top, 0); y < std::min(top + thick, height); ++y) {
                const std::size_t start = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) + static_cast<std::size_t>(from);
                const std::span<uint32_t> row = pixels.subspan(start, static_cast<std::size_t>(right - from));
                std::ranges::transform(row, row.begin(), [strength](uint32_t p) { return mixed(p, 0xFFFFFFU, strength); });
            }
        }
    }
};

TapeScene::TapeScene(int width, int height, const std::string& display_font)
    : parts_(std::make_unique<Parts>(width, height, display_font))
{
}
TapeScene::~TapeScene() = default;

bool TapeScene::at_rest(float time) { return time > kPushFrom + kPushTime; }

void TapeScene::draw(float time, std::span<uint32_t> pixels)
{
    Parts& parts = *parts_;
    const bool rest = at_rest(time);
    if (!rest || !parts.in_slot) {
        parts.set_display(time);
        parts.move_tape(time);
    }
    const Programme programme = programme_at(time);
    if (programme == Programme::kClip) {
        constexpr std::array<uint32_t, 3> kSkies{0x1C2A42, 0x4A2018, 0x173A42};
        const auto which = static_cast<std::size_t>((time - kClipsFrom) / kClipsEvery);
        paint_clip(&parts.clip, time, core::at(kSkies, which % kSkies.size()));
    }
    const Camera camera = parts.camera_at(time);
    const float a_pixel = 1.0F / (parts.unit * camera.zoom); // (in the room's units)
    const float left = camera.x - (static_cast<float>(parts.width) * a_pixel / 2.0F);
    const float top = camera.y - (static_cast<float>(parts.height) * a_pixel / 2.0F);
    const float band = ((1.0F - around(time * 0.4F, 1.0F)) * 880.0F) - 80.0F;
    const float edges = 1.0F - ease((time - kPushFrom) / kPushTime); // (gone once the screen is the window)
    parts.set_shade(edges);
    constexpr float kPicture = kPictureWidth / kScreenWidth; // (the picture's units in one of the room's)
    for (int y = 0; y < parts.height; ++y) {
        const auto across = static_cast<std::size_t>(parts.width);
        const std::span<uint32_t> row = pixels.subspan(static_cast<std::size_t>(y) * across, across);
        const float room_y = top + ((static_cast<float>(y) + 0.5F) * a_pixel);
        const float aside = rest ? pulled(static_cast<float>(y) / parts.unit, time, band) * parts.unit * a_pixel : 0.0F;
        const float room_x = left - aside;
        // the row's part on the television's screen (none while it has the picture painted in the room)
        std::size_t from = across;
        std::size_t to = across;
        const float down = room_y - kScreenTop;
        if (programme != Programme::kBlue && down >= 0.0F && down < kScreenHeight) {
            const float into_corner = kScreenCorner - std::min({down, kScreenHeight - down, kScreenCorner});
            const float inset = kScreenCorner - std::sqrt((kScreenCorner * kScreenCorner) - (into_corner * into_corner));
            const auto pixel_at = [&](float x) {
                return static_cast<std::size_t>(std::clamp((x - room_x) / a_pixel, 0.0F, static_cast<float>(parts.width)));
            };
            from = pixel_at(kScreenLeft + inset);
            to = pixel_at(kScreenLeft + kScreenWidth - inset);
        }
        const auto room_part = [&](std::size_t first, std::size_t end) {
            const float x = room_x + ((static_cast<float>(first) + 0.5F) * a_pixel);
            const Across in_room{.x = x - kRoomLeft, .y = room_y - kRoomTop, .step = a_pixel};
            sample_row(&parts.room, in_room.times(parts.density), &parts.blended, row.subspan(first, end - first));
        };
        room_part(0, from);
        if (from < to) {
            const float x = room_x + ((static_cast<float>(from) + 0.5F) * a_pixel);
            const Across on_screen{.x = x - kScreenLeft, .y = down, .step = a_pixel};
            parts.screen_row(programme, time, on_screen.times(kPicture), row.subspan(from, to - from));
        }
        room_part(to, across);
        parts.finish_row(y, time, edges, row);
    }
    if (rest) {
        parts.scratch(time, band, pixels);
    }
}

} // namespace boot_splash
