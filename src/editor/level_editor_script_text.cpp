// NOT ORIGINAL - the Script panel's parts that need no game and no UI (level_editor_script_text.h).

#include "editor/level_editor_script_text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "base/core/checked_index.h"
#include "editor/level_editor_script_rules.h"

namespace frontend::level_editor::script_text {

namespace {

constexpr char32_t kReplacement = 0xFFFD;
constexpr char32_t kFirstNonAscii = 0x80;

bool is_space(char32_t c) { return c == U' ' || c == U'\t' || c == U'\r' || c == U'\n'; }
bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool is_word_start(char32_t c)
{
    return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || c == U'_' || c == U'$' || c >= kFirstNonAscii;
}

const std::set<std::string>& keywords()
{
    static const std::set<std::string> kKeywords = {
        "as",     "async",  "await",     "break",  "case",   "catch", "class",     "const",  "continue", "default",
        "delete", "do",     "else",      "export", "extends", "false", "finally",  "for",    "from",     "function",
        "if",     "import", "in",        "instanceof", "interface", "let", "new",   "null",   "of",       "return",
        "switch", "this",   "throw",     "true",   "try",    "type",  "typeof",    "undefined", "var",   "void",
        "while",  "yield",
    };
    return kKeywords;
}

// The length of a quoted run from rest[0] (its opening quote) to its closing one, escapes skipped; `closed`: the
// closing one was there (else it runs to the end).
std::size_t quoted(std::u32string_view rest, bool* closed)
{
    const char32_t quote = rest.front();
    std::size_t i = 1;
    while (i < rest.size()) {
        const char32_t c = rest.at(i);
        if (c == U'\\') {
            i += 2;
            continue;
        }
        ++i;
        if (c == quote) {
            *closed = true;
            return i;
        }
    }
    *closed = false;
    return rest.size();
}

// A /* comment from rest[0]: up to its */ (closed) or the end.
std::size_t block_comment(std::u32string_view rest, bool* closed)
{
    const std::size_t end = rest.find(U"*/", 2);
    *closed = end != std::u32string_view::npos;
    return *closed ? end + 2 : rest.size();
}

std::size_t word_end(std::u32string_view text, std::size_t from)
{
    while (from < text.size() && is_word_char(text.at(from))) {
        ++from;
    }
    return from;
}

std::string trimmed(std::string_view text)
{
    const std::size_t from = text.find_first_not_of(" \t\r\n");
    if (from == std::string_view::npos) {
        return {};
    }
    const std::size_t to = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(from, to - from + 1));
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool is_identifier(std::string_view name)
{
    const std::u32string text = to_u32(name);
    return !text.empty() && is_word_start(text.front()) && std::ranges::all_of(text, is_word_char);
}

// --- the file read as code: strings, comments and templates skipped -------------------------------------------------

// A `const { ... } = cmd;` statement: where its braces are (bytes) and what it binds.
struct Binding {
    std::size_t at = 0; // the `const`
    std::size_t open = 0, close = 0;
    std::vector<std::string> names;
};

// The byte after a string / template / comment starting at `at`, or `at` when none starts there.
std::size_t skip_non_code(std::string_view text, std::size_t at)
{
    const char c = text.at(at);
    if (c == '"' || c == '\'' || c == '`') {
        std::size_t i = at + 1;
        while (i < text.size() && text.at(i) != c && (c == '`' || text.at(i) != '\n')) {
            i += text.at(i) == '\\' ? 2 : 1;
        }
        return std::min(text.size(), i + 1);
    }
    if (c == '/' && at + 1 < text.size() && text.at(at + 1) == '/') {
        const std::size_t end = text.find('\n', at);
        return end == std::string_view::npos ? text.size() : end;
    }
    if (c == '/' && at + 1 < text.size() && text.at(at + 1) == '*') {
        const std::size_t end = text.find("*/", at + 2);
        return end == std::string_view::npos ? text.size() : end + 2;
    }
    return at;
}

bool ascii_word_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$'; }

std::size_t skip_spaces(std::string_view text, std::size_t at)
{
    while (at < text.size() && std::isspace(static_cast<unsigned char>(text.at(at))) != 0) {
        ++at;
    }
    return at;
}

// Whether the word `word` is at `at` (not part of a longer one).
bool word_at(std::string_view text, std::size_t at, std::string_view word)
{
    return text.substr(at, word.size()) == word && (at + word.size() >= text.size() || !ascii_word_char(text.at(at + word.size())));
}

std::vector<Binding> find_bindings(std::string_view text)
{
    std::vector<Binding> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t skipped = skip_non_code(text, at);
        if (skipped != at) {
            at = skipped;
            continue;
        }
        const bool starts_word = at == 0 || !ascii_word_char(text.at(at - 1));
        if (!starts_word || !word_at(text, at, "const")) {
            ++at;
            continue;
        }
        Binding binding;
        binding.at = at;
        std::size_t i = skip_spaces(text, at + 5);
        if (i >= text.size() || text.at(i) != '{') {
            at += 5;
            continue;
        }
        binding.open = i;
        const std::size_t close = text.find('}', i);
        if (close == std::string_view::npos) {
            break;
        }
        binding.close = close;
        i = skip_spaces(text, close + 1);
        if (i >= text.size() || text.at(i) != '=') {
            at = close + 1;
            continue;
        }
        i = skip_spaces(text, i + 1);
        if (!word_at(text, i, "cmd")) {
            at = close + 1;
            continue;
        }
        std::string_view inside = text.substr(binding.open + 1, close - binding.open - 1);
        while (!inside.empty()) {
            const std::size_t comma = inside.find(',');
            std::string name = trimmed(inside.substr(0, comma));
            if (const std::size_t colon = name.find(':'); colon != std::string::npos) {
                name = trimmed(std::string_view(name).substr(colon + 1));
            }
            if (is_identifier(name)) {
                binding.names.push_back(name);
            }
            inside = comma == std::string_view::npos ? std::string_view() : inside.substr(comma + 1);
        }
        out.push_back(binding);
        at = i + 3;
    }
    return out;
}

// A byte offset as a line and column.
std::pair<int, int> position_of(std::string_view text, std::size_t offset)
{
    int line = 0;
    std::size_t line_start = 0;
    for (std::size_t i = 0; i < offset && i < text.size(); ++i) {
        if (text.at(i) == '\n') {
            ++line;
            line_start = i + 1;
        }
    }
    int column = 0;
    for (std::size_t i = line_start; i < offset && i < text.size(); ++i) {
        column += (static_cast<unsigned char>(text.at(i)) & 0xC0U) != 0x80U ? 1 : 0;
    }
    return {line, column};
}

// A line and column as a byte offset (past the text's end: its end; past a line's end: that line's end).
std::size_t offset_of(std::string_view text, int line, int column)
{
    std::size_t at = 0;
    for (int k = 0; k < line; ++k) {
        const std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            return text.size();
        }
        at = end + 1;
    }
    for (int k = 0; k < column && at < text.size() && text.at(at) != '\n'; ++k) {
        ++at;
        while (at < text.size() && (static_cast<unsigned char>(text.at(at)) & 0xC0U) == 0x80U) {
            ++at;
        }
    }
    return at;
}

