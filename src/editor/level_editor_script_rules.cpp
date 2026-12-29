// NOT ORIGINAL - the level editor's script file and blocks: the pure parts (level_editor_script_rules.h).

#include "editor/level_editor_script_rules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"

namespace frontend::level_editor::script_rules {

namespace {

constexpr std::size_t kMaxName = 63;
constexpr std::size_t kNumberText = 48;
constexpr uint32_t kFnvBasis = 2166136261U;
constexpr uint32_t kFnvPrime = 16777619U;
constexpr unsigned char kFirstPrintable = 0x20;
constexpr unsigned char kDelete = 0x7F;
constexpr int kCamFrames = 90; // (a start / success shot: 1.5 s, as the levels' own shots run)
constexpr int kSayMilliseconds = 2500;
constexpr int kBlockIdDigits = 2;
constexpr const char* kBegin = "// editor:begin ";
constexpr const char* kEnd = "// editor:end ";

struct WhenInfo {
    const char* word;
    const char* title;
    bool object;
};
constexpr std::array<WhenInfo, kWhens> kWhenInfo = {{
    {.word = "near", .title = "Skater Comes Near", .object = true},
    {.word = "touched", .title = "Skater Touches It", .object = true},
    {.word = "entered", .title = "Skater Enters", .object = false},
    {.word = "hit", .title = "Hit", .object = true},
    {.word = "event", .title = "Gets an Event", .object = true},
    {.word = "started", .title = "Goal Starts", .object = false},
    {.word = "won", .title = "Goal Won", .object = false},
    {.word = "lost", .title = "Goal Lost", .object = false},
}};

struct DoInfo {
    const char* word;
    const char* title;
    bool object;
    Needs needs = Needs::kNothing;
};
constexpr std::array<DoInfo, kDos> kDoInfo = {{
    {.word = "anim", .title = "Play Animation", .object = true, .needs = Needs::kAnimation},
    {.word = "sound", .title = "Play Sound", .object = false},
    {.word = "path", .title = "Move Along Path", .object = true, .needs = Needs::kMotion},
    {.word = "move", .title = "Move By", .object = true, .needs = Needs::kMotion},
    {.word = "seton", .title = "Show Set", .object = false},
    {.word = "setoff", .title = "Hide Set", .object = false},
    {.word = "send", .title = "Send Event", .object = false},
    {.word = "count", .title = "Add to Goal Counter", .object = false},
    {.word = "say", .title = "Say", .object = false},
    {.word = "wait", .title = "Wait", .object = false},
}};

std::string number_text(float value)
{
    std::array<char, kNumberText> buffer{};
    text::format_to(buffer, "%.9g", static_cast<double>(value));
    return buffer.data();
}

// A float where only a float will do (a speed): f(10) for a whole number, as the emitter writes one.
std::string float_text(float value)
{
    const std::string text = number_text(value);
    return text.find_first_of(".eE") == std::string::npos ? "f(" + text + ")" : text;
}

std::string vec_text(Vec3 v)
{
    return "vec(" + number_text(v.x) + ", " + number_text(v.y) + ", " + number_text(v.z) + ")";
}

// A TypeScript string literal (bytes outside printable ASCII as \xNN, as the emitter writes them).
std::string string_literal(const std::string& text)
{
    std::string out = "\"";
    for (const char character : text) {
        const auto u = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\') {
            out += '\\';
            out += character;
        } else if (u < kFirstPrintable || u >= kDelete) {
            std::array<char, 8> hex{};
            text::format_to(hex, "\\x%02x", static_cast<unsigned>(u));
            out += hex.data();
        } else {
            out += character;
        }
    }
    return out + "\"";
}

std::string name_ref(const std::string& name) { return "N." + name; }

bool same_text(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// A record's words: key=value pairs, a value in quotes keeping its spaces.
std::vector<std::string> record_words(const std::string& text)
{
    std::vector<std::string> words;
    std::string word;
    bool quoted = false;
    for (const char character : text) {
        if (character == '"') {
            quoted = !quoted;
            word += character;
        } else if (character == ' ' && !quoted) {
            if (!word.empty()) {
                words.push_back(word);
                word.clear();
            }
        } else {
            word += character;
        }
    }
    if (!word.empty()) {
        words.push_back(word);
    }
    return words;
}

std::string unquoted(const std::string& value)
{
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

bool read_float(const std::string& text, float* out)
{
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end == nullptr || *end != '\0') {
        return false;
    }
    *out = value;
    return true;
}

std::vector<std::string> split(const std::string& text, char separator)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t end = text.find(separator, at);
        if (end == std::string::npos) {
            end = text.size();
        }
        out.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

std::string fail_with(std::string* why, const std::string& text)
{
    if (why) {
        *why = text;
    }
    return text;
}

// --- the regions' code in either language (round QEDIT) -----------------------------------------------------------
//
// Each statement the editor writes is a call - [on an object] a command with its arguments, each a field (`key`) or a
// value given bare - written as the file's language writes it: TypeScript `yield* on(N.obj).Cmd(value, { key:
// value });`, Q (NeverScript's syntax, docs/neverscript.md) `obj:Cmd value key=value` - the same program either way
// (tools/editor_q.test.ts compiles the sample of both and compares). Q is written as NeverScript's decompiler writes
// it (no spaces round `=`, floats with a point, a vector `(x, y, z)`), so a region made again from the .qb reads the same.

// The names NeverScript reads as its keywords (its lexer's list, case as it is): a name spelled so is escaped `name`.
bool q_keyword(std::string_view name)
{
    static constexpr std::array<std::string_view, 18> kWords = {"Begin",  "Repeat", "and",   "break",   "case",    "default",
                                                                "else",   "endswitch", "if", "or",      "random",  "random2",
                                                                "random3", "randomrange", "return", "script", "switch", "while"};
    return std::ranges::find(kWords, name) != kWords.end();
}

bool plain_name(std::string_view name)
{
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front())) != 0) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; });
}

struct Arg {
    std::string key; // "" a value given bare
    std::string value;
};

struct Out {
    Lang lang = Lang::kTs;

    [[nodiscard]] bool q() const { return lang == Lang::kQ; }
    // A name as a value: N.x / x.
    [[nodiscard]] std::string ref(const std::string& name) const
    {
        if (!q()) {
            return name_ref(name);
        }
        return plain_name(name) && !q_keyword(name) ? name : "`" + name + "`";
    }
    // An integer where the value is whole, else a float (the same in both: 12, 0.5).
    [[nodiscard]] static std::string num(float value) { return number_text(value); }
    // A float where only a float will do: f(10) / 10.0.
    [[nodiscard]] std::string flt(float value) const
    {
        if (!q()) {
            return float_text(value);
        }
        const std::string text = number_text(value);
        return text.find_first_of(".eE") == std::string::npos ? text + ".0" : text;
    }
    [[nodiscard]] std::string vec(Vec3 v) const
    {
        return q() ? "(" + flt(v.x) + ", " + flt(v.y) + ", " + flt(v.z) + ")" : vec_text(v);
    }
    // A string: TypeScript's literal (\xNN past printable ASCII); Q's bytes as they are, \" and \\ escaped (NeverScript
    // reads them so).
    [[nodiscard]] std::string str(const std::string& text) const
    {
        if (!q()) {
            return string_literal(text);
        }
        std::string out = "\"";
        for (const char character : text) {
            if (character == '"' || character == '\\') {
                out += '\\';
            }
            out += character;
        }
        return out + "\"";
    }
    // A structure's members (values bare, fields keyed): s(...) / { ... }.
    [[nodiscard]] std::string call(const std::string& target, const std::string& command, const std::vector<Arg>& args) const
    {
        std::string out;
        if (q()) {
            out = (target.empty() ? std::string() : ref(target) + ":") + command;
            for (const Arg& arg : args) {
                out += " " + (arg.key.empty() ? arg.value : ref(arg.key) + "=" + arg.value);
            }
            return out;
        }
        out = (target.empty() ? std::string() : "on(" + name_ref(target) + ").") + command + "(";
        std::string pieces;
        std::size_t i = 0;
        while (i < args.size()) {
            pieces += pieces.empty() ? "" : ", ";
            if (core::at(args, i).key.empty()) {
                pieces += core::at(args, i).value;
                ++i;
                continue;
            }
            std::string fields;
            for (; i < args.size() && !core::at(args, i).key.empty(); ++i) {
                fields += (fields.empty() ? "" : ", ") + core::at(args, i).key + ": " + core::at(args, i).value;
            }
            pieces += "{ " + fields + " }";
        }
        return out + pieces + ")";
    }
    // One statement of a script body (`indent` in).
    void statement(std::string* body, const std::string& call_text, const std::string& indent = "    ") const
    {
        *body += q() ? indent + call_text + "\n" : indent + "yield* " + call_text + ";\n";
    }
    void call_statement(std::string* body, const std::string& target, const std::string& command, const std::vector<Arg>& args) const
    {
        statement(body, call(target, command, args));
    }
    [[nodiscard]] std::string script_open(const std::string& name) const
    {
        return q() ? "script " + ref(name) + " {\n" : "script(" + string_literal(name) + ", function* (p) {\n";
    }
    [[nodiscard]] std::string script_close() const { return q() ? "}\n" : "});\n"; }
};

