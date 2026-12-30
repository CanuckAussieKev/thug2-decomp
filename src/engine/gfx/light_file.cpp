// NOT ORIGINAL - a level's light file (round LD1): see light_file.h.
#include "engine/gfx/light_file.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/rt_scene.h"

namespace render::rt {

namespace {

constexpr float kPi = 3.14159265358979323846F;
constexpr int kMostDepth = 16;
constexpr int kHexBase = 16;
constexpr std::size_t kHexDigits = 8;
// (Rec. 709 luma - the light store's: rt_light_world.cpp switch_lamps)
constexpr float kLumaRed = 0.2126F;
constexpr float kLumaGreen = 0.7152F;
constexpr float kLumaBlue = 0.0722F;

// --- a small JSON reader: objects, arrays, strings, numbers, true / false / null ---

struct Json {
    enum class Kind : uint8_t { kNull, kBool, kNumber, kText, kArray, kObject };
    Kind kind = Kind::kNull;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;
    std::string_view source; // (the value's own text: a note kept as written)

    [[nodiscard]] const Json* member(std::string_view key) const
    {
        for (const auto& [name, value] : members) {
            if (name == key) {
                return &value;
            }
        }
        return nullptr;
    }
};

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}
    bool parse(Json* out)
    {
        if (!value(out, 0)) {
            return false;
        }
        space();
        return at_ == text_.size() || fail("text after the value");
    }
    [[nodiscard]] const std::string& error() const { return error_; }

private:
    bool fail(const char* why)
    {
        if (error_.empty()) {
            error_ = text::format("%s at character %zu", why, at_);
        }
        return false;
    }
    void space()
    {
        while (at_ < text_.size() && (core::at(text_, at_) == ' ' || core::at(text_, at_) == '\t' ||
                                      core::at(text_, at_) == '\n' || core::at(text_, at_) == '\r')) {
            ++at_;
        }
    }
    bool word(std::string_view w)
    {
        if (text_.substr(at_, w.size()) != w) {
            return false;
        }
        at_ += w.size();
        return true;
    }
    bool string(std::string* out)
    {
        ++at_; // (the opening quote)
        while (at_ < text_.size()) {
            const char c = core::at(text_, at_++);
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (at_ >= text_.size()) {
                break;
            }
            const char escape = core::at(text_, at_++);
            switch (escape) {
            case '"':
            case '\\':
            case '/':
                out->push_back(escape);
                break;
            case 'n':
                out->push_back('\n');
                break;
            case 't':
                out->push_back('\t');
                break;
            case 'r':
                out->push_back('\r');
                break;
            case 'b':
            case 'f':
                out->push_back(' ');
                break;
            case 'u':
                if (at_ + 4 > text_.size()) {
                    return fail("a short \\u escape");
                }
                at_ += 4;
                out->push_back('?'); // (the file's text is ASCII: checksums, numbers and notes)
                break;
            default:
                return fail("an unknown escape");
            }
        }
        return fail("a string that doesn't end");
    }
    bool value(Json* out, int depth)
    {
        if (depth > kMostDepth) {
            return fail("nested too deep");
        }
        space();
        if (at_ >= text_.size()) {
            return fail("the text ends where a value should be");
        }
        const std::size_t start = at_;
        const char c = core::at(text_, at_);
        bool ok = false;
        if (c == '{') {
            ok = object(out, depth);
        } else if (c == '[') {
            ok = array(out, depth);
        } else if (c == '"') {
            out->kind = Json::Kind::kText;
            ok = string(&out->text);
        } else if (word("true")) {
            out->kind = Json::Kind::kBool;
            out->boolean = true;
            ok = true;
        } else if (word("false")) {
            out->kind = Json::Kind::kBool;
            ok = true;
        } else if (word("null")) {
            ok = true;
        } else {
            ok = number(out);
        }
        out->source = text_.substr(start, at_ - start);
        return ok;
    }
    bool number(Json* out)
    {
        const std::size_t start = at_;
        while (at_ < text_.size()) {
            const char c = core::at(text_, at_);
            if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
                ++at_;
            } else {
                break;
            }
        }
        if (at_ == start) {
            return fail("not a value");
        }
        const std::string digits(text_.substr(start, at_ - start));
        char* end = nullptr;
        out->number = std::strtod(digits.c_str(), &end);
        if (end == nullptr || *end != '\0' || !std::isfinite(out->number)) {
            return fail("not a number");
        }
        out->kind = Json::Kind::kNumber;
        return true;
    }
    bool object(Json* out, int depth)
    {
        out->kind = Json::Kind::kObject;
        ++at_;
        space();
        if (at_ < text_.size() && core::at(text_, at_) == '}') {
            ++at_;
            return true;
        }
        while (true) {
            space();
            if (at_ >= text_.size() || core::at(text_, at_) != '"') {
                return fail("an object's key isn't a string");
            }
            std::string key;
            if (!string(&key)) {
                return false;
            }
            space();
            if (at_ >= text_.size() || core::at(text_, at_) != ':') {
                return fail("no ':' after a key");
            }
            ++at_;
            Json item;
            if (!value(&item, depth + 1)) {
                return false;
            }
            out->members.emplace_back(std::move(key), std::move(item));
            space();
            if (at_ < text_.size() && core::at(text_, at_) == ',') {
                ++at_;
                continue;
            }
            if (at_ < text_.size() && core::at(text_, at_) == '}') {
                ++at_;
                return true;
            }
            return fail("no ',' or '}' after an object's member");
        }
    }
    bool array(Json* out, int depth)
    {
        out->kind = Json::Kind::kArray;
        ++at_;
        space();
        if (at_ < text_.size() && core::at(text_, at_) == ']') {
            ++at_;
            return true;
        }
        while (true) {
            Json item;
            if (!value(&item, depth + 1)) {
                return false;
            }
            out->items.push_back(std::move(item));
            space();
            if (at_ < text_.size() && core::at(text_, at_) == ',') {
                ++at_;
                continue;
            }
            if (at_ < text_.size() && core::at(text_, at_) == ']') {
                ++at_;
                return true;
            }
            return fail("no ',' or ']' after an array's item");
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
    std::string error_;
};

// --- reading the file's parts ---

bool hex_of(const Json* value, uint32_t* out)
{
    if (value == nullptr || value->kind != Json::Kind::kText || value->text.empty() || value->text.size() > kHexDigits) {
        return false;
    }
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value->text.c_str(), &end, kHexBase);
    if (end == nullptr || *end != '\0') {
        return false;
    }
    *out = static_cast<uint32_t>(parsed);
    return true;
}

bool float_of(const Json* value, float* out)
{
    if (value == nullptr || value->kind != Json::Kind::kNumber) {
        return false;
    }
    *out = static_cast<float>(value->number);
    return true;
}

bool vec3_of(const Json* value, std::array<float, 3>* out)
{
    if (value == nullptr || value->kind != Json::Kind::kArray || value->items.size() != 3) {
        return false;
    }
    for (std::size_t k = 0; k < 3; ++k) {
        if (!float_of(&core::at(value->items, k), &core::at(*out, k))) {
            return false;
        }
    }
    return true;
}

bool surface_of(const Json& value, LightSurface* out, std::string* why)
{
    if (value.kind != Json::Kind::kObject) {
        *why = "a surface isn't an object";
        return false;
    }
    if (const Json* fixture = value.member("fixture"); fixture != nullptr) {
        // (round REMASTER2) a surface of a placed fixture: the sector is the copy's
        if (fixture->kind != Json::Kind::kText || fixture->text.empty()) {
            *why = "a surface's fixture isn't its id";
            return false;
        }
        out->fixture = fixture->text;
        float part = 0.0F;
        if (const Json* which = value.member("part");
            which != nullptr && (!float_of(which, &part) || part < 0.0F || part != std::floor(part) || part > 4096.0F)) {
            *why = "a surface's part isn't a count from 0";
            return false;
        }
        out->part = static_cast<uint32_t>(part);
        out->sector = light_fixture_sector(out->fixture, out->part);
    }
    const Json* object = value.member("object");
    out->object = out->fixture.empty() && object != nullptr && object->kind == Json::Kind::kBool && object->boolean;
    if (out->fixture.empty() && !out->object && !hex_of(value.member("sector"), &out->sector)) {
        *why = "a surface without its sector (or \"object\": true)";
        return false;
    }
    if (!hex_of(value.member("material"), &out->material)) {
        *why = "a surface without its material";
        return false;
    }
    if (const Json* texture = value.member("texture"); texture != nullptr && !hex_of(texture, &out->texture)) {
        *why = "a surface's texture isn't a checksum";
        return false;
    }
    if (const Json* triangles = value.member("triangles"); triangles != nullptr) {
        if (triangles->kind != Json::Kind::kArray) {
            *why = "a surface's triangles aren't a list";
            return false;
        }
        for (const Json& t : triangles->items) {
            std::array<float, 3> centroid{};
            if (!vec3_of(&t, &centroid)) {
                *why = "a surface's triangle isn't [x, y, z]";
                return false;
            }
            out->triangles.push_back(centroid);
        }
    }
    if (out->object && out->triangles.empty()) {
        *why = "an object's surface without its triangles";
        return false;
    }
    return true;
}

