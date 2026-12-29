// NOT ORIGINAL - (round EDHINTS) the Script panel's help from the game's facts (level_editor_script_assist.h).

#include "editor/level_editor_script_assist.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "editor/level_editor_script_text.h"

namespace frontend::level_editor::script_assist {

namespace {

namespace st = script_text;

// The texts go through the editor's text table (tools/editor_text.ts gathers lang::tr's literals): the panel sets the
// table's lookup (set_translate); the check program keeps the English.
using Translate = const char* (*)(const char*);
Translate& translate_hook()
{
    static Translate hook = nullptr;
    return hook;
}
namespace lang {
const char* tr(const char* english) { return translate_hook() != nullptr ? translate_hook()(english) : english; }
} // namespace lang

constexpr std::string_view kHeader = "thug2-decomp script facts 2"; // (round EDOCS: 2 - the documentation)

std::vector<std::string_view> split(std::string_view text, char by)
{
    std::vector<std::string_view> out;
    std::size_t at = 0;
    while (true) {
        const std::size_t end = text.find(by, at);
        out.push_back(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        if (end == std::string_view::npos) {
            return out;
        }
        at = end + 1;
    }
}

std::string_view cell(const std::vector<std::string_view>& cells, std::size_t i) { return i < cells.size() ? cells.at(i) : std::string_view(); }

std::vector<std::string> list(std::string_view text)
{
    std::vector<std::string> out;
    if (text.empty()) {
        return out;
    }
    for (const std::string_view part : split(text, ';')) {
        if (!part.empty()) {
            out.emplace_back(part);
        }
    }
    return out;
}

// "%d" in a translated text replaced by `n`.
std::string with_number(const char* text, int n)
{
    std::string out = text;
    const std::size_t at = out.find("%d");
    if (at != std::string::npos) {
        out.replace(at, 2, std::to_string(n));
    }
    return out;
}

// "int 3, float 1" -> "int | float".
std::string type_names(std::string_view types)
{
    std::string out;
    for (std::string_view part : split(types, ',')) {
        while (!part.empty() && part.front() == ' ') {
            part.remove_prefix(1);
        }
        const std::size_t space = part.find(' ');
        const std::string_view type = part.substr(0, space);
        if (type.empty()) {
            continue;
        }
        out += (out.empty() ? "" : " | ") + std::string(type);
    }
    return out;
}

bool is_word(char32_t c) { return st::is_word_char(c); }

const std::set<std::string>& not_commands()
{
    // the qb module's helpers and the keywords a ( follows - never a command's call
    static const std::set<std::string> kNames = {
        "script", "global", "scriptValue", "code", "on", "vec", "pair", "f", "fbits", "s", "L", "tr", "all", "params",
        "call", "callOn", "run", "test", "is", "select", "random", "random2", "randomNoRepeat", "randomPermute",
        "repeat", "randomRange", "randomRange2", "add", "sub", "mul", "div", "eq", "lt", "gt", "and", "or", "at", "dot",
        "val", "if", "while", "for", "switch", "function", "return", "catch", "import", "typeof", "yield",
    };
    return kNames;
}

// The start of the identifier ending just before `end` on `line` (`end` itself when none ends there).
std::size_t word_before(std::u32string_view line, std::size_t end)
{
    std::size_t start = end;
    while (start > 0 && is_word(line.at(start - 1))) {
        --start;
    }
    return start;
}

std::u32string_view line_of(const std::vector<std::u32string>& lines, int line)
{
    return line >= 0 && static_cast<std::size_t>(line) < lines.size() ? std::u32string_view(lines.at(static_cast<std::size_t>(line))) : std::u32string_view();
}

std::vector<std::u32string> u32_lines(std::string_view text)
{
    std::vector<std::u32string> out;
    for (const std::string_view line : split(text, '\n')) {
        out.push_back(st::to_u32(line));
    }
    return out;
}

} // namespace

void set_translate(const char* (*translate)(const char*)) { translate_hook() = translate; }

std::string lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool parse_facts(std::string_view text, Facts* facts)
{
    *facts = {};
    std::vector<std::string_view> lines = split(text, '\n');
    if (lines.empty() || lines.front() != kHeader) {
        return false;
    }
    CommandFacts* current = nullptr;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        std::string_view line = lines.at(i);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::vector<std::string_view> cells = split(line, '\t');
        const std::string_view what = cell(cells, 0);
        if (what == "key") {
            facts->key = cell(cells, 1);
        } else if (what == "command") {
            CommandFacts command;
            command.name = cell(cells, 1);
            const std::string_view kind = cell(cells, 2);
            command.kind = kind == "cfunc" ? Kind::kCFunction : kind == "script" ? Kind::kScript : kind == "member" ? Kind::kMember : Kind::kOther;
            const std::string_view waits = cell(cells, 3);
            command.waits = waits == "yes" ? Waits::kYes : waits == "maybe" ? Waits::kMaybe : Waits::kNo;
            command.calls = std::atoi(std::string(cell(cells, 4)).c_str());
            command.where = list(cell(cells, 5));
            command.components = list(cell(cells, 6));
            current = &(facts->commands[lower(command.name)] = std::move(command));
        } else if (current != nullptr && what == "field") {
            FieldFact field;
            field.name = cell(cells, 1);
            field.types = cell(cells, 2);
            field.calls = std::atoi(std::string(cell(cells, 3)).c_str());
            field.value = cell(cells, 4);
            field.read = cell(cells, 5) == "1";
            field.description = cell(cells, 6);
            current->fields.push_back(std::move(field));
        } else if (current != nullptr && what == "value") {
            current->values = cell(cells, 1);
        } else if (current != nullptr && what == "flag") {
            current->flags.emplace_back(cell(cells, 1));
        } else if (current != nullptr && what == "doc") {
            // (round EDOCS) doc <summary> <confidence> <missing | script | empty> <source>
            current->description = cell(cells, 1);
            const std::string_view confidence = cell(cells, 2);
            current->confidence = confidence == "high" ? Confidence::kHigh : confidence == "medium" ? Confidence::kMedium : confidence == "low" ? Confidence::kLow : Confidence::kNone;
            current->missing = cell(cells, 3) == "missing";
            current->source = cell(cells, 4);
        } else if (current != nullptr && what == "returns") {
            current->returns = cell(cells, 1);
        } else if (current != nullptr && what == "waitsdoc") {
            current->waits_doc = cell(cells, 1);
        } else if (current != nullptr && what == "notes") {
            current->notes = cell(cells, 1);
        } else if (current != nullptr && what == "valuedoc") {
            current->value_docs.emplace_back(cell(cells, 1));
        } else if (current != nullptr && what == "flagdoc") {
            current->flag_docs.push_back({.name = std::string(cell(cells, 1)), .description = std::string(cell(cells, 2))});
        }
    }
    return true;
}

bool level_only(const CommandFacts& command)
{
    if (command.kind != Kind::kScript || command.where.empty()) {
        return false;
    }
    return std::ranges::all_of(command.where, [](const std::string& where) {
        const std::string w = lower(where);
        return w.starts_with("levels\\") || w.find("\\levels\\") != std::string::npos;
    });
}

const CommandFacts* Knowledge::find(std::string_view name) const
{
    const std::string key = lower(name);
    for (const CommandFacts& script : own) {
        if (lower(script.name) == key) {
            return &script;
        }
    }
    if (facts == nullptr) {
        return nullptr;
    }
    const auto found = facts->commands.find(key);
    if (found == facts->commands.end()) {
        return nullptr;
    }
    if (level_only(found->second) && (!loaded || !loaded(found->second.name))) {
        return nullptr;
    }
    return &found->second;
}

// --- the TypeScript syntax --------------------------------------------------------------------------------------------

CallSite TsSyntax::call_at(std::string_view text, int line, int column) const
{
    const std::vector<std::u32string> lines = u32_lines(text);
    struct Open {
        char32_t c = 0;
        int line = 0, column = 0;
        bool call = false;
        std::string callee;
        bool on_object = false;
        int commas = 0;
        bool at_key = false;
        std::string key;
        int key_start = 0;
    };
    std::vector<Open> stack;
    enum class In : uint8_t { kCode, kBlockComment, kString, kTemplate };
    In in = In::kCode;
    char32_t quote = 0;
    for (int l = 0; l <= line && static_cast<std::size_t>(l) < lines.size(); ++l) {
        const std::u32string_view s = line_of(lines, l);
        const std::size_t stop = l == line ? std::min(s.size(), static_cast<std::size_t>(std::max(column, 0))) : s.size();
        for (std::size_t i = 0; i < stop; ++i) {
            const char32_t c = s.at(i);
            if (in == In::kBlockComment) {
                if (c == U'*' && i + 1 < s.size() && s.at(i + 1) == U'/') {
                    in = In::kCode;
                    ++i;
                }
                continue;
            }
            if (in == In::kString || in == In::kTemplate) {
                if (c == U'\\') {
                    ++i;
                } else if (c == quote) {
                    in = In::kCode;
                }
                continue;
            }
            if (c == U'/' && i + 1 < s.size() && s.at(i + 1) == U'/') {
                break; // (the rest of the line a comment)
            }
            if (c == U'/' && i + 1 < s.size() && s.at(i + 1) == U'*') {
                in = In::kBlockComment;
                ++i;
                continue;
            }
            if (c == U'"' || c == U'\'' || c == U'`') {
                in = c == U'`' ? In::kTemplate : In::kString;
                quote = c;
                continue;
            }
            Open* top = stack.empty() ? nullptr : &stack.back();
            if (c == U'(' || c == U'[' || c == U'{') {
                Open open{.c = c, .line = l, .column = static_cast<int>(i)};
                if (c == U'(') {
                    const std::size_t end = i;
                    const std::size_t start = word_before(s, end);
                    open.callee = st::to_utf8(s.substr(start, end - start));
                    open.call = !open.callee.empty() && !not_commands().contains(open.callee) && !std::isdigit(static_cast<unsigned char>(open.callee.front()));
                    if (open.call && start > 0 && s.at(start - 1) == U'.') {
                        const std::size_t dot = start - 1;
                        const std::size_t before = word_before(s, dot);
                        const std::string object = st::to_utf8(s.substr(before, dot - before));
                        if (dot > 0 && s.at(dot - 1) == U')') {
                            open.on_object = true;
                        } else if (object == "cmd") {
                            open.on_object = true;
                        } else if (object != "fn") {
                            open.call = false; // (loop.again, random.twice, a value's member)
                        }
                    }
                } else if (c == U'{') {
                    open.at_key = true;
                }
                stack.push_back(open);
                continue;
            }
            if (c == U')' || c == U']' || c == U'}') {
                if (!stack.empty()) {
                    stack.pop_back();
                }
                continue;
            }
            if (top == nullptr) {
                continue;
            }
            if (c == U',') {
                if (top->c == U'(') {
                    ++top->commas;
                } else if (top->c == U'{') {
                    top->at_key = true;
                    top->key.clear();
                }
            } else if (c == U':' && top->c == U'{' && top->at_key) {
                top->at_key = false;
            } else if (top->c == U'{' && top->at_key && is_word(c)) {
                if (top->key.empty()) {
                    top->key_start = static_cast<int>(i);
                }
                top->key += st::to_utf8(std::u32string(1, c));
            }
        }
        if (in == In::kString) {
            in = In::kCode; // (a string doesn't run over lines)
        }
    }
    CallSite site;
    if (in != In::kCode) {
        return site; // (inside a string, a template or a comment)
    }
    for (std::size_t k = stack.size(); k-- > 0;) {
        const Open& open = stack.at(k);
        if (open.c != U'(' || !open.call) {
            continue;
        }
        site.found = true;
        site.command = open.callee;
        site.on_object = open.on_object;
        site.argument = open.commas;
        site.open_line = open.line;
        site.open_column = open.column;
        if (k + 1 < stack.size() && stack.at(k + 1).c == U'{') {
            const Open& braces = stack.at(k + 1);
            site.in_fields = true;
            site.field = braces.key;
            site.at_key = braces.at_key && k + 2 == stack.size();
            if (site.at_key) {
                const std::u32string_view s = line_of(lines, line);
                const auto col = std::min(s.size(), static_cast<std::size_t>(std::max(column, 0)));
                const std::size_t start = word_before(s, col);
                site.key_start = static_cast<int>(start);
                site.key_prefix = st::to_utf8(s.substr(start, col - start));
                // (the whole key at the cursor, for the signature's mark)
                std::size_t end = col;
                while (end < s.size() && is_word(s.at(end))) {
                    ++end;
                }
                site.field = st::to_utf8(s.substr(start, end - start));
            }
        }
        return site;
    }
    return site;
}

Word TsSyntax::word_at(std::string_view text, int line, int column) const
{
    const std::vector<std::u32string> lines = u32_lines(text);
    const std::u32string_view s = line_of(lines, line);
    auto col = std::min(s.size(), static_cast<std::size_t>(std::max(column, 0)));
    if ((col >= s.size() || !is_word(s.at(col))) && col > 0 && is_word(s.at(col - 1))) {
        --col; // (just after a word: that word)
    }
    Word word;
    if (col >= s.size() || !is_word(s.at(col))) {
        return word;
    }
    std::size_t start = word_before(s, col);
    std::size_t end = col;
    while (end < s.size() && is_word(s.at(end))) {
        ++end;
    }
    if (std::isdigit(static_cast<unsigned char>(s.at(start))) != 0 && s.at(start) < 0x80) {
        return word; // (a number)
    }
    word.name = st::to_utf8(s.substr(start, end - start));
    word.start = static_cast<int>(start);
    word.end = static_cast<int>(end);
    const st::Inside inside = st::inside_at(text, line, static_cast<int>(start));
    const std::u32string_view before = s.substr(0, start);
    if (inside == st::Inside::kString) {
        if (before.ends_with(U"script(\"") || before.ends_with(U"script('")) {
            word.kind = WordKind::kScriptName;
        }
        return word;
    }
    if (inside == st::Inside::kComment) {
        return word;
    }
    if (start > 0 && s.at(start - 1) == U'.') {
        const std::size_t dot = start - 1;
        const std::size_t object_start = word_before(s, dot);
        const std::string object = st::to_utf8(s.substr(object_start, dot - object_start));
        const bool alone = object_start == 0 || s.at(object_start - 1) != U'.';
        if (alone && object == "N") {
            word.kind = WordKind::kNode;
        } else if ((dot > 0 && s.at(dot - 1) == U')') || (alone && (object == "cmd" || object == "fn"))) {
            word.kind = WordKind::kCommand;
        }
        return word; // (p.x, G.x, a value's member: nothing to tell)
    }
    // a field's key: followed by ':' inside a call's braces
    std::size_t after = end;
    while (after < s.size() && s.at(after) == U' ') {
        ++after;
    }
    if (after < s.size() && s.at(after) == U':') {
        const CallSite site = call_at(text, line, static_cast<int>(end));
        if (site.found && site.in_fields && site.at_key) {
            word.kind = WordKind::kField;
            word.command = site.command;
        }
        return word;
    }
    if (word.name == "p" || word.name == "N" || word.name == "G" || not_commands().contains(word.name)) {
        return word;
    }
    word.kind = WordKind::kCommand;
    return word;
}

std::vector<CommandFacts> TsSyntax::file_scripts(std::string_view text) const
{
    const std::vector<std::string_view> lines = split(text, '\n');
    std::vector<CommandFacts> out;
    constexpr std::string_view kLead = "script(\"";
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view l = lines.at(i);
        if (!l.starts_with(kLead)) {
            continue;
        }
        const std::size_t close = l.find('"', kLead.size());
        if (close == std::string_view::npos) {
            continue;
        }
        CommandFacts script;
        script.name = l.substr(kLead.size(), close - kLead.size());
        script.kind = Kind::kScript;
        script.waits = Waits::kMaybe;
        script.line = static_cast<int>(i) + 1;
        auto field_of = [&](const std::string& name) -> FieldFact& {
            for (FieldFact& f : script.fields) {
                if (lower(f.name) == lower(name)) {
                    return f;
                }
            }
            script.fields.push_back({.name = name});
            return script.fields.back();
        };
        // the defaults: `{ key: value, ... }` right after the name (over this line only)
        std::size_t at = close + 1;
        while (at < l.size() && (l.at(at) == ',' || l.at(at) == ' ')) {
            ++at;
        }
        if (at < l.size() && l.at(at) == '{') {
            int depth = 0;
            std::size_t key_from = std::string_view::npos;
            std::string key;
            std::size_t value_from = 0;
            for (std::size_t k = at; k < l.size(); ++k) {
                const char c = l.at(k);
                const bool top = depth == 1;
                if (c == '{' || c == '(' || c == '[') {
                    ++depth;
                    if (depth == 1) {
                        key_from = k + 1;
                    }
                    continue;
                }
                if (top && c == ':' && key_from != std::string_view::npos) {
                    key = st::to_utf8(st::to_u32(l.substr(key_from, k - key_from)));
                    std::erase(key, ' ');
                    value_from = k + 1;
                    key_from = std::string_view::npos;
                    continue;
                }
                if ((top && c == ',') || ((c == '}' || c == ')' || c == ']') && depth == 1)) {
                    if (!key.empty()) {
                        std::string value(l.substr(value_from, k - value_from));
                        while (!value.empty() && value.front() == ' ') {
                            value.erase(value.begin());
                        }
                        while (!value.empty() && value.back() == ' ') {
                            value.pop_back();
                        }
                        field_of(key).value = value;
                    }
                    key.clear();
                    key_from = k + 1;
                }
                if (c == '}' || c == ')' || c == ']') {
                    if (--depth == 0) {
                        break;
                    }
                }
            }
        }
        // the parameters it reads: p.<name> up to the next definition
        for (std::size_t k = i; k < lines.size(); ++k) {
            const std::string_view b = lines.at(k);
            if (k > i && (b.starts_with("script(") || b.starts_with("global(") || b.starts_with("scriptValue("))) {
                break;
            }
            for (std::size_t p = b.find("p."); p != std::string_view::npos; p = b.find("p.", p + 2)) {
                if (p > 0 && (std::isalnum(static_cast<unsigned char>(b.at(p - 1))) != 0 || b.at(p - 1) == '_' || b.at(p - 1) == '.')) {
                    continue;
                }
                std::size_t e = p + 2;
                while (e < b.size() && (std::isalnum(static_cast<unsigned char>(b.at(e))) != 0 || b.at(e) == '_')) {
                    ++e;
                }
                if (e > p + 2) {
                    field_of(std::string(b.substr(p + 2, e - p - 2))).read = true;
                }
            }
        }
        script.where.push_back(with_number(lang::tr("this file, line %d"), script.line));
        out.push_back(std::move(script));
    }
    return out;
}

