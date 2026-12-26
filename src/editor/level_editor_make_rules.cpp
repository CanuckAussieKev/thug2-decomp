// NOT ORIGINAL - the level editor's rules for making and sharing levels and for placing (ours; see
// level_editor_make_rules.h).

#include "editor/level_editor_make_rules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "editor/level_editor.h"

namespace frontend::level_editor::make_rules {
namespace {

constexpr uint32_t kFnvBasis = 2166136261U; // FNV-1a
constexpr uint32_t kFnvPrime = 16777619U;
constexpr int kMostCandidates = 10000;
constexpr int kKeyDigits = 8;
constexpr std::size_t kFileStemMost = 40;
constexpr float kWholeTurnDegrees = 360.0F;
constexpr float kDegreesPerRadian = 57.2957795F;
constexpr float kParallel = 1e-6F; // a ray this nearly along the plane meets it nowhere
constexpr int kMostNameNumber = 1000;
constexpr unsigned char kFirstPrintable = 0x20;
constexpr unsigned char kDelete = 0x7F;
constexpr unsigned char kContinuationMask = 0xC0;
constexpr unsigned char kContinuation = 0x80;

uint32_t fnv(std::string_view text)
{
    uint32_t hash = kFnvBasis;
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * kFnvPrime;
    }
    return hash;
}

bool starts_with_key(const std::string& file_name, uint32_t key)
{
    const std::string prefix = key_text(key) + ".";
    if (file_name.size() <= prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::toupper(static_cast<unsigned char>(core::at(file_name, i))) != core::at(prefix, i)) {
            return false;
        }
    }
    return true;
}

std::string lowered(std::string text)
{
    std::ranges::transform(text, text.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return text;
}

// At most `most` bytes of `text`, cut before a UTF-8 continuation byte never inside a letter.
std::string cut_whole(const std::string& text, std::size_t most)
{
    if (text.size() <= most) {
        return text;
    }
    std::size_t end = most;
    while (end > 0 && (static_cast<unsigned char>(core::at(text, end)) & kContinuationMask) == kContinuation) {
        --end;
    }
    return text.substr(0, end);
}

constexpr std::string_view kBase64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int base64_value(char c)
{
    const std::size_t at = kBase64.find(c);
    return at == std::string_view::npos ? -1 : static_cast<int>(at);
}

float degrees_to_radians(float degrees) { return degrees / kDegreesPerRadian; }

} // namespace

// --- edited copies -------------------------------------------------------------------------------------------------

std::string key_text(uint32_t key) { return text::format("%08X", key); }

uint32_t fresh_copy_key(uint32_t scene, const std::function<bool(uint32_t)>& taken)
{
    for (int n = 2; n < kMostCandidates; ++n) {
        const uint32_t key = fnv(key_text(scene) + " copy " + std::to_string(n));
        if (key != 0U && key != scene && !taken(key)) {
            return key;
        }
    }
    return 0U;
}

bool layout_own_rest(const std::string& rest)
{
    const std::string lower = lowered(rest);
    return lower == "txt" || lower == "txt.bak" || lower == "txt.tmp" || lower == "autosave.txt" ||
           lower == "autosave.later.txt" || lower.starts_with("unreadable") || lower.ends_with(".tmp");
}

std::optional<std::string> sidecar_for(const std::string& file_name, uint32_t from, uint32_t to)
{
    if (!starts_with_key(file_name, from)) {
        return std::nullopt;
    }
    const std::string rest = file_name.substr(kKeyDigits + 1);
    if (rest.empty() || layout_own_rest(rest)) {
        return std::nullopt;
    }
    return key_text(to) + "." + rest;
}

std::string tidy_name(const std::string& typed)
{
    std::string out;
    bool space = false;
    for (const char c : typed) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte == ' ' || byte == '\t') {
            space = !out.empty();
            continue;
        }
        if (byte < kFirstPrintable || byte == kDelete) {
            continue;
        }
        if (space) {
            out += ' ';
            space = false;
        }
        out += c;
    }
    return cut_whole(out, kNameMost);
}

