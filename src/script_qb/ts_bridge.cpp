// NOT ORIGINAL - TypeScript scripts in the game: QuickJS, the runtime's JavaScript (scripting/*.js, embedded), the
// modules' loading and the natives the runtime's game mode calls (globalThis.__qbGame). See ts_bridge.h.
//
// Values cross as the runtime's value objects (scripting/values.js): {type: 1 | 2 | 13, bits}, {type: 3 | 4, bytes},
// {type: 5 | 6, coordinates}, {type: 10, members}, {type: 12, elementType, elements}; a parameter list is an array of
// [name, value]. Structure / array references (20 / 21) arrive as their copies (10 / 12). The kinds a value can't be
// in a script (script bodies, functions) are a fault, never dropped.
//
// A structure or array crosses whole but not at once: the runtime gets an object that stands for it (Held, below), whose
// members or elements are made when a script first reads them, one level at a time, and which crosses back as the copy
// the game kept. A script that reads one field of a big table (a global's, or one passed down through its calls) costs
// that field, not the table.

#include "script_qb/ts_bridge.h"
#include "script_qb/script_check.h"
#include "script_qb/ts_data.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <windows.h>

#include <quickjs.h>

#include "base/core/checksums.h"
#include "base/maths/random.h"
#include "engine/file/language_copy.h"
#include "engine/file/archive.h"
#include "engine/file/disk.h"
#include "engine/file/data_overlay.h"
#include "engine/file/disk_files.h"
#include "engine/file/file_load.h"
#include "engine/file/packs.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/script/cell.h"
#include "engine/script/context.h"
#include "engine/script/cache.h"
#include "engine/script/declared_calls.h"
#include "engine/script/load.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/patched.h"
#include "engine/script/qb.h"
#include "engine/script/token_reader.h"
#include "engine/script/tokens.h"
#include "engine/script/trace_hooks.h"
#include "engine/sys/game_config.h"
#include "platform/crt.h"
#include "platform/frame_profile.h"
#include "platform/run_log.h"
#include "ts_sources.h"

namespace script::qb::ts {

namespace {

constexpr size_t kMemoryLimit = 512U * 1024U * 1024U;
constexpr size_t kStackLimit = 1024U * 1024U;
// Interrupt checks one resume may take (QuickJS asks every few thousand operations): a level that never stops is a
// fault, not a hang.
constexpr uint32_t kInterruptBudget = 200000;
// The budget each run of QuickJS gets (the script check lowers it: a loop with no calls - `while (true)` of a begin /
// repeat with no count - runs out there as QB's runs out of steps, not after minutes).
uint32_t& interrupt_budget()
{
    static uint32_t budget = kInterruptBudget;
    return budget;
}
constexpr size_t kMaxDepth = 64;

struct Engine {
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;
    JSValue qb = JS_UNDEFINED; // globalThis.qb
    uint32_t budget = 0;
    uint32_t next_level = 0;
    // The property names the conversions use, and the class of the containers the game holds (Held) with its prototypes
    // (a copy's, a global's).
    struct Keys {
        JSAtom type{}, bits{}, bytes{}, coordinates{}, members{}, elements{}, element_type{}, target{}, length{};
    };
    Keys keys;
    JSClassID held_class = 0;
    JSValue held_copy = JS_UNDEFINED;
    JSValue held_global = JS_UNDEFINED;
    // The .qb file whose module is loading (its symbols are tagged with it, as the loader tags a file's).
    std::string loading_file;
    bool loading_temporary = false;
    // Each level's parameter list as the level last saw it (fingerprint): a resume sends the list only when it has
    // changed since (a command's results, a callee's return values...).
    std::unordered_map<uint32_t, uint64_t> synced;
    // [debug] ts_types=1: the types each site sees, saved every few seconds (save_types).
    bool recording = false;
    std::chrono::steady_clock::time_point types_saved = std::chrono::steady_clock::now();
};

// [debug] ts_profile=1: where the time goes, logged every few seconds of activity (resumes, the parameter lists'
// conversions each way, the time in QuickJS, symbol lookups).
struct Profile {
    bool on = false;
    uint64_t resumes = 0, symbols = 0, symbol_ns = 0, to_js_ns = 0, js_ns = 0, from_js_ns = 0, total_ns = 0;
    uint64_t loads = 0, load_ns = 0;                    // modules run (on_qb_loaded)
    uint64_t begins = 0, begin_ns = 0, start_ns = 0;    // levels begun; QuickJS and the runtime started
    std::unordered_map<uint32_t, uint32_t> level_names; // level -> its script
    std::unordered_map<uint32_t, std::pair<uint64_t, uint64_t>> by_script; // script -> (resumes, ns)
    std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
};
Profile& profile()
{
    static Profile p;
    return p;
}
struct Timer {
    uint64_t* into;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    explicit Timer(uint64_t& total) : into(profile().on ? &total : nullptr) {}
    ~Timer()
    {
        if (into) {
            *into += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        }
    }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    Timer(Timer&&) = delete;
    Timer& operator=(Timer&&) = delete;
};
void report_profile()
{
    Profile& p = profile();
    const auto now = std::chrono::steady_clock::now();
    if (!p.on || now - p.last < std::chrono::seconds(2)) {
        return;
    }
    p.last = now;
    const auto ms = [](uint64_t ns) { return static_cast<unsigned>(ns / 1000000U); };
    get_log("ts profile: %u resumes, %u ms in all - params to JS %u ms, QuickJS %u ms, params back %u ms; %u symbol "
            "lookups %u ms; %u modules loaded %u ms; %u levels begun %u ms; started in %u ms (all since start-up)",
            static_cast<unsigned>(p.resumes), ms(p.total_ns), ms(p.to_js_ns), ms(p.js_ns), ms(p.from_js_ns),
            static_cast<unsigned>(p.symbols), ms(p.symbol_ns), static_cast<unsigned>(p.loads), ms(p.load_ns),
            static_cast<unsigned>(p.begins), ms(p.begin_ns), ms(p.start_ns));
    std::vector<std::pair<uint32_t, std::pair<uint64_t, uint64_t>>> top(p.by_script.begin(), p.by_script.end());
    std::ranges::sort(top, [](const auto& a, const auto& b) { return a.second.second > b.second.second; });
    for (size_t i = 0; i < std::min<size_t>(top.size(), 5); ++i) {
        get_log("ts profile:   %s - %u resumes, %u ms", find_checksum_name_or_unknown(top[i].first),
                static_cast<unsigned>(top[i].second.first), ms(top[i].second.second));
    }
}

Engine& engine()
{
    static Engine instance;
    return instance;
}

bool& is_on()
{
    static bool on = false;
    return on;
}

// --- values ---------------------------------------------------------------------------------------------------------

JSValue get(JSContext* c, JSValueConst object, const char* key) { return JS_GetPropertyStr(c, object, key); }
JSValue get(JSContext* c, JSValueConst object, JSAtom key) { return JS_GetProperty(c, object, key); }
const Engine::Keys& keys() { return engine().keys; }

uint32_t to_u32(JSContext* c, JSValueConst value)
{
    if (JS_VALUE_GET_TAG(value) == JS_TAG_INT) {
        return static_cast<uint32_t>(JS_VALUE_GET_INT(value));
    }
    uint32_t out = 0;
    JS_ToUint32(c, &out, value);
    return out;
}

template <typename Key>
uint32_t u32_at(JSContext* c, JSValueConst object, Key key)
{
    const JSValue value = get(c, object, key);
    const uint32_t out = to_u32(c, value);
    JS_FreeValue(c, value);
    return out;
}

uint32_t length_of(JSContext* c, JSValueConst array) { return u32_at(c, array, keys().length); }

uint32_t u32_in(JSContext* c, JSValueConst array, uint32_t index)
{
    const JSValue value = JS_GetPropertyUint32(c, array, index);
    const uint32_t out = to_u32(c, value);
    JS_FreeValue(c, value);
    return out;
}

void set(JSContext* c, JSValueConst object, const char* key, JSValue value)
{
    JS_SetPropertyStr(c, object, key, value);
}
void set(JSContext* c, JSValueConst object, JSAtom key, JSValue value)
{
    JS_DefinePropertyValue(c, object, key, value, JS_PROP_C_W_E);
}

JSValue number_array(JSContext* c, std::span<const uint32_t> words)
{
    const JSValue array = JS_NewArray(c);
    for (uint32_t i = 0; i < words.size(); ++i) {
        JS_SetPropertyUint32(c, array, i, JS_NewUint32(c, words[i]));
    }
    return array;
}

JSValue scalar(JSContext* c, uint32_t type, uint32_t bits)
{
    const JSValue object = JS_NewObject(c);
    set(c, object, keys().type, JS_NewUint32(c, type));
    set(c, object, keys().bits, JS_NewUint32(c, bits));
    return object;
}

JSValue text_value(JSContext* c, uint32_t type, const char* text)
{
    const JSValue object = JS_NewObject(c);
    set(c, object, keys().type, JS_NewUint32(c, type));
    const JSValue bytes = JS_NewArray(c);
    uint32_t i = 0;
    for (const char* at = text ? text : ""; *at != '\0'; ++at) {
        JS_SetPropertyUint32(c, bytes, i++, JS_NewUint32(c, static_cast<uint8_t>(*at)));
    }
    set(c, object, keys().bytes, bytes);
    return object;
}

JSValue coordinates_value(JSContext* c, uint32_t type, std::span<const float> xyz)
{
    std::array<uint32_t, 3> words{};
    for (size_t i = 0; i < xyz.size(); ++i) {
        words.at(i) = std::bit_cast<uint32_t>(xyz[i]);
    }
    const JSValue object = JS_NewObject(c);
    set(c, object, keys().type, JS_NewUint32(c, type));
    set(c, object, keys().coordinates, number_array(c, std::span<const uint32_t>(words.data(), xyz.size())));
    return object;
}

JSValue list_to_js(JSContext* c, Struct* structure, size_t depth);

// A deep fingerprint of a parameter list (every name, kind and value, nested ones included, mixed a 64-bit word at a
// time - it is taken at every resume, over lists holding hundreds of names): equal fingerprints - the level's view of
// it is up to date.
void mix(uint64_t& hash, uint64_t word)
{
    hash = (hash ^ word) * 0x9E3779B97F4A7C15ULL;
    hash ^= hash >> 29U;
}
void mix_text(uint64_t& hash, const char* text)
{
    const size_t length = std::strlen(text);
    size_t i = 0;
    for (; i + 8 <= length; i += 8) {
        uint64_t word = 0;
        std::memcpy(&word, text + i, 8);
        mix(hash, word);
    }
    uint64_t rest = 0;
    std::memcpy(&rest, text + i, length - i);
    mix(hash, rest);
    mix(hash, length);
}
void fingerprint_cell(uint64_t& hash, QbValueKind kind, const Cell& cell, size_t depth);
void fingerprint_list(uint64_t& hash, Struct* structure, size_t depth)
{
    for (Component* component = structure ? structure->step_to_entry(nullptr) : nullptr; component;
         component = structure->step_to_entry(component)) {
        mix(hash, component->name);
        fingerprint_cell(hash, value_kind(*component), component->value, depth + 1);
    }
    mix(hash, 0xFFFFFFFFU);
}
void fingerprint_cell(uint64_t& hash, QbValueKind kind, const Cell& cell, size_t depth)
{
    mix(hash, static_cast<uint64_t>(kind));
    if (depth > kMaxDepth) {
        return;
    }
    switch (kind) {
    case QbValueKind::kString:
    case QbValueKind::kInlineText:
        mix_text(hash, cell.text() ? cell.text() : "");
        break;
    case QbValueKind::kPair:
        if (const Pair* pair = cell.pair()) {
            mix(hash, std::bit_cast<uint32_t>(pair->x()));
            mix(hash, std::bit_cast<uint32_t>(pair->y()));
        }
        break;
    case QbValueKind::kVector:
        if (const Vector* vector = cell.vector()) {
            mix(hash, std::bit_cast<uint32_t>(vector->x()));
            mix(hash, std::bit_cast<uint32_t>(vector->y()));
            mix(hash, std::bit_cast<uint32_t>(vector->z()));
        }
        break;
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
        fingerprint_list(hash, cell.structure(), depth);
        break;
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        if (Array* array = cell.array()) {
            mix(hash, static_cast<uint64_t>(array->kind_tag()));
            mix(hash, array->extent());
            for (uint32_t i = 0; i < array->extent(); ++i) {
                fingerprint_cell(hash, array->kind_tag(), array->cell_at(i), depth + 1);
            }
        }
        break;
    default:
        // (round CAREERPLAY2: the cell's whole bits - a kind holding a pointer, a script's code or a C function, is
        // wider than a word on x64: word() stopped the game on THPS4's Secret Gear rows, whose choose params hold one)
        mix(hash, static_cast<uint64_t>(cell.bits()));
        break;
    }
}
uint64_t fingerprint(Struct* structure)
{
    uint64_t hash = 0xCBF29CE484222325ULL;
    fingerprint_list(hash, structure, 0);
    return hash;
}
JSValue call_qb(const char* method, std::span<JSValue> args);
declared_calls::Source& trigger_source(); // (the TypeScript scripts' trigger data: TriggerData below)

// --- containers the game holds ---------------------------------------------------------------------------------------

// A structure's or array's values, copied out of the game's heaps: never changed, shared by every object that stands
// for it, gone with the last of them.
struct Frozen;
struct FrozenCell {
    QbValueKind kind = QbValueKind::kNone;
    uint32_t name = 0;                   // (a structure's field; 0 in an array)
    std::array<uint32_t, 3> words{};     // a scalar's bits, coordinates'
    std::string text;                    // a string's characters, a script body's code
    std::shared_ptr<const Frozen> inner; // a container's
};
struct Frozen {
    QbValueKind kind = QbValueKind::kStruct;       // kStruct or kArray
    QbValueKind element_kind = QbValueKind::kNone; // (an array's)
    std::vector<FrozenCell> cells;
};

// What a held object stands for: a copy, or - until something keeps it - a global's container: its name and the way to
// the container from there (each step a field's place or an element's), looked up whenever it is read, as the game's
// own evaluator reads a global where it is.
struct Held {
    std::shared_ptr<const Frozen> copy;
    uint32_t global = 0;
    std::vector<uint32_t> way;
    QbValueKind kind = QbValueKind::kNone;         // (a global's)
    QbValueKind element_kind = QbValueKind::kNone; // (a global's array's)
};

bool is_structure(QbValueKind kind) { return kind == QbValueKind::kStruct || kind == QbValueKind::kStructRef; }
bool is_container(QbValueKind kind)
{
    return is_structure(kind) || kind == QbValueKind::kArray || kind == QbValueKind::kArrayRef;
}

std::span<const uint8_t> script_code_of(const Component& component)
{
    const uint8_t* code = component.value.empty() ? nullptr : component.value.code();
    return code ? std::span(code, component.unknown2) : std::span<const uint8_t>{};
}

QbValueKind element_kind_of(Array* array)
{
    return array && array->extent() != 0 ? array->kind_tag() : QbValueKind::kNone;
}

std::shared_ptr<const Frozen> freeze(QbValueKind kind, const Cell& cell, size_t depth);

FrozenCell freeze_cell(QbValueKind kind, const Cell& cell, size_t depth)
{
    FrozenCell out;
    out.kind = kind;
    switch (kind) {
    case QbValueKind::kInteger:
    case QbValueKind::kFloat:
    case QbValueKind::kName:
        out.words[0] = cell.word();
        break;
    case QbValueKind::kString:
    case QbValueKind::kInlineText:
        out.text = cell.text() ? cell.text() : "";
        break;
    case QbValueKind::kPair:
        if (const Pair* pair = cell.pair()) {
            out.words = {std::bit_cast<uint32_t>(pair->x()), std::bit_cast<uint32_t>(pair->y()), 0};
        }
        break;
    case QbValueKind::kVector:
        if (const Vector* vector = cell.vector()) {
            out.words = {std::bit_cast<uint32_t>(vector->x()), std::bit_cast<uint32_t>(vector->y()),
                         std::bit_cast<uint32_t>(vector->z())};
        }
        break;
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        out.inner = freeze(kind, cell, depth + 1);
        break;
    default:
        break; // (a kind no script value has: a fault where it is read - frozen_to_js, thaw)
    }
    return out;
}

// (null: nested deeper than the bridge takes - a fault where it is read)
std::shared_ptr<const Frozen> freeze(QbValueKind kind, const Cell& cell, size_t depth)
{
    if (depth > kMaxDepth) {
        return nullptr;
    }
    const auto out = std::make_shared<Frozen>();
    if (is_structure(kind)) {
        Struct* structure = cell.structure();
        for (Component* component = structure ? structure->step_to_entry(nullptr) : nullptr; component;
             component = structure->step_to_entry(component)) {
            const QbValueKind field_kind = value_kind(*component);
            FrozenCell field = freeze_cell(field_kind, component->value, depth);
            field.name = component->name;
            if (field_kind == QbValueKind::kScriptBody) {
                const std::span<const uint8_t> code = script_code_of(*component);
                field.text.assign(code.begin(), code.end());
            }
            out->cells.push_back(std::move(field));
        }
        return out;
    }
    out->kind = QbValueKind::kArray;
    Array* array = cell.array();
    out->element_kind = element_kind_of(array);
    const uint32_t count = array ? array->extent() : 0;
    out->cells.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        out->cells.push_back(freeze_cell(out->element_kind, array->cell_at(i), depth));
    }
    return out;
}

// A global's container where its way leads now (none: it is gone).
struct Place {
    QbValueKind kind = QbValueKind::kNone;
    std::optional<Cell> cell;
};
Place look_up(const Held& held)
{
    const SymbolTableEntry* symbol = find_symbol(held.global);
    if (!symbol || !is_container(symbol->type())) {
        return {};
    }
    Place at{.kind = symbol->type(), .cell = symbol->value()};
    for (const uint32_t step : held.way) {
        if (is_structure(at.kind)) {
            Struct* structure = at.cell->structure();
            Component* component = structure ? structure->step_to_entry(nullptr) : nullptr;
            for (uint32_t i = 0; component && i < step; ++i) {
                component = structure->step_to_entry(component);
            }
            if (!component) {
                return {};
            }
            at = {.kind = value_kind(*component), .cell = component->value};
        } else {
            Array* array = at.cell->array();
            if (!array || step >= array->extent()) {
                return {};
            }
            at = {.kind = array->kind_tag(), .cell = array->cell_at(step)};
        }
        if (!is_container(at.kind)) {
            return {};
        }
    }
    return at;
}

std::shared_ptr<const Frozen> held_copy_of(const Held& held)
{
    if (held.copy) {
        return held.copy;
    }
    const Place at = look_up(held);
    return at.cell ? freeze(at.kind, *at.cell, 0) : nullptr;
}

const Held* held_of(JSValueConst value)
{
    return static_cast<const Held*>(JS_GetOpaque(value, engine().held_class));
}

// The object that stands for a container: {type, elementType} its own, members / elements its class's (make_held_class).
JSValue held_to_js(JSContext* c, Held held)
{
    const bool copy = held.global == 0;
    if (copy && !held.copy) {
        return JS_ThrowRangeError(c, "QB value too deep for the TypeScript bridge, or its global is gone");
    }
    const bool structure = is_structure(copy ? held.copy->kind : held.kind);
    const QbValueKind element_kind = copy ? held.copy->element_kind : held.element_kind;
    const JSValue object =
        JS_NewObjectProtoClass(c, copy ? engine().held_copy : engine().held_global, engine().held_class);
    if (JS_IsException(object)) {
        return object;
    }
    set(c, object, keys().type,
        JS_NewUint32(c, static_cast<uint32_t>(structure ? QbValueKind::kStruct : QbValueKind::kArray)));
    if (!structure) {
        set(c, object, keys().element_type, JS_NewUint32(c, static_cast<uint32_t>(element_kind)));
    }
    JS_SetOpaque(object, std::make_unique<Held>(std::move(held)).release());
    return object;
}

JSValue held_copy_to_js(JSContext* c, std::shared_ptr<const Frozen> copy)
{
    Held held;
    held.copy = std::move(copy);
    return held_to_js(c, std::move(held));
}

// A global's container `cell`, `way` from global `name`.
JSValue held_global_to_js(JSContext* c, uint32_t name, std::vector<uint32_t> way, QbValueKind kind, const Cell& cell)
{
    Held held;
    held.global = name;
    held.way = std::move(way);
    held.kind = kind;
    held.element_kind = is_structure(kind) ? QbValueKind::kNone : element_kind_of(cell.array());
    return held_to_js(c, std::move(held));
}

JSValue script_body_to_js(JSContext* c, std::span<const uint8_t> code);

JSValue frozen_to_js(JSContext* c, const FrozenCell& cell)
{
    switch (cell.kind) {
    case QbValueKind::kInteger:
    case QbValueKind::kFloat:
    case QbValueKind::kName:
        return scalar(c, static_cast<uint32_t>(cell.kind), cell.words[0]);
    case QbValueKind::kString:
    case QbValueKind::kInlineText:
        return text_value(c, static_cast<uint32_t>(cell.kind), cell.text.c_str());
    case QbValueKind::kPair:
    case QbValueKind::kVector: {
        const auto xyz = std::bit_cast<std::array<float, 3>>(cell.words);
        return coordinates_value(c, static_cast<uint32_t>(cell.kind),
                                 std::span(xyz).first(cell.kind == QbValueKind::kPair ? 2 : 3));
    }
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        return held_copy_to_js(c, cell.inner);
    case QbValueKind::kScriptBody:
        return script_body_to_js(c, std::span(reinterpret_cast<const uint8_t*>(cell.text.data()), cell.text.size()));
    default:
        return JS_ThrowTypeError(c, "QB value kind %u can't cross to TypeScript", static_cast<unsigned>(cell.kind));
    }
}

JSValue field_to_js(JSContext* c, uint32_t name, JSValue value)
{
    const JSValue field = JS_NewArray(c);
    JS_SetPropertyUint32(c, field, 0, JS_NewUint32(c, name));
    JS_SetPropertyUint32(c, field, 1, value);
    return field;
}

JSValue cell_to_js(JSContext* c, QbValueKind kind, const Cell& cell, size_t depth);

// A list being made: each value added, until one is a fault (then its exception is the list's).
class ListMaker {
public:
    ListMaker(JSContext* context, bool fields) : context_(context), fields_(fields), list_(JS_NewArray(context)) {}