// --- the Q syntax (round QEDIT) ---------------------------------------------------------------------------------------

namespace {

// NeverScript's statement words: no command (a statement led by `if`, `else`, `!` has its command after them).
const std::set<std::string>& q_words()
{
    static const std::set<std::string> kWords = {"script", "if", "else", "while", "Begin", "Repeat", "break", "return",
                                                 "switch", "case", "default", "endswitch", "random", "random2", "random3",
                                                 "randomrange", "and", "or", "not", "NOT"};
    return kWords;
}
bool q_leads(const std::string& word) { return word == "if" || word == "else" || word == "not" || word == "NOT"; }

// Whether only blanks and a comment follow `at` on the line.
bool rest_blank(std::u32string_view s, std::size_t at)
{
    while (at < s.size() && (s.at(at) == U' ' || s.at(at) == U'\t')) {
        ++at;
    }
    return at >= s.size() || s.substr(at, 2) == U"//";
}

// The next non-blank character at or after `at` (0: none on the line).
char32_t next_char(std::u32string_view s, std::size_t at)
{
    while (at < s.size() && (s.at(at) == U' ' || s.at(at) == U'\t')) {
        ++at;
    }
    return at < s.size() ? s.at(at) : 0;
}

// A statement as read so far.
struct QStatement {
    bool started = false;
    bool keyword = false; // led by script / while / case... (no call)
    std::string command;
    bool on_object = false;
    bool object_next = false; // `obj:` read: the command comes next
    int command_line = 0, command_column = 0;
    int values = 0;
    std::string key;     // the field whose value is being read (after `key=`)
    bool after_eq = false;
};
struct QFrame {
    char32_t c = 0;    // { ( [ - 0 the file's top
    bool block = true; // statements (a script's body, if / while...) - else a value
    QStatement st;
    std::string key; // a value frame: the field it is the value of
};

} // namespace