std::string free_name(const std::string& name, const std::vector<std::string>& taken)
{
    auto is_taken = [&](const std::string& candidate) {
        return std::ranges::any_of(taken, [&](const std::string& other) { return lowered(other) == lowered(candidate); });
    };
    if (!is_taken(name)) {
        return name;
    }
    for (int n = 2; n < kMostNameNumber; ++n) {
        const std::string number = " " + std::to_string(n);
        const std::string candidate = cut_whole(name, kNameMost - number.size()) + number;
        if (!is_taken(candidate)) {
            return candidate;
        }
    }
    return name;
}

// --- the share file ------------------------------------------------------------------------------------------------

std::string share_text(const Share& share)
{
    std::string text = std::string(kShareHeader) + " " + std::to_string(share.version) + "\n";
    text += "base " + share.base_load + " " + key_text(share.base_scene) + "\n";
    if (!share.name.empty()) {
        text += "name " + share.name + "\n";
    }
    for (const SharePart& part : share.parts) {
        text += "part " + part.kind + (part.name.empty() ? std::string() : " " + part.name) + "\n";
        for (const std::string& line : part.lines) {
            text += "| " + line + "\n";
        }
        text += "end\n";
    }
    return text;
}

bool read_share(const std::string& text, Share* share, int* line, std::string* why)
{
    *share = Share{};
    *line = 0;
    std::istringstream in(text);
    std::string row;
    bool header = false;
    SharePart* part = nullptr;
    int number = 0;
    auto fail = [&](const std::string& reason) {
        *line = number;
        *why = reason;
        return false;
    };
    while (std::getline(in, row)) {
        ++number;
        if (!row.empty() && row.back() == '\r') {
            row.pop_back();
        }
        if (!header) {
            if (!row.starts_with(kShareHeader)) {
                return fail("not a shared level");
            }
            const int version = std::atoi(row.c_str() + std::string_view(kShareHeader).size());
            if (version < 1) {
                return fail("not a shared level");
            }
            if (version > kShareVersion) {
                return fail("made by a newer editor");
            }
            share->version = version;
            header = true;
            continue;
        }
        if (part != nullptr) {
            if (row == "end") {
                part = nullptr;
            } else if (row.starts_with("| ")) {
                part->lines.push_back(row.substr(2));
            } else if (row == "|") {
                part->lines.emplace_back();
            } else {
                return fail("a part's line without its \"| \"");
            }
            continue;
        }
        if (row.empty() || row.front() == '#') {
            continue;
        }
        const std::size_t space = row.find(' ');
        const std::string word = row.substr(0, space);
        const std::string rest = space == std::string::npos ? std::string() : row.substr(space + 1);
        if (word == "base") {
            std::istringstream words(rest);
            std::string load;
            std::string scene;
            words >> load >> scene;
            char* end = nullptr;
            share->base_scene = static_cast<uint32_t>(std::strtoul(scene.c_str(), &end, 16));
            if (load.empty() || scene.size() != kKeyDigits || end == scene.c_str() || *end != '\0') {
                return fail("its level isn't named");
            }
            share->base_load = load;
        } else if (word == "name") {
            share->name = rest;
        } else if (word == "part") {
            const std::size_t kind_end = rest.find(' ');
            SharePart fresh;
            fresh.kind = rest.substr(0, kind_end);
            fresh.name = kind_end == std::string::npos ? std::string() : rest.substr(kind_end + 1);
            if (fresh.kind.empty()) {
                return fail("a part without a kind");
            }
            share->parts.push_back(std::move(fresh));
            part = &share->parts.back();
        }
        // (any other line between parts: a later version's - skipped)
    }
    if (!header) {
        return fail("empty");
    }
    if (part != nullptr) {
        return fail("cut short (a part not ended)");
    }
    if (share->base_load.empty()) {
        return fail("its level isn't named");
    }
    return true;
}