    [[nodiscard]] uint32_t count() const { return count_; }
    bool add(uint32_t name, JSValue value)
    {
        if (JS_IsException(value)) {
            JS_FreeValue(context_, list_);
            list_ = value;
            return false;
        }
        JS_SetPropertyUint32(context_, list_, count_++, fields_ ? field_to_js(context_, name, value) : value);
        return true;
    }
    [[nodiscard]] JSValue list() const { return list_; }

private:
    JSContext* context_;
    bool fields_;
    uint32_t count_ = 0;
    JSValue list_;
};

// One level of a held container: its members' list or its elements, the containers among them held in their turn.
JSValue open_held(JSContext* c, const Held& held, bool structure)
{
    ListMaker out(c, structure);
    if (held.copy) {
        for (const FrozenCell& cell : held.copy->cells) {
            if (!out.add(cell.name, frozen_to_js(c, cell))) {
                break;
            }
        }
        return out.list();
    }
    const Place at = look_up(held);
    if (!at.cell || is_structure(at.kind) != structure) {
        out.add(0, JS_ThrowTypeError(c, "a global's structure or array is gone while a script reads it"));
        return out.list();
    }
    // (a container inside: the global's too, one step further)
    const auto inner = [&](QbValueKind kind, const Cell& cell) {
        if (!is_container(kind)) {
            return cell_to_js(c, kind, cell, 0);
        }
        std::vector<uint32_t> way = held.way;
        way.push_back(out.count());
        return held_global_to_js(c, held.global, std::move(way), kind, cell);
    };
    if (structure) {
        Struct* from = at.cell->structure();
        for (Component* component = from ? from->step_to_entry(nullptr) : nullptr; component;
             component = from->step_to_entry(component)) {
            const JSValue value = value_kind(*component) == QbValueKind::kScriptBody
                                      ? script_body_to_js(c, script_code_of(*component))
                                      : inner(value_kind(*component), component->value);
            if (!out.add(component->name, value)) {
                break;
            }
        }
        return out.list();
    }
    Array* array = at.cell->array();
    for (uint32_t i = 0; array && i < array->extent(); ++i) {
        if (!out.add(0, inner(array->kind_tag(), array->cell_at(i)))) {
            break;
        }
    }
    return out.list();
}

// members / elements, first read: made, and the object's own from then on.
JSValue read_held(JSContext* c, JSValueConst self, bool structure)
{
    const Held* held = held_of(self);
    if (!held) {
        return JS_UNDEFINED;
    }
    const JSValue list = open_held(c, *held, structure);
    if (!JS_IsException(list)) {
        JS_DefinePropertyValue(c, self, structure ? keys().members : keys().elements, JS_DupValue(c, list),
                               JS_PROP_C_W_E);
    }
    return list;
}
JSValue read_members(JSContext* c, JSValueConst self) { return read_held(c, self, true); }
JSValue read_elements(JSContext* c, JSValueConst self) { return read_held(c, self, false); }

void let_go_of_held(JSRuntime* /*runtime*/, JSValueConst value)
{
    const std::unique_ptr<const Held> held(held_of(value));
}

// The class, its prototypes (held: 1 a copy, 2 a global's) and the conversions' property names.
void make_held_class(Engine& e)
{
    JSContext* c = e.context;
    e.keys = {.type = JS_NewAtom(c, "type"),
              .bits = JS_NewAtom(c, "bits"),
              .bytes = JS_NewAtom(c, "bytes"),
              .coordinates = JS_NewAtom(c, "coordinates"),
              .members = JS_NewAtom(c, "members"),
              .elements = JS_NewAtom(c, "elements"),
              .element_type = JS_NewAtom(c, "elementType"),
              .target = JS_NewAtom(c, "target"),
              .length = JS_NewAtom(c, "length")};
    JS_NewClassID(e.runtime, &e.held_class);
    JSClassDef definition{};
    definition.class_name = "QbContainer";
    definition.finalizer = let_go_of_held;
    JS_NewClass(e.runtime, e.held_class, &definition);
    const auto prototype = [&](uint32_t held) {
        const JSValue made = JS_NewObject(c);
        set(c, made, "held", JS_NewUint32(c, held));
        const auto getter = [&](JSAtom key, JSValue (*read)(JSContext*, JSValueConst)) {
            JSCFunctionType function{};
            function.getter = read;
            JS_DefinePropertyGetSet(c, made, key,
                                    JS_NewCFunction2(c, function.generic, "read", 0, JS_CFUNC_getter, 0),
                                    JS_UNDEFINED, JS_PROP_CONFIGURABLE);
        };
        getter(e.keys.members, read_members);
        getter(e.keys.elements, read_elements);
        return made;
    };
    e.held_copy = prototype(1);
    e.held_global = prototype(2);
}

// --- back into the game's heaps

bool set_coordinates(Cell& cell, QbValueKind kind, const std::array<float, 3>& xyz, std::string& error)
{
    if (kind == QbValueKind::kPair) {
        Pair* pair = new_pair();
        pair = pair ? new (pair) script::Pair : nullptr;
        if (!pair) {
            error = "no memory for a pair";
            return false;
        }
        pair->x() = xyz[0];
        pair->y() = xyz[1];
        cell.set_pair(pair);
        return true;
    }
    Vector* vector = alloc_script_vector();
    vector = vector ? new (vector) script::Vector : nullptr;
    if (!vector) {
        error = "no memory for a vector";
        return false;
    }
    vector->x() = xyz[0];
    vector->y() = xyz[1];
    vector->z() = xyz[2];
    cell.set_vector(vector);
    return true;
}

bool set_script_body(Component& component, std::span<const uint8_t> from, std::string& error)
{
    if (from.empty() || from.size() > 0xFFFFU) {
        error = "a script value's body is empty or too long";
        return false;
    }
    memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
    auto* block = static_cast<uint8_t*>(memory::alloc_block(static_cast<uint32_t>(from.size())));
    memory::leave_heap_scope();
    const std::span<uint8_t> code(block, from.size());
    std::ranges::copy(from, code.begin());
    note_code_block(code);
    set_value_kind(component, QbValueKind::kScriptBody);
    component.unknown2 = static_cast<uint16_t>(from.size());
    component.value.set_code(block);
    return true;
}

bool thaw(const std::shared_ptr<const Frozen>& frozen, QbValueKind& kind, Cell& cell, std::string& error);

bool thaw_cell(const FrozenCell& from, QbValueKind& kind, Cell& cell, std::string& error)
{
    kind = from.kind;
    switch (from.kind) {
    case QbValueKind::kInteger:
    case QbValueKind::kFloat:
    case QbValueKind::kName:
        cell.set_word(from.words[0]);
        return true;
    case QbValueKind::kString:
    case QbValueKind::kInlineText:
        cell.set_text(spawn_text(from.text.c_str()));
        return true;
    case QbValueKind::kPair:
    case QbValueKind::kVector:
        return set_coordinates(cell, from.kind, std::bit_cast<std::array<float, 3>>(from.words), error);
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        return thaw(from.inner, kind, cell, error);
    default:
        error = "value of type " + std::to_string(static_cast<uint32_t>(from.kind)) + " can't cross from TypeScript";
        return false;
    }
}

// A held container as a structure or array of the game's, the caller's (false: `error` says why).
bool thaw(const std::shared_ptr<const Frozen>& frozen, QbValueKind& kind, Cell& cell, std::string& error)
{
    if (!frozen) {
        error = "value too deep, or its global is gone";
        return false;
    }
    kind = frozen->kind;
    if (frozen->kind == QbValueKind::kArray) {
        memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
        Array* array = script::new_array();
        if (!frozen->cells.empty()) {
            array->configure_size_kind(static_cast<uint32_t>(frozen->cells.size()), frozen->element_kind);
        }
        memory::leave_heap_scope();
        cell.set_array(array);
        uint32_t i = 0;
        for (const FrozenCell& from : frozen->cells) {
            QbValueKind element_kind = QbValueKind::kNone;
            Cell element;
            if (!thaw_cell(from, element_kind, element, error)) {
                return false;
            }
            array->set_cell(i++, element);
        }
        return true;
    }
    Struct* structure = script::new_struct();
    cell.set_structure(structure);
    for (const FrozenCell& from : frozen->cells) {
        gsl::owner<Component*> component = new_component();
        component->name = from.name;
        bool ok = false;
        if (from.kind == QbValueKind::kScriptBody) {
            ok = set_script_body(
                *component, std::span(reinterpret_cast<const uint8_t*>(from.text.data()), from.text.size()), error);
        } else {
            QbValueKind field_kind = QbValueKind::kNone;
            ok = thaw_cell(from, field_kind, component->value, error);
            set_value_kind(*component, field_kind);
        }
        if (!ok) {
            release_component(component);
            free_component(component);
            return false;
        }
        structure->attach_module(component);
    }
    return true;
}

// Whether a name stands for a global structure (through names that stand for others, as values.js lookup follows them).
bool names_structure(uint32_t name)
{
    for (size_t i = 0; i < kMaxDepth; ++i) {
        const SymbolTableEntry* symbol = find_symbol(name);
        if (!symbol) {
            return false;
        }
        if (symbol->type() != QbValueKind::kName) {
            return is_structure(symbol->type());
        }
        name = symbol->value().word();
    }
    return false;
}

// A value kind and its cell as a value object (JS_EXCEPTION for a kind no script value has); a container as a copy of
// its own, held.
JSValue cell_to_js(JSContext* c, QbValueKind kind, const Cell& cell, size_t depth)
{
    if (depth > kMaxDepth) {
        return JS_ThrowRangeError(c, "QB value too deep for the TypeScript bridge");
    }
    switch (kind) {
    case QbValueKind::kInteger:
    case QbValueKind::kFloat:
    case QbValueKind::kName:
        return scalar(c, static_cast<uint32_t>(kind), cell.word());
    case QbValueKind::kString:
    case QbValueKind::kInlineText:
        return text_value(c, static_cast<uint32_t>(kind), cell.text());
    case QbValueKind::kPair: {
        const Pair* pair = cell.pair();
        const std::array<float, 2> xy{pair ? pair->x() : 0.0F, pair ? pair->y() : 0.0F};
        return coordinates_value(c, 5, xy);
    }
    case QbValueKind::kVector: {
        const Vector* vector = cell.vector();
        const std::array<float, 3> xyz{vector ? vector->x() : 0.0F, vector ? vector->y() : 0.0F,
                                       vector ? vector->z() : 0.0F};
        return coordinates_value(c, 6, xyz);
    }
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        return held_copy_to_js(c, freeze(kind, cell, depth));
    default:
        return JS_ThrowTypeError(c, "QB value kind %u can't cross to TypeScript", static_cast<unsigned>(kind));
    }
}

// A structure's script (`script name ... endscript` in it - append_script; a TypeScript one's body names its function,
// runtime.js inline) as {type: 7, bytes}: its code, `unknown2` bytes.
JSValue script_body_to_js(JSContext* c, std::span<const uint8_t> code)
{
    const JSValue object = JS_NewObject(c);
    set(c, object, keys().type, JS_NewUint32(c, static_cast<uint32_t>(QbValueKind::kScriptBody)));
    const JSValue bytes = JS_NewArray(c);
    uint32_t i = 0;
    for (const uint8_t byte : code) {
        JS_SetPropertyUint32(c, bytes, i++, JS_NewUint32(c, byte));
    }
    set(c, object, keys().bytes, bytes);
    return object;
}

// A script value's code made a structure's script component (as append_script makes one).
bool js_to_script_body(JSContext* c, JSValueConst value, Component& component, std::string& error)
{
    const JSValue bytes = get(c, value, keys().bytes);
    std::vector<uint8_t> code(length_of(c, bytes));
    for (uint32_t i = 0; i < code.size(); ++i) {
        const JSValue byte = JS_GetPropertyUint32(c, bytes, i);
        code[i] = static_cast<uint8_t>(to_u32(c, byte));
        JS_FreeValue(c, byte);
    }
    JS_FreeValue(c, bytes);
    return set_script_body(component, code, error);
}

JSValue list_to_js(JSContext* c, Struct* structure, size_t depth)
{
    const JSValue list = JS_NewArray(c);
    uint32_t i = 0;
    for (Component* component = structure ? structure->step_to_entry(nullptr) : nullptr; component;
         component = structure->step_to_entry(component)) {
        const JSValue value = value_kind(*component) == QbValueKind::kScriptBody
                                  ? script_body_to_js(c, script_code_of(*component))
                                  : cell_to_js(c, value_kind(*component), component->value, depth);
        if (JS_IsException(value)) {
            JS_FreeValue(c, list);
            return value;
        }
        JS_SetPropertyUint32(c, list, i++, field_to_js(c, component->name, value));
    }
    return list;
}

bool list_to_struct(JSContext* c, JSValueConst list, Struct* dest, size_t depth, std::string& error);

std::string bytes_of(JSContext* c, JSValueConst value)
{
    const JSValue bytes = get(c, value, keys().bytes);
    std::string text;
    const uint32_t count = length_of(c, bytes);
    text.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const JSValue byte = JS_GetPropertyUint32(c, bytes, i);
        text.push_back(static_cast<char>(to_u32(c, byte)));
        JS_FreeValue(c, byte);
    }
    JS_FreeValue(c, bytes);
    return text;
}