bool switch_of(const Json* value, LightSwitch* out, std::string* why)
{
    if (value == nullptr) {
        out->kind = LightSwitchKind::kAlways;
        return true;
    }
    if (value->kind == Json::Kind::kText) {
        if (value->text == "always") {
            out->kind = LightSwitchKind::kAlways;
            return true;
        }
        if (value->text == "dark") {
            out->kind = LightSwitchKind::kDark;
            return true;
        }
    } else if (value->kind == Json::Kind::kObject) {
        if (const Json* node = value->member("node"); node != nullptr && hex_of(node, &out->node) && out->node != 0U) {
            out->kind = LightSwitchKind::kNode;
            return true;
        }
        if (float_of(value->member("photocell"), &out->photocell) && out->photocell > 0.0F) {
            out->kind = LightSwitchKind::kPhotocell;
            return true;
        }
    }
    *why = "a switch that isn't \"always\", \"dark\", {\"photocell\": s} or {\"node\": checksum}";
    return false;
}

bool light_of(const Json& value, LightEntry* out, std::string* why)
{
    if (value.kind != Json::Kind::kObject) {
        *why = "a light isn't an object";
        return false;
    }
    if (const Json* id = value.member("id"); id != nullptr && id->kind == Json::Kind::kText) {
        out->id = id->text;
    }
    const Json* one = value.member("surface");
    const Json* many = value.member("surfaces");
    if (one != nullptr) {
        LightSurface surface;
        if (!surface_of(*one, &surface, why)) {
            return false;
        }
        out->surfaces.push_back(std::move(surface));
    }
    if (many != nullptr) {
        if (many->kind != Json::Kind::kArray) {
            *why = "a light's surfaces aren't a list";
            return false;
        }
        for (const Json& item : many->items) {
            LightSurface surface;
            if (!surface_of(item, &surface, why)) {
                return false;
            }
            out->surfaces.push_back(std::move(surface));
        }
    }
    if (out->surfaces.empty()) {
        *why = "a light without a surface";
        return false;
    }
    const Json* colour = value.member("colour");
    if (colour == nullptr || colour->kind != Json::Kind::kObject) {
        *why = "a light without its colour";
        return false;
    }
    if (float_of(colour->member("kelvin"), &out->kelvin)) {
        out->kelvin_given = true;
        if (!(out->kelvin >= 1000.0F && out->kelvin <= 25000.0F)) {
            *why = "a colour temperature outside 1 000 - 25 000 K";
            return false;
        }
    } else if (!vec3_of(colour->member("rgb"), &out->rgb) ||
               !(std::max({out->rgb[0], out->rgb[1], out->rgb[2]}) > 0.0F) ||
               std::min({out->rgb[0], out->rgb[1], out->rgb[2]}) < 0.0F) {
        *why = "a colour that is neither {\"kelvin\": K} nor {\"rgb\": [r, g, b]} (not negative, not black)";
        return false;
    }
    const bool flux = float_of(value.member("flux_lm"), &out->flux_lm);
    const bool area = float_of(value.member("emitting_m2"), &out->emitting_m2);
    const bool nits = float_of(value.member("luminance_nits"), &out->luminance_nits);
    if (!nits && !(flux && area)) {
        *why = "a light without its brightness (flux_lm with emitting_m2, or luminance_nits)";
        return false;
    }
    if (out->flux_lm < 0.0F || out->emitting_m2 < 0.0F || out->luminance_nits < 0.0F ||
        (!nits && !(out->emitting_m2 > 0.0F))) {
        *why = "a light's brightness negative, or its emitting area 0";
        return false;
    }
    if (const Json* faces = value.member("faces"); faces != nullptr) {
        const std::string& f = faces->text;
        if (faces->kind != Json::Kind::kText || (f != "front" && f != "back" && f != "both")) {
            *why = "faces that aren't \"front\", \"back\" or \"both\"";
            return false;
        }
        out->faces = f == "both" ? LightFaces::kBoth : f == "back" ? LightFaces::kBack : LightFaces::kFront;
    }
    if (const Json* pattern = value.member("pattern"); pattern != nullptr) {
        if (pattern->kind != Json::Kind::kText || (pattern->text != "texels" && pattern->text != "whole")) {
            *why = "a pattern that isn't \"texels\" or \"whole\"";
            return false;
        }
        out->pattern = pattern->text == "texels" ? LightPattern::kTexels : LightPattern::kWhole;
    }
    if (!switch_of(value.member("switch"), &out->on, why)) {
        return false;
    }
    if (const Json* by = value.member("by"); by != nullptr) {
        if (by->kind != Json::Kind::kText || by->text != "hand") {
            *why = "a \"by\" that isn't \"hand\"";
            return false;
        }
        out->by_hand = true;
    }
    if (const Json* off = value.member("off"); off != nullptr) {
        if (off->kind != Json::Kind::kBool) {
            *why = "an \"off\" that isn't true or false";
            return false;
        }
        out->off = off->boolean;
    }
    if (const Json* draft = value.member("draft"); draft != nullptr) {
        out->draft = std::string(draft->source);
    }
    return true;
}

bool keys_of(const Json* value, std::vector<std::string>* out)
{
    if (value == nullptr) {
        return true;
    }
    if (value->kind != Json::Kind::kArray) {
        return false;
    }
    for (const Json& item : value->items) {
        if (item.kind != Json::Kind::kText) {
            return false;
        }
        out->push_back(item.text);
    }
    return true;
}

// (round GLAZING) "by": "hand" where given; false when it is anything else.
bool by_hand_of(const Json& value, bool* out)
{
    const Json* by = value.member("by");
    if (by == nullptr) {
        return true;
    }
    *out = by->kind == Json::Kind::kText && by->text == "hand";
    return *out;
}

bool glazing_of_json(const Json& value, LightGlazing* out, std::string* why)
{
    if (value.kind != Json::Kind::kObject) {
        *why = "a glazing isn't an object";
        return false;
    }
    if (const Json* id = value.member("id"); id != nullptr && id->kind == Json::Kind::kText) {
        out->id = id->text;
    }
    if (!hex_of(value.member("material"), &out->material)) {
        *why = "a glazing without its material";
        return false;
    }
    if (const Json* texture = value.member("texture"); texture != nullptr && !hex_of(texture, &out->texture)) {
        *why = "a glazing's texture isn't a checksum";
        return false;
    }
    const Json* glass = value.member("glass");
    if (glass == nullptr || glass->kind != Json::Kind::kObject) {
        *why = "a glazing without its glass";
        return false;
    }
    if (const Json* rects = glass->member("rects"); rects != nullptr) {
        if (rects->kind != Json::Kind::kArray) {
            *why = "a glazing's rects aren't a list";
            return false;
        }
        for (const Json& r : rects->items) {
            std::array<float, 4> rect{};
            bool ok = r.kind == Json::Kind::kArray && r.items.size() == rect.size();
            for (std::size_t k = 0; ok && k < rect.size(); ++k) {
                ok = float_of(&core::at(r.items, k), &core::at(rect, k));
            }
            if (!ok || !(rect[2] > rect[0]) || !(rect[3] > rect[1])) {
                *why = "a glazing's rect isn't [u0, v0, u1, v1] with u1 > u0, v1 > v0";
                return false;
            }
            out->rects.push_back(rect);
        }
    }
    if (const Json* key = glass->member("key"); key != nullptr) {
        if (!vec3_of(key, &out->key) || !float_of(glass->member("within"), &out->within) || out->within < 0.0F) {
            *why = "a glazing's key isn't [r, g, b] with its \"within\"";
            return false;
        }
        out->key_given = true;
    }
    if (out->rects.empty() && !out->key_given) {
        *why = "a glazing's glass names no rects and no key";
        return false;
    }
    if (!by_hand_of(value, &out->by_hand)) {
        *why = "a \"by\" that isn't \"hand\"";
        return false;
    }
    if (const Json* draft = value.member("draft"); draft != nullptr) {
        out->draft = std::string(draft->source);
    }
    return true;
}