bool props_for_load(uint32_t request, uint32_t asked_load, bool refused)
{
    return !refused && request != 0U && request == asked_load;
}

CardStep card_step(CardShot shot)
{
    CardStep step;
    step.next = shot;
    switch (shot.stage) {
    case CardStage::kIdle:
        break;
    case CardStage::kJump:
        step.jump = true;
        step.clean = true;
        step.next = {.stage = CardStage::kSettle, .frames = 0};
        break;
    case CardStage::kSettle:
        step.clean = true;
        if (shot.frames + 1 >= kCardSettleFrames) {
            step.shoot = true;
            step.next = {.stage = CardStage::kHold, .frames = 0};
        } else {
            step.next.frames = shot.frames + 1;
        }
        break;
    case CardStage::kHold:
        step.clean = true;
        if (shot.frames + 1 >= kCardHoldFrames) {
            step.restore = true;
            step.next = {.stage = CardStage::kWaiting, .frames = 0};
        } else {
            step.next.frames = shot.frames + 1;
        }
        break;
    case CardStage::kWaiting:
        step.poll = true;
        if (shot.frames + 1 >= kCardWaitFrames) {
            step.give_up = true;
            step.next = {};
        } else {
            step.next.frames = shot.frames + 1;
        }
        break;
    }
    return step;
}

std::string share_file_name(const std::string& name)
{
    std::string stem;
    for (const char c : name) {
        if (stem.size() >= kFileStemMost) {
            break;
        }
        const auto byte = static_cast<unsigned char>(c);
        stem += byte < kContinuation && std::isalnum(byte) != 0 ? c : '_';
    }
    while (!stem.empty() && stem.back() == '_') {
        stem.pop_back();
    }
    const std::size_t first = stem.find_first_not_of('_');
    stem = first == std::string::npos ? std::string() : stem.substr(first);
    return (stem.empty() ? std::string("level") : stem) + kShareExtension;
}

std::string to_base64(std::span<const uint8_t> bytes)
{
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const uint32_t a = core::at(bytes, i);
        const uint32_t b = i + 1 < bytes.size() ? core::at(bytes, i + 1) : 0U;
        const uint32_t c = i + 2 < bytes.size() ? core::at(bytes, i + 2) : 0U;
        const uint32_t triple = (a << 16U) | (b << 8U) | c;
        out += core::at(kBase64, (triple >> 18U) & 0x3FU);
        out += core::at(kBase64, (triple >> 12U) & 0x3FU);
        out += i + 1 < bytes.size() ? core::at(kBase64, (triple >> 6U) & 0x3FU) : '=';
        out += i + 2 < bytes.size() ? core::at(kBase64, triple & 0x3FU) : '=';
    }
    return out;
}

bool from_base64(const std::string& text, std::vector<uint8_t>* bytes)
{
    bytes->clear();
    if (text.size() % 4 != 0) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); i += 4) {
        std::array<int, 4> values{};
        int pad = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = core::at(text, i + k);
            if (c == '=' && i + 4 == text.size() && k >= 2) {
                ++pad;
                core::at(values, k) = 0;
                continue;
            }
            if (pad > 0) {
                return false; // (a letter after the padding)
            }
            core::at(values, k) = base64_value(c);
            if (core::at(values, k) < 0) {
                return false;
            }
        }
        const uint32_t triple = (static_cast<uint32_t>(core::at(values, 0)) << 18U) |
                                (static_cast<uint32_t>(core::at(values, 1)) << 12U) |
                                (static_cast<uint32_t>(core::at(values, 2)) << 6U) | static_cast<uint32_t>(core::at(values, 3));
        bytes->push_back(static_cast<uint8_t>((triple >> 16U) & 0xFFU));
        if (pad < 2) {
            bytes->push_back(static_cast<uint8_t>((triple >> 8U) & 0xFFU));
        }
        if (pad < 1) {
            bytes->push_back(static_cast<uint8_t>(triple & 0xFFU));
        }
    }
    return true;
}