void step_statements(const Step& step, const std::string& owner, bool owner_is_object, const Writer& writer,
                     std::string* body)
{
    const Out out{.lang = writer.lang};
    const std::string& on = step.target;
    const bool own = step.target.empty();
    // (a ped's walk stopped before a move of it: its ped logic would override the move - Writer::walks_path)
    const bool stops_walk = (step.what == Do::kMove || step.what == Do::kPath) && writer.walks_path &&
                            writer.walks_path(own ? owner : step.target);
    if (stops_walk) {
        out.call_statement(body, on, "Ped_StopMoving", {});
    }
    switch (step.what) {
    case Do::kAnim: {
        std::vector<Arg> args = {{.key = "Anim", .value = out.ref(step.name)}};
        if (step.cycle) {
            args.push_back({.key = {}, .value = out.ref("Cycle")});
        }
        out.call_statement(body, on, "Obj_PlayAnim", args);
        if (own && !step.cycle) {
            out.call_statement(body, {}, "Obj_WaitAnimFinished", {});
        }
        break;
    }
    case Do::kSound:
        if (!own || owner_is_object) {
            out.call_statement(body, on, "Obj_PlaySound", {{.key = {}, .value = out.ref(step.name)}});
        } else {
            out.call_statement(body, {}, "PlaySound", {{.key = {}, .value = out.ref(step.name)}});
        }
        break;
    case Do::kPath: {
        std::vector<std::string> nodes = writer.path_nodes ? writer.path_nodes(step.name) : std::vector<std::string>{};
        if (nodes.empty()) {
            nodes.push_back(step.name);
        }
        for (const std::string& node : nodes) {
            out.call_statement(body, on, "Obj_MoveToNode", {{.key = "name", .value = out.ref(node)}, {.key = "speed", .value = out.flt(step.amount)}});
            if (own) {
                out.call_statement(body, {}, "Obj_WaitMove", {});
            }
        }
        break;
    }
    case Do::kMove:
        out.call_statement(body, on, "Obj_MoveToRelPos", {{.key = {}, .value = out.vec(step.offset)}, {.key = "Speed", .value = out.flt(step.amount)}});
        if (own) {
            out.call_statement(body, {}, "Obj_WaitMove", {});
        }
        break;
    case Do::kSetOn:
    case Do::kSetOff:
        // (the set's own switch - level_editor_sets.h: create / kill prefix="<set>")
        out.call_statement(body, {}, step.what == Do::kSetOn ? "create" : "kill", {{.key = "prefix", .value = out.str(step.name)}});
        break;
    case Do::kSend:
        out.call_statement(body, {}, "SendException", {{.key = {}, .value = out.ref(step.name)}, {.key = "name", .value = out.ref(step.target)}});
        break;
    case Do::kCount:
        out.call_statement(body, {}, "GoalManager_GotCounterObject", {{.key = "name", .value = out.ref(step.name)}});
        break;
    case Do::kSay:
        out.call_statement(body, {}, "create_panel_message",
                           {{.key = "id", .value = out.ref("ed_say")}, {.key = "text", .value = out.str(step.text)},
                            {.key = "time", .value = std::to_string(kSayMilliseconds)}});
        break;
    case Do::kWait:
        out.call_statement(body, {}, "Wait", {{.key = {}, .value = out.flt(step.amount)}, {.key = {}, .value = out.ref("seconds")}});
        break;
    }
    // (the owner's own move waited for above: then on along its own path)
    if (stops_walk && own && step.walk_on) {
        out.call_statement(body, {}, "Ped_StartMoving", {});
    }
}

std::string when_comment(const Block& block)
{
    std::string text = block.owner + ": " + when_title(block.when);
    if (block.when == When::kEvent) {
        text += " " + block.event;
    } else if (when_is_goal(block.when)) {
        text += " (" + block.goal + ")";
    }
    return "// " + text + "\n";
}

std::string region_text(const Region& region)
{
    std::array<char, 16> hash{};
    text::format_to(hash, "#%08x", text_hash(region.body));
    return kBegin + region.kind + " " + region.key + " " + hash.data() + "\n" + region.body + kEnd + region.kind + " " +
           region.key + "\n";
}

std::string without_cr(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (const char character : text) {
        if (character != '\r') {
            out += character;
        }
    }
    return out;
}

// A parsed file: free text and regions in order.
struct Piece {
    bool region = false;
    std::string text; // free text, or the region's body
    std::string kind, key;
    uint32_t hash = 0;
};

bool parse_pieces(const std::string& text, std::vector<Piece>* out, std::string* why)
{
    const std::string_view begin = kBegin;
    const std::string_view end = kEnd;
    Piece free;
    Piece* open = nullptr;
    Piece region;
    std::set<std::string> seen; // (a region's kind and key once: which of two would the editor write?)
    std::size_t at = 0;
    int line_number = 0;
    while (at < text.size()) {
        std::size_t stop = text.find('\n', at);
        stop = stop == std::string::npos ? text.size() : stop + 1;
        const std::string line = text.substr(at, stop - at);
        at = stop;
        ++line_number;
        std::string_view view = line;
        if (view.ends_with('\n')) {
            view.remove_suffix(1); // (the markers' words without the line's end)
        }
        if (view.starts_with(begin)) {
            if (open) {
                *why = "line " + std::to_string(line_number) + ": an editor:begin inside another";
                return false;
            }
            const std::vector<std::string> words = record_words(std::string(view.substr(begin.size())));
            if (words.size() < 3 || words.at(2).size() != 9 || words.at(2).front() != '#') {
                *why = "line " + std::to_string(line_number) + ": an editor:begin line that isn't the editor's";
                return false;
            }
            if (!free.text.empty()) {
                out->push_back(free);
                free = {};
            }
            region = {.region = true,
                      .text = {},
                      .kind = words.at(0),
                      .key = words.at(1),
                      .hash = static_cast<uint32_t>(std::strtoul(words.at(2).c_str() + 1, nullptr, 16))};
            open = &region;
        } else if (view.starts_with(end)) {
            const std::vector<std::string> words = record_words(std::string(view.substr(end.size())));
            if (!open || words.size() < 2 || words.at(0) != open->kind || words.at(1) != open->key) {
                *why = "line " + std::to_string(line_number) + ": an editor:end with no editor:begin";
                return false;
            }
            if (!seen.insert(region.kind + " " + region.key).second) {
                *why = "line " + std::to_string(line_number) + ": " + region.kind + " " + region.key + " is there twice";
                return false;
            }
            out->push_back(region);
            open = nullptr;
        } else if (open) {
            open->text += line;
        } else {
            free.text += line;
        }
    }
    if (open) {
        *why = "the editor:end of " + open->kind + " " + open->key + " is missing";
        return false;
    }
    if (!free.text.empty()) {
        out->push_back(free);
    }
    return true;
}

} // namespace

const char* when_word(When when) { return core::at(kWhenInfo, static_cast<std::size_t>(when)).word; }
const char* when_title(When when) { return core::at(kWhenInfo, static_cast<std::size_t>(when)).title; }
bool when_needs_object(When when) { return core::at(kWhenInfo, static_cast<std::size_t>(when)).object; }
bool when_is_goal(When when) { return when == When::kGoalStarted || when == When::kGoalWon || when == When::kGoalLost; }

bool when_from_word(const std::string& word, When* when)
{
    for (std::size_t i = 0; i < kWhenInfo.size(); ++i) {
        if (word == core::at(kWhenInfo, i).word) {
            *when = static_cast<When>(i);
            return true;
        }
    }
    return false;
}

const char* do_word(Do what) { return core::at(kDoInfo, static_cast<std::size_t>(what)).word; }
const char* do_title(Do what) { return core::at(kDoInfo, static_cast<std::size_t>(what)).title; }
bool do_needs_object(Do what) { return core::at(kDoInfo, static_cast<std::size_t>(what)).object; }
Needs do_needs(Do what) { return core::at(kDoInfo, static_cast<std::size_t>(what)).needs; }

