#pragma once

// NOT ORIGINAL - (round BOARDWIPE) what a board wipe shows (platform/board_wipe.h plays it): a board put on the last
// picture and sprayed round until the paint covers everything; then the board goes, and the hole it leaves in the paint
// grows until the next picture is all there is. Three boards, each with its own way to go. Times are the wipe's own
// seconds; lengths are units of which a 1280 x 720 picture is 1280 x 720 (another shape of window: more of them one
// way). The boards and their timing: kBoards (board_wipe_scene.cpp); how each goes: pose_of and holes_of there.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace board_wipe {

enum class Board : uint8_t {
    kOriginal,  // a grip deck, picked up: orange
    kKickflip,  // flips off the wall, grip then graphic: purple
    kRidesAway, // rolls off down the wall: blue
};
inline constexpr std::size_t kBoardCount = 3;

// How long the paint takes to cover the picture, and the board to open it.
[[nodiscard]] double cover_seconds(Board board);
[[nodiscard]] double open_seconds(Board board);

class Scene {
public:
    // The board painted for a window this size (the slow part, done ahead - a wipe only moves it). `alone`: on the
    // calling thread only, in its own time - nobody waits for it, and the game has the other threads.
    Scene(Board board, int width, int height, bool alone = false);
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;
    ~Scene();

    [[nodiscard]] Board board() const;
    [[nodiscard]] int width() const;
    [[nodiscard]] int height() const;

    // A wipe from its start: no paint, the board not there yet; `seed`: where the paint falls.
    void begin(uint32_t seed);
    // The picture `time` seconds into the wipe (which only goes on), `opened` seconds after the board began to go (below
    // 0: not yet), into `pixels`: the window's rows, top down, colours multiplied by their alpha - what is under the
    // window is seen where that is 0. `behind`: a picture under the paint instead (that size, opaque), empty: none.
    void draw(double time, double opened, std::span<const uint32_t> behind, std::span<uint32_t> pixels);
    // Nothing moves any more, `time` seconds in, until the board goes.
    [[nodiscard]] bool still(double time) const;
    // The paint and all else a wipe in progress needs let go; the board kept.
    void rest();

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

} // namespace board_wipe