std::string pack_id(const std::string& level, const std::string& piece) { return lowered("pp_" + level + "_" + piece); }

namespace {

bool record_of(const std::string& line, const char* keyword)
{
    const std::string word = std::string(keyword) + " ";
    return line.compare(0, word.size(), word) == 0;
}

} // namespace

LayoutParts split_layout(const std::vector<std::string>& lines)
{
    LayoutParts parts;
    for (const std::string& line : lines) {
        (record_of(line, "layer") ? parts.layers : record_of(line, "parent") ? parts.parents : parts.layout).push_back(line);
    }
    return parts;
}

std::vector<std::string> join_layout(const LayoutParts& parts)
{
    std::vector<std::string> lines = parts.layout;
    // (a layout ending in its blank last line keeps it last)
    const bool blank_end = !lines.empty() && lines.back().empty();
    if (blank_end) {
        lines.pop_back();
    }
    for (const std::string& line : parts.layers) {
        if (record_of(line, "layer")) {
            lines.push_back(line);
        }
    }
    for (const std::string& line : parts.parents) {
        if (record_of(line, "parent")) {
            lines.push_back(line);
        }
    }
    if (blank_end) {
        lines.emplace_back();
    }
    return lines;
}

// --- array and radial duplicates ----------------------------------------------------------------------------------

std::vector<CopyPlace> array_places(V3 pos, V3 offset, int count)
{
    std::vector<CopyPlace> places;
    for (int i = 1; i <= std::clamp(count, 0, kMostCopies); ++i) {
        places.push_back({.pos = pos + offset * static_cast<float>(i), .turn = 0.0F});
    }
    return places;
}

std::vector<CopyPlace> radial_places(V3 pos, V3 centre, int count, float total_degrees)
{
    std::vector<CopyPlace> places;
    count = std::clamp(count, 0, kMostCopies);
    if (count == 0) {
        return places;
    }
    const bool whole = std::fabs(std::fabs(total_degrees) - kWholeTurnDegrees) < 1e-3F;
    const float step = degrees_to_radians(total_degrees) / static_cast<float>(whole ? count + 1 : count);
    const V3 arm = pos - centre;
    for (int i = 1; i <= count; ++i) {
        const float turn = step * static_cast<float>(i);
        places.push_back({.pos = centre + turn_about_up(arm, turn), .turn = turn});
    }
    return places;
}

V3 unturned_offset(V3 pos, const CopyPlace& place) { return turn_about_up(place.pos - pos, -place.turn); }

// --- mirroring ---------------------------------------------------------------------------------------------------

V3 mirror_place(V3 pos, V3 middle, int axis)
{
    V3 out = pos;
    if (axis == 0) {
        out.x = (2.0F * middle.x) - pos.x;
    } else {
        out.z = (2.0F * middle.z) - pos.z;
    }
    return out;
}

float mirror_heading(float heading, int axis)
{
    // (across X the facing's x turns over: h to -h; across Z its z: h to pi - h)
    constexpr float kHalfTurn = 3.14159265F;
    float out = axis == 0 ? -heading : kHalfTurn - heading;
    while (out > kHalfTurn) {
        out -= 2.0F * kHalfTurn;
    }
    while (out <= -kHalfTurn) {
        out += 2.0F * kHalfTurn;
    }
    return out;
}

bool turns_inside_out(V3 scale)
{
    const int negative = (scale.x < 0.0F ? 1 : 0) + (scale.y < 0.0F ? 1 : 0) + (scale.z < 0.0F ? 1 : 0);
    return negative % 2 == 1;
}

V3 mirrored(V3 scale, int axis)
{
    V3 out = scale;
    float& component = axis_ref(out, std::clamp(axis, 0, 2));
    component = -component;
    return out;
}

