// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor shell's rules (round EDUI;
// editor/level_editor_ui_rules.h), offline:
//   - the Log window's lines: errors and warnings told apart, the search letter case aside, the editor's own lines;
//   - a long list cut at its cap says how many it left out (the Triggers window stopped at 400 without a word), and a
//     search finds a row past the cap;
//   - the string table: read from its file (comments, blank lines, a line without a tab, the escapes, a byte order
//     mark), a text without a translation stays English, a label's ImGui id isn't translated, a text made at run time
//     matched against the %s patterns, the language's file name;
//   - the import's progress figure: the step and its percent, never past 100.
// Run from editor_check.cpp's main (ui_checks()).

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "editor/level_editor_ui_rules.h"

namespace {

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

namespace ui_rules = frontend::level_editor::ui_rules;

void check_log_lines()
{
    using ui_rules::LineKind;
    expect(ui_rules::line_kind("level editor: ERROR - Couldn't save: the folder is read-only") == LineKind::kError,
           "an ERROR line is an error");
    expect(ui_rules::line_kind("level editor: WARNING - mp spawn and team spawn share a key") == LineKind::kWarning,
           "a WARNING line is a warning");
    expect(ui_rules::line_kind("level editor: message - Saved") == LineKind::kInfo, "any other line is information");
    const ui_rules::LogFilter problems{.least = LineKind::kWarning};
    expect(!ui_rules::log_shows("level editor: message - Saved", problems), "Errors and warnings hides the rest");
    expect(ui_rules::log_shows("level editor: ERROR - x", problems), "... and shows errors");
    const ui_rules::LogFilter search{.text = "saved"};
    expect(ui_rules::log_shows("level editor: message - SAVED", search), "the search letter case aside");
    expect(!ui_rules::log_shows("level editor: message - Placed", search), "the search hides what doesn't hold it");
    const ui_rules::LogFilter editor{.editor_only = true};
    expect(ui_rules::log_shows("editor mode: the Start page is up", editor), "the editor mode's lines are the editor's");
    expect(ui_rules::log_shows("level import: converting 2 level(s)", editor), "the import's are too");
    expect(!ui_rules::log_shows("render: swapchain made (1280 x 720)", editor), "the renderer's aren't");
}

void check_long_list()
{
    // The Triggers window's list as it was: the first 400 drawn, the rest not drawn and not said (the "before").
    constexpr std::size_t kCap = 400;
    constexpr std::size_t kTriggers = 523;
    const ui_rules::ListCut cut = ui_rules::cut_list(kTriggers, kCap);
    expect(cut.shown == kCap && cut.more == kTriggers - kCap, "523 rows at a cap of 400: 400 drawn, 123 more");
    expect(ui_rules::more_line(cut.more) == "123 more - search to find them", "the more line says how many");
    expect(ui_rules::more_line(0).empty(), "no more line when nothing is left out");
    expect(ui_rules::cut_list(12, kCap).more == 0 && ui_rules::cut_list(12, kCap).shown == 12, "a short list whole");
    // A row past the cap found by the search: only the matching rows count.
    std::vector<std::string> names;
    for (std::size_t i = 0; i < kTriggers; ++i) {
        names.push_back("TRG_Ped_" + std::to_string(i));
    }
    names.emplace_back("TRG_Gap_Rooftop");
    std::size_t matching = 0;
    bool found = false;
    for (const std::string& name : names) {
        if (ui_rules::holds(name, "rooftop")) {
            ++matching;
            found = true;
        }
    }
    expect(found && ui_rules::cut_list(matching, kCap).shown == 1, "a trigger past the 400th found by the search");
    expect(ui_rules::holds("anything", ""), "an empty search holds everything");
    expect(!ui_rules::holds("ab", "abc"), "a longer search doesn't fit");
}

void check_string_table()
{
    int bad = -1;
    const std::string file = "\xEF\xBB\xBF# the editor's text in French\n"
                             "\n"
                             "Save\tEnregistrer\r\n"
                             "Couldn't save\tEnregistrement impossible\n"
                             "Placed %s\tPlace : %s\n"
                             "%s of %s\t%s sur %s\n"
                             "Two\\tcells\tDeux\\tcases\n"
                             "a line without a tab\n"
                             "Empty\t\n"
                             "Save\tSauvegarder\n";
    const ui_rules::StringTable table = ui_rules::parse_table(file, &bad);
    expect(bad == 1, "a line without a tab is skipped and counted");
    expect(ui_rules::look_up(table, "Save") == "Sauvegarder", "a later line for the same text wins");
    expect(ui_rules::look_up(table, "Couldn't save") == "Enregistrement impossible", "the byte order mark isn't in the key");
    expect(ui_rules::look_up(table, "Open Level...") == "Open Level...", "a text without a translation stays English");
    expect(ui_rules::look_up(table, "Empty") == "Empty", "an empty translation: English");
    expect(ui_rules::look_up(table, "Two\tcells") == "Deux\tcases", "the escapes read back");
    expect(!table.contains("# the editor's text in French"), "a comment line is no entry");
    const std::vector<std::string> patterns = ui_rules::patterns_of(table);
    expect(patterns.size() == 2, "the %s keys are the patterns");
    expect(ui_rules::translate(table, patterns, "Placed bench01") == "Place : bench01", "a made text fits its pattern");
    expect(ui_rules::translate(table, patterns, "3 of 7") == "3 sur 7", "two holes, in order");
    expect(ui_rules::translate(table, patterns, "Save") == "Sauvegarder", "an exact key before the patterns");
    expect(ui_rules::translate(table, patterns, "Deleted bench01") == "Deleted bench01", "nothing fits: English");
    // Any printf conversion is a hole (the texts are made from their formats); "%%" is a '%'; a key of holes and
    // punctuation only is no pattern (it would fit every text).
    const ui_rules::StringTable formats = ui_rules::parse_table("Step %d of %d - %d%%\tEtape %d sur %d - %d %%\n"
                                                                "Speed %.1f\tVitesse %.1f\n"
                                                                "%s: %s\t%s : %s\n");
    const std::vector<std::string> format_patterns = ui_rules::patterns_of(formats);
    expect(format_patterns.size() == 2, "%d and %.1f keys are patterns, \"%s: %s\" isn't");
    expect(ui_rules::translate(formats, format_patterns, "Step 2 of 5 - 40%") == "Etape 2 sur 5 - 40 %",
           "%d holes and a %% filled");
    expect(ui_rules::translate(formats, format_patterns, "Speed 2.5") == "Vitesse 2.5", "a %.1f hole");
    expect(ui_rules::translate(formats, format_patterns, "bench01: off") == "bench01: off",
           "a name and a word stay as they are");
    expect(ui_rules::escape_cell("a\\b\tc\nd") == "a\\\\b\\tc\\nd", "a cell written with its escapes");
    expect(ui_rules::unescape_cell(ui_rules::escape_cell("a\\b\tc\nd")) == "a\\b\tc\nd", "... and read back");
    expect(ui_rules::table_file_for("fr") == "editor_text_fr.txt", "the French table's file");
    expect(ui_rules::table_file_for("") == "editor_text_en.txt", "no language: English's");
    expect(ui_rules::table_file_for("..\\x") == "editor_text_en.txt", "an odd code never makes a path");
}

void check_progress()
{
    using ui_rules::ImportProgress;
    expect(ui_rules::progress_text({.step = 1, .steps = 2, .part = 0.5F}) == "Step 1 of 2 - 25%", "half the first of two");
    expect(ui_rules::progress_text({.step = 2, .steps = 2, .part = 0.0F}) == "Step 2 of 2 - 50%", "the second begun");
    expect(ui_rules::progress_percent({.step = 2, .steps = 2, .part = 3.0F}) == 100, "never past 100");
    expect(ui_rules::progress_percent({.step = 9, .steps = 2, .part = 1.0F}) == 100, "a step past the last: 100");
    expect(ui_rules::progress_text({}).empty(), "no steps: no figure");
}

} // namespace

int ui_checks()
{
    check_log_lines();
    check_long_list();
    check_string_table();
    check_progress();
    std::printf("ui checks: %d checked, %d failed\n", g_checked, g_failed);
    return g_failed;
}