std::array<float, 3> coordinates_of(JSContext* c, JSValueConst value)
{
    std::array<float, 3> out{};
    const JSValue words = get(c, value, keys().coordinates);
    for (uint32_t i = 0; i < std::min<uint32_t>(3, length_of(c, words)); ++i) {
        const JSValue word = JS_GetPropertyUint32(c, words, i);
        out.at(i) = std::bit_cast<float>(to_u32(c, word));
        JS_FreeValue(c, word);
    }
    JS_FreeValue(c, words);
    return out;
}

// A value object as a kind and a cell the caller takes over (false: `error` says why).
bool js_to_cell(JSContext* c, JSValueConst value, QbValueKind& kind, Cell& cell, size_t depth, std::string& error);

bool js_to_array(JSContext* c, JSValueConst value, Array*& out, size_t depth, std::string& error)
{
    const auto element_type = static_cast<QbValueKind>(u32_at(c, value, keys().element_type));
    const JSValue elements = get(c, value, keys().elements);
    const uint32_t count = length_of(c, elements);
    memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
    out = script::new_array();
    if (count != 0) {
        out->configure_size_kind(count, element_type);
    }
    memory::leave_heap_scope();
    bool ok = true;
    for (uint32_t i = 0; ok && i < count; ++i) {
        const JSValue element = JS_GetPropertyUint32(c, elements, i);
        QbValueKind kind = QbValueKind::kNone;
        Cell cell;
        ok = js_to_cell(c, element, kind, cell, depth + 1, error);
        JS_FreeValue(c, element);
        if (ok && kind != element_type) {
            error = "array element of another type";
            ok = false;
        }
        if (ok) {
            out->set_cell(i, cell);
        }
    }
    JS_FreeValue(c, elements);
    return ok;
}