std::vector<uint16_t> flipped_strip(std::span<const uint16_t> strip)
{
    std::vector<uint16_t> out;
    if (strip.empty()) {
        return out;
    }
    out.reserve(strip.size() + 1);
    out.push_back(strip.front());
    out.insert(out.end(), strip.begin(), strip.end());
    return out;
}

void flip_face_corners(std::span<uint32_t, 3> corners) { std::swap(core::at(corners, 1), core::at(corners, 2)); }

std::vector<uint16_t> rewound_strip(std::span<const uint16_t> strip)
{
    const size_t n = strip.size();
    if (n < 3) {
        return {strip.begin(), strip.end()};
    }
    // (a strip's triangles alternate in winding: shifting every one by an odd place, or reversing an odd strip, turns
    // all of them over)
    if (n % 2 == 1) {
        return {strip.rbegin(), strip.rend()};
    }
    if (core::at(strip, 0) == core::at(strip, 1)) {
        return {std::next(strip.begin()), strip.end()};
    }
    if (core::at(strip, n - 1) == core::at(strip, n - 2)) {
        return {std::next(strip.rbegin()), strip.rend()};
    }
    return flipped_strip(strip);
}

void rewind_list(std::span<uint16_t> list)
{
    for (size_t i = 0; i + 2 < list.size(); i += 3) {
        std::swap(core::at(list, i + 1), core::at(list, i + 2));
    }
}

Orientation mirror_turn(const Orientation& turn, int axis)
{
    Orientation out = turn;
    const int across = std::clamp(axis, 0, 2);
    for (V3& column : out.axes) {
        float& component = axis_ref(column, across);
        component = -component;
    }
    core::at(out.axes, 0) = core::at(out.axes, 0) * -1.0F;
    return out;
}

// --- placing and snapping ---------------------------------------------------------------------------------------

V3 nearest_on_segment(V3 a, V3 b, V3 point)
{
    const V3 along = b - a;
    const float length2 = get_dot(along, along);
    if (length2 <= 0.0F) {
        return a;
    }
    const float t = std::clamp(get_dot(point - a, along) / length2, 0.0F, 1.0F);
    return a + along * t;
}

V3 nearest_on_edges(std::span<const V3, 3> triangle, V3 point)
{
    V3 best = core::at(triangle, 0);
    float best_d = -1.0F;
    for (std::size_t i = 0; i < 3; ++i) {
        const V3 on = nearest_on_segment(core::at(triangle, i), core::at(triangle, (i + 1) % 3), point);
        const V3 delta = on - point;
        const float d = get_dot(delta, delta);
        if (best_d < 0.0F || d < best_d) {
            best = on;
            best_d = d;
        }
    }
    return best;
}

V3 flush_on_face(V3 pos, std::span<const V3> corners, V3 point, V3 normal)
{
    // (how far the box reaches behind its place, against the normal: its face toward the surface)
    float behind = 0.0F;
    bool any = false;
    for (const V3 corner : corners) {
        const float d = get_dot(corner - pos, normal);
        if (!any || d < behind) {
            behind = d;
            any = true;
        }
    }
    return point - normal * (any ? behind : 0.0F);
}

GridView grid_view(float grid)
{
    constexpr float kDefaultGrid = 100.0F;
    const float spacing = grid > 0.0F ? grid : kDefaultGrid;
    return {.spacing = spacing, .radius = std::min(spacing * kGridLines / 2.0F, kGridRadiusMost)};
}

std::array<float, 16> turn_matrix_about(V3 at, float radians)
{
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    // (x' = x c + z s, z' = -x s + z c about `at`: rows 0 and 2 the turn, row 3 what keeps `at` where it is)
    const V3 moved = at - turn_about_up(at, radians);
    return {c, 0.0F, -s, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, s, 0.0F, c, 0.0F, moved.x, 0.0F, moved.z, 1.0F};
}

float snap_height(float y, float base, float grid) { return grid > 0.0F ? base + (std::round((y - base) / grid) * grid) : y; }

