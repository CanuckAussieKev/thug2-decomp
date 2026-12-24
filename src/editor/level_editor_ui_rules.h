#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// NOT ORIGINAL - the level editor shell's small rules that need no game (ours; round EDUI): the Log panel's lines, a
// long list's search and its "more" line, the editor's string table and the import's progress figure. Kept apart from
// ImGui and the game so that thug2_editor_check (src/editor/check/ui_checks.cpp) can prove them.
namespace frontend::level_editor::ui_rules {

// --- the Log panel (level_editor_log_panel.h) ---

// What a log line is: an error ("ERROR" anywhere in it, as the game's own lines and the editor's say it), a warning
// ("WARNING"), or anything else.
enum class LineKind : uint8_t { kInfo, kWarning, kError };
LineKind line_kind(std::string_view line);
// Whether the Log panel shows `line`: its kind is at least `least` and it holds `filter` (letter case aside; an empty
// filter: every line). `editor_only`: only the editor's own lines (level editor, editor mode, edit level, import).
struct LogFilter {
    std::string_view text;
    LineKind least = LineKind::kInfo;
    bool editor_only = false;
};
bool log_shows(std::string_view line, const LogFilter& filter);

// --- a long list (the Triggers window's, the Log's) ---

// Whether `name` holds `search`, letter case aside (an empty search: every name).
bool holds(std::string_view name, std::string_view search);
// A list shown at most `cap` rows: of `matching` rows, how many are drawn and how many go on the "N more" line.
struct ListCut {
    std::size_t shown = 0;
    std::size_t more = 0;
};
ListCut cut_list(std::size_t matching, std::size_t cap);
// The "more" line's text ("12 more - search to find them"); empty when nothing is left out.
std::string more_line(std::size_t more);

// --- the editor's string table (level_editor_text.h) ---

// A language's table: the English text -> its translation. The file is UTF-8 text, a pair a line:
//   English text<TAB>translation
// Blank lines and lines starting with '#' are skipped; "\t" and "\n" inside a text are written \t and \n (a
// backslash itself \\). A line without a tab is skipped (counted in `bad`). A later line for the same English wins.
using StringTable = std::map<std::string, std::string, std::less<>>;
StringTable parse_table(std::string_view file, int* bad = nullptr);
// A text as it is written in a table file (the escapes above) and back.
std::string escape_cell(std::string_view text);
std::string unescape_cell(std::string_view cell);
// The translation of `english` (itself when the table has none or an empty one).
std::string_view look_up(const StringTable& table, std::string_view english);
// A text made at run time ("Placed bench01", "3 of 7"): the translation of the table's first pattern it fits - a key
// holding printf conversions (%s, %d, %.1f...: the format the text was made with), each standing for any text
// ("Placed %s" -> "Place %s"), the translation's conversions filled in the same order ("%%" a '%'); an exact key
// first. `patterns`: the table's keys that hold a conversion (patterns_of), longest first. Itself when nothing fits.
std::vector<std::string> patterns_of(const StringTable& table);
std::string translate(const StringTable& table, const std::vector<std::string>& patterns, std::string_view text);
// The table file for a language's code (game_config::language_code: "en", "fr", "de"... - [features] language= or the
// game's language): "editor_text_<code>.txt" ("en" for an empty or odd code). English's, editor_text_en.txt, is
// shipped: every text of the editor's, each its own translation - what a translator starts from; the English text is
// the key, so a text missing from a table shows in English.
std::string table_file_for(std::string_view code);

// --- the Import window's progress figure (level_editor_import.h) ---

// "Step 2 of 5 - 40%" from the steps done and the step's own part done (0..1); a whole percent, never past 100.
struct ImportProgress {
    int step = 0;   // (the step running, from 1)
    int steps = 0;  // (all of them)
    float part = 0; // (of the running step, 0..1)
};
int progress_percent(const ImportProgress& progress);
std::string progress_text(const ImportProgress& progress);

} // namespace frontend::level_editor::ui_rules
