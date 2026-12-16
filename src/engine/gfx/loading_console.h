#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <array>

#include "base/core/format.h"

// NOT ORIGINAL - the loading console (ours, added at the user's request: "a console that shows what is currently
// loading, so we can differentiate between a hang and something still loading"; not the game's and not PartyMod's).
//
// While a loading screen is up, a small panel in its bottom-left corner (JetBrains Mono on a dark, half-transparent
// box - clear of the loading bar, which is centred) shows:
//   LOADING 12.3 s                    last activity 0.4 s ago
//   [the last lines of what is being loaded, oldest first, each with its time since the load began]
// The lines: files opened (FileLoad::unseal - archives, the data overlay, the data folder - by file name and size),
// files loaded whole (the PIP loader: from an archive, the cache or disk, with their size), .prx archives loaded,
// the script commands that load or build things (Load* / Add* scene and collision / Create* / Parse* / Init* /
// Preload*: scenes, collision, node arrays, QB files, assets, objects, the skater), the scripts called meanwhile
// whose names the game knows (the level's load script and what it calls), and the game log's own lines (thug2-decomp.log; not the data
// overlay's - its files are already there as opened). A line repeated (the same file opened again) counts up as
// "(xN)" instead of filling the panel.
//
// Hang or still loading: the loading screen is drawn by a multimedia timer (timeSetEvent, every 29 ms - 0x004B7400,
// its callback 0x004B6FF0 on winmm's timer thread), not by the loader: the loader never yields to it, and the main
// thread's frames don't run while it's up. So the panel keeps being drawn while the loader works - or is stuck:
// when nothing new has been loaded, "last activity N s ago" keeps counting, and after 10 s it turns orange ("no
// activity") - the last line is then what it's stuck on (or still busy with: a big file, a long script). Only if
// the picture itself stops (the timer thread blocked: the Direct3D device held by the main thread, the game
// crashed or deadlocked) is it frozen. A loading screen shown without a time (no loading bar - then the original
// draws it once and never again) gets a timer of ours that draws it with the panel (100 ms); one shown with
// `freeze` (the last frame kept: cutscenes, the start-up's first view, a return to the front end) gets none and no
// panel - by any timer or cover (panel_shown) -, as in the original.
//
// After the original's HideLoadingScreen the loading screen stays over the level's first frames until the level is
// ready (render_pc/load_cover.h): the main loop's frames draw the panel then, its lines go on (what those frames make),
// and the console ends when the level is shown ("the loading screen was up N s (M s of it the level's first frames)").
//
// Cost: a line is a few bytes copied into a fixed ring (64 lines, a lock held for the copy), only while a loading
// screen is up; the panel's text is laid out at most 10 times a second and the result drawn with each of the
// loading screen's frames (one draw call).
//
// thug2-decomp.ini [features] loading_console=0 turns it off (default 1): the loading screen exactly as the
// original's (the same timer, the same picture, no extra timer).
namespace script {
class Struct;
}

namespace gfx::loading_console {

// [features] loading_console (read once).
bool is_switched_on();
// Whether a loading screen is up and the console runs (lines are kept only then).
bool live_now();
// (round FEHOME3) Whether its panel is drawn: it runs and the last loading screen shown isn't a frame kept (`freeze` - the
// frame up before the load held: nothing is drawn over it, the panel neither - the start-up's first view, a return to
// the front end). Its lines are still kept (the log has them).
bool panel_shown();

// DisplayLoadingScreen (0x00490890's callers: the script command, the cutscene loader): a loading screen shown -
// `freeze`: the last frame kept, `blank`: black instead of the picture. Starts the console's clock (the first
// screen of a load; a screen shown again while one is up keeps it) and, unless frozen, its own drawing timer.
void screen_shown(bool freeze, bool blank);
// HideLoadingScreen (0x004908C0's callers): the original's screen gone - the console's own timer stopped, but its lines
// and clock go on while the loading screen stays over the level's first frames (render_pc/load_cover.h), drawn by them.
void screen_hidden();
// (round LS) The level shown - the cover over its first frames lifted (or none was needed): the console stopped, the load's
// time logged. Nothing unless screen_hidden came first.
void level_shown();

// A line for the panel, as it is (cut to kLineWidth characters). Nothing while not Active.
void note_text(const char* text);
// A file: `what` ("open", "load"...), the file's name without its folder, its size if known (< 0: not known).
void note_file(const char* what, const char* path, long long size);
// A script command or script being run (by checksum; only the interesting ones are kept - see above), with what it
// loads or makes if its parameters say (an unnamed string, scene= / file= / name=...).
void note_script_call(uint32_t name, bool cfunction, script::Struct* params);
// A line of the game log (thug2-decomp.log), filtered.
void note_log_line(const char* line);

// The panel is the graphics backend's (loading_console_panel.h: its font, its layout, its timer, its drawing over the
// loading screen); these are its ends, called at screen_shown / screen_hidden's points. app/ installs them at start-up
// (install_panel), before any loading screen.
struct PanelHooks {
    void (*prepare)();                       // the font made (once: the first loading screen)
    void (*restart_layout)();                // a new load: the panel laid out again on its first frame
    void (*start)(bool freeze, bool blank);  // drawn by its own timer unless `freeze`
    void (*stop)();                          // the timer stopped
};
void install_panel(const PanelHooks& hooks);

// The clock the lines are timed by (seconds, the performance counter).
double get_now();
// The newest `line_count` lines (Ring::final_one), when the load began and the last line's time - taken together.
struct Snapshot {
    std::vector<std::string> lines;
    double started = 0.0;
    double last_activity = 0.0;
};
Snapshot take_snapshot(size_t line_count);

// --- pure helpers, for the self-test ---
constexpr size_t kLineWidth = 96;
constexpr size_t kRingLines = 64;

// A line for the panel (printf-style; cut to kLineWidth characters). Nothing while not Active.
template <typename... Args>
void get_note(text::FormatFor<Args...> format, Args... args)
{
    if (!live_now()) {
        return;
    }
    std::array<char, kLineWidth> line{};
    text::format_to(line, format, args...);
    note_text(line.data());
}
// "name.ext" of "folder\\sub/name.ext".
const char* get_file_name(const char* path);
// "512 B", "12.3 KB", "4.5 MB".
std::string size_text(long long bytes);
// Whether a script command's name is one the panel shows.
bool interesting_command(const char* name);
// Whether a log line is one the panel shows.
bool interesting_log_line(const char* line);

// The ring of lines (the console's own state, also used by the self-test on a separate instance).
struct Ring {
    struct Seg {
        std::array<char, kLineWidth> text;
        double time;     // seconds since the load began
        unsigned repeat; // the same text again: 1 = once
    };
    // The fields other code reads and sets.
    void set_count(unsigned value) { count = value; }

private:
    std::array<Seg, kRingLines> lines{};
    unsigned count = 0; // lines ever added

public:
    // Add `text` at `time`; the same text as the newest line counts that one up instead.
    void append_one(const char* text, double time);
    // The newest `n` lines' text ("[  1.2] text (x3)"), oldest first.
    [[nodiscard]] std::vector<std::string> final_one(size_t line_count) const;
};

} // namespace gfx::loading_console
