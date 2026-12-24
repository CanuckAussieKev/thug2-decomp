// NOT ORIGINAL - the level editor's rules that need no game (ours). See level_editor_work_rules.h.

#include "editor/level_editor_work_rules.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <istream>
#include <sstream>
#include <string_view>
#include <string>
#include <vector>

namespace frontend::level_editor::rules {

namespace {

constexpr std::string_view kViewHeader = "thug2-decomp view 1";
constexpr std::size_t kNameSize = 32;

void put_ids(std::ostringstream& out, const char* kind, const std::vector<uint32_t>& ids)
{
    for (const uint32_t id : ids) {
        std::array<char, kNameSize> hex{};
        std::snprintf(hex.data(), hex.size(), "%08X", static_cast<unsigned>(id));
        out << kind << ' ' << hex.data() << '\n';
    }
}

bool read_hex(const std::string& word, uint32_t* value)
{
    if (word.empty() || word.size() > 8) {
        return false;
    }
    uint32_t number = 0;
    for (const char letter : word) {
        int digit = -1;
        if (letter >= '0' && letter <= '9') {
            digit = letter - '0';
        } else if (letter >= 'a' && letter <= 'f') {
            digit = letter - 'a' + 10;
        } else if (letter >= 'A' && letter <= 'F') {
            digit = letter - 'A' + 10;
        }
        if (digit < 0) {
            return false;
        }
        number = (number << 4U) | static_cast<uint32_t>(digit);
    }
    *value = number;
    return true;
}

} // namespace

int undo_depth(int setting) { return std::clamp(setting, kLeastUndoDepth, kMostUndoDepth); }

bool trim_loses_saved_point(bool saved_valid, uint64_t saved_top, uint64_t trimmed)
{
    return saved_valid && saved_top <= trimmed;
}

const char* change_label(Tool tool)
{
    switch (tool) {
    case Tool::kRotate:
        return "Rotate";
    case Tool::kScale:
        return "Scale";
    case Tool::kMove:
        break;
    }
    return "Move";
}

bool view_empty(const ViewState& state) { return state.sectors.empty() && state.objects.empty() && state.gizmos.empty(); }

std::string view_file_name(uint32_t scene)
{
    std::array<char, kNameSize> name{};
    std::snprintf(name.data(), name.size(), "%08X.view.txt", static_cast<unsigned>(scene));
    return name.data();
}

std::string view_text(const ViewState& state)
{
    std::ostringstream out;
    out << kViewHeader << '\n';
    put_ids(out, "sector", state.sectors);
    put_ids(out, "object", state.objects);
    put_ids(out, "gizmo", state.gizmos);
    return out.str();
}

bool read_view(const std::string& text, ViewState* state)
{
    *state = ViewState{};
    std::istringstream lines(text);
    std::string line;
    if (!std::getline(lines, line)) {
        return false;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    if (line != kViewHeader) {
        return false;
    }
    while (std::getline(lines, line)) {
        std::istringstream in(line);
        std::string kind;
        std::string word;
        uint32_t id = 0;
        if (!(in >> kind >> word) || !read_hex(word, &id)) {
            continue;
        }
        std::vector<uint32_t>* list = kind == "sector" ? &state->sectors
                                      : kind == "object" ? &state->objects
                                      : kind == "gizmo"  ? &state->gizmos
                                                         : nullptr;
        if (list != nullptr && std::ranges::find(*list, id) == list->end()) {
            list->push_back(id);
        }
    }
    return true;
}

} // namespace frontend::level_editor::rules
