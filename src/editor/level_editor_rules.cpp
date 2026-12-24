// NOT ORIGINAL - the level editor's small rules that need no game (ours; see level_editor_rules.h).

#include "editor/level_editor_rules.h"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <array>

#include "editor/level_editor.h"
#include "editor/level_editor_triggers.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"

namespace frontend::level_editor::rules {
namespace {

constexpr int kMostNameNumber = 100000;           // (node_create's fresh names go as far)
constexpr std::size_t kNumberText = 16;           // a name's number
constexpr double kSignatureStep = 0.01;           // distances to a hundredth of a unit
constexpr uint32_t kFnvBasis = 2166136261U;       // FNV-1a
constexpr uint32_t kFnvPrime = 16777619U;
constexpr float kNoTurn = 1e-6F;                  // a turn this small is none
constexpr std::size_t kAnchorText = 64;           // " @ x y z"

char ascii_lower(char character) { return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character; }

std::string lowered(const std::string& text)
{
    std::string out = text;
    std::ranges::transform(out, out.begin(), ascii_lower);
    return out;
}

void mix(uint32_t* hash, uint64_t value)
{
    for (int i = 0; i < 8; ++i) {
        *hash = (*hash ^ static_cast<uint32_t>((value >> (8 * i)) & 0xFFU)) * kFnvPrime;
    }
}

} // namespace

bool same_name(const std::string& a, const std::string& b) { return lowered(a) == lowered(b); }

int compare_names(const std::string& a, const std::string& b)
{
    const std::size_t common = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < common; ++i) {
        const auto x = static_cast<unsigned char>(ascii_lower(core::at(a, i)));
        const auto y = static_cast<unsigned char>(ascii_lower(core::at(b, i)));
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

V3 spread_from_pivot(V3 start, V3 pivot, std::span<const V3, 3> axes, V3 reached)
{
    const std::array<float, 3> factors = {{reached.x, reached.y, reached.z}};
    const V3 delta = start - pivot;
    V3 placed = pivot;
    for (int axis = 0; axis < 3; ++axis) {
        placed = placed + core::at(axes, axis) * (get_dot(delta, core::at(axes, axis)) * core::at(factors, axis));
    }
    return placed;
}

V3 along_axis(V3 start, V3 axis, V3 wanted) { return start + axis * get_dot(wanted - start, axis); }

std::string fresh_name_from(const std::string& stem, const std::function<bool(const std::string&)>& taken, int* next)
{
    for (int suffix = std::max(1, *next); suffix < kMostNameNumber; ++suffix) {
        std::array<char, kNumberText> number{};
        text::format_to(number, "%02d", suffix);
        std::string name = stem + number.data();
        if (!taken(name)) {
            *next = suffix + 1;
            return name;
        }
    }
    *next = kMostNameNumber;
    return "";
}

bool thumb_due(const ThumbCell& cell, uint64_t frame, uint64_t delay)
{
    return !cell.drawn && (!cell.failed || frame - cell.failed_at_ >= delay);
}

void note_thumb(ThumbCell* cell, bool drew, uint64_t frame)
{
    cell->drawn = drew;
    cell->failed = !drew;
    cell->failed_at_ = drew ? 0 : frame;
}

DropFate drop_fate(const DropTicket& ticket, const std::string& finished, bool worked, int level_loads_now)
{
    if (ticket.level_loads_ != level_loads_now) {
        return DropFate::kStale;
    }
    if (ticket.piece != finished) {
        return DropFate::kWait;
    }
    return worked ? DropFate::kPlace : DropFate::kLost;
}

uint32_t mesh_signature(std::span<const V3> vertices)
{
    if (vertices.empty()) {
        return 0;
    }
    double sum_x = 0.0;
    double sum_y = 0.0;
    double sum_z = 0.0;
    for (const V3 v : vertices) {
        sum_x += v.x;
        sum_y += v.y;
        sum_z += v.z;
    }
    const auto count = static_cast<double>(vertices.size());
    const V3 middle = {.x = static_cast<float>(sum_x / count), .y = static_cast<float>(sum_y / count),
                       .z = static_cast<float>(sum_z / count)};
    std::vector<int64_t> distances;
    distances.reserve(vertices.size());
    for (const V3 v : vertices) {
        const V3 d = v - middle;
        distances.push_back(std::llround(std::sqrt(static_cast<double>(get_dot(d, d))) / kSignatureStep));
    }
    std::ranges::sort(distances);
    uint32_t hash = kFnvBasis;
    mix(&hash, static_cast<uint64_t>(vertices.size()));
    for (const int64_t distance : distances) {
        mix(&hash, static_cast<uint64_t>(distance));
    }
    return hash == 0U ? 1U : hash;
}

std::vector<std::string> duplicate_names(const std::vector<std::string>& names)
{
    std::vector<std::string> seen;
    std::vector<std::string> twice;
    for (const std::string& name : names) {
        const std::string key = lowered(name);
        if (std::ranges::find(seen, key) == seen.end()) {
            seen.push_back(key);
        } else if (std::ranges::none_of(twice, [&](const std::string& got) { return lowered(got) == key; })) {
            twice.push_back(name);
        }
    }
    return twice;
}

int renamed_in_list(std::vector<std::string>* names, const std::string& from, const std::string& to)
{
    int count = 0;
    for (std::string& name : *names) {
        if (same_name(name, from)) {
            name = to;
            ++count;
        }
    }
    return count;
}

std::vector<std::string> missing_names(const std::vector<std::string>& wanted, const std::vector<std::string>& have)
{
    std::vector<std::string> missing;
    for (const std::string& name : wanted) {
        const std::string key = lowered(name);
        if (std::ranges::none_of(have, [&](const std::string& got) { return lowered(got) == key; })) {
            missing.push_back(name);
        }
    }
    return missing;
}

std::string clip_anchor_text(V3 at)
{
    std::array<char, kAnchorText> text{};
    text::format_to(text, " @ %.3f %.3f %.3f", static_cast<double>(at.x), static_cast<double>(at.y),
                    static_cast<double>(at.z));
    return text.data();
}

bool read_clip_anchor(const std::string& first_line_in, V3* at)
{
    // (the clipboard keeps a line's end as the system writes it: Windows' "\r\n" leaves a '\r' after the last number)
    std::string first_line = first_line_in;
    while (!first_line.empty() && (first_line.back() == '\r' || first_line.back() == ' ')) {
        first_line.pop_back();
    }
    const std::size_t mark = first_line.rfind(" @ ");
    if (mark == std::string::npos) {
        return false;
    }
    std::array<float, 3> values{};
    std::size_t from = mark + 3;
    for (float& value : values) {
        const std::size_t end = first_line.find(' ', from);
        const std::string word = first_line.substr(from, end == std::string::npos ? std::string::npos : end - from);
        const auto [rest, error] = std::from_chars(word.data(), word.data() + word.size(), value);
        if (error != std::errc() || rest != word.data() + word.size() || word.empty()) {
            return false;
        }
        from = end == std::string::npos ? first_line.size() : end + 1;
    }
    *at = {.x = core::at(values, 0), .y = core::at(values, 1), .z = core::at(values, 2)};
    return std::isfinite(at->x) && std::isfinite(at->y) && std::isfinite(at->z);
}

std::string flag_set_partner(const std::vector<std::string>& names, const std::string& name,
                             const std::function<bool(const std::string&)>& is_flag_set)
{
    static constexpr std::string_view kBase = "_Base";
    auto present = [&](const std::string& wanted) {
        const auto found = std::ranges::find_if(names, [&](const std::string& one) { return same_name(one, wanted); });
        return found != names.end() ? *found : std::string();
    };
    if (is_flag_set(name)) {
        const std::string base = present(name + std::string(kBase));
        if (!base.empty()) {
            return base;
        }
    }
    if (name.size() > kBase.size() && same_name(name.substr(name.size() - kBase.size()), std::string(kBase))) {
        const std::string flag = present(name.substr(0, name.size() - kBase.size()));
        return !flag.empty() && is_flag_set(flag) ? flag : std::string();
    }
    return {};
}

bool axis_angle_of(const Orientation& turn, V3* axis, float* radians)
{
    // (the matrix's element m(r, c): component r of axes[c])
    const std::array<V3, 3>& a = turn.axes;
    const double trace = static_cast<double>(core::at(a, 0).x) + core::at(a, 1).y + core::at(a, 2).z;
    const double cosine = std::clamp((trace - 1.0) * 0.5, -1.0, 1.0);
    const double angle = std::acos(cosine);
    if (angle < kNoTurn) {
        return false;
    }
    V3 k = {.x = core::at(a, 1).z - core::at(a, 2).y, .y = core::at(a, 2).x - core::at(a, 0).z,
            .z = core::at(a, 0).y - core::at(a, 1).x};
    if (get_dot(k, k) < kNoTurn) {
        // (half a turn: the axis from the diagonal, m + m^T = 2 k k^T then)
        const double xx = std::sqrt(std::max(0.0, (core::at(a, 0).x + 1.0) * 0.5));
        const double yy = std::sqrt(std::max(0.0, (core::at(a, 1).y + 1.0) * 0.5));
        const double zz = std::sqrt(std::max(0.0, (core::at(a, 2).z + 1.0) * 0.5));
        k = {.x = static_cast<float>(xx), .y = static_cast<float>(yy), .z = static_cast<float>(zz)};
        // (signs: from the off-diagonal, relative to the largest)
        if (xx >= yy && xx >= zz) {
            k.y = std::copysign(k.y, core::at(a, 0).y + core::at(a, 1).x);
            k.z = std::copysign(k.z, core::at(a, 0).z + core::at(a, 2).x);
        } else if (yy >= zz) {
            k.x = std::copysign(k.x, core::at(a, 0).y + core::at(a, 1).x);
            k.z = std::copysign(k.z, core::at(a, 1).z + core::at(a, 2).y);
        } else {
            k.x = std::copysign(k.x, core::at(a, 0).z + core::at(a, 2).x);
            k.y = std::copysign(k.y, core::at(a, 1).z + core::at(a, 2).y);
        }
    }
    *axis = make_unit(k);
    *radians = static_cast<float>(angle);
    return true;
}

} // namespace frontend::level_editor::rules

namespace frontend::level_editor::triggers {

int live_partner(const std::vector<Added>& added, int index)
{
    if (index < 0 || std::cmp_greater_equal(index, added.size())) {
        return -1;
    }
    const Added& one = core::at(added, index);
    Kind other{};
    if (one.spec.kind == Kind::kGapStart) {
        other = Kind::kGapEnd;
    } else if (one.spec.kind == Kind::kGapEnd) {
        other = Kind::kGapStart;
    } else {
        return -1;
    }
    if (one.spec.gap.empty()) {
        return -1;
    }
    for (std::size_t i = 0; i < added.size(); ++i) {
        const Added& candidate = core::at(added, i);
        if (std::cmp_not_equal(i, index) && candidate.alive && candidate.spec.kind == other &&
            rules::same_name(candidate.spec.gap, one.spec.gap)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace frontend::level_editor::triggers