CallSite QSyntax::call_at(std::string_view text, int line, int column) const
{
    const std::vector<std::u32string> lines = u32_lines(text);
    std::vector<QFrame> stack(1);
    bool in_comment = false;
    bool continued = false;
    bool typing_word = false; // the cursor stands right after a word's characters
    std::size_t word_start = 0;
    for (int l = 0; l <= line && static_cast<std::size_t>(l) < lines.size(); ++l) {
        const std::u32string_view s = line_of(lines, l);
        const std::size_t stop = l == line ? std::min(s.size(), static_cast<std::size_t>(std::max(column, 0))) : s.size();
        if (!continued) {
            while (stack.size() > 1 && stack.back().c == U'(') {
                stack.pop_back(); // (a bracket left open: Q's ( ) don't run over lines - [ ] and { } do)
            }
        }
        if (!continued && !in_comment && stack.back().block) {
            stack.back().st = {}; // (a new line: a new statement)
        }
        continued = false;
        typing_word = false;
        for (std::size_t i = 0; i < stop; ++i) {
            const char32_t c = s.at(i);
            if (in_comment) {
                if (c == U'*' && i + 1 < s.size() && s.at(i + 1) == U'/') {
                    in_comment = false;
                    ++i;
                }
                continue;
            }
            if (c == U'/' && i + 1 < s.size() && s.at(i + 1) == U'/') {
                break;
            }
            if (c == U'/' && i + 1 < s.size() && s.at(i + 1) == U'*') {
                in_comment = true;
                ++i;
                continue;
            }
            // the statement whose words these are: the innermost block's (a value frame's words are its value's)
            QFrame* owner = nullptr;
            for (std::size_t k = stack.size(); k-- > 0;) {
                if (stack.at(k).block) {
                    owner = &stack.at(k);
                    break;
                }
            }
            QStatement& st_ = owner->st;
            const bool direct = owner == &stack.back();
            if (c == U'"' || (c == U'%' && i + 1 < s.size() && s.at(i + 1) == U'"')) {
                std::size_t k = c == U'%' ? i + 2 : i + 1;
                while (k < s.size() && s.at(k) != U'"') {
                    k += s.at(k) == U'\\' ? 2 : 1;
                }
                if (k >= stop) {
                    return {}; // (inside a string)
                }
                if (direct) {
                    st_.values += st_.after_eq ? 0 : 1;
                    st_.after_eq = false;
                }
                i = k;
                continue;
            }
            if (c == U'\\' && rest_blank(s, i + 1)) {
                continued = true;
                break;
            }
            if (c == U'{' || c == U'(' || c == U'[') {
                const bool body = c == U'{' && direct && rest_blank(s, i + 1) && (st_.keyword || st_.started) &&
                                  !st_.after_eq;
                QFrame frame{.c = c, .block = body, .st = {}, .key = st_.after_eq ? st_.key : std::string()};
                if (body) {
                    st_ = {}; // (the header done: the body's statements follow)
                }
                stack.push_back(frame);
                continue;
            }
            if (c == U'}' || c == U')' || c == U']') {
                if (stack.size() > 1) {
                    const bool was_value = !stack.back().block;
                    const bool unnamed = stack.back().key.empty();
                    stack.pop_back();
                    if (was_value) {
                        QFrame* o = nullptr;
                        for (std::size_t k = stack.size(); k-- > 0;) {
                            if (stack.at(k).block) {
                                o = &stack.at(k);
                                break;
                            }
                        }
                        if (o == &stack.back()) {
                            if (unnamed && !o->st.after_eq) {
                                ++o->st.values; // (a vector, an array, a structure given unnamed: a value done)
                            }
                            o->st.after_eq = false; // (a structure value done)
                        }
                    } else {
                        stack.back().st = {}; // (a block closed: `} else {` / `}` ends the statement)
                    }
                }
                continue;
            }
            if (!direct) {
                continue; // (inside a value: its words aren't the statement's)
            }
            if (c == U'=') {
                st_.after_eq = true;
                continue;
            }
            if (c == U'!') {
                continue;
            }
            if (c == U':' && st_.started && !st_.command.empty() && st_.values == 0 && !st_.on_object) {
                st_.on_object = true; // (obj:Command - the word read was the object)
                st_.object_next = true;
                st_.command.clear();
                continue;
            }
            if (c == U'<') {
                const std::size_t close = s.find(U'>', i);
                if (close != std::u32string_view::npos) {
                    if (close >= stop) {
                        return {}; // (typing a parameter's name)
                    }
                    st_.values += st_.after_eq ? 0 : 1;
                    st_.after_eq = false;
                    i = close;
                }
                continue;
            }
            if (is_word(c) || c == U'#' || c == U'`' || c == U'-' || c == U'.') {
                std::size_t end = i;
                if (c == U'`') {
                    const std::size_t close = s.find(U'`', i + 1);
                    end = close == std::u32string_view::npos ? s.size() : close + 1;
                } else {
                    while (end < s.size() && (is_word(s.at(end)) || s.at(end) == U'.' || s.at(end) == U'#' || (end == i && s.at(end) == U'-'))) {
                        ++end;
                    }
                }
                if (end >= stop) {
                    // the word the cursor is in (or just after)
                    typing_word = true;
                    word_start = i;
                    break;
                }
                const std::string word = st::to_utf8(s.substr(c == U'`' ? i + 1 : i, (c == U'`' ? end - 1 : end) - (c == U'`' ? i + 1 : i)));
                const char32_t after = next_char(s, end);
                if (!st_.started || st_.object_next) {
                    if (!st_.object_next && q_leads(word)) {
                        // (if / else / not: the command comes after)
                    } else if (!st_.object_next && q_words().contains(word)) {
                        st_.started = true;
                        st_.keyword = true;
                    } else if (after != U'=') {
                        st_.started = true;
                        st_.object_next = false;
                        st_.command = word;
                        st_.command_line = l;
                        st_.command_column = static_cast<int>(i);
                    } else {
                        st_.started = true;
                        st_.keyword = true; // (an assignment: `x = ...`)
                    }
                } else if (after == U'=') {
                    st_.key = word;
                } else if (st_.after_eq) {
                    st_.after_eq = false;
                } else if (!st_.keyword) {
                    ++st_.values;
                }
                i = end - 1;
                continue;
            }
        }
    }
    CallSite site;
    if (in_comment) {
        return site;
    }
    // the innermost block's statement
    std::size_t b = stack.size();
    while (b-- > 0 && !stack.at(b).block) {
    }
    const QStatement& st_ = stack.at(b).st;
    if (st_.command.empty() || st_.keyword) {
        return site;
    }
    const std::u32string_view s = line_of(lines, line);
    const auto col = std::min(s.size(), static_cast<std::size_t>(std::max(column, 0)));
    if (typing_word && line == st_.command_line && static_cast<int>(word_start) == st_.command_column) {
        return site; // (typing the command itself)
    }
    site.found = true;
    site.command = st_.command;
    site.on_object = st_.on_object;
    site.argument = st_.values;
    site.open_line = st_.command_line;
    site.open_column = st_.command_column;
    if (b + 1 < stack.size()) {
        // inside a value given to it: the field it is the value of
        site.in_fields = !stack.at(b + 1).key.empty();
        site.field = stack.at(b + 1).key;
        return site;
    }
    if (st_.after_eq) {
        site.in_fields = true; // (a field's value)
        site.field = st_.key;
        return site;
    }
    // a word being typed, or a blank: a field's name (or a value - a flag)
    site.in_fields = true;
    site.at_key = true;
    const std::size_t start = typing_word ? word_start : col;
    site.key_start = static_cast<int>(start);
    site.key_prefix = st::to_utf8(s.substr(start, col - start));
    std::size_t end = col;
    while (end < s.size() && is_word(s.at(end))) {
        ++end;
    }
    site.field = st::to_utf8(s.substr(start, end - start));
    return site;
}