bool js_to_cell(JSContext* c, JSValueConst value, QbValueKind& kind, Cell& cell, size_t depth, std::string& error)
{
    if (depth > kMaxDepth) {
        error = "value too deep";
        return false;
    }
    if (const Held* held = held_of(value)) {
        return thaw(held_copy_of(*held), kind, cell, error);
    }
    const uint32_t type = u32_at(c, value, keys().type);
    switch (type) {
    case 1:
    case 2:
    case 13:
        kind = static_cast<QbValueKind>(type);
        cell.set_word(u32_at(c, value, keys().bits));
        return true;
    case 3:
    case 4:
        kind = type == 3 ? QbValueKind::kString : QbValueKind::kInlineText;
        cell.set_text(spawn_text(bytes_of(c, value).c_str()));
        return true;
    case 5: {
        kind = QbValueKind::kPair;
        return set_coordinates(cell, kind, coordinates_of(c, value), error);
    }
    case 6: {
        kind = QbValueKind::kVector;
        return set_coordinates(cell, kind, coordinates_of(c, value), error);
    }
    case 10:
    case 20: {
        kind = QbValueKind::kStruct;
        const JSValue source = type == 20 ? get(c, value, keys().target) : JS_DupValue(c, value);
        if (const Held* held = held_of(source)) {
            const bool made = thaw(held_copy_of(*held), kind, cell, error);
            JS_FreeValue(c, source);
            return made;
        }
        const JSValue members = get(c, source, keys().members);
        Struct* structure = script::new_struct();
        const bool ok = list_to_struct(c, members, structure, depth + 1, error);
        JS_FreeValue(c, members);
        JS_FreeValue(c, source);
        cell.set_structure(structure);
        return ok;
    }
    case 12:
    case 21: {
        kind = QbValueKind::kArray;
        const JSValue source = type == 21 ? get(c, value, keys().target) : JS_DupValue(c, value);
        if (const Held* held = held_of(source)) {
            const bool made = thaw(held_copy_of(*held), kind, cell, error);
            JS_FreeValue(c, source);
            return made;
        }
        Array* array = nullptr;
        const bool ok = js_to_array(c, source, array, depth, error);
        JS_FreeValue(c, source);
        cell.set_array(array);
        return ok;
    }
    default:
        error = "value of type " + std::to_string(type) + " can't cross from TypeScript";
        return false;
    }
}

// The list's fields appended to `dest` in order (the list is merged already: nothing replaces anything).
bool list_to_struct(JSContext* c, JSValueConst list, Struct* dest, size_t depth, std::string& error)
{
    const uint32_t count = length_of(c, list);
    for (uint32_t i = 0; i < count; ++i) {
        const JSValue field = JS_GetPropertyUint32(c, list, i);
        const JSValue name = JS_GetPropertyUint32(c, field, 0);
        const JSValue value = JS_GetPropertyUint32(c, field, 1);
        gsl::owner<Component*> component = new_component();
        component->name = to_u32(c, name);
        bool ok = false;
        if (u32_at(c, value, keys().type) == static_cast<uint32_t>(QbValueKind::kScriptBody)) {
            ok = js_to_script_body(c, value, *component, error);
        } else {
            QbValueKind kind = QbValueKind::kNone;
            ok = js_to_cell(c, value, kind, component->value, depth, error);
            set_value_kind(*component, kind);
        }
        JS_FreeValue(c, value);
        JS_FreeValue(c, name);
        JS_FreeValue(c, field);
        if (!ok) {
            release_component(component);
            free_component(component);
            return false;
        }
        dest->attach_module(component);
    }
    return true;
}

std::string exception_text(JSContext* c)
{
    const JSValue exception = JS_GetException(c);
    std::string text;
    if (const char* message = JS_ToCString(c, exception)) {
        text = message;
        JS_FreeCString(c, message);
    }
    if (JS_IsObject(exception)) {
        const JSValue stack = get(c, exception, "stack");
        if (const char* where = JS_IsUndefined(stack) ? nullptr : JS_ToCString(c, stack)) {
            text += " | ";
            text += where;
            JS_FreeCString(c, where);
        }
        JS_FreeValue(c, stack);
    }
    JS_FreeValue(c, exception);
    return text;
}

// --- natives (globalThis.__qbGame) ------------------------------------------------------------------------------------

JSValue throw_error(JSContext* c, const std::string& error) { return JS_ThrowTypeError(c, "%s", error.c_str()); }

// symbol(n): the global's value, a callable's descriptor, or undefined (values.js follows names standing for others).
JSValue native_symbol(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    ++profile().symbols;
    const Timer timer(profile().symbol_ns);
    const uint32_t name = to_u32(c, argv[0]);
    const SymbolTableEntry* symbol = find_symbol(name);
    if (!symbol) {
        return JS_UNDEFINED;
    }
    const QbValueKind kind = symbol->type();
    if (kind == QbValueKind::kScriptBody || kind == QbValueKind::kNativeFunc || kind == QbValueKind::kNativeMethod) {
        const JSValue callable = JS_NewObject(c);
        set(c, callable, "kind", JS_NewString(c, "callable"));
        set(c, callable, "type", JS_NewUint32(c, static_cast<uint32_t>(kind)));
        set(c, callable, "name", JS_NewUint32(c, name));
        return callable;
    }
    if (is_container(kind)) {
        return held_global_to_js(c, name, {}, kind, symbol->value());
    }
    return cell_to_js(c, kind, symbol->value(), 0);
}

// find(list, n): the last value named n in a parameter list, undefined when there is none - or null when an unnamed
// name in the list stands for a structure (a global's), whose members count as the list's: values.js looks then.
JSValue native_find(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const uint32_t name = to_u32(c, argv[1]);
    const uint32_t count = length_of(c, argv[0]);
    JSValue found = JS_UNDEFINED;
    for (uint32_t i = 0; i < count; ++i) {
        const JSValue field = JS_GetPropertyUint32(c, argv[0], i);
        const uint32_t field_name = u32_in(c, field, 0);
        bool stands_for = false;
        if (field_name == name) {
            JS_FreeValue(c, found);
            found = JS_GetPropertyUint32(c, field, 1);
        } else if (field_name == 0) {
            const JSValue value = JS_GetPropertyUint32(c, field, 1);
            stands_for = u32_at(c, value, keys().type) == static_cast<uint32_t>(QbValueKind::kName) &&
                         names_structure(u32_at(c, value, keys().bits));
            JS_FreeValue(c, value);
        }
        JS_FreeValue(c, field);
        if (stands_for) {
            JS_FreeValue(c, found);
            return JS_NULL;
        }
    }
    return found;
}

// What a field is replaced by in a list: a value of its name and kind (an integer and a float are one kind; an unnamed
// name only by the same name).
struct FieldKey {
    uint32_t name = 0, kind = 0, flag = 0;
    bool operator==(const FieldKey&) const = default;
};
FieldKey field_key(JSContext* c, JSValueConst field)
{
    const JSValue value = JS_GetPropertyUint32(c, field, 1);
    FieldKey key{.name = u32_in(c, field, 0), .kind = u32_at(c, value, keys().type)};
    if (key.kind == static_cast<uint32_t>(QbValueKind::kFloat)) {
        key.kind = static_cast<uint32_t>(QbValueKind::kInteger);
    } else if (key.name == 0 && key.kind == static_cast<uint32_t>(QbValueKind::kName)) {
        key.flag = u32_at(c, value, keys().bits);
    }
    JS_FreeValue(c, value);
    return key;
}

// put(list, field): the field added last, what it replaces taken out, as a structure's append does it.
JSValue native_put(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const FieldKey added = field_key(c, argv[1]);
    const uint32_t count = length_of(c, argv[0]);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const JSValue field = JS_GetPropertyUint32(c, argv[0], i);
        const bool replaced = u32_in(c, field, 0) == added.name && field_key(c, field) == added;
        if (replaced || kept == i) {
            JS_FreeValue(c, field);
        } else {
            JS_SetPropertyUint32(c, argv[0], kept, field);
        }
        kept += replaced ? 0 : 1;
    }
    JS_SetPropertyUint32(c, argv[0], kept, JS_DupValue(c, argv[1]));
    if (kept + 1 < count) {
        JS_SetProperty(c, argv[0], keys().length, JS_NewUint32(c, kept + 1));
    }
    return JS_UNDEFINED;
}

// hold(container): a copy of a container the game holds, as a value of its own (a global's as it is now).
JSValue native_hold(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const Held* held = held_of(argv[0]);
    if (!held) {
        return throw_error(c, "not a container the game holds");
    }
    return held_copy_to_js(c, held_copy_of(*held));
}

JSValue native_symbol_kind(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const SymbolTableEntry* symbol = resolve_symbol(to_u32(c, argv[0]));
    if (symbol && symbol->type() == QbValueKind::kNativeFunc) {
        return JS_NewString(c, "function");
    }
    if (symbol && symbol->type() == QbValueKind::kNativeMethod) {
        return JS_NewString(c, "method");
    }
    return JS_UNDEFINED;
}

// callFunction(n, args): a C function in an expression (push_name): called with the arguments, the running script's
// record its context; its result, its outputs dropped.
JSValue native_call_function(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const SymbolTableEntry* symbol = resolve_symbol(to_u32(c, argv[0]));
    if (!symbol || symbol->type() != QbValueKind::kNativeFunc) {
        return JS_NewBool(c, false);
    }
    gsl::owner<Struct*> params = script::new_struct();
    std::string error;
    if (!list_to_struct(c, argv[1], params, 0, error)) {
        params->get_clear();
        delete_struct(params);
        return throw_error(c, error);
    }
    const auto routine = symbol->value().function();
    trace_hooks::note_command(get_running_script(), trace_hooks::CommandKind::kExpression, symbol->name_value(), 0,
                              params); // (the simulation trace: trace_hooks.h)
    // (the script check answers for it: script_check.h)
    const std::optional<bool> stubbed = check::command(get_running_script(), symbol->name_value(), 0, params);
    const bool result = stubbed ? *stubbed : routine(params, Context(get_running_script()));
    params->get_clear();
    delete_struct(params);
    return JS_NewBool(c, result);
}

// defineScript(n, id): script n's symbol, a body of one kTsBody token naming its definition `id` (runtime.js: each
// definition has its own, so the symbol table alone says which runs - a temporary load undone puts the older back),
// as the loader defines a .qb file's scripts. (What the engine asks of a script without running it - its trigger data
// - is its file's data: declared_calls.h, TriggerData below.)
JSValue native_define_script(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    Engine& e = engine();
    const uint32_t name = to_u32(c, argv[0]);
    const uint32_t id = to_u32(c, argv[1]);
    // 01 (the defaults' empty line), 4A <id>, 01, 24 (the end)
    const std::array<uint8_t, 8> body{0x01,
                                      token_byte(QbToken::kTsBody),
                                      static_cast<uint8_t>(id),
                                      static_cast<uint8_t>(id >> 8U),
                                      static_cast<uint8_t>(id >> 16U),
                                      static_cast<uint8_t>(id >> 24U),
                                      0x01,
                                      token_byte(QbToken::kScriptEnd)};
    SymbolTableEntry* existing = find_symbol(name);
    if (existing && definition_held(name)) { // NOT ORIGINAL (round CAREERCAS2): the career's script stays
        note_definition_held(name, e.loading_file.c_str());
        return JS_UNDEFINED;
    }
    if (existing) {
        replace_symbol_for_definition(existing, e.loading_temporary);
    }
    SymbolTableEntry* symbol = define_script_symbol(body, checksums::Name{name},
                                                    calculate_script_checksum(Tokens(body)), e.loading_file.c_str());
    if (!existing && e.loading_temporary) {
        remove_symbol_later(symbol);
    }
    return JS_UNDEFINED;
}

// Global `name`'s symbol, its value `cell` (taken over), as parse_symbol_definition makes a .qb file's - of the file
// being loaded.
void define_global(uint32_t name, QbValueKind kind, Cell& cell)
{
    Engine& e = engine();
    SymbolTableEntry* existing = find_symbol(name);
    if (existing && definition_held(name)) { // NOT ORIGINAL (round CAREERCAS2): a career's set holds it - the value let go
        gsl::owner<Component*> dropped = new_component();
        dropped->value = cell;
        cell.clear();
        set_value_kind(*dropped, kind);
        release_component(dropped);
        free_component(dropped);
        note_definition_held(name, e.loading_file.c_str());
        return;
    }
    if (existing) {
        replace_symbol_for_definition(existing, e.loading_temporary);
    }
    SymbolTableEntry* symbol = create_symbol(name);
    symbol->set_unknown8(checksums::hash_from_text(e.loading_file.c_str()));
    symbol->set_type(kind);
    symbol->value() = cell;
    cell.clear();
    if (!existing && e.loading_temporary) {
        remove_symbol_later(symbol);
    }
}