bool do_from_word(const std::string& word, Do* what)
{
    for (std::size_t i = 0; i < kDoInfo.size(); ++i) {
        if (word == core::at(kDoInfo, i).word) {
            *what = static_cast<Do>(i);
            return true;
        }
    }
    return false;
}

bool same_block(const Block& a, const Block& b) { return block_record(a) == block_record(b); }

bool valid_name(const std::string& name)
{
    if (name.empty() || name.size() > kMaxName || std::isalpha(static_cast<unsigned char>(name.front())) == 0) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; });
}

std::string clean_say(const std::string& text)
{
    std::string out;
    for (const char character : text) {
        const auto u = static_cast<unsigned char>(character);
        if (u < kFirstPrintable || u == kDelete || character == '"' || character == ';' || character == '#' ||
            character == '\\') {
            continue;
        }
        if (out.size() >= kMaxSayText) {
            break;
        }
        out += character;
    }
    const std::size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos) {
        return "";
    }
    return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

std::string step_text(const Step& step)
{
    std::string verb = do_word(step.what);
    const bool has_target = step.what == Do::kAnim || step.what == Do::kSound || step.what == Do::kPath || step.what == Do::kMove;
    if (has_target && !step.target.empty()) {
        verb += "@" + step.target;
    }
    switch (step.what) {
    case Do::kAnim:
        return verb + " " + step.name + (step.cycle ? " cycle" : "");
    case Do::kSound:
    case Do::kSetOn:
    case Do::kSetOff:
    case Do::kCount:
        return verb + " " + step.name;
    case Do::kPath:
        return verb + " " + step.name + " " + number_text(step.amount) + (step.walk_on ? " walk" : "");
    case Do::kMove:
        return verb + " " + number_text(step.offset.x) + "," + number_text(step.offset.y) + "," + number_text(step.offset.z) +
               " " + number_text(step.amount) + (step.walk_on ? " walk" : "");
    case Do::kSend:
        return verb + " " + step.name + " " + step.target;
    case Do::kSay:
        return verb + " " + clean_say(step.text);
    case Do::kWait:
        return verb + " " + number_text(step.amount);
    }
    return verb;
}

bool read_step(const std::string& text, Step* out, std::string* why)
{
    std::vector<std::string> words = record_words(text);
    if (words.empty()) {
        fail_with(why, "an empty step");
        return false;
    }
    Step step;
    std::string verb = words.front();
    const std::size_t at = verb.find('@');
    if (at != std::string::npos) {
        step.target = verb.substr(at + 1);
        verb.resize(at);
        if (!valid_name(step.target)) {
            fail_with(why, "a step's target isn't a name: " + step.target);
            return false;
        }
    }
    if (!do_from_word(verb, &step.what)) {
        fail_with(why, "no step called " + verb);
        return false;
    }
    if (!step.target.empty() && !do_needs_object(step.what) && step.what != Do::kSound) {
        fail_with(why, std::string("a ") + verb + " step takes no target");
        return false;
    }
    // (a move / path of the owner may end "walk": walk on after it - Step::walk_on)
    if ((step.what == Do::kPath || step.what == Do::kMove) && words.size() == 4 && words.back() == "walk") {
        if (!step.target.empty()) {
            fail_with(why, "only the owner's own move walks on");
            return false;
        }
        step.walk_on = true;
        words.pop_back();
    }
    const std::size_t args = words.size() - 1;
    auto need = [&](std::size_t count) {
        if (args != count) {
            fail_with(why, std::string("a ") + verb + " step takes " + std::to_string(count) + " values");
            return false;
        }
        return true;
    };
    switch (step.what) {
    case Do::kAnim:
        if (args != 1 && !(args == 2 && words.at(2) == "cycle")) {
            fail_with(why, "anim takes an animation (and cycle)");
            return false;
        }
        step.name = words.at(1);
        step.cycle = args == 2;
        break;
    case Do::kSound:
    case Do::kSetOn:
    case Do::kSetOff:
    case Do::kCount:
        if (!need(1)) {
            return false;
        }
        step.name = words.at(1);
        break;
    case Do::kPath:
        if (!need(2) || !read_float(words.at(2), &step.amount)) {
            fail_with(why, "path takes a node and a speed");
            return false;
        }
        step.name = words.at(1);
        break;
    case Do::kMove: {
        const std::vector<std::string> xyz = args == 2 ? split(words.at(1), ',') : std::vector<std::string>{};
        if (xyz.size() != 3 || !read_float(xyz.at(0), &step.offset.x) || !read_float(xyz.at(1), &step.offset.y) ||
            !read_float(xyz.at(2), &step.offset.z) || !read_float(words.at(2), &step.amount)) {
            fail_with(why, "move takes x,y,z and a speed");
            return false;
        }
        break;
    }
    case Do::kSend:
        if (!need(2)) {
            return false;
        }
        step.name = words.at(1);
        step.target = words.at(2);
        break;
    case Do::kSay: {
        const std::size_t space = text.find(' ');
        step.text = space == std::string::npos ? std::string() : clean_say(text.substr(space + 1));
        break;
    }
    case Do::kWait:
        if (!need(1) || !read_float(words.at(1), &step.amount) || step.amount < 0.0F) {
            fail_with(why, "wait takes seconds");
            return false;
        }
        break;
    }
    const bool named = step.what != Do::kSay && step.what != Do::kWait && step.what != Do::kMove;
    if (named && !valid_name(step.name)) {
        fail_with(why, "not a name: " + step.name);
        return false;
    }
    if (step.what == Do::kSend && !valid_name(step.target)) {
        fail_with(why, "not a name: " + step.target);
        return false;
    }
    *out = step;
    return true;
}

std::string block_record(const Block& block)
{
    std::string out = "block " + block.id + " owner=" + block.owner + " when=" + when_word(block.when);
    if (block.when == When::kNear || block.when == When::kTouched) {
        out += " radius=" + number_text(block.radius);
    }
    if (block.when == When::kEvent) {
        out += " event=" + block.event;
    }
    if (when_is_goal(block.when)) {
        out += " goal=" + block.goal;
    }
    std::string steps;
    for (const Step& step : block.steps) {
        steps += (steps.empty() ? "" : ";") + step_text(step);
    }
    return out + " do=\"" + steps + "\"";
}

bool read_block_record(const std::string& text, Block* out, std::string* why)
{
    std::vector<std::string> words = record_words(text);
    if (!words.empty() && words.front() == "block") {
        words.erase(words.begin());
    }
    if (words.empty() || !valid_name(words.front())) {
        fail_with(why, "a block with no id");
        return false;
    }
    Block block;
    block.id = words.front();
    std::set<std::string> seen;
    bool have_when = false;
    for (std::size_t i = 1; i < words.size(); ++i) {
        const std::string& word = words.at(i);
        const std::size_t equals = word.find('=');
        if (equals == std::string::npos) {
            fail_with(why, "not key=value: " + word);
            return false;
        }
        const std::string key = word.substr(0, equals);
        const std::string value = unquoted(word.substr(equals + 1));
        if (!seen.insert(key).second) {
            fail_with(why, key + " twice");
            return false;
        }
        if (key == "owner") {
            block.owner = value;
        } else if (key == "when") {
            have_when = when_from_word(value, &block.when);
            if (!have_when) {
                fail_with(why, "no when called " + value);
                return false;
            }
        } else if (key == "radius") {
            if (!read_float(value, &block.radius) || block.radius <= 0.0F) {
                fail_with(why, "a radius that isn't a number above 0");
                return false;
            }
        } else if (key == "event") {
            block.event = value;
        } else if (key == "goal") {
            block.goal = value;
        } else if (key == "do") {
            if (!value.empty()) {
                for (const std::string& part : split(value, ';')) {
                    Step step;
                    if (!read_step(part, &step, why)) {
                        return false;
                    }
                    block.steps.push_back(step);
                }
            }
        } // (an unknown key: a later build's - skipped)
    }
    if (!valid_name(block.owner) || !have_when) {
        fail_with(why, "a block needs an owner and a when");
        return false;
    }
    if (block.when == When::kEvent && !valid_name(block.event)) {
        fail_with(why, "an event block needs its event");
        return false;
    }
    if (when_is_goal(block.when) && !valid_name(block.goal)) {
        fail_with(why, "a goal block needs its goal");
        return false;
    }
    *out = block;
    return true;
}

