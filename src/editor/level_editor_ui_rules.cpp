// NOT ORIGINAL - the level editor shell's small rules (ours). See level_editor_ui_rules.h.

#include "editor/level_editor_ui_rules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

#include "base/core/checked_index.h"

namespace frontend::level_editor::ui_rules {

namespace {

constexpr float kPercent = 100.0F;

char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

// The editor's own lines (what its parts write: level_editor*, the shell, -edit's start, the import).
constexpr auto kEditorPrefixes = std::to_array<std::string_view>(
    {"level editor", "editor mode", "edit level", "import", "LevelEditor"});

bool editor_line(std::string_view line)
{
    return std::ranges::any_of(kEditorPrefixes, [line](std::string_view prefix) { return holds(line, prefix); });
}

} // namespace

LineKind line_kind(std::string_view line)
{
    if (line.find("ERROR") != std::string_view::npos) {
        return LineKind::kError;
    }
    if (line.find("WARNING") != std::string_view::npos) {
        return LineKind::kWarning;
    }
    return LineKind::kInfo;
}

bool log_shows(std::string_view line, const LogFilter& filter)
{
    if (static_cast<int>(line_kind(line)) < static_cast<int>(filter.least)) {
        return false;
    }
    if (filter.editor_only && !editor_line(line)) {
        return false;
    }
    return holds(line, filter.text);
}

bool holds(std::string_view name, std::string_view search)
{
    if (search.empty()) {
        return true;
    }
    if (search.size() > name.size()) {
        return false;
    }
    for (std::size_t at = 0; at + search.size() <= name.size(); ++at) {
        bool same = true;
        for (std::size_t i = 0; i < search.size(); ++i) {
            if (lower(core::at(name, at + i)) != lower(core::at(search, i))) {
                same = false;
                break;
            }
        }
        if (same) {
            return true;
        }
    }
    return false;
}

ListCut cut_list(std::size_t matching, std::size_t cap)
{
    const std::size_t shown = std::min(matching, cap);
    return {.shown = shown, .more = matching - shown};
}

std::string more_line(std::size_t more)
{
    if (more == 0) {
        return {};
    }
    return std::to_string(more) + " more - search to find them";
}

std::string escape_cell(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    return out;
}

std::string unescape_cell(std::string_view cell)
{
    std::string out;
    out.reserve(cell.size());
    for (std::size_t i = 0; i < cell.size(); ++i) {
        const char c = core::at(cell, i);
        if (c != '\\' || i + 1 == cell.size()) {
            out += c;
            continue;
        }
        const char next = core::at(cell, ++i);
        if (next == 't') {
            out += '\t';
        } else if (next == 'n') {
            out += '\n';
        } else if (next == '\\') {
            out += '\\';
        } else {
            out += '\\'; // (an escape this format doesn't have: kept as written)
            out += next;
        }
    }
    return out;
}

StringTable parse_table(std::string_view file, int* bad)
{
    StringTable table;
    int bad_lines = 0;
    // (a UTF-8 byte order mark at the start - an editor may write one - isn't part of the first text)
    if (file.starts_with("\xEF\xBB\xBF")) {
        file.remove_prefix(3);
    }
    while (!file.empty()) {
        const std::size_t end = file.find('\n');
        std::string_view line = file.substr(0, end);
        file = end == std::string_view::npos ? std::string_view{} : file.substr(end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::size_t tab = line.find('\t');
        if (tab == std::string_view::npos || tab == 0) {
            ++bad_lines;
            continue;
        }
        table.insert_or_assign(unescape_cell(line.substr(0, tab)), unescape_cell(line.substr(tab + 1)));
    }
    if (bad != nullptr) {
        *bad = bad_lines;
    }
    return table;
}

std::string_view look_up(const StringTable& table, std::string_view english)
{
    const auto it = table.find(english);
    if (it == table.end() || it->second.empty()) {
        return english;
    }
    return it->second;
}

namespace {

// A pattern in pieces: literal text (a "%%" in it the '%' it prints) and holes (a printf conversion: %s, %d, %.1f,
// %u, %zu, %08X...), in order.
struct Piece {
    std::string text; // (a literal's)
    bool hole = false;
};

// The length of the printf conversion at `at` (a '%'), 0 when there is none there ("%%" is no hole).
std::size_t conversion_length(std::string_view pattern, std::size_t at)
{
    std::size_t i = at + 1;
    const auto next_is = [&](std::string_view set) {
        return i < pattern.size() && set.find(core::at(pattern, i)) != std::string_view::npos;
    };
    while (next_is("-+ #0")) {
        ++i;
    }
    while (next_is("0123456789*")) {
        ++i;
    }
    if (next_is(".")) {
        ++i;
        while (next_is("0123456789*")) {
            ++i;
        }
    }
    while (next_is("hlzjtLqI")) {
        ++i;
    }
    if (!next_is("diouxXeEfFgGaAcsp")) {
        return 0;
    }
    return i + 1 - at;
}

std::vector<Piece> pieces_of(std::string_view pattern)
{
    std::vector<Piece> out(1);
    for (std::size_t at = 0; at < pattern.size();) {
        if (core::at(pattern, at) == '%' && at + 1 < pattern.size() && core::at(pattern, at + 1) == '%') {
            out.back().text += '%';
            at += 2;
            continue;
        }
        if (core::at(pattern, at) == '%') {
            if (const std::size_t length = conversion_length(pattern, at); length != 0) {
                out.push_back({.text = {}, .hole = true});
                out.emplace_back();
                at += length;
                continue;
            }
        }
        out.back().text += core::at(pattern, at);
        ++at;
    }
    return out;
}

// Whether a key is a pattern: a hole, and a letter in its text ("%s: %s" isn't one - it would fit any text).
bool has_hole(std::string_view pattern)
{
    const std::vector<Piece> pieces = pieces_of(pattern);
    return std::ranges::any_of(pieces, [](const Piece& piece) { return piece.hole; }) &&
           std::ranges::any_of(pieces, [](const Piece& piece) {
               return std::ranges::any_of(piece.text, [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
           });
}

// Whether `text` fits the pieces from `first` on (each hole any text, the shortest first), each hole's text in
// `parts`.
bool fits(const std::vector<Piece>& pieces, std::size_t first, std::string_view text, std::vector<std::string_view>* parts)
{
    if (first == pieces.size()) {
        return text.empty();
    }
    const Piece& piece = core::at(pieces, first);
    if (!piece.hole) {
        return text.starts_with(piece.text) && fits(pieces, first + 1, text.substr(piece.text.size()), parts);
    }
    for (std::size_t length = 0; length <= text.size(); ++length) {
        parts->push_back(text.substr(0, length));
        if (fits(pieces, first + 1, text.substr(length), parts)) {
            return true;
        }
        parts->pop_back();
    }
    return false;
}

} // namespace

std::vector<std::string> patterns_of(const StringTable& table)
{
    std::vector<std::string> out;
    for (const auto& [english, translation] : table) {
        if (!translation.empty() && has_hole(english)) {
            out.push_back(english);
        }
    }
    // (the longest first: "Placed %s copies" before "Placed %s")
    std::ranges::stable_sort(out, [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    return out;
}

std::string translate(const StringTable& table, const std::vector<std::string>& patterns, std::string_view text)
{
    if (const auto it = table.find(text); it != table.end()) {
        return it->second.empty() ? std::string(text) : it->second;
    }
    for (const std::string& pattern : patterns) {
        std::vector<std::string_view> parts;
        if (!fits(pieces_of(pattern), 0, text, &parts)) {
            continue;
        }
        // (the translation's holes filled in order, whatever their conversion; its "%%" a '%')
        std::string out;
        std::size_t part = 0;
        for (const Piece& piece : pieces_of(table.find(pattern)->second)) {
            if (!piece.hole) {
                out += piece.text;
            } else if (part < parts.size()) {
                out += core::at(parts, part++);
            }
        }
        return out;
    }
    return std::string(text);
}

std::string table_file_for(std::string_view code)
{
    const bool plain = code.size() >= 2 && code.size() <= 8 &&
                       std::ranges::all_of(code, [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_'; });
    return "editor_text_" + std::string(plain ? code : std::string_view("en")) + ".txt";
}

int progress_percent(const ImportProgress& progress)
{
    if (progress.steps <= 0) {
        return 0;
    }
    const int step = std::clamp(progress.step, 1, progress.steps);
    const float part = std::clamp(progress.part, 0.0F, 1.0F);
    const float done = (static_cast<float>(step - 1) + part) / static_cast<float>(progress.steps);
    return std::clamp(static_cast<int>(std::floor(done * kPercent)), 0, static_cast<int>(kPercent));
}

std::string progress_text(const ImportProgress& progress)
{
    if (progress.steps <= 0) {
        return {};
    }
    const int step = std::clamp(progress.step, 1, progress.steps);
    return "Step " + std::to_string(step) + " of " + std::to_string(progress.steps) + " - " +
           std::to_string(progress_percent(progress)) + "%";
}

} // namespace frontend::level_editor::ui_rules