// defineGlobal(n, value): its symbol (a module with its globals in it - the game's modules have theirs in their data
// file: load_data).
JSValue native_define_global(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const uint32_t name = to_u32(c, argv[0]);
    gsl::owner<Component*> value = new_component();
    QbValueKind kind = QbValueKind::kNone;
    std::string error;
    if (!js_to_cell(c, argv[1], kind, value->value, 0, error)) {
        set_value_kind(*value, kind);
        release_component(value);
        free_component(value);
        return throw_error(c, error);
    }
    define_global(name, kind, value->value);
    free_component(value);
    return JS_UNDEFINED;
}

// draw(range, stream): the game's random generator (maths::rnd, or its side stream).
JSValue native_draw(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const auto range = static_cast<int>(to_u32(c, argv[0]));
    const int pick = to_u32(c, argv[1]) == 0 ? maths::rnd(range) : maths::roll_side_stream(range);
    return JS_NewUint32(c, static_cast<uint32_t>(pick));
}

// storedChoice(opcode, site, count): a RandomNoRepeat (0x40) / RandomPermute (0x41) choice by the game's own stored
// random state (token_reader.cpp pick_stored_random) - the pool QB's Randoms use: an entry is the running record's or
// left without an owner (a record gone), at most so many kept, the oldest dropped. QB finds an entry by its Random's
// table of jumps; a TypeScript site by a byte of its own, one per site text (module, script, site), kept for good.
std::unordered_map<std::string, std::unique_ptr<uint8_t>>& stored_keys()
{
    static std::unordered_map<std::string, std::unique_ptr<uint8_t>> keys;
    return keys;
}
// registerNames([checksum, name, ...]): a standalone module's file's checksum names, as the .qb loader registers them
// (the game's table - when its debug names are on - and ours, kept for the level editor and the console).
JSValue native_register_names(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    const uint32_t count = length_of(c, argv[0]);
    for (uint32_t i = 0; i + 1 < count; i += 2) {
        const JSValue number = JS_GetPropertyUint32(c, argv[0], i);
        const JSValue text = JS_GetPropertyUint32(c, argv[0], i + 1);
        const uint32_t checksum = to_u32(c, number);
        if (const char* name = JS_ToCString(c, text)) {
            // (as read_qb_file: into the file's checksum names when its reader wants them - a level's node array -,
            // which registers it too; else registered only)
            if (script_checksum_names_open()) {
                add_script_checksum_name(checksum, name);
            } else {
                register_name_hash(checksum, name);
            }
            note_qb_name(checksum, name);
            JS_FreeCString(c, name);
        }
        JS_FreeValue(c, number);
        JS_FreeValue(c, text);
    }
    return JS_UNDEFINED;
}

JSValue native_stored_choice(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    auto& keys = stored_keys();
    const uint32_t opcode = to_u32(c, argv[0]);
    std::string site;
    if (const char* text = JS_ToCString(c, argv[1])) {
        site = text;
        JS_FreeCString(c, text);
    }
    const uint32_t count = to_u32(c, argv[2]);
    std::unique_ptr<uint8_t>& key = keys[site];
    if (!key) {
        key = std::make_unique<uint8_t>(0);
    }
    const QbToken kind = opcode == 0x41U ? QbToken::kRandomPermute : QbToken::kRandomNoRepeat;
    return JS_NewUint32(c, pick_stored_random(key.get(), kind, count));
}

// forgetStored(source): module `source` is gone - its sites' stored randoms with it (as QB's go with their code:
// tokens.cpp forget_code_block), so a module loaded again starts afresh, as its QB would.
JSValue native_forget_stored(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    std::string source;
    if (const char* text = JS_ToCString(c, argv[0])) {
        source = std::string(text) + "|";
        JS_FreeCString(c, text);
    }
    auto& keys = stored_keys();
    for (auto it = keys.begin(); it != keys.end();) {
        if (it->first.starts_with(source)) {
            forget_stored_randoms(it->second.get(), 1);
            it = keys.erase(it);
        } else {
            ++it;
        }
    }
    return JS_UNDEFINED;
}

// decide(kind, natural, arms[, script, place]): the script check's arm for a decision (script_check.h decide_ts) -
// outside it, natural. The script and place (the check's translation passes them) make it TypeScript coverage.
JSValue native_decide(JSContext* c, JSValueConst /*self*/, int argc, JSValueConst* argv)
{
    int64_t place = -1;
    if (argc >= 5 && JS_IsNumber(argv[4])) {
        JS_ToInt64(c, &place, argv[4]);
    }
    const uint32_t script = argc >= 5 ? to_u32(c, argv[3]) : 0;
    return JS_NewUint32(c, check::decide_ts(to_u32(c, argv[0]), to_u32(c, argv[1]), to_u32(c, argv[2]), script, place));
}

// reach(script, place): a statement of the check's translation about to run (script_check.h reach_ts).
JSValue native_reach(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* argv)
{
    int64_t place = -1;
    JS_ToInt64(c, &place, argv[1]);
    if (!check::reach_ts(to_u32(c, argv[0]), place)) {
        return JS_ThrowInternalError(c, "script check: the run is over");
    }
    return JS_UNDEFINED;
}

// frame(): the game's frame count (ts_bridge.h frame_clock).
JSValue native_frame(JSContext* c, JSValueConst /*self*/, int /*argc*/, JSValueConst* /*argv*/)
{
    return JS_NewUint32(c, frame_clock());
}

void add_native(JSContext* c, JSValueConst object, const char* name, JSCFunction* function, int arity)
{
    set(c, object, name, JS_NewCFunction(c, function, name, arity));
}

bool evaluate(const char* source, size_t size, const char* filename, std::string& error)
{
    Engine& e = engine();
    JS_UpdateStackTop(e.runtime);
    e.budget = interrupt_budget();
    const JSValue result = JS_Eval(e.context, source, size, filename, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) {
        error = exception_text(e.context);
        return false;
    }
    JS_FreeValue(e.context, result);
    return true;
}

bool start_engine()
{
    Engine& e = engine();
    e.runtime = JS_NewRuntime();
    if (!e.runtime) {
        return false;
    }
    JS_SetMemoryLimit(e.runtime, kMemoryLimit);
    JS_SetMaxStackSize(e.runtime, kStackLimit);
    JS_SetInterruptHandler(
        e.runtime,
        [](JSRuntime* /*runtime*/, void* opaque) -> int {
            auto& self = *static_cast<Engine*>(opaque);
            if (self.budget == 0 || check::ended()) {
                return 1;
            }
            --self.budget;
            return 0;
        },
        &e);
    e.context = JS_NewContext(e.runtime);
    if (!e.context) {
        return false;
    }
    JSContext* c = e.context;
    declared_calls::set_source(&trigger_source()); // (the TypeScript scripts' trigger data: their files' - load_data)
    make_held_class(e);
    const JSValue global = JS_GetGlobalObject(c);
    const JSValue game = JS_NewObject(c);
    add_native(c, game, "symbol", native_symbol, 1);
    add_native(c, game, "find", native_find, 2);
    add_native(c, game, "put", native_put, 2);
    add_native(c, game, "hold", native_hold, 1);
    add_native(c, game, "symbolKind", native_symbol_kind, 1);
    add_native(c, game, "callFunction", native_call_function, 2);
    add_native(c, game, "defineScript", native_define_script, 2);
    add_native(c, game, "defineGlobal", native_define_global, 2);
    add_native(c, game, "draw", native_draw, 2);
    add_native(c, game, "frame", native_frame, 0);
    add_native(c, game, "decide", native_decide, 5);
    add_native(c, game, "reach", native_reach, 2);
    add_native(c, game, "registerNames", native_register_names, 1);
    add_native(c, game, "storedChoice", native_stored_choice, 3);
    add_native(c, game, "forgetStored", native_forget_stored, 1);
    set(c, game, "recording", JS_NewBool(c, e.recording));
    set(c, global, "__qbGame", game);
    JS_FreeValue(c, global);
    struct Source {
        const unsigned char* bytes;
        size_t size;
        const char* name;
    };
    const std::array<Source, 5> sources{{{k_numeric_js, sizeof(k_numeric_js) - 1, "numeric.js"},
                                         {k_random_js, sizeof(k_random_js) - 1, "random.js"},
                                         {k_values_js, sizeof(k_values_js) - 1, "values.js"},
                                         {k_runtime_js, sizeof(k_runtime_js) - 1, "runtime.js"},
                                         {k_qb_ts_js, sizeof(k_qb_ts_js) - 1, "qb_ts.js"}}};
    for (const Source& source : sources) {
        std::string error;
        if (!evaluate(reinterpret_cast<const char*>(source.bytes), source.size, source.name, error)) {
            get_log("ts: %s failed to load: %s", source.name, error.c_str());
            return false;
        }
    }
    const JSValue global_again = JS_GetGlobalObject(c);
    e.qb = get(c, global_again, "qb");
    JS_FreeValue(c, global_again);
    return true;
}

// FNV-1a over a .qb file's bytes: which version of a file it is (tools/qbjs/game_scripts.ts fileHash) - an overlay's
// or a mod's version of a file has its own.
uint32_t file_hash(std::span<const uint8_t> bytes)
{
    uint32_t hash = 0x811C9DC5U;
    for (const uint8_t byte : bytes) {
        hash = (hash ^ byte) * 0x01000193U;
    }
    return hash;
}

// A cached module's first bytes: what made it - this QuickJS, this word size, from this very source.
std::string cache_header(const std::string& source)
{
    std::array<char, 96> header{};
    const auto bytes = std::span(reinterpret_cast<const uint8_t*>(source.data()), source.size());
    const int length = std::snprintf(header.data(), header.size(), "QBTS bytecode %s %zu-bit %08x %zu\n",
                                     JS_GetVersion(), sizeof(void*) * 8, file_hash(bytes), source.size());
    return {header.data(), static_cast<size_t>(std::max(length, 0))};
}

// A module run: from its bytecode cached in `cache_path` when that was compiled from this source (QuickJS reads
// bytecode far faster than it parses - a few modules are megabytes); else compiled, cached, run.
// `text` made `path`'s whole content: written beside (.part) and moved over it, so a reader never sees half of it.
void replace_file(const std::string& path, std::string_view text)
{
    const std::string partial = path + ".part";
    const fs::Written written = fs::write_text(partial, text);
    if (!written.written || !written.closed || !fs::disk().replace(partial.c_str(), path.c_str(), false)) {
        fs::disk().remove(partial.c_str());
    }
}

bool evaluate_module(const std::string& source, const std::string& name, const std::string& cache_path, bool& cached,
                     std::string& error)
{
    Engine& e = engine();
    JSContext* c = e.context;
    JS_UpdateStackTop(e.runtime);
    // (the game's budget, never the script check's lower one: a standalone level module builds megabytes of node arrays)
    e.budget = kInterruptBudget;
    const std::string header = cache_header(source);
    JSValue function = JS_UNDEFINED;
    cached = false;
    if (std::string bytes; fs::read_text(cache_path, &bytes)) {
        if (bytes.size() > header.size() && bytes.starts_with(header)) {
            // (our own file, made below from a module we installed - read as trusted bytecode)
            function = JS_ReadObject(c, reinterpret_cast<const uint8_t*>(bytes.data()) + header.size(),
                                     bytes.size() - header.size(), JS_READ_OBJ_BYTECODE);
            if (JS_IsException(function)) {
                JS_FreeValue(c, JS_GetException(c));
                function = JS_UNDEFINED;
            } else {
                cached = true;
            }
        }
    }
    if (!cached) {
        function =
            JS_Eval(c, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(function)) {
            error = exception_text(c);
            return false;
        }
        size_t size = 0;
        if (uint8_t* bytes = JS_WriteObject(c, &size, function, JS_WRITE_OBJ_BYTECODE)) {
            fs::disk().make_folders(cache_path.substr(0, cache_path.find_last_of('\\')).c_str());
            replace_file(cache_path, header + std::string(reinterpret_cast<const char*>(bytes), size));
            js_free(c, bytes);
        }
    }
    const JSValue result = JS_EvalFunction(c, function); // (takes the function)
    if (JS_IsException(result)) {
        error = exception_text(c);
        return false;
    }
    JS_FreeValue(c, result);
    return true;
}

std::unordered_map<uint32_t, LoadedFile>& loaded_files()
{
    static std::unordered_map<uint32_t, LoadedFile> files;
    return files;
}