std::vector<std::string_view> lines_of(std::string_view text)
{
    std::vector<std::string_view> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        const std::size_t stop = end == std::string_view::npos ? text.size() : end + 1;
        out.push_back(text.substr(at, stop - at));
        at = stop;
    }
    return out;
}

} // namespace

bool is_word_char(char32_t c) { return is_word_start(c) || is_digit(c); }

std::u32string to_u32(std::string_view utf8)
{
    std::u32string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<unsigned char>(utf8.at(i));
        int more = 0;
        char32_t c = 0;
        if (lead < 0x80U) {
            c = lead;
        } else if ((lead & 0xE0U) == 0xC0U) {
            c = lead & 0x1FU;
            more = 1;
        } else if ((lead & 0xF0U) == 0xE0U) {
            c = lead & 0x0FU;
            more = 2;
        } else if ((lead & 0xF8U) == 0xF0U) {
            c = lead & 0x07U;
            more = 3;
        } else {
            out.push_back(kReplacement);
            ++i;
            continue;
        }
        ++i;
        bool ok = true;
        for (int k = 0; k < more; ++k, ++i) {
            if (i >= utf8.size() || (static_cast<unsigned char>(utf8.at(i)) & 0xC0U) != 0x80U) {
                ok = false;
                break;
            }
            c = (c << 6U) | (static_cast<unsigned char>(utf8.at(i)) & 0x3FU);
        }
        out.push_back(ok ? c : kReplacement);
    }
    return out;
}

std::string to_utf8(std::u32string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char32_t c : text) {
        if (c < 0x80U) {
            out += static_cast<char>(c);
        } else if (c < 0x800U) {
            out += static_cast<char>(0xC0U | (c >> 6U));
            out += static_cast<char>(0x80U | (c & 0x3FU));
        } else if (c < 0x10000U) {
            out += static_cast<char>(0xE0U | (c >> 12U));
            out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80U | (c & 0x3FU));
        } else {
            out += static_cast<char>(0xF0U | (c >> 18U));
            out += static_cast<char>(0x80U | ((c >> 12U) & 0x3FU));
            out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
            out += static_cast<char>(0x80U | (c & 0x3FU));
        }
    }
    return out;
}