std::string fresh_block_id(const std::vector<Block>& blocks)
{
    for (int n = 1;; ++n) {
        std::string digits = std::to_string(n);
        while (digits.size() < static_cast<std::size_t>(kBlockIdDigits)) {
            digits.insert(digits.begin(), '0');
        }
        const std::string id = "ed_block" + digits;
        if (std::ranges::none_of(blocks, [&](const Block& block) { return same_text(block.id, id); })) {
            return id;
        }
    }
}

std::string block_problem(const Block& block, const Facts& facts)
{
    auto is = [](const std::function<bool(const std::string&)>& test, const std::string& name) { return test && test(name); };
    const bool owner_object = is(facts.is_object, block.owner);
    const bool owner_trigger = is(facts.is_trigger, block.owner);
    if (!owner_object && !owner_trigger) {
        return "no object or trigger called " + block.owner;
    }
    if (when_needs_object(block.when) && !owner_object) {
        return std::string("\"") + when_title(block.when) + "\" needs an object, not a trigger";
    }
    if (block.when == When::kEntered && !owner_trigger) {
        return std::string("\"") + when_title(block.when) + "\" needs a trigger volume";
    }
    if (when_is_goal(block.when) && !is(facts.is_goal, block.goal)) {
        return "no script goal " + block.goal;
    }
    if (block.steps.empty()) {
        return "it does nothing yet";
    }
    for (const Step& step : block.steps) {
        const std::string& acts_on = step.target.empty() ? block.owner : step.target;
        if (do_needs_object(step.what) && !is(facts.is_object, acts_on)) {
            return std::string("\"") + do_title(step.what) + "\" needs an object (" + acts_on + " isn't one)";
        }
        const Needs needs = do_needs(step.what);
        if (needs != Needs::kNothing && facts.has && !facts.has(acts_on, needs)) {
            return std::string("\"") + do_title(step.what) + "\" needs an object that " +
                   (needs == Needs::kMotion ? "moves" : "animates") + " (" + acts_on + " doesn't)";
        }
        if (step.what == Do::kSend && !is(facts.is_object, step.target)) {
            return "the event goes to " + step.target + ", which isn't an object";
        }
        if (step.what == Do::kCount && !is(facts.is_counter_goal, step.name)) {
            return "no counter goal " + step.name;
        }
    }
    return "";
}

std::string goal_add_script(const std::string& goal) { return goal + "_add"; }

uint32_t text_hash(const std::string& text)
{
    uint32_t hash = kFnvBasis;
    for (const char character : text) {
        if (character == '\r') {
            continue;
        }
        hash ^= static_cast<unsigned char>(character);
        hash *= kFnvPrime;
    }
    return hash;
}

namespace {

// (round EDSCRIPT3) The radius a block's When is a state of - the skater inside the owner's radius: the object's
// proximity component posts its event EVERY frame the skater is inside (object_proximity.cpp tick_frame), and an
// exception handler runs again from its start each time (a near block's send and move were started 60 times a second:
// the receiving ped's block never got past its move). So a block on one fires once each time the skater comes in, as
// the stock scripts' handlers do (BO_Pigeon_Fly / BO_Pigeon_Return, BO_Blader_Trick_Near): its first statement takes its
// exception off, its last sets the way out - the out event at twice the radius (the pigeons' 10 / 20 feet) - whose
// handler (<block>_rearm) takes that off and puts the block's exception back. nullptr: a When that fires once (hit, an
// event, a goal's hooks).
struct RadiusState {
    const char* in_event;
    const char* out_event;
    const char* out_radius;
};
const RadiusState* radius_state(When when)
{
    static constexpr RadiusState kNear = {.in_event = "ObjectInRadius", .out_event = "ObjectOutofRadius", .out_radius = "Obj_SetOuterRadius"};
    static constexpr RadiusState kTouched = {
        .in_event = "ObjectInAvoidRadius", .out_event = "ObjectOutofAvoidRadius", .out_radius = "Obj_SetOuterAvoidRadius"};
    if (when == When::kNear) {
        return &kNear;
    }
    return when == When::kTouched ? &kTouched : nullptr;
}
constexpr float kOutRadiusTimes = 2.0F;

} // namespace

Region block_region(const Block& block, const Writer& writer)
{
    const bool owner_is_object = writer.is_object && writer.is_object(block.owner);
    const RadiusState* state = owner_is_object && when_needs_object(block.when) ? radius_state(block.when) : nullptr;
    const Out out{.lang = writer.lang};
    std::string body = when_comment(block);
    body += out.script_open(block.id);
    if (state != nullptr) {
        out.call_statement(&body, {}, "Obj_ClearObjectException", {{.key = {}, .value = out.ref(state->in_event)}});
    }
    for (const Step& step : block.steps) {
        step_statements(step, owner_is_object ? block.owner : std::string(), owner_is_object, writer, &body);
    }
    if (state != nullptr) {
        const std::string rearm = block.id + "_rearm";
        out.call_statement(&body, {}, state->out_radius, {{.key = {}, .value = Out::num(block.radius * kOutRadiusTimes)}});
        out.call_statement(&body, {}, "Obj_SetObjectException", {{.key = "Ex", .value = out.ref(state->out_event)}, {.key = "Scr", .value = out.ref(rearm)}});
        body += out.script_close();
        body += out.script_open(rearm);
        out.call_statement(&body, {}, "Obj_ClearObjectException", {{.key = {}, .value = out.ref(state->out_event)}});
        out.call_statement(&body, {}, state->out_radius, {{.key = {}, .value = "0"}});
        out.call_statement(&body, {}, "Obj_SetObjectException", {{.key = "Ex", .value = out.ref(state->in_event)}, {.key = "Scr", .value = out.ref(block.id)}});
    }
    body += out.script_close();
    return {.kind = "block", .key = block.id, .body = body};
}

Region setup_region(const std::vector<Block>& blocks, Lang lang)
{
    // Each object block's handler on its owner (and the proximity radius it reads), run when the edited copy starts.
    const Out out{.lang = lang};
    std::string body = "// The blocks' handlers on their objects.\n" + out.script_open(kSetupScript);
    for (const Block& block : blocks) {
        if (!when_needs_object(block.when)) {
            continue;
        }
        std::string event;
        switch (block.when) {
        case When::kNear:
            out.call_statement(&body, block.owner, "Obj_SetInnerRadius", {{.key = {}, .value = Out::num(block.radius)}});
            event = "ObjectInRadius";
            break;
        case When::kTouched:
            out.call_statement(&body, block.owner, "Obj_SetInnerAvoidRadius", {{.key = {}, .value = Out::num(block.radius)}});
            event = "ObjectInAvoidRadius";
            break;
        case When::kHit:
            event = "PedHitByProjectile";
            break;
        default:
            event = block.event;
            break;
        }
        out.call_statement(&body, block.owner, "Obj_SetObjectException", {{.key = "Ex", .value = out.ref(event)}, {.key = "Scr", .value = out.ref(block.id)}});
    }
    body += out.script_close();
    return {.kind = "setup", .key = "blocks", .body = body};
}

