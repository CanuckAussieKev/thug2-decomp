// NOT ORIGINAL - the start-up's animation: see boot_splash.h.
#include "platform/boot_splash.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <objidl.h>
#include <span>
#include <string>
#include <thread>
#include <vector>

// (gdiplus.h names min and max bare; the project builds with NOMINMAX)
namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus
#include <dwmapi.h>
#include <gdiplus.h>

#include "base/core/checked_index.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"

namespace boot_splash {

namespace {

namespace gp = Gdiplus;
using Clock = std::chrono::steady_clock;

constexpr float kDesignHeight = 720.0F; // (everything below is in its units: the window's height is this many)
constexpr double kFadeSeconds = 0.22;
constexpr double kMostSeconds = 30.0; // (a start-up that never shows anything: the window under it is shown then)
constexpr double kLeastFrameSeconds = 0.012;

std::atomic<bool>& finishing()
{
    static std::atomic<bool> asked{false};
    return asked;
}

// (round LIVEMENU) kept over the first view until the front end's first menu (keep_until_menu)
std::atomic<bool>& kept_until_menu()
{
    static std::atomic<bool> kept{false};
    return kept;
}

gp::Color colour(uint32_t rgb, int alpha = 255)
{
    return {static_cast<BYTE>(alpha), static_cast<BYTE>(rgb >> 16U), static_cast<BYTE>(rgb >> 8U), static_cast<BYTE>(rgb)};
}

// A fixed pseudo-random number (0 - 1) for a place: the same torn edge and grain every run.
float noise(uint32_t x, uint32_t y)
{
    uint32_t h = (x * 0x9E3779B1U) ^ (y * 0x85EBCA77U);
    h = (h ^ (h >> 15U)) * 0xC2B2AE3DU;
    h ^= h >> 13U;
    return static_cast<float>(h & 0xFFFFU) / 65535.0F;
}

// Out past the end and back (the front end's snap): 0 -> 1.
float back_out(float t)
{
    constexpr float kOvershoot = 1.9F;
    const float u = std::clamp(t, 0.0F, 1.0F) - 1.0F;
    return 1.0F + ((kOvershoot + 1.0F) * u * u * u) + (kOvershoot * u * u);
}

float ease_out(float t)
{
    const float u = 1.0F - std::clamp(t, 0.0F, 1.0F);
    return 1.0F - (u * u * u);
}

// The picture the window shows: a top-down 32-bit bitmap GDI+ draws into and UpdateLayeredWindow takes.
class Canvas {
public:
    Canvas(int width, int height) : width_(width), height_(height)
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
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    Canvas& operator=(Canvas&&) = delete;
    ~Canvas()
    {
        if (before_ != nullptr) {
            SelectObject(context_, before_);
        }
        DeleteObject(bitmap_);
        DeleteDC(context_);
    }
    [[nodiscard]] bool made() const { return !pixels_.empty(); }
    [[nodiscard]] HDC context() const { return context_; }
    [[nodiscard]] std::span<uint32_t> pixels() const { return pixels_; }
    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }

private:
    int width_;
    int height_;
    HDC context_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ before_ = nullptr;
    std::span<uint32_t> pixels_;
};

// A font file's family (kept by its collection), or Windows' `fallback`.
class Face {
public:
    Face(const std::string& file, const wchar_t* fallback)
    {
        const std::wstring wide(file.begin(), file.end());
        int found = 0;
        if (!file.empty() && files_.AddFontFile(wide.c_str()) == gp::Ok) {
            files_.GetFamilies(1, &family_, &found);
        }
        if (found == 0) {
            named_ = std::make_unique<gp::FontFamily>(fallback);
        }
    }
    [[nodiscard]] const gp::FontFamily* family() const { return named_ ? named_.get() : &family_; }

private:
    gp::PrivateFontCollection files_;
    gp::FontFamily family_;
    std::unique_ptr<gp::FontFamily> named_;
};

// Words as an outline, its box's middle at (0, 0).
void add_words(gp::GraphicsPath* path, const Face& face, const wchar_t* words, float size)
{
    const gp::FontFamily* family = face.family();
    const INT style = family->IsStyleAvailable(gp::FontStyleRegular) != 0 ? gp::FontStyleRegular : gp::FontStyleBold;
    path->AddString(words, -1, family, style, size, gp::PointF(0.0F, 0.0F), gp::StringFormat::GenericTypographic());
    gp::RectF box;
    path->GetBounds(&box);
    gp::Matrix middle(1.0F, 0.0F, 0.0F, 1.0F, -(box.X + (box.Width / 2.0F)), -(box.Y + (box.Height / 2.0F)));
    path->Transform(&middle);
}

// A strip of paper or tape round (0, 0), its ends torn and its long edges nearly straight.
void add_torn(gp::GraphicsPath* path, float width, float height, float tear, uint32_t seed)
{
    constexpr uint32_t kTeeth = 9;
    constexpr uint32_t kAlong = 24;
    constexpr float kEdge = 0.18F; // (the long edges' roughness over the ends')
    std::vector<gp::PointF> points;
    const float left = -width / 2.0F;
    const float top = -height / 2.0F;
    const auto rough = [seed](uint32_t side, uint32_t i) { return noise(seed + side, i) - 0.5F; };
    for (uint32_t i = 0; i <= kAlong; ++i) {
        const float at = static_cast<float>(i) / kAlong;
        points.emplace_back(left + (width * at), top + (rough(0, i) * tear * kEdge));
    }
    for (uint32_t i = 1; i < kTeeth; ++i) {
        points.emplace_back(left + width + (rough(1, i) * tear), top + (height * static_cast<float>(i) / kTeeth));
    }
    for (uint32_t i = 0; i <= kAlong; ++i) {
        const float at = 1.0F - (static_cast<float>(i) / kAlong);
        points.emplace_back(left + (width * at), top + height + (rough(2, i) * tear * kEdge));
    }
    for (uint32_t i = 1; i < kTeeth; ++i) {
        points.emplace_back(left + (rough(3, i) * tear), top + height - (height * static_cast<float>(i) / kTeeth));
    }
    path->AddPolygon(points.data(), static_cast<INT>(points.size()));
}

// The ground: grip tape - dark grains and light glints - and a halftone wash out of the lower right corner.
void paint_ground(const Canvas& canvas, const Look& look, std::vector<uint32_t>* ground)
{
    const auto width = static_cast<std::size_t>(canvas.width());
    const auto height = static_cast<std::size_t>(canvas.height());
    ground->resize(width * height);
    const float unit = static_cast<float>(height) / kDesignHeight;
    const float dot = 11.0F * unit;
    const auto level = [&look](unsigned shift) { return static_cast<int>((look.ground >> shift) & 0xFFU); };
    const std::array<int, 3> base{level(16), level(8), level(0)};
    for (std::size_t y = 0; y < height; ++y) {
        const float row = std::floor(static_cast<float>(y) / dot);
        const float dy = static_cast<float>(y) - ((row + 0.5F) * dot);
        const float stagger = std::fmod(row, 2.0F) * 0.5F * dot;
        const float down = static_cast<float>(y) / static_cast<float>(height);
        for (std::size_t x = 0; x < width; ++x) {
            const float grain = noise(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
            constexpr float kGlint = 0.965F;
            int lift = grain > kGlint ? 16 : static_cast<int>(grain * 7.0F) - 3;
            const float along = static_cast<float>(x) + stagger;
            const float dx = along - ((std::floor(along / dot) + 0.5F) * dot);
            const float wash = (static_cast<float>(x) / static_cast<float>(width)) + down - 1.15F;
            const float radius = std::clamp(wash, 0.0F, 0.6F) * dot * 0.7F;
            if ((dx * dx) + (dy * dy) < radius * radius) {
                lift += 13;
            }
            uint32_t pixel = 0;
            for (const int channel : base) {
                pixel = (pixel << 8U) | static_cast<uint32_t>(std::clamp(channel + lift, 0, 255));
            }
            core::at(*ground, (y * width) + x) = 0xFF000000U | pixel;
        }
    }
}

// A picture drawn once and moved about after: `draw` with (0, 0) in its middle.
template <typename Draw>
std::unique_ptr<gp::Bitmap> sprite(float unit, float width, float height, Draw draw)
{
    auto made = std::make_unique<gp::Bitmap>(static_cast<INT>(width * unit), static_cast<INT>(height * unit), PixelFormat32bppPARGB);
    gp::Graphics g(made.get());
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.ScaleTransform(unit, unit);
    g.TranslateTransform(width / 2.0F, height / 2.0F);
    draw(&g);
    return made;
}

constexpr float kStickerWidth = 620.0F;
constexpr float kStickerHeight = 330.0F;
constexpr float kTapeWidth = 380.0F;
constexpr float kTapeHeight = 80.0F;

void draw_sticker(gp::Graphics* g, const Look& look, const Face& display)
{
    constexpr float kWordsSize = 250.0F;
    constexpr uint32_t kSeed = 11;
    gp::GraphicsPath words;
    add_words(&words, display, L"THUG2", kWordsSize);
    gp::RectF box;
    words.GetBounds(&box);
    gp::GraphicsPath paper;
    add_torn(&paper, std::min(box.Width + 64.0F, kStickerWidth - 24.0F), std::min(box.Height + 52.0F, kStickerHeight - 24.0F), 14.0F, kSeed);
    const gp::SolidBrush shade(colour(0x000000, 130));
    const gp::SolidBrush sheet(colour(look.paper));
    const gp::SolidBrush ink(colour(look.ink));
    g->TranslateTransform(6.0F, 8.0F);
    g->FillPath(&shade, &paper);
    g->TranslateTransform(-6.0F, -8.0F);
    g->FillPath(&sheet, &paper);
    g->FillPath(&ink, &words);
    // the print worn: specks of the paper through the ink
    constexpr uint32_t kSpecks = 260;
    for (uint32_t i = 0; i < kSpecks; ++i) {
        const float x = (noise(i, 1) - 0.5F) * box.Width;
        const float y = (noise(i, 2) - 0.5F) * box.Height;
        const float size = 1.0F + (noise(i, 3) * noise(i, 4) * 4.5F);
        g->FillEllipse(&sheet, x, y, size, size * 0.8F);
    }
}

void draw_tape(gp::Graphics* g, const Look& look, const Face& mono)
{
    constexpr float kWordsSize = 32.0F;
    constexpr uint32_t kSeed = 37;
    gp::GraphicsPath strip;
    add_torn(&strip, kTapeWidth - 30.0F, 46.0F, 12.0F, kSeed);
    gp::GraphicsPath words;
    add_words(&words, mono, L"& EXTRAS", kWordsSize);
    const gp::SolidBrush shade(colour(0x000000, 120));
    const gp::SolidBrush tape(colour(look.accent));
    const gp::SolidBrush sheen(colour(0xFFFFFF, 60));
    const gp::SolidBrush ink(colour(look.ink));
    g->TranslateTransform(4.0F, 5.0F);
    g->FillPath(&shade, &strip);
    g->TranslateTransform(-4.0F, -5.0F);
    g->FillPath(&tape, &strip);
    g->FillRectangle(&sheen, -(kTapeWidth / 2.0F) + 24.0F, -20.0F, kTapeWidth - 48.0F, 4.0F);
    g->FillPath(&ink, &words);
}

// --- the board --------------------------------------------------------------------------------------------------------

constexpr float kGroundLine = 618.0F;  // where the wheels roll
constexpr float kRollIn = 0.32F;       // seconds: in from the left
constexpr float kTrickEvery = 1.3F;    // seconds from one pop to the next
constexpr float kFirstPop = 0.34F;     // the first one's
constexpr float kAirTime = 0.62F;
constexpr float kPopHeight = 128.0F;
constexpr float kRollSpeed = 820.0F;   // the ground's, a second

// Where the board is in its trick at `time`: `air` 0 - 1 while it is off the ground (below 0: rolling), and the seconds
// since it last landed.
struct Trick {
    float air = -1.0F;
    float landed = 10.0F;
};

Trick trick_at(float time)
{
    if (time < kFirstPop) {
        return {};
    }
    const float turn = std::fmod(time - kFirstPop, kTrickEvery);
    if (turn < kAirTime) {
        return {.air = turn / kAirTime, .landed = time - kFirstPop < kTrickEvery ? 10.0F : turn + kTrickEvery - kAirTime};
    }
    return {.air = -1.0F, .landed = turn - kAirTime};
}

// The deck seen from the side, turned `roll` about its length: its edge, and of its face what shows - the grip on top,
// the print underneath.
void draw_deck(gp::Graphics* g, const Look& look, float roll)
{
    constexpr float kHalf = 108.0F;
    constexpr float kFlat = 70.0F;
    constexpr float kKick = 17.0F;
    constexpr float kHalfWide = 25.0F;
    constexpr float kThick = 8.0F;
    const float wide = std::abs(std::sin(roll)) * kHalfWide;
    const float upright = std::cos(roll);
    const float kick = kKick * upright;
    // the near edge and the far one, the ends kicked up
    const auto edge = [&](float offset) {
        return std::array<gp::PointF, 4>{{{-kHalf, offset - kick}, {-kFlat, offset}, {kFlat, offset}, {kHalf, offset - kick}}};
    };
    const std::array<gp::PointF, 4> near_edge = edge(wide);
    const std::array<gp::PointF, 4> far_edge = edge(-wide);
    gp::GraphicsPath face;
    face.AddLines(far_edge.data(), 4);
    face.AddLine(far_edge[3], near_edge[3]);
    const std::array<gp::PointF, 4> back{near_edge[3], near_edge[2], near_edge[1], near_edge[0]};
    face.AddLines(back.data(), 4);
    face.CloseFigure();
    const bool grip = std::sin(roll) * upright < 0.0F;
    const gp::SolidBrush top(colour(grip ? 0x1C1C1B : look.accent));
    g->FillPath(&top, &face);
    gp::Pen ply(colour(look.accent), kThick);
    ply.SetStartCap(gp::LineCapRound);
    ply.SetEndCap(gp::LineCapRound);
    ply.SetLineJoin(gp::LineJoinRound);
    g->DrawLines(&ply, near_edge.data(), 4);
    if (wide > 1.0F) {
        g->DrawLines(&ply, far_edge.data(), 4);
    }
}

void draw_wheels(gp::Graphics* g, const Look& look, float roll, float spin)
{
    constexpr float kTruck = 62.0F;
    constexpr float kDrop = 21.0F;
    constexpr float kRadius = 13.0F;
    const float drop = kDrop * std::cos(roll);
    const gp::SolidBrush wheel(colour(look.paper));
    const gp::SolidBrush hub(colour(look.ink));
    gp::Pen axle(colour(0x8E8A82), 7.0F);
    for (const float x : {-kTruck, kTruck}) {
        g->DrawLine(&axle, x, 0.0F, x, drop);
        g->FillEllipse(&wheel, x - kRadius, drop - kRadius, kRadius * 2.0F, kRadius * 2.0F);
        g->FillEllipse(&hub, x - 4.5F, drop - 4.5F, 9.0F, 9.0F);
        gp::Pen print(colour(look.accent), 3.0F); // (a mark on the wheel: it is seen to turn)
        g->DrawArc(&print, x - 9.0F, drop - 9.0F, 18.0F, 18.0F, spin, 80.0F);
    }
}

void draw_board(gp::Graphics* g, const Look& look, float width, float time)
{
    constexpr float kWheelBottom = 34.0F; // (the wheels' lowest under the deck's line)
    constexpr float kStart = -260.0F;
    constexpr float kPi = std::numbers::pi_v<float>;
    const Trick trick = trick_at(time);
    const float x = kStart + ((((width / 2.0F) - kStart)) * ease_out(time / kRollIn));
    float lift = 0.0F;
    float pitch = 0.0F;
    float roll = 0.0F;
    if (trick.air >= 0.0F) {
        const float u = trick.air;
        lift = kPopHeight * 4.0F * u * (1.0F - u);
        pitch = -34.0F * std::sin(kPi * std::min(u * 2.2F, 1.0F)) * (1.0F - u); // (the tail popped, levelled in the air)
        constexpr float kFlipFrom = 0.14F;
        constexpr float kFlipTo = 0.86F;
        roll = 2.0F * kPi * std::clamp((u - kFlipFrom) / (kFlipTo - kFlipFrom), 0.0F, 1.0F);
    } else {
        lift = trick.landed < 0.12F ? -3.0F * (1.0F - (trick.landed / 0.12F)) : 0.0F; // (the landing taken)
    }
    // its shadow on the ground, smaller and fainter the higher it is
    const float near_ground = 1.0F - (std::max(lift, 0.0F) / (kPopHeight * 1.5F));
    const gp::SolidBrush shade(colour(0x000000, static_cast<int>(150.0F * near_ground)));
    const float wide = 118.0F * near_ground;
    g->FillEllipse(&shade, x - wide, kGroundLine - 3.0F, wide * 2.0F, 9.0F);
    const gp::GraphicsState kept = g->Save();
    g->TranslateTransform(x, kGroundLine - kWheelBottom - lift);
    g->RotateTransform(pitch);
    const bool wheels_over = std::cos(roll) < 0.0F; // (upside down: the wheels on the near side of the deck)
    const float spin = std::fmod(time * 1500.0F, 360.0F);
    if (!wheels_over) {
        draw_wheels(g, look, roll, spin);
    }
    draw_deck(g, look, roll);
    if (wheels_over) {
        draw_wheels(g, look, roll, spin);
    }
    g->Restore(kept);
    // grit kicked up as it lands
    constexpr float kGritTime = 0.28F;
    if (trick.landed < kGritTime) {
        const float age = trick.landed / kGritTime;
        const gp::SolidBrush grit(colour(look.paper, static_cast<int>(210.0F * (1.0F - age))));
        for (uint32_t i = 0; i < 14; ++i) {
            const float side = i % 2 == 0 ? -1.0F : 1.0F;
            const float out = 62.0F + (age * (40.0F + (noise(i, 8) * 110.0F)));
            const float up = (4.0F * age * (1.0F - age)) * (8.0F + (noise(i, 9) * 30.0F));
            const float size = 2.0F + (noise(i, 10) * 3.0F);
            g->FillRectangle(&grit, x + (side * out), kGroundLine - up - size, size, size);
        }
    }
}

// The ground line, its joints and the streaks of speed going by.
void draw_street(gp::Graphics* g, const Look& look, float width, float time)
{
    gp::Pen line(colour(look.rule), 3.0F);
    const float y = kGroundLine + 2.0F;
    g->DrawLine(&line, 0.0F, y, width, y);
    const float gone = time * kRollSpeed;
    constexpr float kJoint = 230.0F;
    for (float x = width + kJoint - std::fmod(gone, kJoint); x > -kJoint; x -= kJoint) {
        g->DrawLine(&line, x, y, x - 16.0F, y + 22.0F);
    }
    constexpr uint32_t kStreaks = 7;
    for (uint32_t i = 0; i < kStreaks; ++i) {
        const float speed = kRollSpeed * (1.1F + (noise(i, 20) * 0.9F));
        const float length = 50.0F + (noise(i, 21) * 120.0F);
        const float round = width + 500.0F;
        const float x = width + length - std::fmod((time * speed) + (noise(i, 22) * round), round);
        const float height = kGroundLine - 18.0F - (noise(i, 23) * 120.0F);
        gp::Pen streak(colour(i % 3 == 0 ? look.accent : look.rule, i % 3 == 0 ? 150 : 255), 2.0F);
        g->DrawLine(&streak, x, height, x + length, height);
    }
}

// --- a frame ----------------------------------------------------------------------------------------------------------

struct Scene {
    Look look;
    std::unique_ptr<Canvas> canvas;
    std::vector<uint32_t> ground;
    std::unique_ptr<gp::Bitmap> sticker;
    std::unique_ptr<gp::Bitmap> tape;
};

// A sprite (its own pixels) with its middle at `at`, turned.
void place(gp::Graphics* g, gp::Bitmap* picture, const gp::PointF& at, float degrees)
{
    const gp::GraphicsState kept = g->Save();
    g->TranslateTransform(at.X, at.Y);
    g->RotateTransform(degrees);
    const float width = static_cast<float>(picture->GetWidth());
    const float height = static_cast<float>(picture->GetHeight());
    g->DrawImage(picture, gp::RectF(-width / 2.0F, -height / 2.0F, width, height));
    g->Restore(kept);
}

// The window's rows a frame changes: the picture is drawn and handed to Windows in these alone. (The animation costs the
// start-up ~20 ms, all in being set up - measured: a single still picture costs the same.)
struct Rows {
    int top = 0;
    int bottom = 0;
};

// All of them while the stickers move; the board's and the street's otherwise.
Rows moving_rows(const Canvas& canvas, float time, float before)
{
    constexpr float kStickersOn = 0.45F; // (both at rest)
    constexpr float kJolted = 0.2F;
    const bool still = before > kStickersOn && trick_at(before).landed > kJolted && trick_at(time).landed > kJolted;
    if (!still) {
        return {.top = 0, .bottom = canvas.height()};
    }
    constexpr float kTop = kGroundLine - 250.0F;
    constexpr float kBottom = kGroundLine + 32.0F;
    const float unit = static_cast<float>(canvas.height()) / kDesignHeight;
    return {.top = static_cast<int>(kTop * unit), .bottom = std::min(static_cast<int>(kBottom * unit) + 1, canvas.height())};
}

void draw_frame(Scene* scene, float time, const Rows& rows)
{
    const Canvas& canvas = *scene->canvas;
    const std::span<uint32_t> pixels = canvas.pixels();
    const auto first = static_cast<std::size_t>(rows.top) * static_cast<std::size_t>(canvas.width());
    const auto count = static_cast<std::size_t>(rows.bottom - rows.top) * static_cast<std::size_t>(canvas.width());
    std::ranges::copy(std::span(scene->ground).subspan(first, count), pixels.subspan(first, count).begin());
    const float unit = static_cast<float>(canvas.height()) / kDesignHeight;
    const float width = static_cast<float>(canvas.width()) / unit;
    gp::Bitmap target(canvas.width(), canvas.height(), canvas.width() * 4, PixelFormat32bppRGB,
                      static_cast<BYTE*>(static_cast<void*>(pixels.data())));
    gp::Graphics g(&target);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetInterpolationMode(gp::InterpolationModeBilinear);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    g.SetClip(gp::Rect(0, rows.top, canvas.width(), rows.bottom - rows.top));
    // the stickers: slammed on one after the other, jolted when the board lands
    const float jolt = trick_at(time).landed;
    const float shake = jolt < 0.16F ? std::sin(jolt * 90.0F) * 3.0F * (1.0F - (jolt / 0.16F)) : 0.0F;
    const auto pixel = [unit](float x, float y) { return gp::PointF(x * unit, y * unit); };
    constexpr float kSlam = 0.24F;
    const float on = back_out(time / kSlam);
    place(&g, scene->sticker.get(), pixel((width / 2.0F) - ((1.0F - on) * width), 268.0F + shake), -4.0F);
    constexpr float kTapeLater = 0.11F;
    if (time > kTapeLater) {
        const float taped = back_out((time - kTapeLater) / kSlam);
        place(&g, scene->tape.get(), pixel((width / 2.0F) + 150.0F + ((1.0F - taped) * width), 408.0F + shake), 2.5F);
    }
    g.ScaleTransform(unit, unit);
    draw_street(&g, scene->look, width, time);
    draw_board(&g, scene->look, width, time);
}

bool make_scene(Scene* scene, int width, int height, const Face& display, const Face& mono)
{
    scene->canvas = std::make_unique<Canvas>(width, height);
    if (!scene->canvas->made()) {
        return false;
    }
    paint_ground(*scene->canvas, scene->look, &scene->ground);
    const float unit = static_cast<float>(height) / kDesignHeight;
    scene->sticker = sprite(unit, kStickerWidth, kStickerHeight, [&](gp::Graphics* g) { draw_sticker(g, scene->look, display); });
    scene->tape = sprite(unit, kTapeWidth, kTapeHeight, [&](gp::Graphics* g) { draw_tape(g, scene->look, mono); });
    return true;
}

// --- the window -------------------------------------------------------------------------------------------------------

// The game window's client area on the screen; false while there is none (minimised).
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

HWND make_window(HWND game)
{
    const auto* const name = L"thug2-decomp start-up";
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

// The scene's picture put in the window at `area`, `alpha` of it over what is under: `rows` of it are new.
void show(HWND window, const Canvas& canvas, const RECT& area, BYTE alpha, const Rows& rows)
{
    const POINT at{.x = area.left, .y = area.top};
    const POINT from{};
    const SIZE size{.cx = canvas.width(), .cy = canvas.height()};
    const BLENDFUNCTION blend{.BlendOp = AC_SRC_OVER, .BlendFlags = 0, .SourceConstantAlpha = alpha, .AlphaFormat = 0};
    const RECT changed{.left = 0, .top = rows.top, .right = canvas.width(), .bottom = rows.bottom};
    UPDATELAYEREDWINDOWINFO update{};
    update.cbSize = sizeof(update);
    update.pptDst = &at;
    update.psize = &size;
    update.hdcSrc = canvas.context();
    update.pptSrc = &from;
    update.pblend = &blend;
    update.dwFlags = ULW_ALPHA;
    update.prcDirty = &changed;
    UpdateLayeredWindowIndirect(window, &update);
}

void run(HWND game, const Look& look)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // (the start-up's own threads first)
    gp::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (gp::GdiplusStartup(&token, &input, nullptr) != gp::Ok) {
        return;
    }
    HWND window = make_window(game);
    unsigned frames = 0;
    double longest = 0.0;
    const Clock::time_point began = Clock::now();
    const auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
    if (window != nullptr) {
        const Face display(look.display_font, L"Impact");
        const Face mono(look.mono_font, L"Consolas");
        Scene scene{.look = look, .canvas = nullptr, .ground = {}, .sticker = nullptr, .tape = nullptr};
        Clock::time_point first = began;
        Clock::time_point last = began;
        Clock::time_point fading;
        bool fade = false;
        float drawn = 0.0F; // (the last frame's time)
        for (;;) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
                DispatchMessageW(&message);
            }
            if (!fade && (finishing().load() || seconds(began) > kMostSeconds)) {
                fade = true;
                fading = Clock::now();
            }
            const double faded = fade ? seconds(fading) / kFadeSeconds : 0.0;
            if (faded >= 1.0) {
                break;
            }
            RECT area{};
            if (client_area(game, &area)) {
                const int width = area.right - area.left;
                const int height = area.bottom - area.top;
                const bool new_size = !scene.canvas || scene.canvas->width() != width || scene.canvas->height() != height;
                if (new_size && !make_scene(&scene, width, height, display, mono)) {
                    break;
                }
                if (frames == 0) {
                    first = Clock::now(); // (the animation's time: from its first picture)
                } else {
                    longest = std::max(longest, seconds(last));
                }
                last = Clock::now();
                const auto time = static_cast<float>(seconds(first));
                const Rows rows = new_size || frames == 0 ? Rows{.top = 0, .bottom = height} : moving_rows(*scene.canvas, time, drawn);
                drawn = time;
                draw_frame(&scene, time, rows);
                show(window, *scene.canvas, area, static_cast<BYTE>(255.0 * (1.0 - faded)), rows);
                if (frames++ == 0) {
                    // right over the game's window, under anything that is over that
                    HWND above = GetWindow(game, GW_HWNDPREV);
                    SetWindowPos(window, above != nullptr && above != window ? above : HWND_TOP, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
                    startup_timeline::mark("the start-up's animation up (on its thread)");
                }
            }
            // the next composition (a screen's refresh), and no more than ~80 a second
            do {
                if (FAILED(DwmFlush())) {
                    Sleep(10);
                }
            } while (seconds(last) < kLeastFrameSeconds);
        }
        DestroyWindow(window);
    }
    gp::GdiplusShutdown(token);
    get_log("start-up animation: %u frames in %.2f s, the longest %.0f ms apart", frames, seconds(began), longest * 1000.0);
}

} // namespace

void start(HWND game, const Look& look)
{
    static bool started = false;
    if (started || finishing().load()) {
        return;
    }
    started = true;
    std::thread([game, look] { run(game, look); }).detach();
}

void finish() { finishing().store(true); }

void keep_until_menu() { kept_until_menu().store(true); }

bool hides_messages() { return kept_until_menu().load() && !finishing().load(); }

void level_shown()
{
    if (!kept_until_menu().load()) {
        finish();
    }
}

} // namespace boot_splash