namespace {

// (round QEDIT) NeverScript's keywords (its lexer's, case as it is - docs/q-editing.md), the words coloured so. The
// TextMate grammar (tools/vscode-neverscript/syntaxes/neverscript.tmLanguage.json) has the same list.
const std::set<std::string>& q_keywords()
{
    static const std::set<std::string> kKeywords = {"script", "if",     "else",    "while",       "Begin",  "Repeat",
                                                    "break",  "return", "switch",  "case",        "default", "endswitch",
                                                    "random", "random2", "random3", "randomrange", "and",    "or",
                                                    "__register_checksums__"};
    return kKeywords;
}

// The words after which a statement's command comes: `if Cmd`, `else if`, `! Cmd`, `{ Cmd`, `obj:Cmd`.
bool q_command_follows(std::string_view token)
{
    return token == "if" || token == "else" || token == "!" || token == ":"; // (not `{`: a structure's first name is a value)
}

// Q's next token (the rules the grammar's are): // and /* */ comments; "..." and %"..." strings; numbers (and #hex
// checksums); <name> and <...> parameters; `escaped` names; keywords; a statement's command (its first word, the word
// after if / else / ! / obj:) - a script of the file in its own colour; `script <name>`'s name; a name in a value's place -
// a node of the level, a script of the file, else a plain name; everything else punctuation.
std::size_t q_next_token(std::u32string_view rest, const Words& words, Context* context, Tok* tok)
{
    const char32_t c = rest.front();
    const char32_t after = rest.size() > 1 ? rest.at(1) : U'\0';
    const Context was = *context;
    *context = was;
    context->q_seen = true;
    context->q_command_next = false;
    context->script_step = 0;
    bool closed = false;
    if (is_space(c)) {
        std::size_t n = 1;
        while (n < rest.size() && is_space(rest.at(n))) {
            ++n;
        }
        *tok = Tok::kSpace;
        *context = was; // (spaces change nothing - but a '-' after one starts a number: `<x> -1`, as NeverScript reads it)
        context->q_value_ended = false;
        return n;
    }
    if (c == U'/' && after == U'/') {
        *tok = Tok::kComment;
        *context = was;
        return rest.size();
    }
    if (c == U'/' && after == U'*') {
        *tok = Tok::kComment;
        *context = was;
        return block_comment(rest, &closed);
    }
    if (c == U'"' || (c == U'%' && after == U'"')) {
        *tok = Tok::kString;
        return c == U'%' ? 1 + quoted(rest.substr(1), &closed) : quoted(rest, &closed);
    }
    if (c == U'#' && after != U'\0' && std::u32string_view(U"0123456789abcdefABCDEF").find(after) != std::u32string_view::npos) {
        std::size_t n = 1;
        while (n < rest.size() && is_word_char(rest.at(n))) {
            ++n;
        }
        *tok = Tok::kNumber;
        return n;
    }
    if (is_digit(c) || (c == U'-' && is_digit(after) && !was.q_value_ended) || (c == U'.' && is_digit(after))) {
        std::size_t n = 1;
        while (n < rest.size() && (is_word_char(rest.at(n)) || rest.at(n) == U'.')) {
            ++n;
        }
        *tok = Tok::kNumber;
        context->q_value_ended = true;
        return n;
    }
    if (c == U'<') {
        // <name> / <...>: a parameter (else the operator)
        std::size_t n = 1;
        while (n < rest.size() && (is_word_char(rest.at(n)) || rest.at(n) == U'.')) {
            ++n;
        }
        if (n > 1 && n < rest.size() && rest.at(n) == U'>') {
            *tok = Tok::kIdentifier;
            context->q_value_ended = true;
            return n + 1;
        }
        *tok = Tok::kPunct;
        context->q_value_ended = false;
        return 1;
    }
    std::size_t n = 0;
    std::string word;
    if (c == U'`') {
        const std::size_t close = rest.find(U'`', 1);
        n = close == std::u32string_view::npos ? rest.size() : close + 1;
        word = to_utf8(rest.substr(1, close == std::u32string_view::npos ? std::u32string_view::npos : close - 1));
    } else if (is_word_start(c)) {
        n = word_end(rest, 1);
        word = to_utf8(rest.substr(0, n));
    }
    if (n > 0) {
        context->q_value_ended = true;
        if (c != U'`' && q_keywords().contains(word)) {
            *tok = Tok::kKeyword;
            context->script_step = word == "script" ? 1 : 0;
            context->q_command_next = q_command_follows(word);
            context->q_value_ended = false;
            return n;
        }
        if (was.script_step == 1) {
            *tok = Tok::kScriptName;
            return n;
        }
        const std::string key = lower(word);
        // (a word followed by '=': a field's name, never a command)
        std::size_t next = n;
        while (next < rest.size() && (rest.at(next) == U' ' || rest.at(next) == U'\t')) {
            ++next;
        }
        const bool field = next < rest.size() && rest.at(next) == U'=';
        const bool object = next < rest.size() && rest.at(next) == U':';
        if (!field && !object && (!was.q_seen || was.q_command_next)) {
            *tok = words.scripts.contains(key) ? Tok::kScriptName : Tok::kCommand;
            return n;
        }
        if (field) {
            *tok = Tok::kIdentifier;
            return n;
        }
        *tok = words.nodes.contains(key) ? Tok::kNodeName : words.scripts.contains(key) ? Tok::kScriptName : Tok::kIdentifier;
        return n;
    }
    *tok = Tok::kPunct;
    const std::u32string piece(1, c);
    context->q_command_next = q_command_follows(to_utf8(piece));
    context->q_value_ended = c == U')' || c == U']' || c == U'}';
    return 1;
}

} // namespace

