#pragma once

#include <cstddef>
#include <cstdint>
#include <array>

#include "base/core/api.h"
#include "base/core/layout_32bit.h"
#include "engine/memory/task_list.h"

// The main loop's task manager (frame_loop::Hub, the singleton 0x0044F260 creates). sys::Main hands it the engine's
// tasks and then runs its loop (MainLoop), which returns only when the game is quit or the loop is told to stop.
namespace frame_loop {

// The original's layout, as checked inside the class.
constexpr size_t kDisplayTasksOffset = 0x38;
constexpr size_t kSystemTasksOffset = 0x6C;
constexpr size_t kUnknownB8Offset = 0xA0;
constexpr size_t kProfileFramesOffset = 0xAC;
constexpr size_t kProfilingOffset = 0xB0;
constexpr size_t kHubBytes = 0xB4;

struct Hub {
    // The fields other code reads and sets.
    tasks::PileUp& logic_tasks() { return logic_tasks_; }
    [[nodiscard]] const tasks::PileUp& logic_tasks() const { return logic_tasks_; }
    tasks::PileUp& display_tasks() { return display_tasks_; }
    [[nodiscard]] const tasks::PileUp& display_tasks() const { return display_tasks_; }
    tasks::PileUp& system_tasks() { return system_tasks_; }
    [[nodiscard]] const tasks::PileUp& system_tasks() const { return system_tasks_; }

private:
    uint8_t is_finished_{0U}; // +0x00: (a bool) ends the loop after the current frame
    std::array<uint8_t, 3> pad01{};
    tasks::PileUp logic_tasks_;   // +0x04: a task list (0x00406C90 adds, 0x004070A0 runs)
    tasks::PileUp display_tasks_; // +0x38 (the original's +0x40; not run by the loop)
    tasks::PileUp system_tasks_;  // +0x6C (+0x7C): the module manager's and the input devices' tasks
    uint32_t unknownb8_{0};       // +0xA0 (+0xB8; cleared by the constructor, otherwise unused here)
    uint32_t unknownbc_{0};       // +0xA4 (+0xBC; the same)
    std::array<uint8_t, 0x04> padc0_{};
    int profile_frames_{}; // +0xAC (+0xC4): frames still to profile (announced, counted down)
    int profiling_{};      // +0xB0 (+0xC8): this frame is being profiled (passed to the task lists)

public:

    // 0x0044EDC0: the three task lists (0x00406E80 each), the +0xB8/+0xBC words and is_finished_ cleared.
    Hub();
    // 0x0044EE30: the task lists destroyed (0x004070E0), the last first (the members' destructors).
    ~Hub() = default;
    Hub(const Hub&) = delete;
    Hub& operator=(const Hub&) = delete;
    // 0x0044EE90 (also reached by the jump at 0x0044F250): after the device was lost (0x00786AB4), once
    // TestCooperativeLevel no longer says D3DERR_DEVICELOST: the default-pool objects released, the device Reset
    // and, if that worked, the objects made again and the flag cleared. (Doesn't use a manager.)
    static void reset_device_if_lost();
    // 0x0044F220 (ProfileTasks): profile the next `frames` frames.
    void profile_frames(int frames);
    // 0x0044F240 (ResetEngine): end the main loop after this frame (sys::Main then shuts down and starts again).
    void stop_loop();

    // 0x0044EEF0: the game's main loop - one frame per pass, at most 60 a second (QueryPerformanceCounter),
    // skipping the render of frames that run late, idling while the window is inactive and resetting the
    // device after it's lost. Returns when the game is quit (0x007D6A2C) or is_finished_ is set; is_finished_ is then put
    // back as it was on entry. PartyMod's letterbox per level is built in (render_frame_letterboxed).
    void get_main_loop();
private:
    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(Hub, logic_tasks_) == 0x04));
        static_assert(core::layout_32bit(offsetof(Hub, display_tasks_) == kDisplayTasksOffset));
        static_assert(core::layout_32bit(offsetof(Hub, system_tasks_) == kSystemTasksOffset));
        static_assert(core::layout_32bit(offsetof(Hub, unknownb8_) == kUnknownB8Offset));
        static_assert(core::layout_32bit(offsetof(Hub, profile_frames_) == kProfileFramesOffset));
        static_assert(core::layout_32bit(offsetof(Hub, profiling_) == kProfilingOffset));
    }
};
// (The task lists' heads are 8 bytes smaller than the original's: the offsets after the first moved. The logic tasks at
// +0x04 are read by byte offset elsewhere.)
static_assert(core::layout_32bit(sizeof(Hub) == kHubBytes));

// NOT ORIGINAL: the main loop's passes so far (ours: features that need the game up - the front end's input logic
// also runs in the early self-tests, on stand-in state - wait for the first).
THUG2_API uint32_t& frames_run();

// NOT ORIGINAL: the window's client area changed to `width` x `height` pixels (the editor mode's resizable window -
// platform/sdl_window.h): the back buffer made at that size by the next reset, asked for now (the device marked lost);
// the window's noted size, the 640x480 layout's factors and the screen copies follow it. A size under 16 pixels
// either way (minimised) is ignored.
struct BackBufferSize {
    int width{};
    int height{};
};
void request_back_buffer_size(BackBufferSize size);
// NOT ORIGINAL - (round CS) the display's settings changed while the game runs ([Graphics] msaa, AntiAliasing,
// anisotropy, the window's, the upscaler's - engine/config/settings_live.h): read again by the next frame's reset
// (render::Device::apply_display_settings), which makes the back buffer, its depth and the screen copies again at them
// and the swap chain for the window - the level, its meshes and textures, stay as they are.
void request_display_reset();
// NOT ORIGINAL (round RESUMELIVE) - the next frame is due a frame after now, however late the loop is, and drawn: after
// work that stops the loop as a pause does (a level change with no loading screen), the game goes on from where the
// picture stopped instead of running the frames missed undrawn.
void go_on_from_now();

// The singleton (0x00696D68, references 0x00696D6C). 0x0044F260: the first call with `create` makes it (0xCC
// bytes, zeroed, on the current heap), every call takes a reference and returns it (null if there is none).
Hub* create_manager(bool create);
// 0x0044F2B0: drops a reference; the last one destroys and frees the manager.
void release_manager();

// The frame's render (0x0048C330), then PartyMod's letterbox: on in the front end, off in a level (in place of
// the main loop's plain render call at 0x0044F1C0).
void render_frame_letterboxed();

// NOT ORIGINAL - (round FEHOME3) a frame drawn outside the loop, as a covered loop draws one (a render-only frame: the
// world as it is, no simulation, no step of the renderer's own) after the window's events and the backend's step for
// its views (render::Device::step_frame - what it culls by, a new scene's data): the start-up's first view
// (game/skate/resident_front_end.h), drawn before the loop's first frame.
void draw_frame_outside_loop();

} // namespace frame_loop
