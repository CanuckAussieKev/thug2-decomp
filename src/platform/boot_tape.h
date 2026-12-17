#pragma once

// NOT ORIGINAL - (round TAPESPLASH) what the start-up's animation shows (platform/boot_splash.h): a hand-labelled video
// tape - THUG2 & EXTRAS - comes off a stack with a tape for every game, the camera follows it into the video recorder
// and goes on into the television, whose picture - the name, on a worn tape - then fills the window until the menu is up.
// The room is painted once (GDI+); a frame is the camera's window on that painting, sampled a row at a time, with the
// television's picture and the tape's damage put in on the way (GDI+ itself is too slow to move a whole window's picture).
#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace boot_splash {

class TapeScene {
public:
    // Painted for a window this size; `display_font`: the name's face, a file (missing: Windows' own). GDI+ is up.
    TapeScene(int width, int height, const std::string& display_font);
    TapeScene(const TapeScene&) = delete;
    TapeScene& operator=(const TapeScene&) = delete;
    TapeScene(TapeScene&&) = delete;
    TapeScene& operator=(TapeScene&&) = delete;
    ~TapeScene();

    // The picture at `time` seconds (which only goes on) into `pixels`: the window's rows, top down, 0xRRGGBB.
    void draw(float time, std::span<uint32_t> pixels);
    // Whether the camera is at rest in the television at `time`: a tape's 30 pictures a second are enough from then on.
    [[nodiscard]] static bool at_rest(float time);

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

} // namespace boot_splash