std::size_t next_token(std::u32string_view rest, const Words& words, Context* context, Tok* tok, Lang lang)
{
    if (rest.empty()) {
        *tok = Tok::kSpace;
        return 0;
    }
    if (lang == Lang::kQ) {
        return q_next_token(rest, words, context, tok);
    }
    const char32_t c = rest.front();
    const char32_t after = rest.size() > 1 ? rest.at(1) : U'\0';
    const Context was = *context;
    *context = {};
    if (is_space(c)) {
        std::size_t n = 1;
        while (n < rest.size() && is_space(rest.at(n))) {
            ++n;
        }
        *tok = Tok::kSpace;
        *context = was; // (spaces change nothing)
        return n;
    }
    bool closed = false;
    if (c == U'/' && after == U'/') {
        *tok = Tok::kComment;
        return rest.size();
    }
    if (c == U'/' && after == U'*') {
        *tok = Tok::kComment;
        return block_comment(rest, &closed);
    }
    if (c == U'`') {
        *tok = Tok::kTemplate;
        return quoted(rest, &closed);
    }
    if (c == U'"' || c == U'\'') {
        *tok = was.script_step == 2 ? Tok::kScriptName : Tok::kString;
        return quoted(rest, &closed);
    }
    if (is_digit(c) || (c == U'.' && is_digit(after))) {
        std::size_t n = 1;
        while (n < rest.size() && (is_word_char(rest.at(n)) || rest.at(n) == U'.')) {
            ++n;
        }
        *tok = Tok::kNumber;
        return n;
    }
    if (is_word_start(c)) {
        const std::size_t n = word_end(rest, 1);
        const std::string word = to_utf8(rest.substr(0, n));
        if (word == "N" && !was.after_dot && n + 1 < rest.size() && rest.at(n) == U'.' && is_word_start(rest.at(n + 1))) {
            *tok = Tok::kNodeName;
            return word_end(rest, n + 1);
        }
        if ((word == "function" || word == "yield") && n < rest.size() && rest.at(n) == U'*') {
            *tok = Tok::kKeyword;
            return n + 1;
        }
        if (was.after_dot) {
            *tok = words.commands.contains(word) ? Tok::kCommand : Tok::kIdentifier;
            return n;
        }
        if (keywords().contains(word)) {
            *tok = Tok::kKeyword;
            return n;
        }
        *tok = words.bound.contains(word) ? Tok::kCommand : Tok::kIdentifier;
        context->script_step = word == "script" ? 1 : 0;
        return n;
    }
    *tok = Tok::kPunct;
    context->script_step = c == U'(' && was.script_step == 1 ? 2 : 0;
    context->after_dot = c == U'.';
    return 1;
}

std::vector<Span> colour_line(std::string_view utf8, const Words& words, LineState* state, Lang lang)
{
    const std::u32string line = to_u32(utf8);
    std::vector<Span> out;
    std::size_t at = 0;
    bool closed = false;
    if (*state == LineState::kBlockComment) {
        const std::size_t end = line.find(U"*/");
        at = end == std::u32string::npos ? line.size() : end + 2;
        *state = end == std::u32string::npos ? LineState::kBlockComment : LineState::kCode;
        out.push_back({.from = 0, .length = at, .tok = Tok::kComment});
    } else if (*state == LineState::kTemplate) {
        // (the template's rest: a ` with the one before it standing for itself)
        std::u32string probe = U"`" + line;
        const std::size_t n = quoted(probe, &closed) - 1;
        at = n;
        *state = closed ? LineState::kCode : LineState::kTemplate;
        out.push_back({.from = 0, .length = at, .tok = Tok::kTemplate});
    }
    Context context;
    while (at < line.size()) {
        Tok tok = Tok::kSpace;
        const std::u32string_view rest = std::u32string_view(line).substr(at);
        const std::size_t n = std::max<std::size_t>(1, next_token(rest, words, &context, &tok, lang));
        if (tok == Tok::kComment && rest.substr(0, 2) == U"/*") {
            block_comment(rest, &closed);
            if (!closed) {
                *state = LineState::kBlockComment;
            }
        } else if (tok == Tok::kTemplate) {
            quoted(rest, &closed);
            if (!closed) {
                *state = LineState::kTemplate;
            }
        }
        out.push_back({.from = at, .length = n, .tok = tok});
        at += n;
    }
    return out;
}

std::set<std::string> bound_names(std::string_view text)
{
    std::set<std::string> out;
    for (const Binding& binding : find_bindings(text)) {
        out.insert(binding.names.begin(), binding.names.end());
    }
    return out;
}

namespace {

// Whether the text at `offset` is inside one of the editor's regions.
bool in_a_region(std::string_view text, const std::vector<script_rules::FileRegion>& regions, std::size_t offset)
{
    const int line = position_of(text, offset).first + 1;
    return std::ranges::any_of(regions, [&](const script_rules::FileRegion& region) {
        return line >= region.begin_line && line <= region.end_line;
    });
}

} // namespace

std::set<std::string> own_bound_names(std::string_view text)
{
    const std::vector<script_rules::FileRegion> regions = script_rules::file_regions(std::string(text));
    std::set<std::string> out;
    for (const Binding& binding : find_bindings(text)) {
        if (!in_a_region(text, regions, binding.at)) {
            out.insert(binding.names.begin(), binding.names.end());
        }
    }
    return out;
}