Region goal_region(const GoalScript& goal, Lang lang)
{
    const Out out{.lang = lang};
    const bool q = out.q();
    std::string fields;
    auto field = [&](const std::string& key, const std::string& value) {
        fields += q ? "        " + key + "=" + value + "\n" : "                " + key + ": " + value + ",\n";
    };
    auto names_list = [&](const std::vector<std::string>& names) {
        std::string list = "[";
        for (std::size_t i = 0; i < names.size(); ++i) {
            list += (i ? (q ? " " : ", ") : "") + out.ref(core::at(names, i));
        }
        return list + "]";
    };
    auto flags = [](std::size_t count) {
        std::vector<std::string> made;
        for (std::size_t i = 1; i <= count; ++i) {
            made.push_back("got_" + std::to_string(i));
        }
        return made;
    };
    auto with_flags = [&](const std::vector<std::string>& ids) {
        std::string list = "[";
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const std::string flag = out.ref("got_" + std::to_string(i + 1));
            list += q ? std::string(i ? " " : "") + "{id=" + out.ref(core::at(ids, i)) + " flag=" + flag + "}"
                      : std::string(i ? ", " : "") + "{ id: " + out.ref(core::at(ids, i)) + ", flag: " + flag + " }";
        }
        return list + "]";
    };
    auto cam = [&](const Cam& shot) {
        if (q) {
            return "[{virtual_cam targetid=world targetOffset=" + out.vec(shot.target) + " positionOffset=" + out.vec(shot.position) +
                   " frames=" + std::to_string(kCamFrames) + " skippable=1 play_hold=1}]";
        }
        return "[s(N.virtual_cam, { targetid: N.world, targetOffset: " + vec_text(shot.target) +
               ", positionOffset: " + vec_text(shot.position) + ", frames: " + std::to_string(kCamFrames) +
               ", skippable: 1, play_hold: 1 })]";
    };
    field("goal_text", out.str(goal.text.empty() ? goal.name : goal.text));
    field("view_goals_text", out.str(goal.name));
    field("goal_description", out.str(goal.text));
    if (!goal.win.empty()) {
        field("win_message", out.str(goal.win));
    }
    field("time", std::to_string(goal.time));
    field("trigger_obj_id", out.ref(goal.pro_node));
    field("restart_node", out.ref(goal.restart_node));
    field("reward_points", std::to_string(goal.reward));
    field("goal_start_script", out.ref(goal.id + "_start"));
    field("goal_success_script", out.ref(goal.id + "_won"));
    field("goal_fail_script", out.ref(goal.id + "_lost"));
    field("goal_deactivate_script", out.ref(goal.id + "_end"));
    if (goal.has_start_cam) {
        field("start_cam_anims", cam(goal.start_cam));
    }
    if (goal.has_win_cam) {
        field("success_cam_anims", cam(goal.win_cam));
    }
    std::vector<std::string> flagged; // (the type's bare flags after the fields)
    if (goal.kind == "counter") {
        field("number", std::to_string(goal.count));
        field("counter_objects", "[]");
        field("hud_counter_caption", out.str(goal.name));
        flagged.emplace_back("use_hud_counter");
    } else if (goal.kind == "score") {
        field("score", std::to_string(goal.score));
    } else if (goal.kind == "race") {
        field("race_waypoints", with_flags(goal.checkpoints));
        field("goal_flags", names_list(flags(goal.checkpoints.size())));
        field("race_total_laps", std::to_string(goal.laps));
    } else if (goal.kind == "collect") {
        field("goal_collect_objects", with_flags(goal.collect));
        field("goal_flags", names_list(flags(goal.collect.size())));
    } else if (goal.kind == "gaps") {
        field("goal_flags", names_list(flags(goal.gaps.size())));
    } else if (goal.kind == "trickspot") {
        field("trick_object_prefix", out.str(goal.trick_set));
    }
    if (goal.locked) {
        flagged.emplace_back("unlocked_by_another");
    }
    std::string body = "// " + goal.name + ": a " + goal.kind + " goal\n";
    body += out.script_open(goal_add_script(goal.id));
    if (q) {
        // (the structure over lines, as TypeScript's: a line end inside a structure is nothing to the game)
        body += "    GoalManager_AddGoal name=" + out.ref(goal.id) + " params={\n        " + out.ref(goal.params_global) + "\n" + fields +
                "        " + out.ref("edited_goal") + "\n";
        for (const std::string& flag : flagged) {
            body += "        " + out.ref(flag) + "\n";
        }
        body += "    }\n";
    } else {
        std::string flag_text;
        for (const std::string& flag : flagged) {
            flag_text += ", " + out.ref(flag);
        }
        body += "    yield* GoalManager_AddGoal({\n        name: " + name_ref(goal.id) + ",\n        params: s(\n            " +
                name_ref(goal.params_global) + ",\n            {\n" + fields + "            },\n            N.edited_goal" +
                flag_text + ",\n        ),\n    });\n";
    }
    out.call_statement(&body, {}, "GoalManager_InitializeGoal", {{.key = "name", .value = out.ref(goal.id)}});
    body += out.script_close();
    auto hook = [&](const char* suffix, const std::vector<GoalScript::Spawn>& spawns, const std::vector<std::string>& unlocks) {
        body += out.script_open(goal.id + suffix);
        for (const std::string& other : unlocks) {
            out.call_statement(&body, {}, "GoalManager_UnlockGoal", {{.key = "name", .value = out.ref(other)}});
        }
        for (const GoalScript::Spawn& spawn : spawns) {
            out.call_statement(&body, spawn.object, spawn.object.empty() ? "SpawnScript" : "Obj_SpawnScript",
                               {{.key = {}, .value = out.ref(spawn.script)}});
        }
        body += out.script_close();
    };
    auto set_ops = [&](const std::vector<GoalScript::SetOp>& ops, const std::string& indent) {
        for (const GoalScript::SetOp& op : ops) {
            out.statement(&body, out.call({}, op.create ? "create" : "kill", {{.key = "prefix", .value = out.str(op.set)}}), indent);
        }
    };
    std::vector<GoalScript::Spawn> on_start = goal.on_start;
    if (goal.kind == "gaps") {
        // (each gap's success is an event, <GapID>_Success - the skater's EndGap launches it: game/rider/gap_entry.cpp;
        // a watcher spawned at the start sets the gap's flag from it, and goes at the end)
        on_start.insert(on_start.begin(), {.script = goal.id + "_gapwatch", .object = {}});
    }
    hook("_start", on_start, {});
    if (!goal.start_sets.empty()) {
        // (the sets go in before the blocks the start spawns: put the made ones before the closing line)
        body.erase(body.size() - out.script_close().size());
        set_ops(goal.start_sets, "    ");
        body += out.script_close();
    }
    hook("_won", goal.on_won, goal.unlocks);
    hook("_lost", goal.on_lost, {});
    if (goal.kind == "gaps") {
        body += out.script_open(goal.id + "_gapwatch");
        for (std::size_t k = 0; k < goal.gaps.size(); ++k) {
            out.call_statement(&body, {}, "SetEventHandler",
                               {{.key = "Ex", .value = out.ref(core::at(goal.gaps, k) + "_Success")},
                                {.key = "Scr", .value = out.ref(goal.id + "_gap" + std::to_string(k + 1))}});
        }
        out.call_statement(&body, {}, "Block", {});
        body += out.script_close();
        for (std::size_t k = 0; k < goal.gaps.size(); ++k) {
            body += out.script_open(goal.id + "_gap" + std::to_string(k + 1));
            out.call_statement(&body, {}, "GoalManager_SetGoalFlag",
                               {{.key = "name", .value = out.ref(goal.id)}, {.key = {}, .value = out.ref("got_" + std::to_string(k + 1))}, {.key = {}, .value = "1"}});
            body += out.script_close();
        }
    }
    body += out.script_open(goal.id + "_end");
    if (goal.kind == "gaps") {
        out.call_statement(&body, {}, "KillSpawnedScript", {{.key = "name", .value = out.ref(goal.id + "_gapwatch")}});
    }
    if (goal.keep_sets && !goal.end_sets.empty()) {
        out.call_statement(&body, {}, "SpawnScript", {{.key = {}, .value = out.ref(goal.id + "_end_won")}});
        body += out.script_close() + out.script_open(goal.id + "_end_won");
        out.call_statement(&body, {}, "Wait", {{.key = {}, .value = "1"}, {.key = {}, .value = out.ref("gameframe")}});
        const std::string won = out.call({}, "GoalManager_HasWonGoal", {{.key = "name", .value = out.ref(goal.id)}});
        body += q ? "    if ! " + won + " {\n" : "    if (!(yield* " + won + ")) {\n";
        set_ops(goal.end_sets, "        ");
        body += "    }\n";
    } else {
        set_ops(goal.end_sets, "    ");
    }
    body += out.script_close();
    return {.kind = "goal", .key = goal.id, .body = body};
}

Region commands_region(const std::vector<Region>& regions, const std::set<std::string>& bound_elsewhere)
{
    // Every bare command called (`yield* Name(`): on(...).Member(...) calls need no binding.
    static const std::set<std::string> kHelpers = {"on", "call", "callOn", "run"};
    std::set<std::string> names;
    for (const Region& region : regions) {
        const std::string& body = region.body;
        std::size_t at = 0;
        const std::string_view lead = "yield* ";
        while ((at = body.find(lead, at)) != std::string::npos) {
            at += lead.size();
            std::size_t end = at;
            while (end < body.size() && (std::isalnum(static_cast<unsigned char>(body.at(end))) != 0 || body.at(end) == '_')) {
                ++end;
            }
            if (end < body.size() && body.at(end) == '(' && end > at) {
                const std::string name = body.substr(at, end - at);
                if (!kHelpers.contains(name) && !bound_elsewhere.contains(name)) {
                    names.insert(name);
                }
            }
        }
    }
    std::string list;
    for (const std::string& name : names) {
        list += (list.empty() ? "" : ", ") + name;
    }
    return {.kind = "commands", .key = "editor", .body = names.empty() ? std::string() : "const { " + list + " } = cmd;\n"};
}