bool seal_of_json(const Json& value, LightSeal* out, std::string* why)
{
    if (value.kind != Json::Kind::kObject) {
        *why = "a seal isn't an object";
        return false;
    }
    if (const Json* id = value.member("id"); id != nullptr && id->kind == Json::Kind::kText) {
        out->id = id->text;
    }
    const Json* polygon = value.member("polygon");
    if (polygon == nullptr || polygon->kind != Json::Kind::kArray || polygon->items.size() < 3) {
        *why = "a seal without its polygon (three corners or more)";
        return false;
    }
    for (const Json& corner : polygon->items) {
        std::array<float, 3> at{};
        if (!vec3_of(&corner, &at)) {
            *why = "a seal's corner isn't [x, y, z]";
            return false;
        }
        out->polygon.push_back(at);
    }
    if (!by_hand_of(value, &out->by_hand)) {
        *why = "a \"by\" that isn't \"hand\"";
        return false;
    }
    return true;
}

// (round REMASTER2) A placed fixture.
bool fixture_of_json(const Json& value, LightFixture* out, std::string* why)
{
    if (value.kind != Json::Kind::kObject) {
        *why = "a fixture isn't an object";
        return false;
    }
    const Json* id = value.member("id");
    if (id == nullptr || id->kind != Json::Kind::kText || id->text.empty()) {
        *why = "a fixture without its id";
        return false;
    }
    out->id = id->text;
    if (const Json* kind = value.member("kind"); kind == nullptr || kind->kind != Json::Kind::kText || kind->text != "copy") {
        *why = "a fixture whose kind isn't \"copy\"";
        return false;
    }
    const Json* of = value.member("of");
    if (of == nullptr || of->kind != Json::Kind::kArray || of->items.empty()) {
        *why = "a fixture without the sectors it is a copy of (\"of\": [\"<checksum>\", ...])";
        return false;
    }
    for (const Json& source : of->items) {
        uint32_t sector = 0;
        if (!hex_of(&source, &sector) || sector == 0U || std::ranges::find(out->of, sector) != out->of.end()) {
            *why = "a fixture's \"of\" names something that isn't a sector's checksum, or one twice";
            return false;
        }
        out->of.push_back(sector);
    }
    if (!vec3_of(value.member("at"), &out->at)) {
        *why = "a fixture without its place (\"at\": [x, y, z])";
        return false;
    }
    if (const Json* turn = value.member("turn"); turn != nullptr && (!float_of(turn, &out->turn) || !std::isfinite(out->turn))) {
        *why = "a fixture's \"turn\" isn't a number of degrees";
        return false;
    }
    if (!by_hand_of(value, &out->by_hand)) {
        *why = "a \"by\" that isn't \"hand\"";
        return false;
    }
    return true;
}

// --- writing ---

std::string hex(uint32_t value) { return text::format("%08x", value); }

std::string number(double value)
{
    // (six significant digits: a light's numbers as a person reads them - 0.0001 relative, nothing a picture shows)
    std::string out = text::format("%.6g", value);
    return out == "-0" ? "0" : out;
}

std::string place(const std::array<float, 3>& v) // (a triangle's centroid: a tenth of a unit)
{
    return text::format("[%.1f, %.1f, %.1f]", static_cast<double>(v[0]), static_cast<double>(v[1]),
                        static_cast<double>(v[2]));
}

std::string direction(const std::array<float, 3>& v)
{
    return text::format("[%.6f, %.6f, %.6f]", static_cast<double>(v[0]), static_cast<double>(v[1]),
                        static_cast<double>(v[2]));
}

std::string quoted(const std::string& s)
{
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20U) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string surface_text(const LightSurface& s)
{
    std::string out = s.object ? "{ \"object\": true" : "{ \"sector\": \"" + hex(s.sector) + "\"";
    if (!s.fixture.empty()) {
        out = "{ \"fixture\": " + quoted(s.fixture);
        if (s.part != 0U) {
            out += ", \"part\": " + number(s.part);
        }
    }
    out += ", \"material\": \"" + hex(s.material) + "\"";
    if (s.texture != 0U) {
        out += ", \"texture\": \"" + hex(s.texture) + "\"";
    }
    if (!s.triangles.empty()) {
        out += ", \"triangles\": [";
        for (std::size_t i = 0; i < s.triangles.size(); ++i) {
            out += (i == 0 ? "" : ", ") + place(core::at(s.triangles, i));
        }
        out += "]";
    }
    return out + " }";
}

std::string switch_text(const LightSwitch& on)
{
    switch (on.kind) {
    case LightSwitchKind::kAlways:
        return "\"always\"";
    case LightSwitchKind::kDark:
        return "\"dark\"";
    case LightSwitchKind::kPhotocell:
        return "{ \"photocell\": " + number(on.photocell) + " }";
    case LightSwitchKind::kNode:
        return "{ \"node\": \"" + hex(on.node) + "\" }";
    }
    return "\"always\"";
}

std::string keys_text(const std::vector<std::string>& keys)
{
    std::string out = "[";
    for (std::size_t i = 0; i < keys.size(); ++i) {
        out += (i == 0 ? "" : ", ") + quoted(core::at(keys, i));
    }
    return out + "]";
}

float luma(const std::array<float, 3>& c) { return (kLumaRed * c[0]) + (kLumaGreen * c[1]) + (kLumaBlue * c[2]); }

struct Shared {
    std::atomic<uint64_t> reloads{0};
    std::mutex mutex;
    std::string report;
};
Shared& shared()
{
    static Shared made;
    return made;
}

} // namespace

std::string light_file_name(uint32_t scene) { return hex(scene) + ".json"; }

uint32_t light_fixture_sector(std::string_view id, uint32_t part)
{
    const std::string name = "light_fixture_" + std::string(id) + (part == 0U ? std::string() : text::format("_%u", part));
    return checksums::hash_from_text(name.c_str());
}

std::array<float, 3> light_fixture_point(const LightFixture& fixture, const std::array<float, 3>& middle,
                                         const std::array<float, 3>& point)
{
    constexpr double kDegree = 0.017453292519943295;
    const double c = std::cos(static_cast<double>(fixture.turn) * kDegree);
    const double s = std::sin(static_cast<double>(fixture.turn) * kDegree);
    const double x = static_cast<double>(point[0]) - middle[0];
    const double z = static_cast<double>(point[2]) - middle[2];
    return {static_cast<float>((x * c) + (z * s) + fixture.at[0]),
            static_cast<float>(static_cast<double>(point[1]) - middle[1] + fixture.at[1]),
            static_cast<float>((z * c) - (x * s) + fixture.at[2])};
}