bool add_binding(std::string_view text, const std::string& name, Edit* edit)
{
    if (!is_identifier(name) || own_bound_names(text).contains(name)) {
        return false;
    }
    const std::vector<script_rules::FileRegion> regions = script_rules::file_regions(std::string(text));
    auto in_region = [&](std::size_t offset) { return in_a_region(text, regions, offset); };
    for (const Binding& binding : find_bindings(text)) {
        if (in_region(binding.at)) {
            continue;
        }
        const std::string_view inside = text.substr(binding.open + 1, binding.close - binding.open - 1);
        const std::size_t last = inside.find_last_not_of(" \t\r\n");
        if (last == std::string_view::npos) {
            const auto [line, column] = position_of(text, binding.open + 1);
            const auto [end_line, end_column] = position_of(text, binding.close);
            *edit = {.line = line, .column = column, .end_line = end_line, .end_column = end_column, .text = " " + name + " "};
            return true;
        }
        const std::size_t at = binding.open + 1 + last + 1;
        const auto [line, column] = position_of(text, at);
        *edit = {.line = line, .column = column, .end_line = line, .end_column = column,
                 .text = (inside.at(last) == ',' ? " " : ", ") + name};
        return true;
    }
    // None of the file's own: a line after the import (or at the top).
    const std::vector<std::string_view> lines = lines_of(text);
    int after = 0;
    std::size_t offset = 0;
    for (std::size_t k = 0; k < lines.size(); ++k) {
        const std::string_view line = core::at(lines, k);
        if (line.starts_with("import ") && line.find("from \"qb\"") != std::string_view::npos && !in_region(offset)) {
            after = static_cast<int>(k) + 1;
            break;
        }
        offset += line.size();
    }
    *edit = {.line = after, .column = 0, .end_line = after, .end_column = 0, .text = "const { " + name + " } = cmd;\n"};
    return true;
}

std::string apply_edit(std::string_view text, const Edit& edit)
{
    const std::size_t from = offset_of(text, edit.line, edit.column);
    const std::size_t to = std::max(from, offset_of(text, edit.end_line, edit.end_column));
    std::string out(text.substr(0, from));
    out += edit.text;
    out += text.substr(to);
    return out;
}

Typed typed_at(std::string_view line_utf8, int column, Lang lang)
{
    const std::u32string line = to_u32(line_utf8);
    const std::size_t col = std::min<std::size_t>(line.size(), static_cast<std::size_t>(std::max(column, 0)));
    // (inside a string, a comment or a template: nothing to complete)
    LineState state = LineState::kCode;
    for (const Span& span : colour_line(line_utf8, {}, &state, lang)) {
        const bool text_like = span.tok == Tok::kString || span.tok == Tok::kScriptName || span.tok == Tok::kTemplate ||
                               span.tok == Tok::kComment;
        if (!text_like || col <= span.from) {
            continue;
        }
        const std::u32string_view piece = std::u32string_view(line).substr(span.from, span.length);
        bool open = span.tok == Tok::kComment && piece.substr(0, 2) == U"//";
        if (span.tok == Tok::kComment && !open) {
            open = piece.size() < 4 || piece.substr(piece.size() - 2) != U"*/";
        } else if (span.tok != Tok::kComment) {
            open = piece.size() < 2 || piece.back() != piece.front() || piece.at(piece.size() - 2) == U'\\';
        }
        if (col < span.from + span.length || open) {
            return {};
        }
    }
    std::size_t start = col;
    while (start > 0 && is_word_char(line.at(start - 1))) {
        --start;
    }
    if (start < col && !is_word_start(line.at(start))) {
        return {}; // (a number)
    }
    Typed typed;
    typed.start = static_cast<int>(start);
    typed.prefix = to_utf8(std::u32string_view(line).substr(start, col - start));
    if (lang == Lang::kQ) {
        // (round QEDIT) Q: <name> a parameter, #hex a checksum - nothing; after `obj:` a member function; after `=` a
        // value (the level's nodes, the file's scripts); after `script` a new script's name - nothing; else a command
        // (a call's field: the help's call_at makes it one)
        if (start > 0 && (line.at(start - 1) == U'<' || line.at(start - 1) == U'#' || line.at(start - 1) == U'`')) {
            return {};
        }
        std::size_t before = start;
        while (before > 0 && (line.at(before - 1) == U' ' || line.at(before - 1) == U'\t')) {
            --before;
        }
        const char32_t lead = before > 0 ? line.at(before - 1) : U'\0';
        if (lead == U':' && before == start) {
            typed.where = Where::kMember;
        } else if (lead == U'=') {
            typed.where = Where::kNode;
        } else {
            std::size_t word = before;
            while (word > 0 && is_word_char(line.at(word - 1))) {
                --word;
            }
            const std::string previous = to_utf8(std::u32string_view(line).substr(word, before - word));
            typed.where = previous == "script" ? Where::kNone : Where::kCommand;
        }
        return typed;
    }
    if (start > 0 && line.at(start - 1) == U'.') {
        const std::size_t dot = start - 1;
        if (dot > 0 && line.at(dot - 1) == U')') {
            typed.where = Where::kMember;
            return typed;
        }
        std::size_t word = dot;
        while (word > 0 && is_word_char(line.at(word - 1))) {
            --word;
        }
        const std::string before = to_utf8(std::u32string_view(line).substr(word, dot - word));
        const bool alone = word == 0 || line.at(word - 1) != U'.';
        if (alone && before == "N") {
            typed.where = Where::kNode;
        } else if (alone && before == "cmd") {
            typed.where = Where::kMember;
        }
        return typed;
    }
    typed.where = Where::kCommand;
    return typed;
}