Merged merge_file(const std::string& existing, const std::vector<Region>& regions, const std::string& header)
{
    Merged merged;
    std::vector<Piece> pieces;
    const std::string text = without_cr(existing);
    if (!parse_pieces(text, &pieces, &merged.why)) {
        return merged;
    }
    std::vector<bool> used(regions.size(), false);
    auto find = [&](const std::string& kind, const std::string& key) -> int {
        for (std::size_t i = 0; i < regions.size(); ++i) {
            if (core::at(regions, i).kind == kind && core::at(regions, i).key == key) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    std::string out;
    bool any_region = false;
    std::string commands_pending; // (a commands region new to the file: before the first region)
    const int commands = find("commands", "editor");
    const bool file_has_commands = std::ranges::any_of(pieces, [](const Piece& p) { return p.region && p.kind == "commands"; });
    if (commands >= 0 && !file_has_commands) {
        commands_pending = region_text(core::at(regions, static_cast<std::size_t>(commands)));
        core::at(used, static_cast<std::size_t>(commands)) = true;
    }
    if (pieces.empty()) {
        out = header;
    }
    for (const Piece& piece : pieces) {
        if (!piece.region) {
            out += piece.text;
            continue;
        }
        if (!any_region) {
            out += commands_pending;
            commands_pending.clear();
            any_region = true;
        }
        const int at = find(piece.kind, piece.key);
        const bool edited = text_hash(piece.text) != piece.hash;
        if (edited) {
            // (left as the modder made it - the editor writes this one no more until it's taken back)
            Region kept = {.kind = piece.kind, .key = piece.key, .body = piece.text};
            out += kBegin + kept.kind + " " + kept.key + " ";
            std::array<char, 16> hash{};
            text::format_to(hash, "#%08x", piece.hash);
            out += std::string(hash.data()) + "\n" + kept.body + kEnd + kept.kind + " " + kept.key + "\n";
            merged.by_hand.push_back(piece.kind + " " + piece.key);
            if (at >= 0) {
                core::at(used, static_cast<std::size_t>(at)) = true;
            }
            continue;
        }
        if (at >= 0) {
            out += region_text(core::at(regions, static_cast<std::size_t>(at)));
            core::at(used, static_cast<std::size_t>(at)) = true;
        } // (else: the editor no longer has it, and nobody edited it - dropped)
    }
    out += commands_pending;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        if (!core::at(used, i) && !core::at(regions, i).body.empty()) {
            if (!out.empty() && !out.ends_with("\n\n")) {
                out += "\n";
            }
            out += region_text(core::at(regions, i));
        }
    }
    merged.ok = true;
    merged.text = out;
    return merged;
}

std::vector<FileRegion> file_regions(const std::string& text)
{
    std::vector<FileRegion> out;
    const std::string_view begin = kBegin;
    const std::string_view end = kEnd;
    const std::string clean = without_cr(text);
    FileRegion open;
    bool in_region = false;
    uint32_t hash = 0;
    std::string body;
    int line_number = 0;
    std::size_t at = 0;
    while (at < clean.size()) {
        std::size_t stop = clean.find('\n', at);
        stop = stop == std::string::npos ? clean.size() : stop + 1;
        const std::string line = clean.substr(at, stop - at);
        at = stop;
        ++line_number;
        std::string_view view = line;
        if (view.ends_with('\n')) {
            view.remove_suffix(1);
        }
        if (view.starts_with(begin)) {
            const std::vector<std::string> words = record_words(std::string(view.substr(begin.size())));
            if (in_region || words.size() < 3 || words.at(2).size() != 9 || words.at(2).front() != '#') {
                break; // (as merge_file would refuse it)
            }
            open = {.kind = words.at(0), .key = words.at(1), .begin_line = line_number, .end_line = 0, .by_hand = false, .label = {}};
            hash = static_cast<uint32_t>(std::strtoul(words.at(2).c_str() + 1, nullptr, 16));
            body.clear();
            in_region = true;
        } else if (view.starts_with(end)) {
            const std::vector<std::string> words = record_words(std::string(view.substr(end.size())));
            if (!in_region || words.size() < 2 || words.at(0) != open.kind || words.at(1) != open.key) {
                break;
            }
            open.end_line = line_number;
            open.by_hand = text_hash(body) != hash;
            const std::string_view first = std::string_view(body).substr(0, body.find('\n'));
            open.label = first.starts_with("// ") ? std::string(first.substr(3)) : open.kind + " " + open.key;
            out.push_back(open);
            in_region = false;
        } else if (in_region) {
            body += line;
        }
    }
    return out;
}

bool drop_region(std::string* text, const std::string& region)
{
    std::string clean = without_cr(*text);
    const std::string begin = std::string(kBegin) + region + " #";
    const std::string end = std::string(kEnd) + region + "\n";
    std::size_t from = clean.find(begin);
    while (from != std::string::npos && from != 0 && clean.at(from - 1) != '\n') {
        from = clean.find(begin, from + 1); // (a marker starts its line)
    }
    const std::size_t to = from == std::string::npos ? std::string::npos : clean.find(end, from);
    if (to == std::string::npos) {
        return false;
    }
    clean.erase(from, to + end.size() - from);
    *text = clean;
    return true;
}

std::string file_header(const std::string& title, Lang lang)
{
    const std::string top = "// " + title +
                            ": this level's scripts. The level editor writes its blocks and goals between its begin and end\n"
                            "// lines and writes them again when they change; a region you edit is left as you made it.\n"
                            "// Your own scripts go anywhere outside them.\n";
    if (lang == Lang::kQ) {
        return top + "// Q (NeverScript's text). Saving makes the level's TypeScript (.ts) again from this file.\n\n";
    }
    return top + "import { script, on, cmd, N, vec, f, s } from \"qb\";\n"
                 "const { Wait } = cmd; // (the commands your own scripts call)\n\n";
}

namespace {

// A Q name as written: `escaped` or plain, up to a blank, `{`, `=` or the line's end.
std::string q_name_at(std::string_view line, std::size_t at)
{
    if (at < line.size() && line.at(at) == '`') {
        const std::size_t close = line.find('`', at + 1);
        return std::string(line.substr(at + 1, close == std::string_view::npos ? std::string_view::npos : close - at - 1));
    }
    std::size_t end = at;
    while (end < line.size() && line.at(end) != ' ' && line.at(end) != '\t' && line.at(end) != '{' && line.at(end) != '=' &&
           line.at(end) != '\r') {
        ++end;
    }
    return std::string(line.substr(at, end - at));
}

std::vector<std::string_view> text_lines(std::string_view text)
{
    std::vector<std::string_view> lines;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        lines.push_back(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        if (end == std::string_view::npos) {
            break;
        }
        at = end + 1;
    }
    return lines;
}

} // namespace

std::vector<std::string> script_names(const std::string& text, Lang lang)
{
    std::vector<std::string> names;
    if (lang == Lang::kQ) {
        // (`script <name>` at a line's start - a script of the file; in a comment or a string it isn't at the start)
        for (const std::string_view line : text_lines(text)) {
            if (line.starts_with("script ") || line.starts_with("script\t")) {
                const std::size_t at = line.find_first_not_of(" \t", 6);
                if (at != std::string_view::npos) {
                    const std::string name = q_name_at(line, at);
                    if (!name.empty()) {
                        names.push_back(name);
                    }
                }
            }
        }
        return names;
    }
    const std::string_view lead = "script(\"";
    std::size_t at = 0;
    while ((at = text.find(lead, at)) != std::string::npos) {
        // (at a line's start only: not inside a comment or a string)
        const bool line_start = at == 0 || text.at(at - 1) == '\n';
        at += lead.size();
        const std::size_t end = text.find('"', at);
        if (end == std::string::npos) {
            break;
        }
        if (line_start) {
            names.push_back(text.substr(at, end - at));
        }
        at = end;
    }
    return names;
}

namespace {

// The index of the bracket closing the one at `open` (`open_char` / `close_char`), past strings and // comments; npos
// when it isn't closed.
std::size_t closing(const std::string& text, std::size_t open, char open_char, char close_char)
{
    int depth = 0;
    for (std::size_t i = open; i < text.size(); ++i) {
        const char c = text.at(i);
        if (c == '"' || c == '\'' || c == '`') {
            for (++i; i < text.size() && text.at(i) != c; ++i) {
                if (text.at(i) == '\\') {
                    ++i;
                }
            }
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text.at(i + 1) == '/') {
            i = text.find('\n', i);
            if (i == std::string::npos) {
                return std::string::npos;
            }
            continue;
        }
        if (c == open_char) {
            ++depth;
        } else if (c == close_char && --depth == 0) {
            return i;
        }
    }
    return std::string::npos;
}

bool is_word_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$'; }

bool has_word(const std::string& text, std::string_view word)
{
    for (std::size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        const bool before = at > 0 && is_word_char(text.at(at - 1));
        const bool after = at + word.size() < text.size() && is_word_char(text.at(at + word.size()));
        if (!before && !after) {
            return true;
        }
    }
    return false;
}

// Whether the loop body calls something that may wait: `yield* <name>(` / `yield* on(...).<name>(`.
bool may_wait_in(const std::string& body, const std::function<bool(const std::string&)>& is_command)
{
    const std::string_view lead = "yield*";
    for (std::size_t at = body.find(lead); at != std::string::npos; at = body.find(lead, at + 1)) {
        std::size_t i = at + lead.size();
        while (i < body.size() && body.at(i) == ' ') {
            ++i;
        }
        if (body.compare(i, 3, "on(") == 0) { // (on(N.x).<name>(...): the name after the call's dot)
            const std::size_t end = closing(body, i + 2, '(', ')');
            if (end == std::string::npos || end + 1 >= body.size() || body.at(end + 1) != '.') {
                return true;
            }
            i = end + 2;
        }
        std::size_t end = i;
        while (end < body.size() && is_word_char(body.at(end))) {
            ++end;
        }
        std::string name = body.substr(i, end - i);
        std::string lower = name;
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name.empty() || lower.find("wait") != std::string::npos || !is_command || !is_command(name)) {
            return true; // (a wait, a script - it may wait -, or something not a plain name)
        }
    }
    return false;
}

} // namespace