bool read_light_file(std::string_view text, LightFile* out, std::string* why)
{
    std::string ignored;
    std::string& reason = why != nullptr ? *why : ignored;
    Json root;
    Reader reader(text);
    if (!reader.parse(&root)) {
        reason = reader.error();
        return false;
    }
    if (root.kind != Json::Kind::kObject) {
        reason = "not a JSON object";
        return false;
    }
    LightFile file;
    float version = 0.0F;
    if (!float_of(root.member("version"), &version) || version != static_cast<float>(kLightFileVersion)) {
        reason = text::format("not a light file of version %u", kLightFileVersion);
        return false;
    }
    if (!hex_of(root.member("scene"), &file.scene)) {
        reason = "no scene checksum";
        return false;
    }
    if (const Json* level = root.member("level"); level != nullptr && level->kind == Json::Kind::kText) {
        file.level = level->text;
    }
    if (const Json* sun = root.member("sun"); sun != nullptr && sun->kind == Json::Kind::kObject) {
        std::array<float, 3> toward{};
        const float length = vec3_of(sun->member("toward"), &toward)
                                 ? std::sqrt((toward[0] * toward[0]) + (toward[1] * toward[1]) + (toward[2] * toward[2]))
                                 : 0.0F;
        if (!(length > 0.0F)) {
            reason = "a sun without a direction";
            return false;
        }
        file.sun_given = true;
        file.sun_toward = {toward[0] / length, toward[1] / length, toward[2] / length};
        if (const Json* from = sun->member("from"); from != nullptr && from->kind == Json::Kind::kText) {
            file.sun_from = from->text;
        }
    }
    // (round LD2 - the level's compass, before rt_relit_levels.json's "north")
    if (const Json* north = root.member("north"); north != nullptr) {
        if (!float_of(north, &file.north_heading)) {
            reason = "a north that isn't a heading";
            return false;
        }
        file.north_given = true;
    }
    if (const Json* outside = root.member("outside"); outside != nullptr) {
        if (outside->kind != Json::Kind::kText || outside->text != "none") {
            reason = "an outside that isn't \"none\"";
            return false;
        }
        file.outside_none = true;
    }
    if (const Json* look = root.member("look"); look != nullptr) {
        if (look->kind != Json::Kind::kObject) {
            reason = "the look isn't settings and their values";
            return false;
        }
        for (const auto& [key, value] : look->members) {
            if (value.kind != Json::Kind::kText) {
                reason = "the look's " + key + " isn't a text";
                return false;
            }
            file.look.emplace_back(key, value.text);
        }
    }
    if (const Json* lights = root.member("lights"); lights != nullptr) {
        if (lights->kind != Json::Kind::kArray) {
            reason = "the lights aren't a list";
            return false;
        }
        for (std::size_t i = 0; i < lights->items.size(); ++i) {
            LightEntry light;
            std::string bad;
            if (!light_of(core::at(lights->items, i), &light, &bad)) {
                reason = text::format("light %zu: %s", i, bad.c_str());
                return false;
            }
            file.lights.push_back(std::move(light));
        }
    }
    if (const Json* cards = root.member("cards"); cards != nullptr) {
        if (cards->kind != Json::Kind::kObject || !keys_of(cards->member("hide"), &file.hide) ||
            !keys_of(cards->member("show"), &file.show)) {
            reason = "the cards aren't { \"hide\": [...], \"show\": [...] } of checksums";
            return false;
        }
    }
    if (const Json* unplaced = root.member("unplaced"); unplaced != nullptr) {
        file.unplaced = std::string(unplaced->source);
    }
    if (const Json* glazing = root.member("glazing"); glazing != nullptr) {
        if (glazing->kind != Json::Kind::kArray) {
            reason = "the glazing isn't a list";
            return false;
        }
        for (std::size_t i = 0; i < glazing->items.size(); ++i) {
            LightGlazing made;
            std::string bad;
            if (!glazing_of_json(core::at(glazing->items, i), &made, &bad)) {
                reason = text::format("glazing %zu: %s", i, bad.c_str());
                return false;
            }
            file.glazing.push_back(std::move(made));
        }
    }
    if (const Json* fixtures = root.member("fixtures"); fixtures != nullptr) {
        if (fixtures->kind != Json::Kind::kArray) {
            reason = "the fixtures aren't a list";
            return false;
        }
        for (std::size_t i = 0; i < fixtures->items.size(); ++i) {
            LightFixture made;
            std::string bad;
            if (!fixture_of_json(core::at(fixtures->items, i), &made, &bad)) {
                reason = text::format("fixture %zu: %s", i, bad.c_str());
                return false;
            }
            for (const LightFixture& other : file.fixtures) {
                if (other.id == made.id || light_fixture_sector(other.id) == light_fixture_sector(made.id)) {
                    reason = text::format("fixture %zu: its id \"%s\" is another fixture's", i, made.id.c_str());
                    return false;
                }
            }
            file.fixtures.push_back(std::move(made));
        }
    }
    // (a light on a fixture's lens names a fixture the file places)
    for (const LightEntry& light : file.lights) {
        for (const LightSurface& surface : light.surfaces) {
            if (surface.fixture.empty()) {
                continue;
            }
            const auto placed =
                std::ranges::find_if(file.fixtures, [&](const LightFixture& f) { return f.id == surface.fixture; });
            if (placed == file.fixtures.end()) {
                reason = text::format("light \"%s\": no fixture \"%s\" is placed", light.id.c_str(), surface.fixture.c_str());
                return false;
            }
            if (surface.part >= placed->of.size()) {
                reason = text::format("light \"%s\": fixture \"%s\" has no part %u", light.id.c_str(),
                                      surface.fixture.c_str(), surface.part);
                return false;
            }
        }
    }
    if (const Json* seals = root.member("seals"); seals != nullptr) {
        if (seals->kind != Json::Kind::kArray) {
            reason = "the seals aren't a list";
            return false;
        }
        for (std::size_t i = 0; i < seals->items.size(); ++i) {
            LightSeal made;
            std::string bad;
            if (!seal_of_json(core::at(seals->items, i), &made, &bad)) {
                reason = text::format("seal %zu: %s", i, bad.c_str());
                return false;
            }
            file.seals.push_back(std::move(made));
        }
    }
    *out = std::move(file);
    return true;
}

std::array<float, 3> blackbody_colour(float kelvin)
{
    const double t = std::clamp(static_cast<double>(kelvin), 1667.0, 25000.0);
    const double t1 = 1.0 / t;
    const double t2 = t1 * t1;
    const double t3 = t2 * t1;
    // Kim et al. 2002: the Planckian locus in xy
    const double x = t <= 4000.0 ? (-0.2661239e9 * t3) - (0.2343589e6 * t2) + (0.8776956e3 * t1) + 0.179910
                                 : (-3.0258469e9 * t3) + (2.1070379e6 * t2) + (0.2226347e3 * t1) + 0.240390;
    const double x2 = x * x;
    const double x3 = x2 * x;
    double y = 0.0;
    if (t <= 2222.0) {
        y = (-1.1063814 * x3) - (1.34811020 * x2) + (2.18555832 * x) - 0.20219683;
    } else if (t <= 4000.0) {
        y = (-0.9549476 * x3) - (1.37418593 * x2) + (2.09137015 * x) - 0.16748867;
    } else {
        y = (3.0817580 * x3) - (5.87338670 * x2) + (3.75112997 * x) - 0.37001483;
    }
    const double big_x = x / y;
    const double big_z = (1.0 - x - y) / y;
    std::array<float, 3> rgb{static_cast<float>(std::max(0.0, (3.2406 * big_x) - 1.5372 - (0.4986 * big_z))),
                             static_cast<float>(std::max(0.0, (-0.9689 * big_x) + 1.8758 + (0.0415 * big_z))),
                             static_cast<float>(std::max(0.0, (0.0557 * big_x) - 0.2040 + (1.0570 * big_z)))};
    const float luma = (0.2126F * rgb[0]) + (0.7152F * rgb[1]) + (0.0722F * rgb[2]);
    for (float& channel : rgb) {
        channel = luma > 0.0F ? channel / luma : 1.0F;
    }
    return rgb;
}

float light_point_intensity(double lumens, float core, double unit_lux)
{
    constexpr double kMetresPerUnit = 1.0 / 39.37; // (the world's units are inches)
    constexpr double kPi = 3.14159265358979323846;
    const double radius = static_cast<double>(core) * kMetresPerUnit;
    if (!(radius > 0.0) || !(unit_lux > 0.0) || !(lumens > 0.0)) {
        return 0.0F;
    }
    // (lumens -> candela of a point sending them every way -> its light right at the core's radius, in the unit)
    const double candela = lumens / (4.0 * kPi);
    return static_cast<float>(candela / (unit_lux * radius * radius));
}