// Who a module's definitions belong to (runtime.js loadingAs / forget): its file's checksum - a temporary load's apart,
// past the 32-bit checksums, so undoing it lets go of only what it defined.
JSValue owner_value(JSContext* c, uint32_t file_checksum, bool temporary)
{
    constexpr int64_t kTemporaryOwners = int64_t{1} << 32;
    return temporary ? JS_NewInt64(c, kTemporaryOwners + file_checksum) : JS_NewUint32(c, file_checksum);
}

// A translated text ({"$tr": token} in a data file): the language's table's, else English's (as qb_ts.js tr) - its
// characters as bytes.
std::optional<std::string> translated_text(std::string_view token)
{
    JSContext* context = engine().context;
    const JSValue global = JS_GetGlobalObject(context);
    const std::string key(token);
    std::optional<std::string> found;
    for (const char* table_name : {"qbText", "qbTextEnglish"}) {
        const JSValue table = get(context, global, table_name);
        if (JS_IsObject(table)) {
            const JSValue text = JS_GetPropertyStr(context, table, key.c_str());
            size_t size = 0;
            if (const char* utf8 = JS_IsString(text) ? JS_ToCStringLen(context, &size, text) : nullptr) {
                found = bytes_from_utf8(std::string_view(utf8, size));
                JS_FreeCString(context, utf8);
            }
            JS_FreeValue(context, text);
        }
        JS_FreeValue(context, table);
        if (found) {
            break;
        }
    }
    JS_FreeValue(context, global);
    if (!found) {
        // (read as the token itself, as tr does - a file made against tables that were made again without its tokens;
        // the sync - thug2-level-converter-core's qbts/sync.ts - makes such a file again from its .qb. Each token once.)
        static std::unordered_set<std::string> reported;
        if (reported.insert(key).second) {
            get_log("ts: ERROR - no text for the token %s in Data\\lang\\en.json: read as the token (the file's .ts was "
                    "made against other tables - bring the scripts into step: tools/qbjs/unpack_game.ts --refresh or "
                    "make_menu_level)",
                    key.c_str());
        }
    }
    return found;
}

// A data file's script value ({"$script": key}): the code its module gave that key (qb_ts.js scriptValue) as a
// structure's script component.
bool script_value_of(std::string_view key, Component& component, std::string& error)
{
    JSContext* context = engine().context;
    const JSValue global = JS_GetGlobalObject(context);
    const JSValue helpers = get(context, global, "qbTs");
    const JSValue of = get(context, helpers, "scriptValueOf");
    std::array<JSValue, 1> args{JS_NewStringLen(context, key.data(), key.size())};
    const JSValue value = JS_Call(context, of, helpers, static_cast<int>(args.size()), args.data());
    bool made = false;
    if (JS_IsException(value)) {
        error = exception_text(context);
    } else if (!JS_IsObject(value)) {
        error = "its .ts has no scriptValue " + std::string(key);
    } else {
        made = js_to_script_body(context, value, component, error);
    }
    JS_FreeValue(context, value);
    for (const JSValue arg : args) {
        JS_FreeValue(context, arg);
    }
    JS_FreeValue(context, of);
    JS_FreeValue(context, helpers);
    JS_FreeValue(context, global);
    return made;
}

// --- trigger data (declared_calls.h) ------------------------------------------------------------------------------

// Who a definition belongs to, as a number: its file's checksum - a temporary load's apart (owner_value).
uint64_t owner_key(uint32_t file_checksum, bool temporary)
{
    constexpr uint64_t kTemporaryOwners = uint64_t{1} << 32U;
    return temporary ? kTemporaryOwners + file_checksum : file_checksum;
}

// (round FASTBOOT) The owners (owner_key) a module was run for since they were last let go of: those the runtime may
// hold anything of (what loadingAs gave them). An unload of a file none of whose loads ran a module has nothing to let
// go of - no call into the runtime and no garbage collection (the game unloads every boot script before loading it: a
// collection each, over a heap growing with them, was 0.7 s of the start-up).
std::unordered_set<uint64_t>& owners_given()
{
    static std::unordered_set<uint64_t> owners;
    return owners;
}

// The TypeScript scripts' declarations: each definition's (by the number its kTsBody names) - its file's .json
// "triggers" entry, kept as text and read when asked (a level's hundreds of them read once, at its load, by the gap
// list) - and whom it belongs to (let go of with its file: forget_file).
class TriggerData final : public declared_calls::Source {
public:
    void declare(uint64_t owner, uint32_t definition, std::string_view json)
    {
        entries_[definition] = Entry{.owner = owner, .json = std::string(json)};
    }
    void forget(uint64_t owner) { std::erase_if(entries_, [owner](const auto& entry) { return entry.second.owner == owner; }); }

    bool owns(uint32_t script) override { return definition_of(script).has_value(); }

    void for_each_call(uint32_t script, uint32_t function, level_nodes::ScriptCallCallback callback) override
    {
        Struct* declaration = read(script);
        if (!declaration) {
            return;
        }
        Struct* calls = nullptr;
        Array* list = nullptr;
        if (declaration->read_sub_struct(checksums::hash_from_text("calls"), &calls, 0) && calls &&
            calls->fetch_list(function, &list, 0) && list) {
            for (uint32_t i = 0; i < list->extent(); ++i) {
                callback(list->struct_at(i), nullptr);
            }
        }
        free_declaration(declaration);
    }

    bool keeps_editor_camera_out(uint32_t script) override
    {
        Struct* declaration = read(script);
        if (!declaration) {
            return false;
        }
        const bool keeps_out = declaration->has_bare_flag(checksums::hash_from_text("keeps_editor_camera_out"));
        free_declaration(declaration);
        return keeps_out;
    }

private:
    struct Entry {
        uint64_t owner = 0;
        std::string json;
    };
    std::unordered_map<uint32_t, Entry> entries_;

    // The definition script `script` is now, when it is a TypeScript one: the number its body's kTsBody names.
    static std::optional<uint32_t> definition_of(uint32_t script)
    {
        const SymbolTableEntry* symbol = find_symbol(script);
        if (!symbol || symbol->type() != QbValueKind::kScriptBody) {
            return std::nullopt;
        }
        ScriptStore* store = script_store();
        const uint8_t* code = store->fetch_script(script);
        if (!code) {
            return std::nullopt;
        }
        const Tokens token = skip_newline_tokens(tokens_at(code));
        std::optional<uint32_t> definition;
        if (as_token(*token) == QbToken::kTsBody) {
            definition = fetch_word32(token + 1);
        }
        store->release_script(script);
        return definition;
    }

    // Script `script`'s declaration read (none: it declares nothing - or isn't TypeScript): the caller frees it.
    Struct* read(uint32_t script)
    {
        const std::optional<uint32_t> definition = definition_of(script);
        const auto found = definition ? entries_.find(*definition) : entries_.end();
        if (found == entries_.end()) {
            return nullptr;
        }
        const DataHooks hooks{.text = translated_text, .script_value = {}, .define = {}, .declare = {}};
        QbValueKind kind = QbValueKind::kNone;
        Cell cell;
        std::string error;
        memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
        const bool made = read_value(found->second.json, hooks, kind, cell, error);
        memory::leave_heap_scope();
        if (!made || kind != QbValueKind::kStruct) {
            get_log("ts: %s's trigger data isn't a structure: %s", find_checksum_name_or_unknown(script),
                    error.c_str());
            if (made) {
                const gsl::owner<Component*> value = new_component();
                value->value = cell;
                set_value_kind(*value, kind);
                release_component(value);
                free_component(value);
            }
            return nullptr;
        }
        return cell.structure();
    }

    static void free_declaration(Struct* declaration)
    {
        declaration->get_clear();
        delete_struct(declaration);
    }
};

TriggerData& trigger_data()
{
    static TriggerData data;
    return data;
}
declared_calls::Source& trigger_source() { return trigger_data(); }

// A data file's globals defined (ts_data.h) - of the file being loaded - and its scripts' trigger data declared (each
// the definition the module just gave its name). `from`: the hash of the .qb its .ts was made from, which the data must
// have been made from too.
bool load_data(const std::string& json, uint32_t from, std::string& error)
{
    constexpr int kHex = 16;
    Engine& e = engine();
    const uint64_t owner = owner_key(checksums::hash_from_text(e.loading_file.c_str()), e.loading_temporary);
    const auto declare = [owner](uint32_t script, std::string_view text) {
        const SymbolTableEntry* symbol = find_symbol(script);
        if (!symbol || symbol->type() != QbValueKind::kScriptBody) {
            get_log("ts: trigger data for %s, which isn't a script - left out", find_checksum_name_or_unknown(script));
            return;
        }
        ScriptStore* store = script_store();
        const uint8_t* code = store->fetch_script(script);
        if (!code) {
            return;
        }
        const Tokens token = skip_newline_tokens(tokens_at(code));
        if (as_token(*token) == QbToken::kTsBody) {
            trigger_data().declare(owner, fetch_word32(token + 1), text);
        }
        store->release_script(script);
    };
    const DataHooks hooks{
        .text = translated_text, .script_value = script_value_of, .define = define_global, .declare = declare};
    std::string made_from;
    if (!define_data(json, hooks, &made_from, error)) {
        return false;
    }
    if (static_cast<uint32_t>(std::strtoul(made_from.c_str(), nullptr, kHex)) != from) {
        error = "made from another .qb (" + made_from + ") than its .ts - tools/qbjs/sync_scripts.ts";
        return false;
    }
    return true;
}

// A module run for file `filename` (`relative`: its name in faults and the log; `cache_name`: its bytecode's file in
// thug2-decomp-ts\cache): what it defines belongs to the file - its temporary loads' apart - then its data file's
// globals (`data`, `data_name`; none: it has no globals). True when it ran.
bool run_module(const char* filename, bool temporary, const std::string& source, const std::string& relative,
                const char* cache_name, const std::string* data, const std::string& data_name, uint32_t from)
{
    Engine& e = engine();
    e.loading_file = filename;
    e.loading_temporary = temporary;
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    const std::string cache = game_folder_path("thug2-decomp-ts") + "\\cache\\" + cache_name;
    bool cached = false;
    // (what it defines belongs to its file: let go of when the file is unloaded - on_qb_unloaded)
    std::array<JSValue, 1> owner{owner_value(e.context, checksums::hash_from_text(filename), temporary)};
    owners_given().insert(owner_key(checksums::hash_from_text(filename), temporary));
    JS_FreeValue(e.context, call_qb("loadingAs", owner));
    bool loaded = evaluate_module(source, relative, cache, cached, error);
    std::array<JSValue, 1> nobody{JS_NULL};
    JS_FreeValue(e.context, call_qb("loadingAs", nobody));
    const auto evaluated = std::chrono::steady_clock::now();
    if (!loaded) {
        get_log("ts: %s - its TypeScript module failed: %s", filename, error.c_str());
    } else if (data && !load_data(*data, from, error)) {
        loaded = false;
        get_log("ts: ERROR - %s: %s - its globals not all defined", data_name.c_str(), error.c_str());
    }
    if (loaded) {
        const auto now = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start);
        const auto data_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - evaluated);
        ++profile().loads;
        profile().load_ns += static_cast<uint64_t>(ms.count()) * 1000000U;
        // (the .ts read - the game still asks for its files by their .qb names)
        const std::string data_time = data ? ", its data " + std::to_string(data_ms.count()) + " ms" : "";
        get_log("ts: %s loaded (%u ms%s%s)", relative.c_str(), static_cast<unsigned>(ms.count()), data_time.c_str(),
                cached ? ", compiled before" : "");
        loaded_files()[checksums::hash_from_text(filename)].module = true;
    }
    e.loading_file.clear();
    e.loading_temporary = false;
    return loaded;
}

// After each .qb file read: its bytes' hash (the script check says which version of a file the game ran).
void on_qb_loaded(const char* filename, std::span<const uint8_t> file, bool /*temporary*/)
{
    if (filename) {
        loaded_files()[checksums::hash_from_text(filename)] = LoadedFile{file_hash(file), false};
    }
}

// The TypeScript of game file `filename` ([features] ts_scripts=1, tools/qbjs/unpack_game.ts): <name>.ts where its .qb
// was, read as the game reads a file (packs::read_in) - the data overlay's, else a loaded archive's (Data\pre\<archive>\
// as a folder: archive_folder.h), else Data's - so it is the version the .qb would have been. False when there's none.
// (the script check: the next read of a file from a .ts of its choosing - a version the game would read from elsewhere)
std::pair<std::string, std::string>& next_version()
{
    static std::pair<std::string, std::string> next;
    return next;
}

bool read_game_file(const std::string& name_text, std::string* text);