bool on_grid_plane(Ray ray, float y, V3* point)
{
    if (std::fabs(ray.dir.y) < kParallel) {
        return false;
    }
    const float t = (y - ray.origin.y) / ray.dir.y;
    if (t <= 0.0F) {
        return false;
    }
    *point = ray.origin + ray.dir * t;
    return true;
}

void turn_held(Held* held, int quarters) { held->quarters = (((held->quarters + quarters) % 4) + 4) % 4; }

void raise_held(Held* held, float notches, float grid)
{
    const float step = grid > 0.0F ? grid : 1.0F;
    held->raise = std::max(0.0F, held->raise + (notches * step));
}

V3 held_spot(V3 point, const Held& held, float grid, bool snapped)
{
    V3 spot = point;
    if (snapped && grid > 0.0F) {
        spot.x = snap_to_grid(spot.x, grid);
        spot.z = snap_to_grid(spot.z, grid);
    }
    spot.y += held.raise;
    return spot;
}

// --- play options ---------------------------------------------------------------------------------------------------

PlayOptions confined(const PlayOptions& options)
{
    PlayOptions out = options;
    out.stats = out.stats < 1 ? -1 : std::min(out.stats, kMostStat);
    return out;
}

// --- Play's two players and skater (round EDMAKE3) ------------------------------------------------------------------

const char* editor_players_refusal(int players) { return players > 1 ? "Not with two players" : nullptr; }

std::string words_from(const std::vector<std::string>& words, std::size_t first)
{
    std::string joined;
    for (std::size_t word = first; word < words.size(); ++word) {
        joined += (joined.empty() ? "" : " ") + core::at(words, word);
    }
    return joined;
}

bool two_players_seen(const TwoPlayerNow& now) { return now.split && now.level_up && now.loaded; }

TwoPlayerStep two_player_step(const TwoPlayerNow& now)
{
    const bool seen = now.seen_split || two_players_seen(now);
    if (!seen) {
        return now.frames > kTwoPlayerMostFrames ? TwoPlayerStep::kGiveUp : TwoPlayerStep::kWait;
    }
    // (the two players over: QUIT from their pause menu or ours - the main menu up)
    if (now.menu_up && !now.level_up) {
        return TwoPlayerStep::kOpenEditor;
    }
    if (now.back_asked && now.level_up && !now.quit_sent) {
        return TwoPlayerStep::kSendQuit;
    }
    return TwoPlayerStep::kWait;
}

bool skater_offered(const SkaterEntry& entry) { return !entry.not_in_frontend && (!entry.secret || entry.unlocked); }

const char* skater_choice_refusal(bool in_level, bool takes_profile, int players)
{
    if (!in_level) {
        return "No skater here";
    }
    if (players > 1) {
        return "Not with two players";
    }
    if (!takes_profile) {
        return "Not right now";
    }
    return nullptr;
}

// --- an edited copy in a LAN session (round EDMAKE3) ----------------------------------------------------------------

namespace {

uint32_t fnv_add(uint32_t hash, std::string_view text)
{
    for (const char c : text) {
        hash = (hash ^ static_cast<uint8_t>(c)) * kFnvPrime;
    }
    return hash;
}

// The `level` record's line without its level-card fields: its words (a quoted value one word, its escapes kept).
std::string without_card(std::string_view line)
{
    static constexpr auto kCard = std::to_array<std::string_view>({"name=", "author=", "desc=", "loading=", "music="});
    std::string out;
    std::size_t at = 0;
    while (at < line.size()) {
        while (at < line.size() && core::at(line, at) == ' ') {
            ++at;
        }
        const std::size_t start = at;
        bool quoted = false;
        while (at < line.size() && (quoted || core::at(line, at) != ' ')) {
            if (core::at(line, at) == '\\' && quoted && at + 1 < line.size()) {
                ++at; // (an escaped character inside the quotes)
            } else if (core::at(line, at) == '"') {
                quoted = !quoted;
            }
            ++at;
        }
        const std::string_view word = line.substr(start, at - start);
        if (word.empty() || std::ranges::any_of(kCard, [&](std::string_view key) { return word.starts_with(key); })) {
            continue;
        }
        if (!out.empty()) {
            out += ' ';
        }
        out += word;
    }
    return out;
}

} // namespace

