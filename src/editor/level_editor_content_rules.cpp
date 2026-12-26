// NOT ORIGINAL - the level editor's rules for new things and surfaces (round EDCONTENT). See
// level_editor_content_rules.h.

#include "editor/level_editor_content_rules.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "editor/level_editor.h"
#include "editor/level_editor_fields.h"

namespace frontend::level_editor::content_rules {
namespace {

constexpr int kHexBase = 16;
constexpr float kDegreesPerHalfTurn = 180.0F;
constexpr uint32_t kChannelOne = 0x80U;  // a colour channel of 1.0 (the PS2 range)
constexpr uint32_t kChannelTop = 0xFFU;
constexpr int kMaxTerrain = 0xFFFF;

uint32_t hash(const char* text) { return checksums::hash_from_text(text); }

bool parse_uint(const std::string& text, int base, uint32_t limit, uint32_t* out)
{
    if (text.empty() || text.size() > 10) {
        return false;
    }
    for (const char c : text) {
        if (base == kHexBase ? std::isxdigit(static_cast<unsigned char>(c)) == 0
                             : std::isdigit(static_cast<unsigned char>(c)) == 0) {
            return false;
        }
    }
    const unsigned long long value = std::strtoull(text.c_str(), nullptr, base);
    if (value > limit) {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parse_floats(const std::string& text, std::span<float> out)
{
    std::istringstream in(text);
    for (size_t i = 0; i < out.size(); ++i) {
        std::string part;
        if (!std::getline(in, part, ',') || part.empty()) {
            return false;
        }
        char* end = nullptr;
        core::at(out, i) = std::strtof(part.c_str(), &end);
        if (end == part.c_str() || *end != '\0' || !std::isfinite(core::at(out, i))) {
            return false;
        }
    }
    std::string extra;
    return !std::getline(in, extra);
}

std::string hex8(uint32_t value)
{
    std::array<char, 9> text{};
    static constexpr std::array<char, 16> kDigits = {'0', '1', '2', '3', '4', '5', '6', '7',
                                                     '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    for (int i = 7; i >= 0; --i) {
        core::at(text, i) = core::at(kDigits, value & 0xFU);
        value >>= 4U;
    }
    return {text.data(), 8};
}

std::string number_text(float value)
{
    std::ostringstream out;
    out.precision(7);
    out << value;
    return out.str();
}

} // namespace

// --- shared collision in parts -------------------------------------------------------------------------------------

int part_count(int faces) { return faces <= 0 ? 0 : ((faces + kPartFaces - 1) / kPartFaces); }

std::vector<int> chunk_order(const std::vector<V3>& centres)
{
    std::vector<int> order(centres.size());
    for (size_t i = 0; i < order.size(); ++i) {
        core::at(order, i) = static_cast<int>(i);
    }
    if (centres.size() <= static_cast<size_t>(kPartFaces)) {
        return order; // (one part: as gathered)
    }
    V3 lo = centres.front();
    V3 hi = lo;
    for (const V3& c : centres) {
        lo = {.x = std::min(lo.x, c.x), .y = std::min(lo.y, c.y), .z = std::min(lo.z, c.z)};
        hi = {.x = std::max(hi.x, c.x), .y = std::max(hi.y, c.y), .z = std::max(hi.z, c.z)};
    }
    const V3 spread = hi - lo;
    const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0 : (spread.y >= spread.z ? 1 : 2);
    auto along = [&](int i) {
        const V3& c = core::at(centres, i);
        return axis == 0 ? c.x : (axis == 1 ? c.y : c.z);
    };
    std::ranges::stable_sort(order, [&](int a, int b) { return along(a) < along(b); });
    return order;
}

// --- surfaces ------------------------------------------------------------------------------------------------------

std::string write_terrain(const std::vector<FaceTerrain>& sectors)
{
    std::string out;
    for (const FaceTerrain& sector : sectors) {
        if (sector.faces.empty()) {
            continue;
        }
        out += "faceterrain " + hex8(sector.sector) + " ";
        for (size_t i = 0; i < sector.faces.size(); ++i) {
            out += (i != 0 ? "," : "") + std::to_string(core::at(sector.faces, i).first) + ":" +
                   std::to_string(core::at(sector.faces, i).second);
        }
        out += "\n";
    }
    return out;
}

bool read_terrain(std::istringstream& in, FaceTerrain* out)
{
    std::string sector_text;
    std::string list;
    if (!(in >> sector_text >> list) || sector_text.size() != 8 || !parse_uint(sector_text, kHexBase, 0xFFFFFFFFU, &out->sector)) {
        return false;
    }
    std::string extra;
    if (in >> extra) {
        return false;
    }
    out->faces.clear();
    std::set<uint16_t> seen;
    std::istringstream items(list);
    std::string item;
    while (std::getline(items, item, ',')) {
        const size_t colon = item.find(':');
        uint32_t face = 0;
        uint32_t terrain = 0;
        if (colon == std::string::npos || !parse_uint(item.substr(0, colon), 10, 0xFFFF, &face) ||
            !parse_uint(item.substr(colon + 1), 10, kMaxTerrain, &terrain) ||
            !seen.insert(static_cast<uint16_t>(face)).second) {
            return false;
        }
        out->faces.emplace_back(static_cast<uint16_t>(face), static_cast<uint16_t>(terrain));
    }
    std::ranges::sort(out->faces);
    return !out->faces.empty();
}

bool uv_identity(const UvEdit& edit) { return edit == UvEdit{}; }

void apply_uv(const UvEdit& edit, float* u, float* v)
{
    const float a = edit.degrees * std::numbers::pi_v<float> / kDegreesPerHalfTurn;
    const float x = *u * edit.su;
    const float y = *v * edit.sv;
    const float c = std::cos(a);
    const float s = std::sin(a);
    *u = (x * c) - (y * s) + edit.du;
    *v = (x * s) + (y * c) + edit.dv;
}

uint32_t apply_colour(ColourMode mode, uint32_t colour_rgba, uint32_t stored_argb)
{
    const std::array<uint32_t, 4> edit = {(colour_rgba >> 24U) & 0xFFU, (colour_rgba >> 16U) & 0xFFU,
                                          (colour_rgba >> 8U) & 0xFFU, colour_rgba & 0xFFU}; // r g b a
    const std::array<uint32_t, 4> now = {(stored_argb >> 16U) & 0xFFU, (stored_argb >> 8U) & 0xFFU,
                                         stored_argb & 0xFFU, (stored_argb >> 24U) & 0xFFU}; // r g b a
    std::array<uint32_t, 4> out{};
    for (size_t i = 0; i < out.size(); ++i) {
        if (mode == ColourMode::kPaint) {
            core::at(out, i) = i == 3 ? core::at(now, i) : core::at(edit, i);
        } else {
            core::at(out, i) = std::min(kChannelTop, (core::at(now, i) * core::at(edit, i) + (kChannelOne / 2)) / kChannelOne);
        }
    }
    return (core::at(out, 3) << 24U) | (core::at(out, 0) << 16U) | (core::at(out, 1) << 8U) | core::at(out, 2);
}

std::vector<int> file_meshes(std::span<const uint16_t> load_indices)
{
    std::vector<int> out;
    for (size_t i = 0; i < load_indices.size(); ++i) {
        const uint16_t index = core::at(load_indices, i);
        if (index > out.size()) {
            continue; // (no file mesh skips one: not a mesh of the file's order)
        }
        if (index == out.size()) {
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

bool surface_vacant(const MeshSurface& surface)
{
    return surface.material == 0U && (!surface.has_uv || uv_identity(surface.uv)) && !surface.has_colour;
}

std::string write_surface(const MeshSurface& surface)
{
    std::string out = "surface " + hex8(surface.sector) + " " + std::to_string(surface.mesh);
    if (surface.material != 0U) {
        out += " mat=" + hex8(surface.material);
    }
    if (surface.has_uv && !uv_identity(surface.uv)) {
        out += " uv=" + number_text(surface.uv.du) + "," + number_text(surface.uv.dv) + "," + number_text(surface.uv.su) +
               "," + number_text(surface.uv.sv) + "," + number_text(surface.uv.degrees);
    }
    if (surface.has_colour) {
        out += " col=" + hex8(surface.colour_rgba);
        if (surface.mode == ColourMode::kPaint) {
            out += " paint";
        }
    }
    return out + "\n";
}

bool read_surface(std::istringstream& in, MeshSurface* out)
{
    *out = MeshSurface{};
    std::string sector_text;
    std::string mesh_text;
    uint32_t mesh = 0;
    if (!(in >> sector_text >> mesh_text) || sector_text.size() != 8 ||
        !parse_uint(sector_text, kHexBase, 0xFFFFFFFFU, &out->sector) || !parse_uint(mesh_text, 10, 0xFFFF, &mesh)) {
        return false;
    }
    out->mesh = static_cast<uint16_t>(mesh);
    std::string word;
    while (in >> word) {
        const size_t eq = word.find('=');
        const std::string key = word.substr(0, eq);
        const std::string value = eq == std::string::npos ? std::string() : word.substr(eq + 1);
        if (key == "mat" && value.size() == 8 && parse_uint(value, kHexBase, 0xFFFFFFFFU, &out->material) &&
            out->material != 0U) {
            continue;
        }
        if (key == "uv") {
            std::array<float, 5> v{};
            if (!parse_floats(value, v) || core::at(v, 2) == 0.0F || core::at(v, 3) == 0.0F) {
                return false;
            }
            out->has_uv = true;
            out->uv = {.du = core::at(v, 0), .dv = core::at(v, 1), .su = core::at(v, 2), .sv = core::at(v, 3), .degrees = core::at(v, 4)};
            continue;
        }
        if (key == "col" && value.size() == 8 && parse_uint(value, kHexBase, 0xFFFFFFFFU, &out->colour_rgba)) {
            out->has_colour = true;
            continue;
        }
        if (word == "paint" && out->has_colour) {
            out->mode = ColourMode::kPaint;
            continue;
        }
        return false;
    }
    return true;
}

// --- new things ----------------------------------------------------------------------------------------------------

uint32_t class_pedestrian() { return hash("Pedestrian"); }
uint32_t class_vehicle() { return hash("Vehicle"); }
uint32_t class_particles() { return hash("ParticleObject"); }
uint32_t class_game_object() { return hash("GameObject"); }
uint32_t class_level_object() { return hash("LevelObject"); }

Kind kind_of(const NodeFacts& facts)
{
    if (facts.cls == class_pedestrian()) {
        return Kind::kPed;
    }
    if (facts.cls == class_vehicle()) {
        return Kind::kCar;
    }
    if (facts.cls == class_particles()) {
        return Kind::kParticles;
    }
    if (facts.cls != class_game_object() && facts.cls != class_level_object()) {
        return Kind::kNone;
    }
    if (!facts.has_model && !facts.drawn_by_sector) {
        return Kind::kNone; // (nothing to draw: a game object that only runs a script)
    }
    if (facts.bouncy) {
        return Kind::kBouncy;
    }
    if (facts.linked) {
        return Kind::kMoving;
    }
    return facts.cls == class_game_object() ? Kind::kPickup : Kind::kObject;
}

const char* kind_label(Kind kind)
{
    switch (kind) {
    case Kind::kPed:
        return "Ped";
    case Kind::kCar:
        return "Car";
    case Kind::kParticles:
        return "Particles";
    case Kind::kPickup:
        return "Pickup";
    case Kind::kObject:
        return "Object";
    case Kind::kBouncy:
        return "Bouncy";
    case Kind::kMoving:
        return "Moving";
    case Kind::kNone:
        break;
    }
    return "";
}

namespace {

// The .qb reader: tokens as qb.h has them (script::step_over_token's sizes).
struct Reader {
    std::span<const uint8_t> bytes;
    size_t at = 0;
    std::map<uint32_t, size_t> definitions; // top-level name -> its value's first token
    std::set<uint32_t> shared;             // definitions that are structures (ncomp_<class>_<n>)
    std::map<uint32_t, std::string>* names = nullptr;
    std::string error;

    [[nodiscard]] bool more() const { return at < bytes.size(); }
    [[nodiscard]] uint8_t peek(size_t ahead = 0) const { return at + ahead < bytes.size() ? core::at(bytes, at + ahead) : 0; }
    [[nodiscard]] uint32_t word(size_t offset) const
    {
        if (offset + 4 > bytes.size()) {
            return 0;
        }
        return core::at(bytes, offset) | (core::at(bytes, offset + 1) << 8U) | (core::at(bytes, offset + 2) << 16U) |
               (static_cast<uint32_t>(core::at(bytes, offset + 3)) << 24U);
    }
    [[nodiscard]] float real(size_t offset) const
    {
        const uint32_t w = word(offset);
        float f = 0.0F;
        std::memcpy(&f, &w, sizeof f);
        return f;
    }
    // The size of the token at `offset` (0: one the reader doesn't step over).
    [[nodiscard]] size_t size_at(size_t offset) const
    {
        const uint8_t t = offset < bytes.size() ? core::at(bytes, offset) : 0;
        switch (t) {
        case 0x02: case 0x16: case 0x17: case 0x18: case 0x1A: case 0x2E: case 0x43: case 0x44: case 0x46: case 0x4A:
            return 5;
        case 0x1B: case 0x1C:
            return 5 + word(offset + 1);
        case 0x1E:
            return 13;
        case 0x1F:
            return 9;
        case 0x2B: {
            size_t end = offset + 5;
            while (end < bytes.size() && core::at(bytes, end) != 0) {
                ++end;
            }
            return end + 1 - offset;
        }
        case 0x2F: case 0x37: case 0x40: case 0x41:
            return 5 + (static_cast<size_t>(word(offset + 1)) * 6);
        case 0x47: case 0x48: case 0x49:
            return 3;
        case 0x00: case 0x10: case 0x19: case 0x1D: case 0x2A: case 0x31:
            return 0;
        default:
            return t <= 0x4A ? 1 : 0;
        }
    }
    bool step()
    {
        const size_t size = size_at(at);
        if (size == 0 || at + size > bytes.size()) {
            error = "a token the reader doesn't know at byte " + std::to_string(at);
            return false;
        }
        if (peek() == 0x2B && names) {
            const size_t text_at = at + 5;
            (*names)[word(at + 1)] = std::string(reinterpret_cast<const char*>(&core::at(bytes, text_at)), size - 6);
        }
        at += size;
        return true;
    }
    void skip_lines()
    {
        while (more() && (peek() == 0x01 || peek() == 0x02 || peek() == 0x09)) {
            at += peek() == 0x02 ? 5 : 1;
        }
    }
    // Past one value (a structure or an array whole).
    bool skip_value()
    {
        skip_lines();
        const uint8_t open = peek();
        if (open != 0x03 && open != 0x05) {
            return step();
        }
        const uint8_t close = open == 0x03 ? 0x04 : 0x06;
        int depth = 0;
        do {
            const uint8_t t = peek();
            depth += (t == 0x03 || t == 0x05) ? 1 : ((t == 0x04 || t == 0x06) ? -1 : 0);
            if (!step()) {
                return false;
            }
        } while (depth > 0 && more());
        static_cast<void>(close);
        return depth == 0;
    }

    // One value as the Inspector's fields have it (structures and arrays of anything else: kOther).
    bool value(fields::Value* out)
    {
        skip_lines();
        const uint8_t t = peek();
        *out = fields::Value{};
        switch (t) {
        case 0x16:
            out->kind = fields::Kind::kName;
            out->checksum = word(at + 1);
            return step();
        case 0x17: case 0x18:
            out->kind = fields::Kind::kInteger;
            out->integer = static_cast<int32_t>(word(at + 1));
            return step();
        case 0x1A:
            out->kind = fields::Kind::kFloat;
            core::at(out->numbers, 0) = real(at + 1);
            return step();
        case 0x1B: case 0x1C: {
            out->kind = t == 0x1B ? fields::Kind::kChars : fields::Kind::kLocalisedText;
            const uint32_t length = word(at + 1);
            if (length > 0 && at + 5 + length <= bytes.size()) {
                out->text.assign(reinterpret_cast<const char*>(&core::at(bytes, at + 5)), length - 1);
            }
            return step();
        }
        case 0x1E:
            out->kind = fields::Kind::kVec4;
            out->numbers = {real(at + 1), real(at + 5), real(at + 9)};
            return step();
        case 0x1F:
            out->kind = fields::Kind::kPair;
            core::at(out->numbers, 0) = real(at + 1);
            core::at(out->numbers, 1) = real(at + 5);
            return step();
        case 0x05:
            return array(out);
        default:
            out->kind = fields::Kind::kOther;
            return skip_value();
        }
    }
    bool array(fields::Value* out)
    {
        const size_t start = at;
        ++at; // '['
        std::vector<fields::Value> items;
        for (skip_lines(); more() && peek() != 0x06; skip_lines()) {
            fields::Value item;
            if (!value(&item)) {
                return false;
            }
            items.push_back(item);
        }
        if (!more()) {
            error = "an array not closed at byte " + std::to_string(start);
            return false;
        }
        ++at; // ']'
        auto all = [&](fields::Kind kind) {
            return std::ranges::all_of(items, [&](const fields::Value& item) { return item.kind == kind; });
        };
        auto numeric = [&] {
            return std::ranges::all_of(items, [](const fields::Value& item) {
                return item.kind == fields::Kind::kInteger || item.kind == fields::Kind::kFloat;
            });
        };
        if (!items.empty() && all(fields::Kind::kName)) {
            out->kind = fields::Kind::kNames;
            for (const auto& item : items) {
                out->list.push_back(item.checksum);
            }
        } else if (items.empty() || all(fields::Kind::kInteger)) {
            out->kind = fields::Kind::kIntegers;
            for (const auto& item : items) {
                out->list.push_back(static_cast<uint32_t>(item.integer));
            }
        } else if (numeric()) {
            out->kind = fields::Kind::kFloats;
            for (const auto& item : items) {
                out->floats.push_back(item.kind == fields::Kind::kFloat ? core::at(item.numbers, 0)
                                                                        : static_cast<float>(item.integer));
            }
        } else {
            out->kind = fields::Kind::kOther;
        }
        return true;
    }
    // A structure's items into `fields` (its shared structures put in their place).
    bool structure(std::vector<fields::Edit>* fields, int depth)
    {
        skip_lines();
        if (peek() != 0x03) {
            error = "a structure expected at byte " + std::to_string(at);
            return false;
        }
        ++at;
        for (skip_lines(); more() && peek() != 0x04; skip_lines()) {
            if (peek() == 0x16) {
                const uint32_t key = word(at + 1);
                at += 5;
                skip_lines();
                if (peek() == 0x07) {
                    ++at;
                    fields::Edit edit;
                    edit.key = key;
                    if (!value(&edit.value)) {
                        return false;
                    }
                    fields->push_back(edit);
                } else if (shared.contains(key) && depth < 4) {
                    const size_t back = at;
                    at = definitions.at(key);
                    const bool ok = structure(fields, depth + 1);
                    at = back;
                    if (!ok) {
                        return false;
                    }
                } else {
                    fields::Edit flag;
                    flag.key = key;
                    flag.value.kind = fields::Kind::kBitMark;
                    flag.value.on = true;
                    fields->push_back(flag);
                }
            } else if (!skip_value()) {
                return false;
            }
        }
        if (!more()) {
            error = "a structure not closed";
            return false;
        }
        ++at; // '}'
        return true;
    }
};

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return text;
}

} // namespace

bool read_level_file(std::span<const uint8_t> bytes, SourceFile* out, std::string* error)
{
    *out = SourceFile{};
    Reader r{.bytes = bytes, .at = 0, .definitions = {}, .shared = {}, .names = &out->names, .error = {}};
    std::vector<std::pair<uint32_t, size_t>> arrays; // top-level arrays of structures (the node array among them)
    // (first: the file's definitions, its scripts and its name table - the names come after what they name)
    while (r.more() && r.peek() != 0x00) {
        const uint8_t t = r.peek();
        if (t == 0x23) { // a script: to its end
            ++r.at;
            if (r.peek() == 0x16) {
                out->scripts.push_back(r.word(r.at + 1));
            }
            while (r.more() && r.peek() != 0x24) {
                if (!r.step()) {
                    *error = r.error;
                    return false;
                }
            }
            if (r.more()) {
                ++r.at;
            }
            continue;
        }
        if (t == 0x16 && r.peek(5) == 0x07) {
            const uint32_t name = r.word(r.at + 1);
            r.at += 6;
            r.skip_lines();
            r.definitions[name] = r.at;
            if (r.peek() == 0x03) {
                r.shared.insert(name);
            } else if (r.peek() == 0x05) {
                size_t next = r.at + 1;
                while (next < bytes.size() && (core::at(bytes, next) == 0x01 || core::at(bytes, next) == 0x02)) {
                    next += core::at(bytes, next) == 0x02 ? 5 : 1;
                }
                if (next < bytes.size() && core::at(bytes, next) == 0x03) {
                    arrays.emplace_back(name, r.at);
                }
            }
            if (!r.skip_value()) {
                *error = r.error;
                return false;
            }
            continue;
        }
        if (!r.step()) {
            *error = r.error;
            return false;
        }
    }
    // The node array: the one named <level>_NodeArray in the file's name table, else the only array of structures.
    size_t array_at = 0;
    for (const auto& [name, at] : arrays) {
        auto it = out->names.find(name);
        if (it != out->names.end() && lower(it->second).ends_with("_nodearray")) {
            out->node_array = name;
            array_at = at;
        }
    }
    if (out->node_array == 0U && arrays.size() == 1) {
        out->node_array = arrays.front().first;
        array_at = arrays.front().second;
    }
    if (out->node_array == 0U) {
        *error = "no node array";
        return false;
    }
    r.at = array_at + 1;
    for (r.skip_lines(); r.more() && r.peek() != 0x06; r.skip_lines()) {
        SourceNode node;
        if (!r.structure(&node.fields, 0)) {
            *error = r.error;
            return false;
        }
        static const uint32_t kName = hash("Name");
        if (const fields::Edit* name = field_of(node, kName); name && name->value.kind == fields::Kind::kName) {
            node.name = name->value.checksum;
        }
        out->nodes.push_back(std::move(node));
    }
    return true;
}

const fields::Edit* field_of(const SourceNode& node, uint32_t key)
{
    for (auto it = node.fields.rbegin(); it != node.fields.rend(); ++it) {
        if (it->key == key) {
            return &*it;
        }
    }
    return nullptr;
}

NodeFacts facts_of(const SourceNode& node)
{
    static const uint32_t kClass = hash("Class");
    static const uint32_t kBouncy = hash("bouncy");
    static const uint32_t kLinks = hash("Links");
    static const uint32_t kModel = hash("model");
    static const uint32_t kProfile = hash("profile");
    NodeFacts facts;
    if (const fields::Edit* cls = field_of(node, kClass); cls && cls->value.kind == fields::Kind::kName) {
        facts.cls = cls->value.checksum;
    }
    const fields::Edit* bouncy = field_of(node, kBouncy);
    facts.bouncy = bouncy && bouncy->value.kind == fields::Kind::kBitMark;
    const fields::Edit* links = field_of(node, kLinks);
    facts.linked = links && !links->value.list.empty();
    facts.has_model = field_of(node, kModel) != nullptr || field_of(node, kProfile) != nullptr;
    facts.drawn_by_sector = facts.cls == class_level_object();
    return facts;
}

std::vector<fields::Edit> portable_fields(const SourceNode& node, const SourceFile& file)
{
    static const std::array<uint32_t, 4> kOwn = {hash("Name"), hash("Pos"), hash("Angles"), hash("Links")};
    std::set<uint32_t> local(file.scripts.begin(), file.scripts.end());
    for (const SourceNode& other : file.nodes) {
        if (other.name != 0U) {
            local.insert(other.name);
        }
    }
    auto points_home = [&](const fields::Edit& edit) {
        if (edit.value.kind == fields::Kind::kName) {
            return local.contains(edit.value.checksum);
        }
        if (edit.value.kind == fields::Kind::kNames) {
            return std::ranges::any_of(edit.value.list, [&](uint32_t name) { return local.contains(name); });
        }
        return false;
    };
    std::vector<fields::Edit> out;
    for (const fields::Edit& edit : node.fields) {
        if (std::ranges::find(kOwn, edit.key) != kOwn.end() || edit.value.kind == fields::Kind::kOther ||
            points_home(edit)) {
            continue;
        }
        // (a key again: the last one counts - the earlier taken out)
        std::erase_if(out, [&](const fields::Edit& kept) { return kept.key == edit.key; });
        out.push_back(edit);
    }
    return out;
}

Assets assets_of(const std::vector<fields::Edit>& fields)
{
    static const uint32_t kAnimName = hash("AnimName");
    static const uint32_t kExtraAnims = hash("Extra_Anims");
    static const uint32_t kTexture = hash("Texture");
    static const uint32_t kClass = hash("Class");
    Assets assets;
    bool particles = false;
    for (const fields::Edit& edit : fields) {
        if (edit.key == kClass && edit.value.kind == fields::Kind::kName && edit.value.checksum == class_particles()) {
            particles = true;
        }
    }
    auto add = [](std::vector<uint32_t>& list, uint32_t name) {
        if (name != 0U && std::ranges::find(list, name) == list.end()) {
            list.push_back(name);
        }
    };
    for (const fields::Edit& edit : fields) {
        if (edit.key == kAnimName || edit.key == kExtraAnims) {
            if (edit.value.kind == fields::Kind::kName) {
                add(assets.anim_scripts, edit.value.checksum);
            }
            for (const uint32_t name : edit.value.kind == fields::Kind::kNames ? edit.value.list : std::vector<uint32_t>{}) {
                add(assets.anim_scripts, name);
            }
        } else if (particles && edit.key == kTexture && edit.value.kind == fields::Kind::kName) {
            add(assets.particle_textures, edit.value.checksum);
        }
    }
    return assets;
}

std::string definition_key(const std::vector<fields::Edit>& fields)
{
    static const std::array<uint32_t, 5> kKeys = {hash("Class"), hash("Type"), hash("profile"), hash("model"), hash("Texture")};
    std::string key;
    for (const uint32_t k : kKeys) {
        const fields::Edit* found = nullptr;
        for (const fields::Edit& edit : fields) {
            if (edit.key == k) {
                found = &edit;
            }
        }
        key += "|";
        if (found) {
            key += found->value.kind == fields::Kind::kChars ? lower(found->value.text) : hex8(found->value.checksum);
        }
    }
    return key;
}

std::string write_made_head(const Made& made)
{
    return "make " + hex8(made.name) + " " + made.level + " " + hex8(made.source) + " pos=" + number_text(made.pos.x) +
           "," + number_text(made.pos.y) + "," + number_text(made.pos.z) + " yaw=" + number_text(made.yaw) +
           (made.pack.empty() ? std::string() : " pack=" + made.pack);
}

bool read_made_head(std::istringstream& in, Made* out, std::vector<std::string>* rest)
{
    *out = Made{};
    rest->clear();
    std::string name;
    std::string source;
    if (!(in >> name >> out->level >> source) || name.size() != 8 || source.size() != 8 ||
        !parse_uint(name, kHexBase, 0xFFFFFFFFU, &out->name) || !parse_uint(source, kHexBase, 0xFFFFFFFFU, &out->source) ||
        out->name == 0U) {
        return false;
    }
    bool has_pos = false;
    bool has_yaw = false;
    std::string word;
    while (in >> word) {
        if (word.starts_with("pos=")) {
            std::array<float, 3> v{};
            if (!parse_floats(word.substr(4), v)) {
                return false;
            }
            out->pos = {.x = core::at(v, 0), .y = core::at(v, 1), .z = core::at(v, 2)};
            has_pos = true;
        } else if (word.starts_with("yaw=")) {
            std::array<float, 1> v{};
            if (!parse_floats(word.substr(4), v)) {
                return false;
            }
            out->yaw = core::at(v, 0);
            has_yaw = true;
        } else if (word.starts_with("pack=") && word.size() > 5) {
            out->pack = word.substr(5);
        } else if (word.starts_with("f.")) {
            rest->push_back(word);
        } else {
            return false;
        }
    }
    return has_pos && has_yaw;
}

// --- things drawn by their sectors from other levels ---

uint32_t sector_from(std::span<const uint32_t> sectors, std::span<const std::string> names, uint32_t source)
{
    for (size_t i = 0; i < sectors.size() && i < names.size(); ++i) {
        const std::string& name = core::at(names, i);
        uint32_t named = 0;
        if (!(name.starts_with("0x") && parse_uint(name.substr(2), kHexBase, 0xFFFFFFFFU, &named))) {
            named = hash(name.c_str());
        }
        if (named == source) {
            return core::at(sectors, i);
        }
    }
    return 0;
}

// --- sets (round EDCONTENT2) ---

std::string set_stem(const std::string& name)
{
    size_t end = name.size();
    while (end > 0 && (std::isdigit(static_cast<unsigned char>(core::at(name, end - 1))) != 0)) {
        --end;
    }
    while (end > 0 && core::at(name, end - 1) == '_') {
        --end;
    }
    return end == 0 ? name : name.substr(0, end);
}

V3 pin_anchor_point(const std::vector<V3>& places)
{
    if (places.empty()) {
        return {.x = 0.0F, .y = 0.0F, .z = 0.0F};
    }
    float min_x = core::at(places, 0).x;
    float max_x = core::at(places, 0).x;
    float min_z = core::at(places, 0).z;
    float max_z = core::at(places, 0).z;
    float min_y = core::at(places, 0).y;
    for (const V3& place : places) {
        min_x = std::min(min_x, place.x);
        max_x = std::max(max_x, place.x);
        min_z = std::min(min_z, place.z);
        max_z = std::max(max_z, place.z);
        min_y = std::min(min_y, place.y);
    }
    constexpr float kHalf = 0.5F;
    return {.x = (min_x + max_x) * kHalf, .y = min_y, .z = (min_z + max_z) * kHalf};
}

// --- sounds (round EDCONTENT2) ---

std::vector<Call> read_calls(std::span<const uint8_t> bytes, std::span<const uint32_t> commands)
{
    std::vector<Call> out;
    Reader r{.bytes = bytes, .at = 0, .definitions = {}, .shared = {}, .names = nullptr, .error = {}};
    // (a statement ends with its line, its script or the file)
    const auto line_end = [&r] {
        const uint8_t t = r.peek();
        return !r.more() || t == 0x00 || t == 0x01 || t == 0x02 || t == 0x24;
    };
    while (r.more() && r.peek() != 0x00) {
        if (r.peek() != 0x16 || std::ranges::find(commands, r.word(r.at + 1)) == commands.end()) {
            if (!r.step()) {
                return out;
            }
            continue;
        }
        Call call;
        call.command = r.word(r.at + 1);
        r.at += 5;
        bool ok = true;
        while (ok && !line_end()) {
            CallArg arg;
            if (r.peek() == 0x16 && r.peek(5) == 0x07) {
                arg.key = r.word(r.at + 1);
                r.at += 6;
            }
            switch (r.peek()) {
            case 0x16: case 0x17: case 0x18: case 0x1A: case 0x1B: case 0x1C: case 0x1E: case 0x1F:
                ok = r.value(&arg.value);
                call.args.push_back(arg);
                break;
            default:
                ok = !line_end() && r.step(); // (anything else - an argument passed on, an operator: stepped over)
                break;
            }
        }
        out.push_back(std::move(call));
        if (!ok) {
            return out;
        }
    }
    return out;
}

uint32_t sound_name(std::string_view file)
{
    const size_t slash = file.find_last_of("\\/");
    const std::string name(slash == std::string_view::npos ? file : file.substr(slash + 1));
    return hash(name.c_str());
}

std::vector<SoundLoad> read_sound_loads(std::span<const uint8_t> bytes)
{
    static const uint32_t kLoadSound = hash("LoadSound");
    static const uint32_t kFlagPerm = hash("FLAG_PERM");
    const std::array<uint32_t, 1> commands = {kLoadSound};
    std::vector<SoundLoad> out;
    for (const Call& call : read_calls(bytes, commands)) {
        SoundLoad load;
        for (const CallArg& arg : call.args) {
            if (load.file.empty() && arg.key == 0U && arg.value.kind == fields::Kind::kChars) {
                load.file = arg.value.text;
            } else if (arg.key == 0U && arg.value.kind == fields::Kind::kName && arg.value.checksum == kFlagPerm) {
                load.permanent = true;
            } else {
                load.args.push_back(arg);
            }
        }
        if (load.file.empty()) {
            continue; // (the file passed on as an argument: nothing to know it by)
        }
        load.name = sound_name(load.file);
        if (std::ranges::none_of(out, [&](const SoundLoad& seen) { return seen.name == load.name; })) {
            out.push_back(std::move(load));
        }
    }
    return out;
}

std::vector<uint32_t> read_sounds_played(std::span<const uint8_t> bytes)
{
    const std::array<uint32_t, 2> commands = {hash("PlaySound"), hash("Obj_PlaySound")};
    std::vector<uint32_t> out;
    for (const Call& call : read_calls(bytes, commands)) {
        for (const CallArg& arg : call.args) {
            if (arg.key == 0U && arg.value.kind == fields::Kind::kName) {
                if (std::ranges::find(out, arg.value.checksum) == out.end()) {
                    out.push_back(arg.value.checksum);
                }
                break;
            }
        }
    }
    return out;
}

} // namespace frontend::level_editor::content_rules