Word QSyntax::word_at(std::string_view text, int line, int column) const
{
    const std::vector<std::u32string> lines = u32_lines(text);
    const std::u32string_view s = line_of(lines, line);
    auto col = std::min(s.size(), static_cast<std::size_t>(std::max(column, 0)));
    if ((col >= s.size() || !is_word(s.at(col))) && col > 0 && is_word(s.at(col - 1))) {
        --col; // (just after a word: that word)
    }
    Word word;
    if (col >= s.size() || !is_word(s.at(col))) {
        return word;
    }
    std::size_t start = word_before(s, col);
    std::size_t end = col;
    while (end < s.size() && is_word(s.at(end))) {
        ++end;
    }
    if (s.at(start) < 0x80 && std::isdigit(static_cast<unsigned char>(s.at(start))) != 0) {
        return word; // (a number)
    }
    word.name = st::to_utf8(s.substr(start, end - start));
    word.start = static_cast<int>(start);
    word.end = static_cast<int>(end);
    if (st::inside_at(text, line, static_cast<int>(start), script_rules::Lang::kQ) != st::Inside::kCode) {
        return word; // (in a string or a comment)
    }
    if (start > 0 && (s.at(start - 1) == U'<' || s.at(start - 1) == U'#')) {
        return word; // (a parameter, a checksum)
    }
    std::size_t before = start;
    while (before > 0 && (s.at(before - 1) == U' ' || s.at(before - 1) == U'\t')) {
        --before;
    }
    if (before >= 6 && s.substr(before - 6, 6) == U"script" && (before == 6 || !is_word(s.at(before - 7)))) {
        word.kind = WordKind::kScriptName;
        return word;
    }
    if (q_words().contains(word.name)) {
        return word;
    }
    const char32_t after = next_char(s, end);
    if (after == U'=') {
        const CallSite site = call_at(text, line, static_cast<int>(end));
        if (site.found) {
            word.kind = WordKind::kField;
            word.command = site.command;
        }
        return word;
    }
    if (after == U':') {
        word.kind = WordKind::kNode; // (an object a command is called on)
        return word;
    }
    if (before > 0 && s.at(before - 1) == U':') {
        word.kind = WordKind::kCommand; // (obj:Command)
        return word;
    }
    const CallSite site = call_at(text, line, static_cast<int>(end));
    if (site.found && site.open_line == line && site.open_column == static_cast<int>(start)) {
        word.kind = WordKind::kCommand;
        return word;
    }
    // (not after the command: the statement's command is being typed - call_at says none)
    if (!site.found) {
        const CallSite here = call_at(text, line, static_cast<int>(start));
        if (!here.found) {
            word.kind = WordKind::kCommand; // (the statement's first word)
            return word;
        }
    }
    word.kind = WordKind::kNode; // (a value's name: a node, a script, a flag)
    return word;
}