std::string write_light_file(const LightFile& file)
{
    std::string out = "{\n";
    out += text::format("  \"version\": %u,\n  \"scene\": \"%s\",\n  \"level\": %s,\n", file.version,
                        hex(file.scene).c_str(), quoted(file.level).c_str());
    if (file.sun_given) {
        out += "  \"sun\": { \"toward\": " + direction(file.sun_toward) +
               (file.sun_from.empty() ? "" : ", \"from\": " + quoted(file.sun_from)) + " },\n";
    }
    if (file.north_given) {
        out += "  \"north\": " + number(file.north_heading) + ",\n";
    }
    if (file.outside_none) {
        out += "  \"outside\": \"none\",\n";
    }
    if (!file.look.empty()) {
        out += "  \"look\": {";
        for (std::size_t i = 0; i < file.look.size(); ++i) {
            const auto& [key, value] = core::at(file.look, i);
            out += (i == 0 ? " " : ", ") + quoted(key) + ": " + quoted(value);
        }
        out += " },\n";
    }
    out += "  \"lights\": [";
    for (std::size_t i = 0; i < file.lights.size(); ++i) {
        const LightEntry& l = core::at(file.lights, i);
        out += i == 0 ? "\n" : ",\n";
        out += "    {\n      \"id\": " + quoted(l.id) + ",\n";
        if (l.surfaces.size() == 1) {
            out += "      \"surface\": " + surface_text(l.surfaces.front()) + ",\n";
        } else {
            out += "      \"surfaces\": [\n";
            for (std::size_t s = 0; s < l.surfaces.size(); ++s) {
                out += "        " + surface_text(core::at(l.surfaces, s)) + (s + 1 < l.surfaces.size() ? ",\n" : "\n");
            }
            out += "      ],\n";
        }
        out += l.kelvin_given ? "      \"colour\": { \"kelvin\": " + number(l.kelvin) + " },\n"
                              : "      \"colour\": { \"rgb\": [" + number(l.rgb[0]) + ", " + number(l.rgb[1]) + ", " +
                                    number(l.rgb[2]) + "] },\n";
        if (l.luminance_nits > 0.0F) {
            out += "      \"luminance_nits\": " + number(l.luminance_nits) + ",\n";
        } else {
            out += "      \"flux_lm\": " + number(l.flux_lm) + ",\n      \"emitting_m2\": " + number(l.emitting_m2) + ",\n";
        }
        out += std::string("      \"faces\": \"") +
               (l.faces == LightFaces::kBoth ? "both" : l.faces == LightFaces::kBack ? "back" : "front") + "\",\n";
        out += std::string("      \"pattern\": \"") + (l.pattern == LightPattern::kTexels ? "texels" : "whole") + "\",\n";
        out += "      \"switch\": " + switch_text(l.on);
        if (l.by_hand) {
            out += ",\n      \"by\": \"hand\"";
        }
        if (l.off) {
            out += ",\n      \"off\": true";
        }
        if (!l.draft.empty()) {
            out += ",\n      \"draft\": " + l.draft;
        }
        out += "\n    }";
    }
    out += file.lights.empty() ? "],\n" : "\n  ],\n";
    out += "  \"cards\": { \"hide\": " + keys_text(file.hide) + ", \"show\": " + keys_text(file.show) + " },\n";
    out += "  \"unplaced\": " + (file.unplaced.empty() ? std::string("[]") : file.unplaced) + ",\n";
    out += "  \"glazing\": [";
    for (std::size_t i = 0; i < file.glazing.size(); ++i) {
        const LightGlazing& g = core::at(file.glazing, i);
        out += i == 0 ? "\n" : ",\n";
        out += "    { \"id\": " + quoted(g.id) + ", \"material\": \"" + hex(g.material) + "\"";
        if (g.texture != 0U) {
            out += ", \"texture\": \"" + hex(g.texture) + "\"";
        }
        out += ", \"glass\": { ";
        if (!g.rects.empty()) {
            out += "\"rects\": [";
            for (std::size_t r = 0; r < g.rects.size(); ++r) {
                const std::array<float, 4>& rect = core::at(g.rects, r);
                out += (r == 0 ? "[" : ", [") + number(rect[0]) + ", " + number(rect[1]) + ", " + number(rect[2]) + ", " +
                       number(rect[3]) + "]";
            }
            out += "]";
        }
        if (g.key_given) {
            out += std::string(g.rects.empty() ? "" : ", ") + "\"key\": [" + number(g.key[0]) + ", " + number(g.key[1]) +
                   ", " + number(g.key[2]) + "], \"within\": " + number(g.within);
        }
        out += " }";
        if (g.by_hand) {
            out += ", \"by\": \"hand\"";
        }
        if (!g.draft.empty()) {
            out += ", \"draft\": " + g.draft;
        }
        out += " }";
    }
    out += file.glazing.empty() ? "],\n" : "\n  ],\n";
    out += "  \"seals\": [";
    for (std::size_t i = 0; i < file.seals.size(); ++i) {
        const LightSeal& seal = core::at(file.seals, i);
        out += i == 0 ? "\n" : ",\n";
        out += "    { \"id\": " + quoted(seal.id) + ", \"polygon\": [";
        for (std::size_t c = 0; c < seal.polygon.size(); ++c) {
            out += (c == 0 ? "" : ", ") + place(core::at(seal.polygon, c));
        }
        out += "]";
        if (seal.by_hand) {
            out += ", \"by\": \"hand\"";
        }
        out += " }";
    }
    out += file.seals.empty() ? "]" : "\n  ]";
    if (!file.fixtures.empty()) { // (written only where there are some: the files without stay as they were)
        out += ",\n  \"fixtures\": [";
        for (std::size_t i = 0; i < file.fixtures.size(); ++i) {
            const LightFixture& f = core::at(file.fixtures, i);
            out += i == 0 ? "\n" : ",\n";
            out += "    { \"id\": " + quoted(f.id) + ", \"kind\": \"copy\", \"of\": [";
            for (std::size_t k = 0; k < f.of.size(); ++k) {
                out += (k == 0 ? "\"" : ", \"") + hex(core::at(f.of, k)) + "\"";
            }
            // (its place to a thousandth of a unit: a mount stands flush on its ceiling)
            out += text::format("], \"at\": [%.3f, %.3f, %.3f]", static_cast<double>(f.at[0]), static_cast<double>(f.at[1]),
                                static_cast<double>(f.at[2]));
            if (f.turn != 0.0F) {
                out += ", \"turn\": " + number(f.turn);
            }
            if (f.by_hand) {
                out += ", \"by\": \"hand\"";
            }
            out += " }";
        }
        out += "\n  ]";
    }
    out += "\n}\n";
    return out;
}

std::array<float, 3> light_chromaticity(const LightEntry& light)
{
    const std::array<float, 3> colour = light.kelvin_given ? blackbody_colour(light.kelvin) : light.rgb;
    const float y = luma(colour);
    if (!(y > 0.0F)) {
        return {};
    }
    return {colour[0] / y, colour[1] / y, colour[2] / y};
}

float light_luminance(const LightEntry& light, double drawn_m2)
{
    if (light.off) {
        return 0.0F; // (switched off by hand: matched, picked and kept in the file, sending nothing)
    }
    if (light.luminance_nits > 0.0F) {
        return light.luminance_nits;
    }
    return drawn_m2 > 0.0 ? static_cast<float>(static_cast<double>(light.flux_lm) / (static_cast<double>(kPi) * drawn_m2))
                          : 0.0F;
}

std::array<float, 3> light_radiance(const LightEntry& light, double drawn_m2, float unit_luminance)
{
    const std::array<float, 3> c = light_chromaticity(light);
    const float scale = unit_luminance > 0.0F ? light_luminance(light, drawn_m2) / unit_luminance : 0.0F;
    return {c[0] * scale, c[1] * scale, c[2] * scale};
}

float light_emitting_area(float flux_lm, float luminance)
{
    return luminance > 0.0F && flux_lm > 0.0F ? flux_lm / (kPi * luminance) : 0.0F;
}

uint32_t light_game_light(const LightSwitch& on) { return on.kind == LightSwitchKind::kNode ? on.node : 0U; }

float light_switch_sky(const LightSwitch& on)
{
    switch (on.kind) {
    case LightSwitchKind::kAlways:
        return 1.0e30F; // (rt_lights.h kLampAlwaysOn)
    case LightSwitchKind::kPhotocell:
        return on.photocell;
    case LightSwitchKind::kDark:
    case LightSwitchKind::kNode:
        return 0.0F;
    }
    return 0.0F;
}

uint32_t light_faces_code(LightFaces faces)
{
    switch (faces) {
    case LightFaces::kFront:
        return kStoreFacesFront;
    case LightFaces::kBack:
        return kStoreFacesBack;
    case LightFaces::kBoth:
        return kStoreFacesBoth;
    }
    return kStoreFacesFront;
}

double light_face_count(LightFaces faces) { return faces == LightFaces::kBoth ? 2.0 : 1.0; }

LightShape light_shape(std::span<const LightTriangle> triangles)
{
    LightShape shape;
    if (triangles.empty()) {
        return shape;
    }
    std::array<double, 3> centre{};
    for (const LightTriangle& t : triangles) {
        for (const std::array<float, 3>& corner : t) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(centre, k) += static_cast<double>(core::at(corner, k));
            }
        }
    }
    const double corners = 3.0 * static_cast<double>(triangles.size());
    for (double& c : centre) {
        c /= corners;
    }
    for (const LightTriangle& t : triangles) {
        std::array<double, 3> mid{};
        for (const std::array<float, 3>& corner : t) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(mid, k) += static_cast<double>(core::at(corner, k)) / 3.0;
            }
            const double dx = static_cast<double>(corner[0]) - centre[0];
            const double dy = static_cast<double>(corner[1]) - centre[1];
            const double dz = static_cast<double>(corner[2]) - centre[2];
            shape.size = std::max(shape.size, static_cast<float>(std::sqrt((dx * dx) + (dy * dy) + (dz * dz))));
        }
        const double dx = mid[0] - centre[0];
        const double dz = mid[2] - centre[2];
        shape.across.push_back(static_cast<float>(std::sqrt((dx * dx) + (dz * dz))));
        shape.height.push_back(static_cast<float>(mid[1] - centre[1]));
        const std::array<double, 3> e1{static_cast<double>(t[1][0] - t[0][0]), static_cast<double>(t[1][1] - t[0][1]),
                                       static_cast<double>(t[1][2] - t[0][2])};
        const std::array<double, 3> e2{static_cast<double>(t[2][0] - t[0][0]), static_cast<double>(t[2][1] - t[0][1]),
                                       static_cast<double>(t[2][2] - t[0][2])};
        const double cx = (e1[1] * e2[2]) - (e1[2] * e2[1]);
        const double cy = (e1[2] * e2[0]) - (e1[0] * e2[2]);
        const double cz = (e1[0] * e2[1]) - (e1[1] * e2[0]);
        shape.area.push_back(static_cast<float>(0.5 * std::sqrt((cx * cx) + (cy * cy) + (cz * cz))));
    }
    std::ranges::sort(shape.across);
    std::ranges::sort(shape.height);
    std::ranges::sort(shape.area);
    return shape;
}