namespace {

const std::set<std::string>& q_statement_words()
{
    static const std::set<std::string> kWords = {"if", "else", "while", "Begin", "Repeat", "switch", "case", "default", "endswitch",
                                                 "random", "random2", "random3", "return", "break", "not", "NOT"};
    return kWords;
}

// (round QEDIT) Whether a Q loop body calls something that may wait: each statement's command - its first word, past
// `if` / `!` / `}` / an object's `name:` - a wait, a script, or not a plain name.
bool q_may_wait_in(std::string_view body, const std::function<bool(const std::string&)>& is_command)
{
    for (std::string_view line : text_lines(body)) {
        if (const std::size_t comment = line.find("//"); comment != std::string_view::npos) {
            line = line.substr(0, comment);
        }
        std::size_t at = 0;
        for (;;) {
            at = line.find_first_not_of(" \t{}!", at);
            if (at == std::string_view::npos || line.at(at) == '"' || line.at(at) == '<' || line.at(at) == '(' ||
                std::isdigit(static_cast<unsigned char>(line.at(at))) != 0) {
                break;
            }
            std::size_t end = at;
            while (end < line.size() && (is_word_char(line.at(end)) || line.at(end) == ':')) {
                ++end;
            }
            std::string name(line.substr(at, end - at));
            if (const std::size_t colon = name.rfind(':'); colon != std::string::npos) {
                name = name.substr(colon + 1); // (obj:Command)
            }
            if (q_statement_words().contains(name) || name.empty()) {
                at = end > at ? end : at + 1;
                if (name == "else" || name == "if" || name == "not" || name == "NOT") {
                    continue;
                }
                break;
            }
            const std::size_t after = line.find_first_not_of(" \t", end);
            if (after != std::string_view::npos && line.at(after) == '=') {
                break; // (an assignment)
            }
            std::string lower = name;
            std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("wait") != std::string::npos || !is_command || !is_command(name)) {
                return true;
            }
            break;
        }
    }
    return false;
}

std::vector<std::string> q_endless_loops(const std::string& text, const std::function<bool(const std::string&)>& is_command)
{
    std::vector<std::string> out;
    const std::vector<std::string_view> lines = text_lines(text);
    std::string script = "?";
    std::size_t offset = 0;
    for (std::size_t k = 0; k < lines.size(); ++k) {
        const std::string_view line = core::at(lines, k);
        const std::size_t line_at = offset;
        offset += line.size() + 1;
        if (line.starts_with("script ")) {
            script = q_name_at(line, line.find_first_not_of(' ', 6));
        }
        const std::size_t word = line.find_first_not_of(" \t");
        if (word == std::string_view::npos || line.substr(word, 5) != "while") {
            continue;
        }
        const std::size_t brace = line.find_first_not_of(" \t", word + 5);
        if (brace == std::string_view::npos || line.at(brace) != '{') {
            continue;
        }
        const std::size_t open = line_at + brace;
        const std::size_t close = closing(text, open, '{', '}');
        if (close == std::string::npos) {
            continue;
        }
        // (a count after the closing brace: `while { ... } 5` runs five times)
        const std::size_t next = text.find_first_not_of(" \t", close + 1);
        if (next != std::string::npos && text.at(next) != '\n' && text.at(next) != '\r' && text.compare(next, 2, "//") != 0) {
            continue;
        }
        const std::string body = text.substr(open + 1, close - open - 1);
        if (has_word(body, "break") || has_word(body, "return") || q_may_wait_in(body, is_command)) {
            continue;
        }
        out.push_back(script + ", line " + std::to_string(k + 1));
    }
    return out;
}

} // namespace

std::vector<std::string> endless_loops(const std::string& text, const std::function<bool(const std::string&)>& is_command, Lang lang)
{
    if (lang == Lang::kQ) {
        return q_endless_loops(text, is_command);
    }
    std::vector<std::string> out;
    const std::string_view lead = "while (true)";
    const std::string_view script_lead = "\nscript(\"";
    for (std::size_t at = text.find(lead); at != std::string::npos; at = text.find(lead, at + 1)) {
        // (the script it's in: the last script("<name>" before it, at a line's start)
        std::string script = "?";
        if (const std::size_t found = text.rfind(script_lead, at); found != std::string::npos) {
            const std::size_t name = found + script_lead.size();
            script = text.substr(name, text.find('"', name) - name);
        }
        const std::size_t line_end = text.rfind('\n', at);
        const std::size_t from = line_end == std::string::npos ? 0 : line_end + 1;
        const std::string line = text.substr(from, at - from);
        if (line.find("//") != std::string::npos || line.find('}') != std::string::npos) {
            continue; // (in a comment; or a do { ... } while (true) - its body before it: not read)
        }
        const std::size_t open = text.find_first_not_of(' ', at + lead.size());
        if (open == std::string::npos || text.at(open) != '{') {
            continue;
        }
        const std::size_t close = closing(text, open, '{', '}');
        if (close == std::string::npos) {
            continue;
        }
        const std::string body = text.substr(open + 1, close - open - 1);
        if (has_word(body, "break") || has_word(body, "return") || may_wait_in(body, is_command)) {
            continue;
        }
        const auto line_number = 1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n');
        out.push_back(script + ", line " + std::to_string(line_number));
    }
    return out;
}

bool may_use_file(uint32_t key, bool refused, bool layout_in_place) { return key != 0U && !refused && layout_in_place; }

bool parse_fault(const std::string& output, int* line, std::string* message)
{
    // compile_qb's TsFault: "<file>.ts:<line>: <message>" (Node prints it after "TsFault [Error]: "); (round QEDIT)
    // tools/qbjs/q_text.ts says NeverScript's fault the same way, "<file>.ns:<line>: <message>", and ns itself says
    // "ERROR <file>(line <n>) - <message>" (the draft check runs it alone).
    const std::string text = without_cr(output);
    if (const std::size_t error = text.find("ERROR "); error != std::string::npos) {
        const std::size_t open = text.find("(line ", error);
        const std::size_t stop = text.find('\n', error);
        if (open != std::string::npos && (stop == std::string::npos || open < stop)) {
            *line = std::atoi(text.c_str() + open + 6);
            const std::size_t dash = text.find(" - ", open);
            *message = dash == std::string::npos || (stop != std::string::npos && dash > stop)
                           ? std::string()
                           : text.substr(dash + 3, stop == std::string::npos ? std::string::npos : stop - dash - 3);
            return *line > 0;
        }
    }
    for (const std::string_view lead : {std::string_view(".ts:"), std::string_view(".ns:")}) {
        std::size_t at = 0;
        while ((at = text.find(lead, at)) != std::string::npos) {
            std::size_t digits = at + lead.size();
            std::size_t end = digits;
            while (end < text.size() && std::isdigit(static_cast<unsigned char>(text.at(end))) != 0) {
                ++end;
            }
            if (end > digits && end + 1 < text.size() && text.at(end) == ':' && text.at(end + 1) == ' ') {
                *line = std::atoi(text.substr(digits, end - digits).c_str());
                const std::size_t stop = text.find('\n', end);
                *message = text.substr(end + 2, stop == std::string::npos ? std::string::npos : stop - end - 2);
                return true;
            }
            at = end;
        }
    }
    return false;
}