std::vector<CommandFacts> QSyntax::file_scripts(std::string_view text) const
{
    const std::vector<std::string_view> lines = split(text, '\n');
    std::vector<CommandFacts> out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        std::string_view l = lines.at(i);
        if (l.ends_with('\r')) {
            l.remove_suffix(1);
        }
        if (!l.starts_with("script ") && !l.starts_with("script\t")) {
            continue;
        }
        std::size_t at = l.find_first_not_of(" \t", 6);
        if (at == std::string_view::npos) {
            continue;
        }
        std::size_t end = at;
        while (end < l.size() && l.at(end) != ' ' && l.at(end) != '\t' && l.at(end) != '{') {
            ++end;
        }
        CommandFacts script;
        script.name = std::string(l.substr(at, end - at));
        if (!script.name.empty() && script.name.front() == '`') {
            script.name = script.name.substr(1, script.name.size() - (script.name.back() == '`' ? 2 : 1));
        }
        script.kind = Kind::kScript;
        script.waits = Waits::kMaybe;
        script.line = static_cast<int>(i) + 1;
        auto field_of = [&](const std::string& name) -> FieldFact& {
            for (FieldFact& f : script.fields) {
                if (lower(f.name) == lower(name)) {
                    return f;
                }
            }
            script.fields.push_back({.name = name});
            return script.fields.back();
        };
        // the defaults: `key=value` (and bare flags) between the name and the line's `{`
        const std::size_t open = l.rfind('{');
        const std::string_view defaults = l.substr(end, open == std::string_view::npos || open < end ? std::string_view::npos : open - end);
        std::size_t k = 0;
        while (k < defaults.size()) {
            k = defaults.find_first_not_of(" \t", k);
            if (k == std::string_view::npos) {
                break;
            }
            std::size_t e = k;
            while (e < defaults.size() && defaults.at(e) != ' ' && defaults.at(e) != '\t' && defaults.at(e) != '=') {
                ++e;
            }
            const std::string name(defaults.substr(k, e - k));
            std::size_t v = e;
            while (v < defaults.size() && defaults.at(v) == ' ') {
                ++v;
            }
            if (v < defaults.size() && defaults.at(v) == '=') {
                std::size_t from = defaults.find_first_not_of(' ', v + 1);
                if (from == std::string_view::npos) {
                    break;
                }
                std::size_t to = from;
                if (defaults.at(from) == '"') {
                    to = defaults.find('"', from + 1);
                    to = to == std::string_view::npos ? defaults.size() : to + 1;
                } else {
                    while (to < defaults.size() && defaults.at(to) != ' ' && defaults.at(to) != '\t') {
                        ++to;
                    }
                }
                field_of(name).value = std::string(defaults.substr(from, to - from));
                k = to;
            } else {
                if (!name.empty()) {
                    field_of(name).value = "(flag)";
                }
                k = e;
            }
        }
        // the parameters it reads: <name> up to the next definition
        for (std::size_t b = i; b < lines.size(); ++b) {
            const std::string_view body = lines.at(b);
            if (b > i && !body.empty() && body.front() != ' ' && body.front() != '\t' && body.front() != '}' && !body.starts_with("//")) {
                break;
            }
            for (std::size_t p = body.find('<'); p != std::string_view::npos; p = body.find('<', p + 1)) {
                std::size_t e = p + 1;
                while (e < body.size() && (std::isalnum(static_cast<unsigned char>(body.at(e))) != 0 || body.at(e) == '_')) {
                    ++e;
                }
                if (e > p + 1 && e < body.size() && body.at(e) == '>') {
                    field_of(std::string(body.substr(p + 1, e - p - 1))).read = true;
                }
            }
        }
        script.where.push_back(with_number(lang::tr("this file, line %d"), script.line));
        out.push_back(std::move(script));
    }
    return out;
}