bool read_game_ts(const char* filename, std::string* name, std::string* text)
{
    const size_t length = std::strlen(filename);
    if (length < 3 || _stricmp(filename + length - 3, ".qb") != 0) {
        return false;
    }
    *name = std::string(filename, length - 3) + ".ts";
    if (auto [file, path] = std::exchange(next_version(), {}); !path.empty() && _stricmp(file.c_str(), filename) == 0) {
        *name = path;
        return fs::read_text(path, text) && !text->empty();
    }
    return read_game_file(*name, text);
}

// Game file `name` (a .ts, a .json) read as the game reads a file: the data overlay's, else a loaded archive's, else
// Data's. False when there's none.
bool read_game_file(const std::string& name_text, std::string* text)
{
    const std::string* name = &name_text;
    std::array<char, file::kOverlayPathSize> overlay{};
    if (!packs::find_pre_entry(checksums::hash_from_text(name->c_str())) && !file::is_present(name->c_str()) &&
        !frontend::data_overlay::get_overlay_path(name->c_str(), overlay)) {
        return false;
    }
    memory::enter_heap_scope(memory::Hub::get_pull()->top_down_heap());
    const auto* data = static_cast<const char*>(packs::read_in(name->c_str(), false, nullptr, nullptr, nullptr));
    memory::leave_heap_scope();
    const int size = packs::get_file_size(name->c_str());
    if (data && size > 0) {
        text->assign(data, static_cast<size_t>(size));
    }
    packs::offload(name->c_str());
    return data && size > 0;
}

// The hash of game file `filename` (a .qb) as QB mode would read it - read as the game reads a file (the data overlay's,
// else a loaded archive's, else Data's), patched as load_qb patches it (patched.h) - the hash a .ts's manifest names
// (tools/qbjs/game_scripts.ts fileHash over the same bytes). False when there's no such file.
bool game_qb_hash(const char* filename, uint32_t* hash)
{
    std::array<char, file::kOverlayPathSize> overlay{};
    if (!packs::find_pre_entry(checksums::hash_from_text(filename)) && !file::is_present(filename) &&
        !frontend::data_overlay::get_overlay_path(filename, overlay)) {
        return false;
    }
    memory::enter_heap_scope(memory::Hub::get_pull()->top_down_heap());
    const std::span<const uint8_t> bytes = script::load_patched_script(filename);
    memory::leave_heap_scope();
    *hash = file_hash(bytes);
    packs::offload(filename);
    return !bytes.empty();
}

// A JSON string's end: the index past its closing quote (`at`: its opening quote), npos if it has none.
size_t json_string_end(const std::string& text, size_t at)
{
    for (size_t i = at + 1; i < text.size(); ++i) {
        if (text[i] == '\\') {
            ++i;
        } else if (text[i] == '"') {
            return i + 1;
        }
    }
    return std::string::npos;
}

// The JavaScript the runtime runs for a script file's TypeScript (as tools/qbjs/compile_ts.ts makes it): the "qb"
// import read from globalThis.qbTs, the module's manifest from the file's last line - `// qb-file {"source": ...,
// "from": <the .qb's hash>, "globals": <how many - in its data file>, "triggers": <how many scripts' trigger data - in
// its data file too>, "names": [checksum, name, ...]}` - before it; each line where it was (faults' lines are the
// file's). `entries`: what its data file holds, globals and trigger data. False when the file has no qb-file line.
bool module_from_ts(const std::string& ts, std::string* js, uint32_t* from, uint32_t* entries, std::string* error)
{
    static constexpr std::string_view kFileLine = "// qb-file {";
    const size_t file_line = ts.rfind(kFileLine);
    if (file_line == std::string::npos || (file_line != 0 && ts[file_line - 1] != '\n')) {
        *error = "no qb-file line (the file's source, the .qb it was made from and its names)";
        return false;
    }
    const size_t info = file_line + kFileLine.size() - 1;
    size_t info_end = ts.find('\n', info);
    info_end = info_end == std::string::npos ? ts.size() : info_end;
    while (info_end > info && (ts[info_end - 1] == '\r' || ts[info_end - 1] == ' ')) {
        --info_end;
    }
    const std::string manifest = ts.substr(info, info_end - info);
    std::string source = "\"\"";
    if (const size_t at = manifest.find("\"source\":\""); at != std::string::npos) {
        const size_t end = json_string_end(manifest, at + 9);
        if (end != std::string::npos) {
            source = manifest.substr(at + 9, end - at - 9);
        }
    }
    *from = 0;
    if (const size_t at = manifest.find("\"from\":\""); at != std::string::npos) {
        *from = static_cast<uint32_t>(std::strtoul(manifest.c_str() + at + 8, nullptr, 16));
    }
    // (what its data file holds: its globals and its scripts' trigger data - none of either, no data file)
    *entries = 0;
    for (const std::string_view key : {std::string_view("\"globals\":"), std::string_view("\"triggers\":")}) {
        if (const size_t at = manifest.find(key); at != std::string::npos) {
            constexpr int kDecimal = 10;
            constexpr size_t kDigits = 10; // (a 32-bit count)
            const std::string count = manifest.substr(at + key.size(), kDigits);
            *entries += static_cast<uint32_t>(std::strtoul(count.c_str(), nullptr, kDecimal));
        }
    }
    std::string body = ts.substr(0, file_line);
    bool random = false;
    static constexpr std::string_view kImport = "import {";
    static constexpr std::string_view kFrom = "} from \"qb\";";
    for (size_t at = body.find(kImport); at != std::string::npos; at = body.find(kImport, at + 1)) {
        if (at != 0 && body[at - 1] != '\n') {
            continue;
        }
        const size_t end = body.find(kFrom, at);
        if (end == std::string::npos) {
            break;
        }
        std::string names = body.substr(at + kImport.size(), end - at - kImport.size());
        // (an import renamed with `as` is a destructuring rename)
        for (size_t as = names.find(" as "); as != std::string::npos; as = names.find(" as ", as)) {
            names.replace(as, 4, ": ");
        }
        for (size_t name = 0; name < names.size();) {
            while (name < names.size() && (names[name] == ' ' || names[name] == ',' || names[name] == '\n' ||
                                           names[name] == '\r' || names[name] == '\t')) {
                ++name;
            }
            random = random || names.compare(name, 6, "random") == 0;
            name = names.find(',', name);
        }
        body.replace(at, end + kFrom.size() - at, "const {" + names + "} = globalThis.qbTs;");
        break;
    }
    const std::string requires_ = random ? R"({"values":2,"random":1})" : R"({"values":2})";
    *js = "(() => { qb.module({\"format\":2,\"scripts\":[],\"requires\":" + requires_ + "," + manifest.substr(1) +
          "); globalThis.qbTs.beginModule(" + source + "); " + body + "\n})();\n";
    return true;
}

// The script check's own data loaded next (read_check_data_next): read as .qb.
std::string& check_data_next()
{
    static std::string next;
    return next;
}

// load_qb's hook ([features] ts_scripts=1): the file defined by its TypeScript - its globals, its scripts and its
// checksum names - in place of reading the .qb. Never the .qb: a file with no .ts, or one that fails, is logged as an
// error and not loaded (true either way - the loader reads nothing); false only for the script check's own data.
// The scripts' text (thug2-level-converter-core's level_port/qbts/localize.ts): Data\lang\<the language's code>.json as globalThis.qbText and
// Data\lang\en.json as qbTextEnglish - a token missing from the language is read in English (qb_ts.js tr). Read once,
// before the first module.
void load_text_tables()
{
    static bool loaded = false;
    if (std::exchange(loaded, true)) {
        return;
    }
    const std::string code = game_config::language_code();
    JSContext* c = engine().context;
    const JSValue global = JS_GetGlobalObject(c);
    const auto load = [&](const std::string& language, const char* property) {
        const std::string path = game_folder_path(("Data\\lang\\" + language + ".json").c_str());
        std::string json;
        if (!fs::read_text(path, &json)) {
            return;
        }
        const JSValue table = JS_ParseJSON(c, json.c_str(), json.size(), path.c_str());
        if (JS_IsException(table)) {
            get_log("ts: %s: %s", path.c_str(), exception_text(c).c_str());
            return;
        }
        JS_SetPropertyStr(c, global, property, table);
        get_log("ts: the scripts' text from %s", path.c_str());
    };
    load("en", "qbTextEnglish");
    load(code, "qbText");
    JS_FreeValue(c, global);
}

bool load_standalone(const char* filename, bool temporary)
{
    if (!is_on() || !filename) {
        return false;
    }
    if (std::string check = std::exchange(check_data_next(), {}); !check.empty() && _stricmp(check.c_str(), filename) == 0) {
        return false;
    }
    load_text_tables();
    std::string name;
    std::string ts;
    if (!read_game_ts(filename, &name, &ts)) {
        // NOT ORIGINAL (round EDSETS) - a file the game doesn't have at all (no .ts, no .qb in the overlay, an archive or
        // Data): its bytes are the caller's own, made in memory (the level editor's scripts - its sets, proximity
        // nodes, rail speed-ups): read as QB by load_qb_data, as they are in QB mode. A game file without its .ts stays
        // refused.
        std::array<char, file::kOverlayPathSize> overlay{};
        if (!packs::find_pre_entry(checksums::hash_from_text(filename)) && !file::is_present(filename) &&
            !frontend::data_overlay::get_overlay_path(filename, overlay)) {
            return false;
        }
        get_log("ts: ERROR - %s has no .ts (%s): not loaded - TypeScript mode reads no .qb (tools/qbjs/unpack_game.ts)",
                filename, name.c_str());
        return true;
    }
    std::string source;
    uint32_t from = 0;
    uint32_t globals = 0;
    if (std::string error; !module_from_ts(ts, &source, &from, &globals, &error)) {
        get_log("ts: ERROR - %s: %s - not loaded", name.c_str(), error.c_str());
        return true;
    }
    const bool chosen = name.find(':') != std::string::npos; // (the script check's version: a path on disk)
    // Its globals: <name>.json beside the .ts, read the same way (docs/qb-ts.md "Data").
    const std::string data_name = name.substr(0, name.size() - 3) + ".json";
    std::string data;
    if (globals != 0 && !(chosen ? fs::read_text(data_name, &data) : read_game_file(data_name, &data))) {
        get_log("ts: ERROR - %s has no %s (its %u globals and trigger data): not loaded - tools/qbjs/unpack_game.ts", name.c_str(),
                data_name.c_str(), static_cast<unsigned>(globals));
        return true;
    }
    // (the .qb the game would read - beside its .ts in an unpacked game, where QB mode reads it -: the .ts must be made
    // from it, its manifest's hash; one rewritten since - make_menu_level.ts, a converter - leaves the .ts behind it
    // until tools/qbjs/sync_scripts.ts makes it again)
    if (uint32_t qb_hash = 0; !chosen && game_qb_hash(filename, &qb_hash) && qb_hash != from) {
        get_log("ts: ERROR - %s wasn't made from the %s beside it (made from %08x, the .qb is %08x) - its scripts may "
                "differ from QB mode's: node tools/qbjs/sync_scripts.ts --game <this folder>",
                name.c_str(), filename, static_cast<unsigned>(from), static_cast<unsigned>(qb_hash));
    }
    register_name_hash(checksums::hash_from_text(filename), filename); // (as read_qb_file does)
    std::array<char, 24> cache{};
    const auto bytes = std::span(reinterpret_cast<const uint8_t*>(source.data()), source.size());
    std::snprintf(cache.data(), cache.size(), "ts-%08x.qbc", file_hash(bytes));
    // (its globals' structures and arrays where the .qb loader puts a file's: the script heap)
    memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
    const bool loaded = run_module(filename, temporary, source, name, cache.data(), globals != 0 ? &data : nullptr,
                                   data_name, from); // (a failure logged there)
    memory::leave_heap_scope();
    if (loaded) {
        loaded_files()[checksums::hash_from_text(filename)] = LoadedFile{from, true};
    }
    return true;
}

} // namespace

void read_version_next(const std::string& filename, const std::string& ts_path)
{
    next_version() = {filename, ts_path};
}

void read_check_data_next(const std::string& filename) { check_data_next() = filename; }