bool same_light_shape(const LightShape& a, const LightShape& b, float tolerance)
{
    if (a.across.empty() || a.across.size() != b.across.size() || std::abs(a.size - b.size) > tolerance) {
        return false;
    }
    const float area_tolerance = tolerance * std::max(1.0F, std::max(a.size, b.size));
    for (std::size_t i = 0; i < a.across.size(); ++i) {
        if (std::abs(core::at(a.across, i) - core::at(b.across, i)) > tolerance ||
            std::abs(core::at(a.height, i) - core::at(b.height, i)) > tolerance ||
            std::abs(core::at(a.area, i) - core::at(b.area, i)) > area_tolerance) {
            return false;
        }
    }
    return true;
}

namespace {

using Point = std::array<float, 3>;

Point triangle_mid(const LightTriangle& t)
{
    return {(t[0][0] + t[1][0] + t[2][0]) / 3.0F, (t[0][1] + t[1][1] + t[2][1]) / 3.0F, (t[0][2] + t[1][2] + t[2][2]) / 3.0F};
}

// The face's unit normal ((b - a) x (c - a)); zero for a triangle with no area.
Point face_normal(const LightTriangle& t)
{
    const Point e1{t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]};
    const Point e2{t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]};
    const Point n{(e1[1] * e2[2]) - (e1[2] * e2[1]), (e1[2] * e2[0]) - (e1[0] * e2[2]), (e1[0] * e2[1]) - (e1[1] * e2[0])};
    const float l = std::sqrt((n[0] * n[0]) + (n[1] * n[1]) + (n[2] * n[2]));
    return l > 0.0F ? Point{n[0] / l, n[1] / l, n[2] / l} : Point{};
}

uint64_t weld_key(const Point& p)
{
    uint64_t key = 14695981039346656037ULL;
    for (const float c : p) {
        key = (key ^ static_cast<uint64_t>(static_cast<int64_t>(std::lround(c / kFixtureWeld)))) * 1099511628211ULL;
    }
    return key;
}

} // namespace

void way_out_rays(const LightTriangle& triangle, LightFaces faces, std::vector<WayOutRay>* out)
{
    const auto& [a, b, c] = triangle;
    const std::array<float, 3> ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const std::array<float, 3> ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    std::array<float, 3> normal{((ab[1] * ac[2]) - (ab[2] * ac[1])) * kFrontFaceSign, ((ab[2] * ac[0]) - (ab[0] * ac[2])) * kFrontFaceSign,
                                ((ab[0] * ac[1]) - (ab[1] * ac[0])) * kFrontFaceSign};
    const float area2 = std::sqrt((normal[0] * normal[0]) + (normal[1] * normal[1]) + (normal[2] * normal[2]));
    const float along = std::sqrt((ab[0] * ab[0]) + (ab[1] * ab[1]) + (ab[2] * ab[2]));
    if (!(area2 > 0.0F) || !(along > 0.0F)) {
        return; // (no area: no face to send from)
    }
    for (float& value : normal) {
        value /= area2;
    }
    const std::array<float, 3> u{ab[0] / along, ab[1] / along, ab[2] / along};
    const std::array<float, 3> v{(normal[1] * u[2]) - (normal[2] * u[1]), (normal[2] * u[0]) - (normal[0] * u[2]),
                                 (normal[0] * u[1]) - (normal[1] * u[0])};
    const std::array<float, 3> centre{(a[0] + b[0] + c[0]) / 3.0F, (a[1] + b[1] + c[1]) / 3.0F, (a[2] + b[2] + c[2]) / 3.0F};
    constexpr float kPiF = 3.14159265F;
    const float tilt = kWayOutDegrees * kPiF / 180.0F;
    const auto side = [&](float sign) {
        const std::array<float, 3> n{normal[0] * sign, normal[1] * sign, normal[2] * sign};
        const std::array<float, 3> origin{centre[0] + (n[0] * kWayOutLift), centre[1] + (n[1] * kWayOutLift),
                                          centre[2] + (n[2] * kWayOutLift)};
        out->push_back({origin, n});
        for (std::size_t k = 0; k < kWayOutRound; ++k) {
            const float turn = 2.0F * kPiF * static_cast<float>(k) / static_cast<float>(kWayOutRound);
            const float cu = std::sin(tilt) * std::cos(turn);
            const float cv = std::sin(tilt) * std::sin(turn);
            const float cn = std::cos(tilt);
            out->push_back({origin,
                            {(u[0] * cu) + (v[0] * cv) + (n[0] * cn), (u[1] * cu) + (v[1] * cv) + (n[1] * cn),
                             (u[2] * cu) + (v[2] * cv) + (n[2] * cn)}});
        }
    };
    if (faces != LightFaces::kBack) {
        side(1.0F);
    }
    if (faces != LightFaces::kFront) {
        side(-1.0F);
    }
}

namespace {
void lux_pieces(const LightTriangle& t, LightFaces faces, const std::array<float, 3>& point, const std::array<float, 3>& normal,
                int cuts, std::vector<LuxSample>* out)
{
    const auto& [a, b, c] = t;
    const std::array<double, 3> ab{static_cast<double>(b[0]) - a[0], static_cast<double>(b[1]) - a[1], static_cast<double>(b[2]) - a[2]};
    const std::array<double, 3> ac{static_cast<double>(c[0]) - a[0], static_cast<double>(c[1]) - a[1], static_cast<double>(c[2]) - a[2]};
    std::array<double, 3> n{((ab[1] * ac[2]) - (ab[2] * ac[1])) * kFrontFaceSign, ((ab[2] * ac[0]) - (ab[0] * ac[2])) * kFrontFaceSign,
                            ((ab[0] * ac[1]) - (ab[1] * ac[0])) * kFrontFaceSign};
    const double area2 = std::sqrt((n[0] * n[0]) + (n[1] * n[1]) + (n[2] * n[2]));
    if (!(area2 > 0.0)) {
        return;
    }
    const std::array<float, 3> centre{(a[0] + b[0] + c[0]) / 3.0F, (a[1] + b[1] + c[1]) / 3.0F, (a[2] + b[2] + c[2]) / 3.0F};
    const std::array<double, 3> to{static_cast<double>(point[0]) - centre[0], static_cast<double>(point[1]) - centre[1],
                                   static_cast<double>(point[2]) - centre[2]};
    const double distance2 = (to[0] * to[0]) + (to[1] * to[1]) + (to[2] * to[2]);
    const double area = area2 * 0.5;
    if (cuts > 0 && area > kLuxPieceShare * distance2) {
        const auto mid = [](const std::array<float, 3>& p, const std::array<float, 3>& q) {
            return std::array<float, 3>{(p[0] + q[0]) * 0.5F, (p[1] + q[1]) * 0.5F, (p[2] + q[2]) * 0.5F};
        };
        const std::array<float, 3> mab = mid(a, b);
        const std::array<float, 3> mbc = mid(b, c);
        const std::array<float, 3> mca = mid(c, a);
        lux_pieces({a, mab, mca}, faces, point, normal, cuts - 1, out);
        lux_pieces({mab, b, mbc}, faces, point, normal, cuts - 1, out);
        lux_pieces({mca, mbc, c}, faces, point, normal, cuts - 1, out);
        lux_pieces({mab, mbc, mca}, faces, point, normal, cuts - 1, out);
        return;
    }
    if (!(distance2 > 0.0)) {
        return;
    }
    const double distance = std::sqrt(distance2);
    // (the emitter's cosine toward the point - by the faces it sends from -, the point's toward the emitter)
    double at_emitter = ((n[0] * to[0]) + (n[1] * to[1]) + (n[2] * to[2])) / (area2 * distance);
    if (faces == LightFaces::kBack) {
        at_emitter = -at_emitter;
    } else if (faces == LightFaces::kBoth) {
        at_emitter = std::abs(at_emitter);
    }
    const double at_point = -((static_cast<double>(normal[0]) * to[0]) + (static_cast<double>(normal[1]) * to[1]) +
                              (static_cast<double>(normal[2]) * to[2])) / distance;
    if (!(at_emitter > 0.0) || !(at_point > 0.0)) {
        return;
    }
    out->push_back({.from = centre, .weight = at_emitter * at_point * area / distance2});
}
} // namespace