// --- the texts --------------------------------------------------------------------------------------------------------

std::string field_line(const FieldFact& field)
{
    std::string out = field.name;
    const std::string types = type_names(field.types);
    if (!types.empty()) {
        out += ": " + types;
    }
    if (field.calls > 0) {
        out += std::string(" - ") + with_number(field.calls == 1 ? lang::tr("passed once") : lang::tr("passed %d times"), field.calls);
    }
    if (!field.value.empty()) {
        out += std::string(" - ") + (field.value == "(flag)" ? std::string(lang::tr("a flag by default")) : std::string(lang::tr("default")) + " " + field.value);
    } else if (field.read && field.calls == 0) {
        out += std::string(" - ") + lang::tr("read by the script");
    }
    return out;
}

std::string about(const CommandFacts& command)
{
    std::string out;
    switch (command.kind) {
    case Kind::kCFunction:
        out = lang::tr("C function");
        break;
    case Kind::kScript:
        out = lang::tr("Script");
        if (!command.where.empty()) {
            out += " - " + command.where.front();
        }
        break;
    case Kind::kMember:
        out = lang::tr("Member function");
        if (!command.components.empty()) {
            std::string on;
            for (std::size_t i = 0; i < command.components.size() && i < 3; ++i) {
                on += (i == 0 ? "" : ", ") + command.components.at(i);
            }
            out += " (" + on + ")";
        }
        break;
    case Kind::kOther:
        out = lang::tr("Command");
        break;
    }
    if (command.missing) {
        out = lang::tr("Not a command of this game"); // (round EDOCS)
    } else if (!command.waits_doc.empty()) {
        out += std::string(" - ") + lang::tr("Waits:") + " " + command.waits_doc; // (round EDOCS: the documentation's)
    } else {
        out += " - ";
        out += command.waits == Waits::kYes ? lang::tr("Waits") : command.waits == Waits::kMaybe ? lang::tr("May wait") : lang::tr("Returns at once");
    }
    if (command.calls > 0) {
        out += std::string(" - ") + with_number(command.calls == 1 ? lang::tr("the game calls it once") : lang::tr("the game calls it %d times"), command.calls);
    }
    return out;
}