namespace {

// A .qb file unloaded: the functions its module defined let go of (its symbols are gone - a later file's definition
// of the same name has a number of its own).
void on_qb_unloaded(uint32_t file_checksum) { forget_file(file_checksum, false); }

JSValue call_qb(const char* method, std::span<JSValue> args)
{
    Engine& e = engine();
    const JSValue function = get(e.context, e.qb, method);
    JS_UpdateStackTop(e.runtime);
    e.budget = interrupt_budget();
    // ([debug] frame_profile - platform/frame_profile.h: a garbage collection QuickJS ran in the call logged, with the
    // call's time - the collector sets its next threshold, half as much again as the heap it left)
    const bool watched = frame_profile::on();
    const std::size_t threshold = watched ? JS_GetGCThreshold(e.runtime) : 0;
    const auto start = watched ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const JSValue result = JS_Call(e.context, function, e.qb, static_cast<int>(args.size()), args.data());
    if (watched && JS_GetGCThreshold(e.runtime) != threshold) {
        constexpr double kMegabyte = 1024.0 * 1024.0;
        constexpr double kGrowth = 1.5;
        get_log("frame-profile: ts: a garbage collection in %s - the heap %.1f MB after it, the call %.1f ms", method,
                static_cast<double>(JS_GetGCThreshold(e.runtime)) / kGrowth / kMegabyte,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    JS_FreeValue(e.context, function);
    for (JSValue& arg : args) {
        JS_FreeValue(e.context, arg);
    }
    return result;
}

} // namespace

namespace {

std::string types_path() { return game_folder_path("thug2-decomp-ts") + "\\types-recorded.json"; }

// The recorded types written out (runtime.js recordedTypes - the earlier sessions' counts were added in at start-up).
void save_types()
{
    Engine& e = engine();
    std::array<JSValue, 0> none{};
    const JSValue text = call_qb("recordedTypes", none);
    if (const char* json = JS_IsException(text) ? nullptr : JS_ToCString(e.context, text)) {
        replace_file(types_path(), json);
        JS_FreeCString(e.context, json);
    }
    JS_FreeValue(e.context, text);
}

void save_types_now_and_then()
{
    Engine& e = engine();
    const auto now = std::chrono::steady_clock::now();
    if (!e.recording || now - e.types_saved < std::chrono::seconds(5)) {
        return;
    }
    e.types_saved = now;
    save_types();
}

// What the folder holds of the boot scripts - the files the game loads first (scripts\game\levels.qb is one of
// qb_scripts' files) -, by what is in the game's own folders, never the backup (tools/qbjs/unpack_game.ts: nothing
// reads that but its --restore): their TypeScript (an unpacked game: each .qb with its .ts beside it), their .qb (the
// archive Data\pre\qb_scripts.prx, or loose - an unpacked game's). An unpacked folder runs either script engine.
bool folder_has(const char* name)
{
    return fs::disk().kind(game_folder_path(name).c_str()) == fs::PathKind::kFile;
}
bool boot_scripts_ts() { return folder_has("Data\\scripts\\game\\levels.ts"); }
bool boot_scripts_qb()
{
    return folder_has("Data\\pre\\qb_scripts.prx") || folder_has("Data\\scripts\\game\\levels.qb");
}

// The scripts' mode and the game folder disagree - TypeScript mode in a folder that isn't unpacked (no .ts: no file
// would load, the game can't start), or QB mode in one unpacked by an earlier unpack_game.ts that took the .qb files
// away (no .qb to read). Logged, shown in a message
// box (not with the test-automation channel on: nothing may wait for a click there) and the game ended with exit code 1.
[[noreturn]] void stop_for_mismatch(const std::string& text)
{
    std::string line; // (one log line)
    for (const char ch : text) {
        if (ch != '\n') {
            line += ch;
        } else if (!line.empty() && line.back() != ' ') {
            line += ' ';
        }
    }
    get_log("ERROR - %s - the game ends (exit code 1)", line.c_str());
    if (config_int("features", "automation", 0) == 0) {
        MessageBoxA(nullptr, text.c_str(), "THUG2 - scripts", MB_OK | MB_ICONERROR);
    }
    crt::exit_fatal(1);
}

void check_folder_matches(bool ts_scripts)
{
    if (ts_scripts ? boot_scripts_ts() : boot_scripts_qb()) {
        return;
    }
    const std::string game = game_folder_path("");
    const std::string folder = game.size() > 1 && game.back() == '\\' ? game.substr(0, game.size() - 1) : game;
    if (ts_scripts) {
        stop_for_mismatch("[features] ts_scripts=1 needs the game unpacked (the .qb scripts' TypeScript beside them), and "
                          "this game folder has no .ts files.\n\nUnpack it: node tools/qbjs/unpack_game.ts --game \"" +
                          folder + "\"\nor set [features] ts_scripts=0 in thug2-decomp.ini.");
    }
    stop_for_mismatch("The game folder has no .qb scripts (unpacked by an earlier tools/qbjs/unpack_game.ts, which took "
                      "them away) - set [features] ts_scripts=1 in thug2-decomp.ini,\nor unpack it again with the .qb "
                      "files beside their .ts: node tools/qbjs/unpack_game.ts --game \"" + folder + "\" --refresh");
}

} // namespace

void install()
{
    // (any value but 0: 2 was this before the modules beside the .qb files went)
    is_on() = config_int("features", "ts_scripts", 0) != 0;
    // (a data file's copy in the game's language - a French / German script, engine/file/language_copy.h - is QB
    // mode's text; TypeScript mode reads its text from Data\lang\<language>.json, and checks each .ts against the
    // English .qb beside it: game_qb_hash)
    file::language_copy::set_enabled(!is_on());
    // (before any script loads: a mode the folder can't run stops here, with what to do, not later in a crash)
    check_folder_matches(is_on());
    profile().on = config_int("debug", "ts_profile", 0) != 0;
    engine().recording = config_int("debug", "ts_types", 0) != 0;
    // (each .qb file's hash is noted with TypeScript off too: the script check's QB pass says which version it ran)
    set_qb_loaded_hook(on_qb_loaded);
    if (!is_on()) {
        return;
    }
    bool started = false;
    {
        const Timer timer(profile().start_ns);
        started = start_engine();
    }
    if (!started) {
        get_log("ts: QuickJS failed to start - TypeScript scripts are off");
        is_on() = false;
        file::language_copy::set_enabled(true);
        return;
    }
    set_qb_unloaded_hook(on_qb_unloaded);
    set_qb_standalone_hook(load_standalone);
    get_log("ts: TypeScript scripts on (each file's .ts in place of its .qb; compiled in %s\\cache)",
            game_folder_path("thug2-decomp-ts").c_str());
    if (engine().recording) {
        // (the earlier sessions' counts, added to from here)
        if (std::string json;
            fs::disk().kind(types_path().c_str()) == fs::PathKind::kFile && fs::read_text(types_path(), &json)) {
            std::array<JSValue, 1> args{JS_NewStringLen(engine().context, json.data(), json.size())};
            const JSValue loaded = call_qb("loadTypes", args);
            if (JS_IsException(loaded)) {
                get_log("ts: %s unreadable - recording types afresh: %s", types_path().c_str(),
                        exception_text(engine().context).c_str());
            }
            JS_FreeValue(engine().context, loaded);
        }
        get_log("ts: recording the types scripts see into %s", types_path().c_str());
    }
}

bool enabled() { return is_on(); }

namespace {

// Whether a file was let go of since the last collection.
bool& forgotten_not_collected()
{
    static bool waiting = false;
    return waiting;
}

} // namespace

void forget_file(uint32_t file_checksum, bool temporary_only)
{
    if (!is_on()) {
        return;
    }
    bool forgot = false;
    for (const bool temporary : {true, false}) {
        if (temporary || !temporary_only) {
            const uint64_t key = owner_key(file_checksum, temporary);
            trigger_data().forget(key);
            if (owners_given().erase(key) == 0) {
                continue; // (round FASTBOOT: no module ran for it - the runtime holds nothing of it)
            }
            std::array<JSValue, 1> owner{owner_value(engine().context, file_checksum, temporary)};
            JS_FreeValue(engine().context, call_qb("forget", owner));
            forgot = true;
        }
    }
    // (a module's functions and its scope refer to each other: only the cycle collector frees them - a level's module
    // holds megabytes, and the script check loads level after level. Once for all the files of a level change, as the
    // next frame's scripts begin: a collection looks at everything there is, whatever it frees.)
    if (forgot) {
        forgotten_not_collected() = true;
    }
}

void collect_forgotten()
{
    if (std::exchange(forgotten_not_collected(), false) && is_on()) {
        JS_RunGC(engine().runtime);
    }
}

void set_interrupt_budget(uint32_t budget) { interrupt_budget() = budget == 0 ? kInterruptBudget : budget; }

uint32_t begin(uint32_t name, uint32_t title, Struct* args, uint32_t owner, std::string& error)
{
    Engine& e = engine();
    JSContext* c = e.context;
    ++profile().begins;
    const Timer timer(profile().begin_ns);
    const uint32_t level = ++e.next_level == 0 ? ++e.next_level : e.next_level;
    const JSValue list = list_to_js(c, args, 0);
    if (JS_IsException(list)) {
        error = exception_text(c);
        return 0;
    }
    std::array<JSValue, 4> call_args{JS_NewUint32(c, level), JS_NewUint32(c, name), list, JS_NewUint32(c, owner)};
    const JSValue result = call_qb("begin", call_args);
    if (JS_IsException(result)) {
        error = exception_text(c);
        return 0;
    }
    JS_FreeValue(c, result);
    e.synced[level] = fingerprint(args);
    if (profile().on) {
        profile().level_names[level] = title;
    }
    return level;
}

Answer resume(uint32_t level, Struct* args, bool result, Struct* stmt)
{
    Engine& e = engine();
    JSContext* c = e.context;
    Answer answer;
    ++profile().resumes;
    report_profile();
    save_types_now_and_then();
    const Timer total(profile().total_ns);
    JSValue list = JS_NULL;
    const uint64_t seen = fingerprint(args);
    if (e.synced[level] != seen) {
        const Timer timer(profile().to_js_ns);
        list = list_to_js(c, args, 0);
    }
    e.synced[level] = seen;
    if (JS_IsException(list)) {
        answer.error = exception_text(c);
        return answer;
    }
    std::array<JSValue, 3> call_args{JS_NewUint32(c, level), list, JS_NewBool(c, result)};
    JSValue reply = JS_UNDEFINED;
    {
        const auto start = std::chrono::steady_clock::now();
        const Timer timer(profile().js_ns);
        reply = call_qb("resume", call_args);
        if (profile().on) {
            auto& entry = profile().by_script[profile().level_names[level]];
            ++entry.first;
            entry.second += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        }
    }
    const Timer back(profile().from_js_ns);
    if (JS_IsException(reply)) {
        answer.error = exception_text(c);
        return answer;
    }
    // The level's own changes to its parameters: the record's list rebuilt from them.
    const JSValue params = get(c, reply, "params");
    if (JS_IsArray(params)) {
        args->get_clear();
        if (!list_to_struct(c, params, args, 0, answer.error)) {
            JS_FreeValue(c, params);
            JS_FreeValue(c, reply);
            return answer;
        }
        e.synced[level] = fingerprint(args);
    }
    JS_FreeValue(c, params);
    // ... or only its assignments since its last answer, added as an assignment statement adds them.
    const JSValue assigned = get(c, reply, "assigned");
    if (JS_IsArray(assigned)) {
        if (!list_to_struct(c, assigned, args, 0, answer.error)) {
            JS_FreeValue(c, assigned);
            JS_FreeValue(c, reply);
            return answer;
        }
        e.synced[level] = fingerprint(args);
    }
    JS_FreeValue(c, assigned);
    stmt->get_clear();
    const JSValue done = get(c, reply, "done");
    answer.done = JS_ToBool(c, done) != 0;
    JS_FreeValue(c, done);
    const JSValue fields = get(c, reply, answer.done ? "returned" : "args");
    if (JS_IsArray(fields)) {
        list_to_struct(c, fields, stmt, 0, answer.error);
    }
    JS_FreeValue(c, fields);
    if (!answer.done) {
        answer.call = u32_at(c, reply, "call");
        const JSValue on = get(c, reply, "on");
        if (!JS_IsUndefined(on)) {
            answer.on = to_u32(c, on);
        }
        JS_FreeValue(c, on);
    }
    JS_FreeValue(c, reply);
    return answer;
}

void drop(uint32_t level)
{
    if (!is_on() || level == 0) {
        return;
    }
    engine().synced.erase(level);
    std::array<JSValue, 1> call_args{JS_NewUint32(engine().context, level)};
    JS_FreeValue(engine().context, call_qb("drop", call_args));
}

std::optional<LoadedFile> loaded_file(uint32_t file_checksum)
{
    const auto found = loaded_files().find(file_checksum);
    return found == loaded_files().end() ? std::nullopt : std::optional<LoadedFile>(found->second);
}

} // namespace script::qb::ts