void illuminance_samples(const LightTriangle& triangle, LightFaces faces, const std::array<float, 3>& point,
                         const std::array<float, 3>& normal, std::vector<LuxSample>* out)
{
    lux_pieces(triangle, faces, point, normal, kLuxMostCuts, out);
}

void smooth_region(std::span<const LightTriangle> triangles, std::size_t seed, float crease_degrees,
                   std::vector<std::size_t>* out)
{
    out->clear();
    if (seed >= triangles.size()) {
        return;
    }
    // the edges: each pair of welded corners, the triangles that have it
    std::unordered_map<uint64_t, uint32_t> welded;
    std::vector<std::array<uint32_t, 3>> corners(triangles.size());
    for (std::size_t ti = 0; ti < triangles.size(); ++ti) {
        for (std::size_t k = 0; k < 3; ++k) {
            const uint64_t key = weld_key(core::at(core::at(triangles, ti), k));
            core::at(core::at(corners, ti), k) =
                welded.try_emplace(key, static_cast<uint32_t>(welded.size())).first->second;
        }
    }
    std::unordered_map<uint64_t, std::vector<uint32_t>> edges;
    const auto edge_key = [](uint32_t a, uint32_t b) {
        return (static_cast<uint64_t>(std::min(a, b)) << 32U) | static_cast<uint64_t>(std::max(a, b));
    };
    for (std::size_t ti = 0; ti < triangles.size(); ++ti) {
        const std::array<uint32_t, 3>& c = core::at(corners, ti);
        for (std::size_t k = 0; k < 3; ++k) {
            const uint32_t a = core::at(c, k);
            const uint32_t b = core::at(c, (k + 1) % 3);
            if (a != b) {
                edges[edge_key(a, b)].push_back(static_cast<uint32_t>(ti));
            }
        }
    }
    const bool everything = !(crease_degrees < 180.0F);
    const float least_cos = std::cos(std::clamp(crease_degrees, 0.0F, 180.0F) * kPi / 180.0F);
    std::vector<uint8_t> in(triangles.size(), 0);
    std::vector<std::size_t> todo{seed};
    core::at(in, seed) = 1;
    while (!todo.empty()) {
        const std::size_t ti = todo.back();
        todo.pop_back();
        out->push_back(ti);
        const Point n = face_normal(core::at(triangles, ti));
        const std::array<uint32_t, 3>& c = core::at(corners, ti);
        for (std::size_t k = 0; k < 3; ++k) {
            const auto found = edges.find(edge_key(core::at(c, k), core::at(c, (k + 1) % 3)));
            if (found == edges.end()) {
                continue;
            }
            for (const uint32_t next : found->second) {
                if (core::at(in, next) != 0) {
                    continue;
                }
                const Point m = face_normal(core::at(triangles, next));
                const float turn = (n[0] * m[0]) + (n[1] * m[1]) + (n[2] * m[2]);
                const bool flat = (n[0] == 0.0F && n[1] == 0.0F && n[2] == 0.0F) || (m[0] == 0.0F && m[1] == 0.0F && m[2] == 0.0F);
                if (everything || flat || turn >= least_cos) {
                    core::at(in, next) = 1;
                    todo.push_back(next);
                }
            }
        }
    }
    std::ranges::sort(*out);
}

bool map_fixture_part(std::span<const LightTriangle> from, std::span<const std::size_t> part,
                      std::span<const LightTriangle> to, float tolerance, std::vector<std::size_t>* out)
{
    out->clear();
    if (from.empty() || from.size() != to.size()) {
        return false;
    }
    // each fixture's centre (its corners' mean - light_shape's) and its triangles' middles about it
    const auto about_centre = [](std::span<const LightTriangle> triangles) {
        std::array<double, 3> centre{};
        for (const LightTriangle& t : triangles) {
            for (const Point& corner : t) {
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(centre, k) += static_cast<double>(core::at(corner, k));
                }
            }
        }
        std::vector<Point> mids;
        const double corners = 3.0 * static_cast<double>(triangles.size());
        for (const LightTriangle& t : triangles) {
            const Point m = triangle_mid(t);
            mids.push_back({static_cast<float>(static_cast<double>(m[0]) - (centre[0] / corners)),
                            static_cast<float>(static_cast<double>(m[1]) - (centre[1] / corners)),
                            static_cast<float>(static_cast<double>(m[2]) - (centre[2] / corners))});
        }
        return mids;
    };
    const std::vector<Point> a = about_centre(from);
    const std::vector<Point> b = about_centre(to);
    const auto across = [](const Point& p) { return std::sqrt((p[0] * p[0]) + (p[2] * p[2])); };
    // the turns to try: the triangle furthest from the vertical laid on each of `to`'s at its distance and height
    std::size_t anchor = 0;
    for (std::size_t i = 1; i < a.size(); ++i) {
        if (across(core::at(a, i)) > across(core::at(a, anchor))) {
            anchor = i;
        }
    }
    const Point& pa = core::at(a, anchor);
    std::vector<float> turns;
    if (across(pa) <= tolerance) {
        turns.push_back(0.0F); // (every triangle on the vertical axis: no turn to find)
    }
    for (const Point& pb : b) {
        if (std::abs(across(pb) - across(pa)) <= tolerance && std::abs(pb[1] - pa[1]) <= tolerance) {
            turns.push_back(std::atan2(pb[0], pb[2]) - std::atan2(pa[0], pa[2]));
        }
    }
    // each turn: every triangle of `from` turned and its nearest of `to`; the turn whose worst distance is least
    float best_worst = std::numeric_limits<float>::max();
    std::vector<std::size_t> best;
    std::vector<std::size_t> nearest(a.size());
    for (const float turn : turns) {
        const float s = std::sin(turn);
        const float c = std::cos(turn);
        float worst = 0.0F;
        for (std::size_t i = 0; i < a.size() && worst <= best_worst; ++i) {
            const Point& p = core::at(a, i);
            const Point q{(p[0] * c) + (p[2] * s), p[1], (p[2] * c) - (p[0] * s)};
            float least = std::numeric_limits<float>::max();
            for (std::size_t j = 0; j < b.size(); ++j) {
                const Point& r = core::at(b, j);
                const float d = ((q[0] - r[0]) * (q[0] - r[0])) + ((q[1] - r[1]) * (q[1] - r[1])) + ((q[2] - r[2]) * (q[2] - r[2]));
                if (d < least) {
                    least = d;
                    core::at(nearest, i) = j;
                }
            }
            worst = std::max(worst, least);
        }
        if (worst < best_worst) {
            best_worst = worst;
            best = nearest;
        }
    }
    if (best.empty() || best_worst > tolerance * tolerance) {
        return false;
    }
    for (const std::size_t i : part) {
        if (i < best.size()) {
            out->push_back(core::at(best, i));
        }
    }
    return true;
}

void match_light_triangles(std::span<const std::array<float, 3>> listed, std::span<const std::array<float, 3>> centroids,
                           std::vector<std::size_t>* matched)
{
    matched->assign(listed.size(), SIZE_MAX);
    std::vector<uint8_t> taken(centroids.size(), 0);
    constexpr float kMost = kLightTriangleMatch * kLightTriangleMatch;
    // (the closest pairs first: a listed centroid near two triangles takes the nearer, the other is left for its own)
    struct Pair {
        float distance = 0.0F;
        std::size_t listed = 0;
        std::size_t triangle = 0;
    };
    std::vector<Pair> pairs;
    for (std::size_t li = 0; li < listed.size(); ++li) {
        const std::array<float, 3>& a = core::at(listed, li);
        for (std::size_t ti = 0; ti < centroids.size(); ++ti) {
            const std::array<float, 3>& b = core::at(centroids, ti);
            const float dx = a[0] - b[0];
            const float dy = a[1] - b[1];
            const float dz = a[2] - b[2];
            const float d = (dx * dx) + (dy * dy) + (dz * dz);
            if (d <= kMost) {
                pairs.push_back({.distance = d, .listed = li, .triangle = ti});
            }
        }
    }
    std::ranges::stable_sort(pairs, [](const Pair& x, const Pair& y) { return x.distance < y.distance; });
    for (const Pair& p : pairs) {
        if (core::at(*matched, p.listed) == SIZE_MAX && core::at(taken, p.triangle) == 0) {
            core::at(*matched, p.listed) = p.triangle;
            core::at(taken, p.triangle) = 1;
        }
    }
}