std::vector<Item> complete(const Typed& typed, const Sources& sources, std::size_t limit)
{
    // (a keyword typed - yield, const, return... - is no name to complete: the list stays shut, so Enter after it is
    // a new line - VS Code's list would show the keyword itself)
    if (typed.where == Where::kCommand && (sources.lang == Lang::kQ ? q_keywords() : keywords()).contains(typed.prefix)) {
        return {};
    }
    struct Pool {
        const std::vector<std::string>* names;
        ItemKind kind;
    };
    std::vector<Pool> pools;
    switch (typed.where) {
    case Where::kNone:
    case Where::kField: // (a call's fields: script_assist::complete_fields)
        return {};
    case Where::kCommand:
        pools = {{.names = &sources.scripts, .kind = ItemKind::kScript},
                 {.names = &sources.commands, .kind = ItemKind::kCommand},
                 {.names = &sources.game_scripts, .kind = ItemKind::kScript}};
        break;
    case Where::kMember:
        pools = {{.names = &sources.commands, .kind = ItemKind::kCommand}};
        break;
    case Where::kNode:
        pools = {{.names = &sources.nodes, .kind = ItemKind::kNode}, {.names = &sources.scripts, .kind = ItemKind::kScript}};
        break;
    }
    const std::string prefix = lower(typed.prefix);
    struct Ranked {
        int rank = 0;
        std::size_t pool = 0;
        std::string key;
        Item item;
    };
    std::vector<Ranked> found;
    std::set<std::string> seen;
    for (std::size_t p = 0; p < pools.size(); ++p) {
        for (const std::string& name : *core::at(pools, p).names) {
            if (name.empty() || !seen.insert(name).second) {
                continue;
            }
            const std::string key = lower(name);
            int rank = 0;
            if (name.starts_with(typed.prefix)) {
                rank = 0;
            } else if (key.starts_with(prefix)) {
                rank = 1;
            } else if (key.find(prefix) != std::string::npos) {
                rank = 2;
            } else {
                continue;
            }
            Item item;
            item.label = name;
            item.kind = core::at(pools, p).kind;
            item.needs_binding = sources.binds && typed.where == Where::kCommand && !sources.bound.contains(name);
            if (item.kind != ItemKind::kNode && sources.hints != nullptr) {
                auto hint = sources.hints->find(name);
                if (hint == sources.hints->end()) {
                    hint = sources.hints->find(key);
                }
                if (hint != sources.hints->end()) {
                    item.hint = hint->second;
                }
            }
            found.push_back({.rank = rank, .pool = p, .key = key, .item = item});
        }
    }
    std::ranges::sort(found, [](const Ranked& a, const Ranked& b) {
        return std::tie(a.rank, a.pool, a.key) < std::tie(b.rank, b.pool, b.key);
    });
    std::vector<Item> out;
    for (const Ranked& ranked : found) {
        if (out.size() >= limit) {
            break;
        }
        out.push_back(ranked.item);
    }
    return out;
}

std::map<std::string, std::string> parse_command_hints(std::string_view dts)
{
    std::map<std::string, std::string> out;
    constexpr std::string_view kLead = "export declare function ";
    constexpr std::string_view kTail = "): Command;";
    for (const std::string_view raw : lines_of(dts)) {
        const std::string line = trimmed(raw);
        if (!line.starts_with(kLead)) {
            continue;
        }
        const std::size_t open = line.find('(', kLead.size());
        const std::size_t close = line.rfind(kTail);
        if (open == std::string::npos || close == std::string::npos || close < open) {
            continue;
        }
        const std::string name = line.substr(kLead.size(), open - kLead.size());
        if (is_identifier(name)) {
            out[name] = line.substr(open, close - open + 1);
        }
    }
    return out;
}

namespace {

// The file's lines coloured up to `line` (from 0): each span of the lines before it, with the state `line` starts in.
template <typename Visit>
LineState walk_lines(std::string_view text, int line, Visit&& visit, Lang lang = Lang::kTs)
{
    LineState state = LineState::kCode;
    const std::vector<std::string_view> lines = lines_of(text);
    for (int k = 0; k < line && k < static_cast<int>(lines.size()); ++k) {
        std::string_view piece = core::at(lines, static_cast<std::size_t>(k));
        if (piece.ends_with('\n')) {
            piece.remove_suffix(1);
        }
        const std::u32string wide = to_u32(piece);
        for (const Span& span : colour_line(piece, {}, &state, lang)) {
            visit(k, wide, span);
        }
    }
    return state;
}

std::string_view line_at(std::string_view text, int line)
{
    const std::vector<std::string_view> lines = lines_of(text);
    if (line < 0 || line >= static_cast<int>(lines.size())) {
        return {};
    }
    std::string_view piece = core::at(lines, static_cast<std::size_t>(line));
    if (piece.ends_with('\n')) {
        piece.remove_suffix(1);
    }
    return piece;
}

// Whether a string / template / comment span is still open at its end (no closing quote, no */; // always).
bool open_span(std::u32string_view piece, Tok tok)
{
    if (tok == Tok::kComment) {
        return piece.substr(0, 2) == U"//" || piece.size() < 4 || piece.substr(piece.size() - 2) != U"*/";
    }
    return piece.size() < 2 || piece.back() != piece.front() || piece.at(piece.size() - 2) == U'\\';
}

} // namespace