// --- the other language made again (round QEDIT) ------------------------------------------------------------------

namespace {

// A definition of plain text: its name (lower case: QB's names have no case) and its lines.
struct PlainDef {
    std::string name;
    std::string text;
};

// The name a definition's first line gives: script("x" / global("x" / scriptValue("x#1" (TypeScript); script x / x =
// (Q). "" none.
std::string definition_name(std::string_view line, Lang lang)
{
    std::string name;
    if (lang == Lang::kQ) {
        if (line.starts_with("script ")) {
            name = q_name_at(line, line.find_first_not_of(' ', 6));
        } else if (!line.empty() && (line.front() == '`' || std::isalpha(static_cast<unsigned char>(line.front())) != 0 || line.front() == '_' || line.front() == '#')) {
            name = q_name_at(line, 0);
        }
    } else {
        for (const std::string_view lead : {std::string_view("script(\""), std::string_view("global(\""), std::string_view("scriptValue(\"")}) {
            if (line.starts_with(lead)) {
                const std::size_t end = line.find('"', lead.size());
                name = std::string(line.substr(lead.size(), end == std::string_view::npos ? std::string_view::npos : end - lead.size()));
                break;
            }
        }
    }
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}

// Whether a line at the left margin starts a definition (not a closer of one, not TypeScript's preamble).
bool starts_definition(std::string_view line, Lang lang)
{
    if (line.empty() || line.front() == ' ' || line.front() == '\t' || line.front() == '}' || line.front() == ']' ||
        line.front() == ')' || line.starts_with("//")) {
        return false;
    }
    return lang == Lang::kQ || (!line.starts_with("import ") && !line.starts_with("const "));
}

// The plain text's preamble (TypeScript's import and bindings) and its definitions in order.
void split_plain(const std::string& plain, Lang lang, std::string* preamble, std::vector<PlainDef>* defs)
{
    for (const std::string_view line : text_lines(without_cr(plain))) {
        if (starts_definition(line, lang)) {
            defs->push_back({.name = definition_name(line, lang), .text = {}});
        }
        if (defs->empty()) {
            if (!line.empty() && !line.starts_with("//")) {
                *preamble += std::string(line) + "\n";
            }
            continue;
        }
        defs->back().text += std::string(line) + "\n";
    }
    for (PlainDef& def : *defs) {
        while (def.text.ends_with("\n\n")) {
            def.text.pop_back();
        }
    }
}

// The identifiers of `const { ... } = cmd;` (over lines) and of `import { ... } from "qb";` in a preamble.
std::vector<std::string> braced_names(const std::string& preamble, std::string_view opener, std::string_view closer)
{
    std::vector<std::string> names;
    const std::size_t open = preamble.find(opener);
    if (open == std::string::npos) {
        return names;
    }
    const std::size_t close = preamble.find(closer, open);
    if (close == std::string::npos) {
        return names;
    }
    std::string name;
    for (std::size_t i = open + opener.size(); i <= close; ++i) {
        const char c = i < close ? preamble.at(i) : ',';
        if (is_word_char(c)) {
            name += c;
        } else if (c == ',' || c == '}' || c == '\n' || c == ' ') {
            if (!name.empty()) {
                names.push_back(name);
            }
            name.clear();
        }
    }
    return names;
}

// A region as region_text writes it; edited by hand: its marker's hash deliberately not its body's (^1), so the file
// read again says so as the source did.
std::string marker_text(const Region& region, bool by_hand)
{
    std::string text = region_text(region);
    if (by_hand) {
        const std::size_t hash_at = text.find(" #") + 2;
        std::array<char, 16> hash{};
        text::format_to(hash, "%08x", text_hash(region.body) ^ 1U);
        text.replace(hash_at, 8, hash.data());
    }
    return text;
}

} // namespace

std::string regenerate(const std::string& source, Lang source_lang, const std::string& plain, Lang lang, const std::string& title)
{
    // The source's regions: what each defines, whether it was edited by hand, its label (its first comment line).
    struct Held {
        std::string kind, key, label;
        bool by_hand = false;
        std::set<std::string> names;
        std::string body; // (made: the definitions it holds)
        bool written = false;
    };
    std::vector<Held> held;
    std::vector<Piece> pieces;
    std::string why;
    if (parse_pieces(without_cr(source), &pieces, &why)) {
        for (const Piece& piece : pieces) {
            if (!piece.region || piece.kind == "commands") {
                continue; // (TypeScript's bindings: made again for a TypeScript file below)
            }
            Held h{.kind = piece.kind, .key = piece.key, .label = {}, .by_hand = text_hash(piece.text) != piece.hash, .names = {}, .body = {}};
            const std::string_view first = std::string_view(piece.text).substr(0, piece.text.find('\n'));
            if (first.starts_with("//")) {
                h.label = std::string(first) + "\n";
            }
            for (const std::string_view line : text_lines(piece.text)) {
                if (starts_definition(line, source_lang)) {
                    if (const std::string name = definition_name(line, source_lang); !name.empty()) {
                        h.names.insert(name);
                    }
                }
            }
            held.push_back(std::move(h));
        }
    }
    std::string preamble;
    std::vector<PlainDef> defs;
    split_plain(plain, lang, &preamble, &defs);
    auto owner = [&](const std::string& name) -> Held* {
        for (Held& h : held) {
            if (h.names.contains(name)) {
                return &h;
            }
        }
        return nullptr;
    };
    for (const PlainDef& def : defs) {
        if (Held* h = owner(def.name)) {
            h->body += h->body.empty() ? h->label + def.text : def.text;
        }
    }
    std::vector<Region> made;
    for (const Held& h : held) {
        made.push_back({.kind = h.kind, .key = h.key, .body = h.body.empty() ? std::string() : h.body});
    }
    std::string out = file_header(title, lang);
    if (lang == Lang::kTs) {
        // The import as the header has it, with whatever else the text uses; the file's own line binds what the
        // definitions outside the regions call (and Wait, as a new file's does); the commands region the rest.
        std::vector<std::string> imports = braced_names(out, "import {", "}");
        for (const std::string& name : braced_names(preamble, "import {", "}")) {
            if (std::ranges::find(imports, name) == imports.end()) {
                imports.push_back(name);
            }
        }
        std::set<std::string> own = {"Wait"};
        for (const std::string& name : braced_names(preamble, "const {", "} = cmd")) {
            for (const PlainDef& def : defs) {
                if (owner(def.name) == nullptr && has_word(def.text, name)) {
                    own.insert(name);
                }
            }
        }
        std::string import_line = "import { ";
        for (std::size_t i = 0; i < imports.size(); ++i) {
            import_line += (i ? ", " : "") + core::at(imports, i);
        }
        import_line += " } from \"qb\";\n";
        std::string own_line = "const { ";
        bool first = true;
        for (const std::string& name : own) {
            own_line += (first ? "" : ", ") + name;
            first = false;
        }
        own_line += " } = cmd; // (the commands your own scripts call)\n";
        const std::size_t import_at = out.find("import {");
        const std::size_t cmd_end = out.find('\n', out.find("const {", import_at));
        out = out.substr(0, import_at) + import_line + own_line + out.substr(cmd_end + 1);
        if (!held.empty()) {
            const Region commands = commands_region(made, own);
            if (!commands.body.empty()) {
                out += marker_text(commands, false) + "\n";
            }
        }
    }
    auto write_region = [&](Held* h) {
        if (h->written) {
            return;
        }
        h->written = true;
        out += marker_text({.kind = h->kind, .key = h->key, .body = h->body}, h->by_hand) + "\n";
    };
    for (const PlainDef& def : defs) {
        if (Held* h = owner(def.name)) {
            write_region(h);
        } else {
            out += def.text + "\n";
        }
    }
    // (a region whose definitions are gone: one edited by hand stays, empty, as the modder left it; else the editor
    // writes it again)
    for (Held& h : held) {
        if (!h.written && h.by_hand) {
            write_region(&h);
        }
    }
    while (out.ends_with("\n\n")) {
        out.pop_back();
    }
    return out;
}

} // namespace frontend::level_editor::script_rules