Signature signature(const CommandFacts& command, const CallSite& site, script_rules::Lang lang)
{
    // (round QEDIT) Q's: `Command name=int speed=float values Flag | Flag` - the fields at the statement's top level
    const bool q = lang == script_rules::Lang::kQ;
    const char* flag_mark = q ? "" : "N.";
    Signature sig;
    sig.pieces.push_back({.text = command.name + (q ? " " : "(")});
    // the fields shown: the most passed first, the one being typed always
    std::vector<const FieldFact*> shown;
    const FieldFact* active = nullptr;
    for (const FieldFact& f : command.fields) {
        if (site.in_fields && !site.field.empty() && lower(f.name) == lower(site.field)) {
            active = &f;
        }
    }
    for (const FieldFact& f : command.fields) {
        if (shown.size() < kMostSignatureFields || &f == active) {
            shown.push_back(&f);
        }
    }
    const bool more = command.fields.size() > shown.size();
    // (round EDOCS) a documented flag being typed (Q: a bare word where a field's name goes) - not an unknown field
    const FlagDoc* flag = nullptr;
    if (active == nullptr && site.in_fields && !site.field.empty()) {
        for (const FlagDoc& f : command.flag_docs) {
            if (lower(f.name) == lower(site.field)) {
                flag = &f;
            }
        }
    }
    const bool unknown_field = site.in_fields && !site.field.empty() && active == nullptr && flag == nullptr;
    if (!shown.empty() || unknown_field || site.in_fields) {
        const char* separator = q ? " " : ", ";
        if (!q) {
            sig.pieces.push_back({.text = "{ "});
        }
        bool first = true;
        for (const FieldFact* f : shown) {
            if (!first) {
                sig.pieces.push_back({.text = separator});
            }
            first = false;
            const std::string types = type_names(f->types);
            sig.pieces.push_back({.text = f->name + (types.empty() ? (q ? "=" : "") : (q ? "=" : ": ") + types), .active = f == active});
        }
        if (unknown_field) {
            sig.pieces.push_back({.text = std::string(first ? "" : separator) + site.field + "?", .active = true});
            first = false;
        }
        if (more) {
            sig.pieces.push_back({.text = first ? "..." : std::string(separator) + "..."});
        }
        if (!q) {
            sig.pieces.push_back({.text = " }"});
        }
    }
    const bool has_values = !command.values.empty() || !command.flags.empty();
    if (has_values || (!site.in_fields && command.fields.empty())) {
        if (sig.pieces.size() > 1) {
            sig.pieces.push_back({.text = q ? " " : ", "});
        }
        std::string values = type_names(command.values);
        std::string flags;
        for (std::size_t i = 0; i < command.flags.size() && i < 3; ++i) {
            flags += (i == 0 ? std::string() : std::string(" | ")) + flag_mark + command.flags.at(i);
        }
        if (command.flags.size() > 3) {
            flags += " | ...";
        }
        std::string text = values;
        if (!flags.empty()) {
            text += (text.empty() ? "" : (q ? " " : ", ")) + flags;
        }
        sig.pieces.push_back({.text = text.empty() ? "..." : text, .active = !site.in_fields});
    }
    if (!q) {
        sig.pieces.push_back({.text = ")"});
    } else if (!sig.pieces.empty() && sig.pieces.back().text.ends_with(' ')) {
        sig.pieces.back().text.pop_back(); // (a command with nothing to pass: its name alone)
    }
    // (round EDOCS) the documentation's text of what is being typed: a field, a flag, the unnamed values - else the
    // command's summary
    if (active != nullptr && !active->description.empty()) {
        sig.doc = active->description;
    } else if (flag != nullptr) {
        sig.doc = flag->name + " - " + flag->description;
    } else if (!site.in_fields && !command.value_docs.empty()) {
        const auto at = static_cast<std::size_t>(std::max(site.argument, 0));
        sig.doc = command.value_docs.size() == 1 || at >= command.value_docs.size() ? command.value_docs.front() : command.value_docs.at(at);
    } else {
        sig.doc = command.description;
    }
    if (active != nullptr) {
        sig.detail = field_line(*active);
    } else if (flag != nullptr) {
        sig.detail = std::string(lang::tr("A flag")) + " - " + (q ? "" : "N.") + flag->name;
    } else if (unknown_field) {
        sig.detail = site.field + ": " + lang::tr("not passed by the game's scripts");
    } else if (site.in_fields) {
        sig.detail = command.fields.empty() ? std::string(lang::tr("No fields seen in the game's scripts")) : std::string();
    } else {
        std::string text;
        if (!command.values.empty()) {
            text = std::string(lang::tr("Values:")) + " " + type_names(command.values);
        }
        if (!command.flags.empty()) {
            std::string flags;
            for (std::size_t i = 0; i < command.flags.size() && i < 6; ++i) {
                flags += (i == 0 ? std::string() : std::string(", ")) + flag_mark + command.flags.at(i);
            }
            text += (text.empty() ? "" : " - ") + std::string(lang::tr("Flags:")) + " " + flags;
        }
        sig.detail = text;
    }
    sig.about = about(command);
    return sig;
}

std::string not_fully_checked(const CommandFacts& command)
{
    return command.confidence == Confidence::kMedium || command.confidence == Confidence::kLow ? lang::tr("Not fully checked - parts of this may be incomplete or wrong.") : "";
}