Inside inside_at(std::string_view text, int line, int column, Lang lang)
{
    LineState state = walk_lines(text, line, [](int, const std::u32string&, const Span&) {}, lang);
    const std::u32string wide = to_u32(line_at(text, line));
    const std::size_t col = std::min<std::size_t>(wide.size(), static_cast<std::size_t>(std::max(column, 0)));
    const std::string before = to_utf8(std::u32string_view(wide).substr(0, col));
    const LineState start = state;
    const std::vector<Span> spans = colour_line(before, {}, &state, lang);
    if (spans.empty()) {
        return start == LineState::kBlockComment ? Inside::kComment : start == LineState::kTemplate ? Inside::kString : Inside::kCode;
    }
    const Span& last = spans.back();
    const std::u32string_view piece = std::u32string_view(wide).substr(last.from, last.length);
    const bool text_like = last.tok == Tok::kString || last.tok == Tok::kScriptName || last.tok == Tok::kTemplate;
    if ((text_like || last.tok == Tok::kComment) && last.from + last.length == col) {
        // (a span carried over from the line before is open while the state says so)
        const bool carried = last.from == 0 && start != LineState::kCode;
        const bool open = carried ? state != LineState::kCode : open_span(piece, last.tok);
        if (open) {
            return last.tok == Tok::kComment ? Inside::kComment : Inside::kString;
        }
    }
    return Inside::kCode;
}

int opener_line(std::string_view text, int line, int column, Lang lang)
{
    std::vector<int> open; // the lines of the brackets open so far
    auto count = [&](int k, const std::u32string& wide, const Span& span, std::size_t stop) {
        if (span.tok != Tok::kPunct) {
            return;
        }
        for (std::size_t i = span.from; i < span.from + span.length && i < stop; ++i) {
            const char32_t c = wide.at(i);
            if (c == U'(' || c == U'[' || c == U'{') {
                open.push_back(k);
            } else if ((c == U')' || c == U']' || c == U'}') && !open.empty()) {
                open.pop_back();
            }
        }
    };
    LineState state = walk_lines(text, line, [&](int k, const std::u32string& wide, const Span& span) { count(k, wide, span, wide.size()); }, lang);
    const std::string_view here = line_at(text, line);
    const std::u32string wide = to_u32(here);
    const std::size_t stop = std::min<std::size_t>(wide.size(), static_cast<std::size_t>(std::max(column, 0)));
    for (const Span& span : colour_line(here, {}, &state, lang)) {
        count(line, wide, span, stop);
    }
    return open.empty() ? -1 : open.back();
}

OnDisk on_disk(const std::string& base, const std::string& panel, const std::string& disk)
{
    if (disk == base) {
        return OnDisk::kSame;
    }
    if (panel == base || panel == disk) {
        return OnDisk::kReload;
    }
    return OnDisk::kAsk;
}

LineChange line_change(std::string_view before, std::string_view after)
{
    LineChange change;
    change.same = before == after;
    if (change.same) {
        return change;
    }
    const std::vector<std::string_view> old_lines = lines_of(before);
    const std::vector<std::string_view> new_lines = lines_of(after);
    std::size_t head = 0;
    while (head < old_lines.size() && head < new_lines.size() && core::at(old_lines, head) == core::at(new_lines, head)) {
        ++head;
    }
    std::size_t tail = 0;
    while (tail < old_lines.size() - head && tail < new_lines.size() - head &&
           core::at(old_lines, old_lines.size() - 1 - tail) == core::at(new_lines, new_lines.size() - 1 - tail)) {
        ++tail;
    }
    change.line = static_cast<int>(head);
    change.old_lines = static_cast<int>(old_lines.size() - head - tail);
    for (std::size_t k = head; k < new_lines.size() - tail; ++k) {
        change.text += core::at(new_lines, k);
    }
    return change;
}

// --- words -------------------------------------------------------------------------------------------------------------