bool glass_texel(const LightGlazing& glazing, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                 const std::array<uint8_t, 3>& rgb)
{
    if (width == 0U || height == 0U) {
        return false;
    }
    const float u = (static_cast<float>(x) + 0.5F) / static_cast<float>(width);
    const float v = (static_cast<float>(y) + 0.5F) / static_cast<float>(height);
    for (const std::array<float, 4>& r : glazing.rects) {
        if (u >= r[0] && u <= r[2] && v >= r[1] && v <= r[3]) {
            return true;
        }
    }
    if (!glazing.key_given) {
        return false;
    }
    float squared = 0.0F;
    for (std::size_t k = 0; k < 3; ++k) {
        const float d = static_cast<float>(core::at(rgb, k)) - core::at(glazing.key, k);
        squared += d * d;
    }
    return squared <= glazing.within * glazing.within;
}

std::vector<GlazedLevel> glazed_levels(const LightGlazing& glazing, uint32_t width, uint32_t height,
                                       std::span<const std::array<uint8_t, 4>> texels, double* glass_share)
{
    std::vector<GlazedLevel> out;
    if (width == 0U || height == 0U || texels.size() != static_cast<std::size_t>(width) * height) {
        return out;
    }
    constexpr uint8_t kSolid = 255;
    GlazedLevel first{.width = width, .height = height, .texels = {texels.begin(), texels.end()}};
    std::size_t glass = 0;
    std::vector<float> cover(first.texels.size()); // (each texel's solid share, 0 - 1: the box filter's of the first level)
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * width) + x;
            std::array<uint8_t, 4>& t = core::at(first.texels, i);
            const bool is_glass = glass_texel(glazing, x, y, width, height, {t[0], t[1], t[2]});
            t[3] = is_glass ? 0 : kSolid;
            core::at(cover, i) = is_glass ? 0.0F : 1.0F;
            glass += is_glass ? 1U : 0U;
        }
    }
    const double solid_share = 1.0 - (static_cast<double>(glass) / static_cast<double>(first.texels.size()));
    if (glass_share != nullptr) {
        *glass_share = 1.0 - solid_share;
    }
    out.push_back(std::move(first));
    while (out.back().width > 1U || out.back().height > 1U) {
        const GlazedLevel& above = out.back();
        GlazedLevel next{.width = std::max(above.width / 2U, 1U), .height = std::max(above.height / 2U, 1U), .texels = {}};
        next.texels.resize(static_cast<std::size_t>(next.width) * next.height);
        std::vector<float> next_cover(next.texels.size());
        for (uint32_t y = 0; y < next.height; ++y) {
            for (uint32_t x = 0; x < next.width; ++x) {
                std::array<uint32_t, 3> sum{};
                float covered = 0.0F;
                uint32_t n = 0;
                for (uint32_t dy = 0; dy < 2U; ++dy) {
                    for (uint32_t dx = 0; dx < 2U; ++dx) {
                        const uint32_t ax = std::min((x * 2U) + dx, above.width - 1U);
                        const uint32_t ay = std::min((y * 2U) + dy, above.height - 1U);
                        const std::size_t i = (static_cast<std::size_t>(ay) * above.width) + ax;
                        const std::array<uint8_t, 4>& t = core::at(above.texels, i);
                        for (std::size_t k = 0; k < sum.size(); ++k) {
                            core::at(sum, k) += core::at(t, k);
                        }
                        covered += core::at(cover, i);
                        ++n;
                    }
                }
                const std::size_t o = (static_cast<std::size_t>(y) * next.width) + x;
                std::array<uint8_t, 4>& made = core::at(next.texels, o);
                for (std::size_t k = 0; k < sum.size(); ++k) {
                    core::at(made, k) = static_cast<uint8_t>((core::at(sum, k) + (n / 2U)) / n);
                }
                core::at(next_cover, o) = covered / static_cast<float>(n);
            }
        }
        // (the threshold: the share of this level's texels kept solid as near the first level's as can be)
        std::vector<float> sorted = next_cover;
        std::ranges::sort(sorted);
        const auto keep = static_cast<std::size_t>(std::lround(solid_share * static_cast<double>(sorted.size())));
        const float threshold = keep == 0U ? 2.0F : keep >= sorted.size() ? -1.0F : core::at(sorted, sorted.size() - keep);
        for (std::size_t i = 0; i < next.texels.size(); ++i) {
            core::at(next.texels, i)[3] = core::at(next_cover, i) >= threshold ? kSolid : 0;
        }
        cover = std::move(next_cover);
        out.push_back(std::move(next));
    }
    return out;
}

const LightGlazing* glazing_of(const LightFile& file, uint32_t material, uint32_t texture)
{
    for (const LightGlazing& g : file.glazing) {
        if (g.material == material && (g.texture == 0U || g.texture == texture)) {
            return &g;
        }
    }
    return nullptr;
}

std::vector<LightTriangle> seal_triangles(const LightSeal& seal)
{
    std::vector<LightTriangle> out;
    for (std::size_t i = 2; i < seal.polygon.size(); ++i) {
        out.push_back({seal.polygon.front(), core::at(seal.polygon, i - 1), core::at(seal.polygon, i)});
    }
    return out;
}

std::string light_card_key(uint32_t sector, uint32_t material)
{
    return sector == 0U ? hex(material) : hex(sector) + ":" + hex(material);
}

LightCardLists light_card_lists(const LightFile& file)
{
    LightCardLists out;
    const auto add = [&out](const std::vector<std::string>& keys, std::vector<uint32_t>* materials,
                            std::vector<uint64_t>* pairs) {
        for (const std::string& key : keys) {
            const std::size_t colon = key.find(':');
            char* end = nullptr;
            if (colon == std::string::npos) {
                const unsigned long material = std::strtoul(key.c_str(), &end, kHexBase);
                if (end != nullptr && *end == '\0') {
                    materials->push_back(static_cast<uint32_t>(material));
                }
                continue;
            }
            const std::string sector_text = key.substr(0, colon);
            const std::string material_text = key.substr(colon + 1);
            const unsigned long sector = std::strtoul(sector_text.c_str(), &end, kHexBase);
            if (end == nullptr || *end != '\0') {
                continue;
            }
            const unsigned long material = std::strtoul(material_text.c_str(), &end, kHexBase);
            if (end == nullptr || *end != '\0') {
                continue;
            }
            pairs->push_back((static_cast<uint64_t>(sector) << 32U) | static_cast<uint32_t>(material));
            out.pair_materials.push_back(static_cast<uint32_t>(material));
        }
    };
    add(file.hide, &out.hide_materials, &out.hide_pairs);
    add(file.show, &out.show_materials, &out.show_pairs);
    for (std::vector<uint32_t>* v : {&out.hide_materials, &out.show_materials, &out.pair_materials}) {
        std::ranges::sort(*v);
    }
    std::ranges::sort(out.hide_pairs);
    std::ranges::sort(out.show_pairs);
    return out;
}

bool light_card_lists_empty(const LightCardLists& lists)
{
    return lists.hide_materials.empty() && lists.show_materials.empty() && lists.pair_materials.empty();
}

bool light_card_needs_sector(const LightCardLists& lists, uint32_t material)
{
    return std::ranges::binary_search(lists.pair_materials, material);
}

bool light_card_hidden_in(const LightCardLists& lists, uint32_t sector, uint32_t material, bool rule)
{
    const uint64_t pair = (static_cast<uint64_t>(sector) << 32U) | material;
    const bool shown = std::ranges::binary_search(lists.show_materials, material) ||
                       (sector != 0U && std::ranges::binary_search(lists.show_pairs, pair));
    if (shown) {
        return false;
    }
    return rule || std::ranges::binary_search(lists.hide_materials, material) ||
           (sector != 0U && std::ranges::binary_search(lists.hide_pairs, pair));
}

bool light_card_hidden_by(const LightFile& file, uint32_t sector, uint32_t material, bool rule)
{
    return light_card_hidden_in(light_card_lists(file), sector, material, rule);
}

void request_light_file_reload() { shared().reloads.fetch_add(1); }

uint64_t light_file_reloads() { return shared().reloads.load(); }

void set_light_file_report(std::string report)
{
    Shared& s = shared();
    const std::scoped_lock lock(s.mutex);
    s.report = std::move(report);
}

std::string light_file_report()
{
    Shared& s = shared();
    const std::scoped_lock lock(s.mutex);
    return s.report.empty() ? std::string("lights: no level's light file read yet") : s.report;
}

} // namespace render::rt
