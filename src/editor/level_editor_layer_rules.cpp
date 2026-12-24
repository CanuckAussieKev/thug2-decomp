// NOT ORIGINAL - (round EDSETS2) the level editor's layers and parenting, the pure parts (level_editor_layer_rules.h).

#include "editor/level_editor_layer_rules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace frontend::level_editor::organize {

namespace {

constexpr std::size_t kHexDigits = 8;
constexpr std::size_t kMemberTextLength = 10;   // "<o|s|n|c>:<8 hex digits>"
constexpr std::size_t kMaxNameLength = 40;      // the longest name accepted
constexpr unsigned char kFirstPrintable = 0x20; // (control characters refused)
constexpr char kDelete = 0x7F;
constexpr int kHexBase = 16;

std::string hex8(uint32_t value)
{
    std::array<char, kHexDigits + 1> text{};
    std::snprintf(text.data(), text.size(), "%08X", static_cast<unsigned>(value));
    return text.data();
}

bool parse_hex8(const std::string& text, uint32_t* value)
{
    if (text.size() != kHexDigits ||
        !std::ranges::all_of(text, [](char letter) { return std::isxdigit(static_cast<unsigned char>(letter)) != 0; })) {
        return false;
    }
    *value = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, kHexBase));
    return true;
}

} // namespace

bool clean_name(const std::string& text, std::string* out)
{
    const size_t first = text.find_first_not_of(" \t");
    const size_t last = text.find_last_not_of(" \t");
    if (first == std::string::npos) {
        return false;
    }
    const std::string name = text.substr(first, last - first + 1);
    if (name.size() > kMaxNameLength ||
        std::ranges::any_of(name, [](char letter) {
            return static_cast<unsigned char>(letter) < kFirstPrintable || letter == kDelete;
        })) {
        return false;
    }
    *out = name;
    return true;
}

std::string member_text(const Member& member) { return std::string(1, member.kind) + ":" + hex8(member.id); }

bool member_of_text(const std::string& item, Member* member)
{
    if (item.size() != kMemberTextLength || item.at(1) != ':' || std::string("osnc").find(item.at(0)) == std::string::npos ||
        !parse_hex8(item.substr(2), &member->id)) {
        return false;
    }
    member->kind = item.at(0);
    return true;
}

std::string members_text(const std::vector<Member>& members)
{
    if (members.empty()) {
        return "-";
    }
    std::string out;
    for (const Member& member : members) {
        out += (out.empty() ? "" : ",") + member_text(member);
    }
    return out;
}

bool members_of_text(const std::string& text, std::vector<Member>* members)
{
    if (text == "-") {
        return true;
    }
    std::istringstream list(text);
    std::string item;
    while (std::getline(list, item, ',')) {
        Member member;
        if (!member_of_text(item, &member)) {
            return false;
        }
        if (std::ranges::find(*members, member) == members->end()) {
            members->push_back(member);
        }
    }
    return true;
}

int layer_of(const std::vector<Layer>& layers, const Member& member)
{
    for (size_t i = 0; i < layers.size(); ++i) {
        if (std::ranges::find(layers.at(i).members, member) != layers.at(i).members.end()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void put_in_layer(std::vector<Layer>* layers, int index, const std::vector<Member>& members)
{
    for (Layer& layer : *layers) {
        std::erase_if(layer.members,
                      [&](const Member& member) { return std::ranges::find(members, member) != members.end(); });
    }
    if (index < 0 || std::cmp_greater_equal(index, layers->size())) {
        return;
    }
    std::vector<Member>& into = layers->at(static_cast<size_t>(index)).members;
    for (const Member& member : members) {
        if (std::ranges::find(into, member) == into.end()) {
            into.push_back(member);
        }
    }
}

bool make_layer(std::vector<Layer>* layers, const std::string& wanted, std::string* why)
{
    Layer layer;
    if (!clean_name(wanted, &layer.name)) {
        *why = "Give the layer a name";
        return false;
    }
    if (std::ranges::any_of(*layers, [&](const Layer& other) { return other.name == layer.name; })) {
        *why = "There's a layer called " + layer.name + " already";
        return false;
    }
    layers->push_back(layer);
    return true;
}

std::string layer_record(const Layer& layer, const std::string& escaped_name)
{
    const std::string flags = std::string(layer.shown ? "" : "h") + (layer.locked ? "l" : "");
    return escaped_name + " " + (flags.empty() ? "-" : flags) + " " + members_text(layer.members);
}

bool read_layer_record(const std::string& name, const std::string& flags, const std::string& list,
                       const std::vector<Layer>& layers, Layer* out)
{
    Layer layer;
    if (!clean_name(name, &layer.name) || flags.empty() ||
        (flags != "-" && flags.find_first_not_of("hl") != std::string::npos) || !members_of_text(list, &layer.members) ||
        std::ranges::any_of(layers, [&](const Layer& other) { return other.name == layer.name; }) ||
        std::ranges::any_of(layer.members, [&](const Member& member) { return layer_of(layers, member) >= 0; })) {
        return false;
    }
    layer.shown = flags.find('h') == std::string::npos;
    layer.locked = flags.find('l') != std::string::npos;
    *out = layer;
    return true;
}

const Member* parent_of(const std::vector<Parent>& parents, const Member& child)
{
    for (const Parent& parent : parents) {
        if (parent.child == child) {
            return &parent.parent;
        }
    }
    return nullptr;
}

bool set_parent(std::vector<Parent>* parents, const Member& child, const Member& parent, std::string* why)
{
    if (child == parent) {
        *why = "Can't be its own parent";
        return false;
    }
    // (the child up the parent's line: a loop)
    for (const Member* up = &parent; up != nullptr; up = parent_of(*parents, *up)) {
        if (*up == child) {
            *why = "That would make a loop";
            return false;
        }
    }
    clear_parent(parents, child);
    parents->push_back({.child = child, .parent = parent});
    return true;
}

void clear_parent(std::vector<Parent>* parents, const Member& child)
{
    std::erase_if(*parents, [&](const Parent& parent) { return parent.child == child; });
}

std::vector<Member> descendants(const std::vector<Parent>& parents, const std::vector<Member>& roots)
{
    std::vector<Member> out;
    std::vector<Member> open = roots;
    while (!open.empty()) {
        const Member at = open.back();
        open.pop_back();
        for (const Parent& parent : parents) {
            if (parent.parent == at && std::ranges::find(roots, parent.child) == roots.end() &&
                std::ranges::find(out, parent.child) == out.end()) {
                out.push_back(parent.child);
                open.push_back(parent.child);
            }
        }
    }
    return out;
}

} // namespace frontend::level_editor::organize