uint32_t play_hash(std::string_view layout_text)
{
    uint32_t hash = kFnvBasis;
    std::size_t at = 0;
    while (at <= layout_text.size()) {
        std::size_t end = layout_text.find('\n', at);
        if (end == std::string_view::npos) {
            end = layout_text.size();
        }
        std::string_view line = layout_text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            const std::string kept = line.starts_with("level ") || line == "level" ? without_card(line) : std::string(line);
            hash = fnv_add(hash, kept);
            hash = fnv_add(hash, "\n");
        }
        if (end == layout_text.size()) {
            break;
        }
        at = end + 1;
    }
    return hash;
}

const char* copy_refusal(const CopyAsk& ask)
{
    if (!ask.network) {
        return ask.mode_refused;
    }
    if (!ask.lan) {
        return "online: edited levels are LAN only";
    }
    if (!ask.agreed) {
        return "a LAN session: only the session's own edited level";
    }
    // (a LAN session's modes are network ones - the lobby, its games: the copy plays in all of them)
    return ask.net_mode ? nullptr : ask.mode_refused;
}

CopyAnswer match_copy(uint32_t hash, std::span<const uint32_t> local_hashes)
{
    for (std::size_t i = 0; i < local_hashes.size(); ++i) {
        if (core::at(local_hashes, i) == hash) {
            return {.match = CopyMatch::kHave, .index = static_cast<int>(i)};
        }
    }
    return {.match = local_hashes.empty() ? CopyMatch::kMissing : CopyMatch::kDifferent, .index = -1};
}

V3 along_path(const std::vector<PathPoint>& points, float fraction)
{
    if (points.empty()) {
        return {};
    }
    auto step_of = [&](size_t i) {
        const V3 d = core::at(points, i).pos - core::at(points, i - 1).pos;
        return core::at(points, i).jump ? 0.0F : std::sqrt(get_dot(d, d));
    };
    float total = 0.0F;
    for (size_t i = 1; i < points.size(); ++i) {
        total += step_of(i);
    }
    float left = std::clamp(fraction, 0.0F, 1.0F) * total;
    for (size_t i = 1; i < points.size(); ++i) {
        const float step = step_of(i);
        if (step > 0.0F && left <= step) {
            return core::at(points, i - 1).pos + ((core::at(points, i).pos - core::at(points, i - 1).pos) * (left / step));
        }
        left -= step;
    }
    return points.back().pos;
}

// --- a layout put in place ----------------------------------------------------------------------------------------

std::span<const ObjectRecords> object_records_order()
{
    static constexpr std::array kOrder = {ObjectRecords::kLevelObjects, ObjectRecords::kNewThings,
                                          ObjectRecords::kObjectCopies};
    return kOrder;
}

std::span<const ObjectRecords> sources_of(ObjectRecords kind)
{
    static constexpr std::array kCopySources = {ObjectRecords::kLevelObjects, ObjectRecords::kNewThings};
    if (kind == ObjectRecords::kObjectCopies) {
        return kCopySources;
    }
    return {};
}

bool sources_first(std::span<const ObjectRecords> order)
{
    for (size_t i = 0; i < order.size(); ++i) {
        for (const ObjectRecords source : sources_of(core::at(order, i))) {
            const auto at = std::ranges::find(order, source);
            if (at == order.end() || static_cast<size_t>(std::distance(order.begin(), at)) > i) {
                return false; // (a source made after the records that name it - or not at all)
            }
        }
    }
    return true;
}

} // namespace frontend::level_editor::make_rules