std::vector<std::string> hover(const Word& word, const Knowledge& knowledge, script_rules::Lang lang, std::size_t* bright)
{
    const bool q = lang == script_rules::Lang::kQ;
    const char* flag_mark = q ? "" : "N.";
    std::vector<std::string> out;
    std::size_t bright_lines = 1;
    if (bright != nullptr) {
        *bright = bright_lines;
    }
    switch (word.kind) {
    case WordKind::kNone:
        return out;
    case WordKind::kNode: {
        const std::string info = knowledge.node_info ? knowledge.node_info(word.name) : std::string();
        if (q && info.empty() && knowledge.find(word.name) != nullptr) {
            break; // (round QEDIT: Q's names have no N. - a value that names a script or a command is told as one)
        }
        out.push_back((q ? "" : "N.") + word.name);
        out.push_back(info.empty() ? std::string(lang::tr("A name (no node of the level has it)")) : info);
        return out;
    }
    case WordKind::kField: {
        const CommandFacts* command = knowledge.find(word.command);
        if (command == nullptr) {
            return out;
        }
        for (const FieldFact& f : command->fields) {
            if (lower(f.name) == lower(word.name)) {
                out.push_back(field_line(f));
                if (!f.description.empty()) {
                    out.push_back(f.description); // (round EDOCS)
                    ++bright_lines;
                }
                out.push_back(std::string(lang::tr("A field of")) + " " + command->name);
                if (const std::string unsure = not_fully_checked(*command); !unsure.empty() && !f.description.empty()) {
                    out.push_back(unsure);
                }
                if (bright != nullptr) {
                    *bright = bright_lines;
                }
                return out;
            }
        }
        out.push_back(word.name + ": " + lang::tr("not passed by the game's scripts"));
        return out;
    }
    case WordKind::kScriptName:
    case WordKind::kCommand:
        break;
    }
    const CommandFacts* command = knowledge.find(word.name);
    if (command == nullptr) {
        if (knowledge.member && knowledge.member(word.name)) {
            out.push_back(word.name);
            out.emplace_back(lang::tr("Member function - no script of the game calls it"));
        }
        return out;
    }
    out.push_back(command->name + hint(*command));
    // (round EDOCS) the documentation: the summary, how fully it was checked, then the facts with each field's text,
    // the values and flags, what it returns, the notes and where the engine handles it
    if (!command->description.empty()) {
        out.push_back(command->description);
        ++bright_lines;
    }
    if (const std::string unsure = not_fully_checked(*command); !unsure.empty()) {
        out.push_back(unsure);
    }
    if (!command->missing || command->description.empty()) {
        out.push_back(about(*command)); // (a missing one's summary says it already)
    }
    for (std::size_t i = 0; i < command->fields.size() && i < kMostSignatureFields; ++i) {
        const FieldFact& f = command->fields.at(i);
        out.push_back("  " + field_line(f));
        if (!f.description.empty()) {
            out.push_back("      " + f.description);
        }
    }
    if (command->fields.size() > kMostSignatureFields) {
        out.push_back("  " + with_number(lang::tr("and %d more"), static_cast<int>(command->fields.size() - kMostSignatureFields)));
    }
    if (!command->value_docs.empty()) {
        out.emplace_back(lang::tr("Values:"));
        for (const std::string& v : command->value_docs) {
            out.push_back("  " + v);
        }
    } else if (!command->values.empty()) {
        out.push_back(std::string(lang::tr("Values:")) + " " + type_names(command->values));
    }
    if (!command->flag_docs.empty()) {
        out.emplace_back(lang::tr("Flags:"));
        for (const FlagDoc& f : command->flag_docs) {
            out.push_back("  " + std::string(flag_mark) + f.name + " - " + f.description);
        }
    } else if (!command->flags.empty()) {
        std::string flags;
        for (std::size_t i = 0; i < command->flags.size() && i < 8; ++i) {
            flags += (i == 0 ? std::string() : std::string(", ")) + flag_mark + command->flags.at(i);
        }
        out.push_back(std::string(lang::tr("Flags:")) + " " + flags);
    }
    if (!command->returns.empty()) {
        out.push_back(std::string(lang::tr("Returns:")) + " " + command->returns);
    }
    if (!command->notes.empty()) {
        out.push_back(command->notes);
    }
    if (!command->source.empty() && !command->missing) {
        out.push_back(std::string(lang::tr("Defined in")) + " " + command->source);
    }
    if (bright != nullptr) {
        *bright = bright_lines;
    }
    return out;
}

std::string hint(const CommandFacts& command)
{
    std::string out = "(";
    for (std::size_t i = 0; i < command.fields.size() && i < 4; ++i) {
        out += (i == 0 ? "" : ", ") + command.fields.at(i).name;
    }
    if (command.fields.size() > 4) {
        out += ", ...";
    }
    if (!command.flags.empty() || !command.values.empty()) {
        out += command.fields.empty() ? "..." : ", ...";
    }
    return out + ")";
}

std::string completion_detail(const CommandFacts& command)
{
    std::string out = command.description;
    if (const std::string unsure = not_fully_checked(command); !unsure.empty() && !out.empty()) {
        out += " " + unsure;
    }
    return out;
}

std::vector<FieldItem> complete_fields(const CommandFacts& command, std::string_view prefix, std::size_t limit)
{
    const std::string want = lower(prefix);
    std::vector<std::pair<int, const FieldFact*>> found;
    for (const FieldFact& f : command.fields) {
        const std::string key = lower(f.name);
        if (key.starts_with(want)) {
            found.emplace_back(0, &f);
        } else if (key.find(want) != std::string::npos) {
            found.emplace_back(1, &f);
        }
    }
    std::ranges::stable_sort(found, [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<FieldItem> out;
    for (const auto& [rank, f] : found) {
        if (out.size() >= limit) {
            break;
        }
        if (lower(f->name) == want) {
            continue; // (typed out already)
        }
        out.push_back({.name = f->name, .line = field_line(*f), .description = f->description});
    }
    return out;
}

// --- errors as you type -----------------------------------------------------------------------------------------------

bool check_due(DraftCheck* check, const std::string& text, const std::string& saved, uint32_t now, uint32_t pause_ms)
{
    if (text != check->seen) {
        check->seen = text;
        check->changed_at = now;
    }
    if (check->running || text == saved || (check->have && check->checked == text)) {
        return false;
    }
    return now - check->changed_at >= pause_ms;
}

void check_started(DraftCheck* check, const std::string& text)
{
    check->running = true;
    check->running_text = text;
}

void check_finished(DraftCheck* check, bool failed, int line, const std::string& error)
{
    check->running = false;
    check->have = true;
    check->checked = check->running_text;
    check->failed = failed;
    check->line = failed ? line : 0;
    check->error = failed ? error : std::string();
}

Mark mark_for(const DraftCheck& check, const std::string& text, const std::string& saved, bool file_failed, int file_line, const std::string& file_error)
{
    if (text == saved || !check.have) {
        return {.failed = file_failed, .line = file_failed ? file_line : 0, .error = file_failed ? file_error : std::string()};
    }
    return {.failed = check.failed, .line = check.line, .error = check.error, .draft = true};
}

} // namespace frontend::level_editor::script_assist
