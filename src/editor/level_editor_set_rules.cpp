// NOT ORIGINAL - the level editor's sets and names, the pure parts (level_editor_set_rules.h).

#include "editor/level_editor_set_rules.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "base/core/checked_index.h"

namespace frontend::level_editor::set_rules {

namespace {

constexpr std::size_t kHexDigits = 8;
constexpr std::size_t kHexTextSize = 16;

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_ci(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

bool starts_with_ci(const std::string& text, const std::string& start)
{
    return text.size() >= start.size() && same_ci(text.substr(0, start.size()), start);
}

bool word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

std::string hex_of(uint32_t value)
{
    std::array<char, kHexTextSize> text{};
    std::snprintf(text.data(), text.size(), "%08X", value);
    return text.data();
}

} // namespace

bool valid_set_name(const std::string& name, std::string* why)
{
    auto fail = [&](const char* reason) {
        if (why) {
            *why = reason;
        }
        return false;
    };
    if (name.empty()) {
        return fail("Give the set a name");
    }
    if (name.size() > kMaxSetName) {
        return fail("20 letters at most");
    }
    const char first = core::at(name, 0);
    if (!((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z'))) {
        return fail("Start with a letter");
    }
    if (!std::ranges::all_of(name, [](char c) { return word_char(c) && c != '_'; })) {
        return fail("Letters and numbers only");
    }
    if (same_ci(name, "TRG") || same_ci(name, "ed")) {
        return fail("That name is the game's own");
    }
    if (why) {
        why->clear();
    }
    return true;
}

bool is_member(const std::string& node, const std::string& set)
{
    return !set.empty() && node.size() > set.size() + 1 && starts_with_ci(node, set + "_");
}

std::string set_of(const std::string& node, const std::vector<std::string>& sets)
{
    std::string best;
    for (const std::string& set : sets) {
        if (is_member(node, set) && set.size() > best.size()) {
            best = set;
        }
    }
    return best;
}

std::string stem_of(const std::string& node, const std::vector<std::string>& sets)
{
    const std::string set = set_of(node, sets);
    if (!set.empty()) {
        return node.substr(set.size() + 1);
    }
    if (starts_with_ci(node, "ed_") && node.size() > 3) {
        return node.substr(3);
    }
    return node;
}

std::string name_in_set(const std::string& node, const std::string& set, const std::vector<std::string>& sets)
{
    return set + "_" + stem_of(node, sets);
}

std::string name_out_of_set(const std::string& node, const std::vector<std::string>& sets)
{
    return "ed_" + stem_of(node, sets);
}

std::string renamed_in_text(const std::string& text, const std::string& from, const std::string& to, uint32_t from_checksum,
                            uint32_t to_checksum, int* count)
{
    const std::string from_hex = hex_of(from_checksum);
    const std::string to_hex = hex_of(to_checksum);
    std::string out;
    out.reserve(text.size());
    int changed = 0;
    std::size_t at = 0;
    while (at < text.size()) {
        if (!word_char(core::at(text, at))) {
            out.push_back(core::at(text, at));
            ++at;
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && word_char(core::at(text, end))) {
            ++end;
        }
        const std::string word = text.substr(at, end - at);
        if (same_ci(word, from)) {
            out += to;
            ++changed;
        } else if (word.size() == kHexDigits && same_ci(word, from_hex)) {
            out += to_hex;
            ++changed;
        } else if (word.size() == kHexDigits + 2 && (core::at(word, 0) == '0') && lower(core::at(word, 1)) == 'x' &&
                   same_ci(word.substr(2), from_hex)) {
            out += "0x" + to_hex;
            ++changed;
        } else {
            out += word;
        }
        at = end;
    }
    if (count) {
        *count = changed;
    }
    return out;
}

bool empty(const GoalSets& sets) { return sets.appear.empty() && sets.hidden.empty(); }

std::string links_problem(const GoalSets& sets)
{
    std::vector<std::string> seen;
    for (const std::vector<std::string>* list : {&sets.appear, &sets.hidden}) {
        for (const std::string& set : *list) {
            if (std::ranges::any_of(seen, [&](const std::string& other) { return same_ci(other, set); })) {
                return "Set " + set + " is named twice";
            }
            seen.push_back(set);
        }
    }
    return "";
}

std::vector<SetOp> start_ops(const GoalSets& sets)
{
    std::vector<SetOp> ops;
    for (const std::string& set : sets.appear) {
        ops.push_back({.create = true, .set = set});
    }
    for (const std::string& set : sets.hidden) {
        ops.push_back({.create = false, .set = set});
    }
    return ops;
}

std::vector<SetOp> end_ops(const GoalSets& sets, const std::function<bool(const std::string&)>& starts_on)
{
    std::vector<SetOp> ops;
    for (const std::vector<std::string>* list : {&sets.appear, &sets.hidden}) {
        for (const std::string& set : *list) {
            ops.push_back({.create = starts_on(set), .set = set});
        }
    }
    return ops;
}

std::string set_record(const Set& set) { return "nodeset " + set.name + (set.starts_on ? " on" : " off"); }

bool read_set_record(const std::string& line, Set* set)
{
    std::istringstream in(line);
    std::string word;
    std::string name;
    std::string state;
    std::string more;
    if (!(in >> word >> name >> state) || word != "nodeset" || (in >> more) || !valid_set_name(name) ||
        (state != "on" && state != "off")) {
        return false;
    }
    set->name = name;
    set->starts_on = state == "on";
    return true;
}

std::string piece_record(const std::string& piece) { return "setpiece " + piece; }

bool read_piece_record(const std::string& line, std::string* piece)
{
    std::istringstream in(line);
    std::string word;
    std::string name;
    std::string more;
    if (!(in >> word >> name) || word != "setpiece" || (in >> more) || name.empty() ||
        !std::ranges::all_of(name, word_char)) {
        return false;
    }
    *piece = name;
    return true;
}

} // namespace frontend::level_editor::set_rules