namespace {

enum class Kind : uint8_t { kBlank, kWord, kSeparator };

Kind kind_of(char32_t c)
{
    constexpr std::u32string_view kSeparators = U"`~!@#$%^&*()-=+[{]}\\|;:'\",.<>/?";
    if (c == U' ' || c == U'\t') {
        return Kind::kBlank;
    }
    return kSeparators.find(c) != std::u32string_view::npos ? Kind::kSeparator : Kind::kWord;
}

struct Run {
    std::size_t start = 0, end = 0;
    Kind kind = Kind::kBlank; // kBlank: none found
};

// The run of one kind (a word or separators) before `index`, blanks before the cursor skipped; its end taken to where
// the run really ends (the cursor may stand inside it).
Run run_before(std::u32string_view line, std::size_t index)
{
    std::size_t i = std::min(index, line.size());
    while (i > 0 && kind_of(line.at(i - 1)) == Kind::kBlank) {
        --i;
    }
    if (i == 0) {
        return {};
    }
    Run run{.start = i, .end = i, .kind = kind_of(line.at(i - 1))};
    while (run.start > 0 && kind_of(line.at(run.start - 1)) == run.kind) {
        --run.start;
    }
    while (run.end < line.size() && kind_of(line.at(run.end)) == run.kind) {
        ++run.end;
    }
    return run;
}

Run run_after(std::u32string_view line, std::size_t index)
{
    std::size_t i = std::min(index, line.size());
    while (i < line.size() && kind_of(line.at(i)) == Kind::kBlank) {
        ++i;
    }
    if (i == line.size()) {
        return {};
    }
    Run run{.start = i, .end = i, .kind = kind_of(line.at(i))};
    while (run.end < line.size() && kind_of(line.at(run.end)) == run.kind) {
        ++run.end;
    }
    while (run.start > 0 && kind_of(line.at(run.start - 1)) == run.kind) {
        --run.start;
    }
    return run;
}

} // namespace

std::size_t word_left(std::u32string_view line, std::size_t index)
{
    Run run = run_before(line, index);
    // (one separator standing against the word before it: stepped over)
    if (run.kind == Kind::kSeparator && run.end - run.start == 1 && run.start > 0 && kind_of(line.at(run.start - 1)) == Kind::kWord) {
        run = run_before(line, run.start);
    }
    return run.kind == Kind::kBlank ? 0 : run.start;
}

std::size_t word_right(std::u32string_view line, std::size_t index)
{
    Run run = run_after(line, index);
    if (run.kind == Kind::kSeparator && run.end - run.start == 1 && run.end < line.size() && kind_of(line.at(run.end)) == Kind::kWord) {
        run = run_after(line, run.end);
    }
    return run.kind == Kind::kBlank ? line.size() : run.end;
}

std::size_t delete_word_left(std::u32string_view line, std::size_t index)
{
    index = std::min(index, line.size());
    std::size_t blanks = index;
    while (blanks > 0 && kind_of(line.at(blanks - 1)) == Kind::kBlank) {
        --blanks;
    }
    if (index - blanks >= 2) {
        return blanks;
    }
    const Run run = run_before(line, index);
    return run.kind == Kind::kBlank ? 0 : run.start;
}

std::size_t delete_word_right(std::u32string_view line, std::size_t index)
{
    index = std::min(index, line.size());
    std::size_t blanks = index;
    while (blanks < line.size() && kind_of(line.at(blanks)) == Kind::kBlank) {
        ++blanks;
    }
    if (blanks - index >= 2) {
        return blanks;
    }
    const Run run = run_after(line, index);
    // (the run from the cursor on: a cursor inside a word takes the rest of it)
    return run.kind == Kind::kBlank ? line.size() : run.end;
}

std::pair<std::size_t, std::size_t> word_at(std::u32string_view line, std::size_t index)
{
    index = std::min(index, line.size());
    std::size_t start = index;
    std::size_t end = index;
    while (end < line.size() && kind_of(line.at(end)) == Kind::kWord) {
        ++end;
    }
    while (start > 0 && kind_of(line.at(start - 1)) == Kind::kWord) {
        --start;
    }
    return {start, end};
}

std::pair<std::size_t, std::size_t> run_at(std::u32string_view line, std::size_t index)
{
    if (line.empty()) {
        return {0, 0};
    }
    index = std::min(index, line.size() - 1);
    const Kind kind = kind_of(line.at(index));
    std::size_t start = index;
    std::size_t end = index + 1;
    while (start > 0 && kind_of(line.at(start - 1)) == kind) {
        --start;
    }
    while (end < line.size() && kind_of(line.at(end)) == kind) {
        ++end;
    }
    return {start, end};
}

LineBrackets line_brackets(std::u32string_view line, std::size_t index)
{
    LineBrackets found;
    char32_t quote = 0;
    const std::size_t end = std::min(index, line.size());
    for (std::size_t i = 0; i < end; ++i) {
        const char32_t c = line.at(i);
        if (quote != 0) {
            if (c == U'\\') {
                ++i;
            } else if (c == quote) {
                quote = 0;
            }
        } else if (c == U'"' || c == U'\'' || c == U'`') {
            quote = c;
        } else if (c == U'/' && i + 1 < end && line.at(i + 1) == U'/') {
            break;
        } else if (c == U'(' || c == U'[' || c == U'{') {
            ++found.open;
        } else if (c == U')' || c == U']' || c == U'}') {
            if (found.open > 0) {
                --found.open;
            } else {
                found.closer = static_cast<int>(i);
            }
        }
    }
    return found;
}

int line_in(std::string_view where)
{
    constexpr std::string_view kLine = ", line ";
    const std::size_t at = where.rfind(kLine);
    if (at == std::string_view::npos) {
        return 0;
    }
    return std::atoi(std::string(where.substr(at + kLine.size())).c_str());
}

} // namespace frontend::level_editor::script_text
