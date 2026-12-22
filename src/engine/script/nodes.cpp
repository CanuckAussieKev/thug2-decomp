// level_nodes's node functions: a node's name, links, position, angles and orientation, by its structure or by its
// name (nodes.h).

#include "engine/script/nodes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <array>
#include <span>

#include "engine/memory/mem.h"
#include "base/maths/mat4.h"
#include "base/maths/quat_rotation.h"
#include "base/maths/vec4.h"
#include "engine/script/cell.h"
#include "engine/script/node_manager.h"
#include "engine/script/cache.h"
#include "engine/script/node_prefixes.h"
#include "engine/script/token_reader.h"
#include "engine/script/qb.h"
#include "engine/script/tokens.h"
#include "engine/script/script_cfuncs.h"
#include "engine/script/param_struct.h"
#include "base/core/checked_index.h"
#include "engine/script/cscript.h"
#include "engine/script/declared_calls.h"

namespace level_nodes {

using script::Array;
using script::Struct;
using script::VectorValue;

namespace {
// The nearest node search starts from a distance nothing is farther than.
constexpr float kFarthestDistance = 1e20F;

constexpr uint32_t kName = 0xA1DC81F9;        // name
constexpr uint32_t kLinks = 0x2E7D5EE7;       // links
constexpr uint32_t kPos = 0x7F261953;         // pos
constexpr uint32_t kPosition = 0xB9D31B0A;    // position
constexpr uint32_t kAngles = 0x9D2D0915;      // angles
constexpr uint32_t kOrientation = 0xC97F3AA9; // orientation
constexpr uint32_t kScr = 0xA6D2D890;         // scr (SetEventHandler's script)
constexpr uint32_t kEndGap = 0xE5399FB2;      // EndGap
constexpr uint32_t kGapScript = 0x7C9E51AB;   // gapscript
// NOT ORIGINAL - THPS4's exception setter, a member function of this project (objects/object_exceptions.h)
constexpr uint32_t kSetObjectException = 0xD44AB774; // Obj_SetObjectException
constexpr int kDeepestLevel = 5;

NodeManager* hub() { return node_manager_instance().get(); }

VectorValue* as_value(maths::Vec4* v) { return v; }

// A quaternion (x, y, z, w) to a rotation matrix (0x0042BC40, maths::QuatRotation::fetch_mat).
void quat_to_matrix(const std::array<float, 4>& quat, maths::Mat4* matrix)
{
    maths::quat_to_matrix({.x = core::at(quat, 0), .y = core::at(quat, 1), .z = core::at(quat, 2), .w = core::at(quat, 3)}, matrix);
}

// NOT ORIGINAL - a node that isn't there (null: fetch_vertex found no node of the name, and logged it) reads as a node
// with nothing in it: no name, no links, no place, no angles, no orientation - the empty structure's answers. Every
// accessor below, by structure and by name, goes through it, so no caller reads through the null.
// Original behaviour: each accessor read the node's members through the null (a crash reading address 4) - e.g.
// KillSkater with neither node= nor prefix= on a script that runs on no node (0x005835D0: 0x0045C3A0 with the script's
// node 0); round SHPRETRY.
Array* node_links(Struct* node)
{
    Array* links = nullptr;
    if (node) {
        node->fetch_list(kLinks, &links, 0);
    }
    return links;
}

bool node_vector(Struct* node, uint32_t name, VectorValue* out) { return node && node->fetch_vec(name, out, 0); }

} // namespace

// 0x0045BE40
uint32_t get_node_name(Struct* node)
{
    uint32_t name = 0;
    if (node) { // (NOT ORIGINAL - a missing node: no name, above)
        node->read_hash_value(kName, &name, 0);
    }
    return name;
}

// 0x0045C020
uint32_t get_link_count(Struct* node)
{
    const Array* links = node_links(node);
    return links ? links->extent() : 0;
}

// 0x0045BE10
uint32_t fetch_link(Struct* node, int index)
{
    // NOT ORIGINAL - no links (or no node): no link, 0. Original behaviour: the null array read (no check).
    Array* links = node_links(node);
    return links ? links->fetch_part(index) : 0;
}

// 0x0045C420
Struct* fetch_neighbour_node(Struct* node, int index) { return hub()->fetch_vertex(fetch_link(node, index), true); }

// 0x0045C4B0
bool has_link_to(Struct* node, const Struct* target)
{
    Array* links = node_links(node);
    if (!links) {
        return false;
    }
    const int count = static_cast<int>(links->extent());
    for (int i = 0; i < count; ++i) {
        if (hub()->fetch_vertex(links->fetch_part(i), true) == target) {
            return true;
        }
    }
    return false;
}

// 0x0045C050
bool fetch_place(Struct* node, maths::Vec4* out)
{
    if (node_vector(node, kPos, as_value(out))) {
        return true;
    }
    if (node_vector(node, kPosition, as_value(out))) {
        out->z = -out->z; // (the files' position= is in the exporter's coordinates)
        return true;
    }
    *out = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return false;
}

// 0x0045C180
bool read_turn_angles(Struct* node, maths::Vec4* out)
{
    *out = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    return node_vector(node, kAngles, as_value(out));
}

// 0x0045C0B0
void fetch_facing(Struct* node, maths::Mat4* out)
{
    VectorValue v;
    if (!node_vector(node, kOrientation, &v)) {
        for (int row = 0; row < 4; ++row) {
            core::at(out->row, row) = {.x = row == 0 ? 1.0F : 0.0F,
                                       .y = row == 1 ? 1.0F : 0.0F,
                                       .z = row == 2 ? 1.0F : 0.0F,
                                       .w = row == 3 ? 1.0F : 0.0F};
        }
        return;
    }
    // (x87, 53-bit: the squares summed z, y, x in double, w = sqrt(1 - min(sum, 1)) rounded once)
    double sum = (static_cast<double>(v.z) * v.z) + (static_cast<double>(v.y) * v.y);
    sum += static_cast<double>(v.x) * v.x;
    sum = std::min(sum, 1.0);
    const std::array<float, 4> quat = {{v.x, v.y, v.z, static_cast<float>(std::sqrt(1.0 - sum))}};
    quat_to_matrix(quat, out);
}

// 0x0045C1B0
Struct* fetch_vertex(uint32_t name, bool assert) { return hub()->fetch_vertex(name, assert); }

// 0x0045BE70
bool node_exists(uint32_t name) { return hub()->fetch_vertex(name, false) != nullptr; }

// 0x0045C3A0
uint32_t get_link_count(uint32_t name) { return get_link_count(hub()->fetch_vertex(name, true)); }

// 0x0045C3E0
uint32_t fetch_link(uint32_t name, int index) { return fetch_link(hub()->fetch_vertex(name, true), index); }

// 0x0045C460
Struct* fetch_neighbour_node(uint32_t name, int index)
{
    return fetch_neighbour_node(hub()->fetch_vertex(name, true), index);
}

// 0x0045C560
bool fetch_place(uint32_t name, maths::Vec4* out) { return fetch_place(hub()->fetch_vertex(name, true), out); }

// 0x0045C590
bool read_turn_angles(uint32_t name, maths::Vec4* out)
{
    return read_turn_angles(hub()->fetch_vertex(name, true), out);
}

// 0x0045C520
bool has_link_to(uint32_t name, uint32_t target)
{
    Struct* node = hub()->fetch_vertex(name, true);
    return has_link_to(node, hub()->fetch_vertex(target, true));
}

// 0x0045C2D0
Struct* find_closest_node_with_prefix(uint32_t prefix, const maths::Vec4* pos)
{
    Struct* nearest = nullptr;
    float best = kFarthestDistance;
    const std::span<const uint32_t> names = node_prefixes()->get_nodes(prefix);
    if (names.empty()) {
        return nullptr;
    }
    // (The original's position isn't reset between nodes, nor set before the first: a node without pos= is
    // measured where the one before it was. Here the first such node is at the origin.)
    VectorValue position = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
    for (const uint32_t name : names) {
        Struct* node = hub()->fetch_vertex(name, true);
        node_vector(node, kPos, &position); // (NOT ORIGINAL - a missing node: no pos=, above)
        // (x87, 53-bit: the differences and squares in double, summed z, y, x)
        const double dx = static_cast<double>(position.x) - pos->x;
        const double dy = static_cast<double>(position.y) - pos->y;
        const double dz = static_cast<double>(position.z) - pos->z;
        double distance = (dz * dz) + (dy * dy);
        distance += dx * dx;
        if (distance < best) {
            best = static_cast<float>(distance);
            nearest = node;
        }
    }
    return nearest;
}

namespace {

// A script call walk's statement at a name: where it starts, what the walk looks for and where it reports, the
// parameters read into, the caller's, and how deep the walk is.
struct NameCall {
    script::Tokens call;
    uint32_t target{};
    ScriptCallCallback callback{};
    Struct* params{};
    Struct* parent_params{};
    int depth{};
};

// A name at the start of a statement (or one already looked up): a script is followed into, a C or member
// function that is the target handed to the callback; EndGap's gapscript= is followed too. The token after
// what was read returned.
script::Tokens follow_name_call(script::Tokens token, const NameCall& walk)
{
    const script::Tokens call = walk.call;
    const uint32_t target = walk.target;
    const ScriptCallCallback callback = walk.callback;
    Struct* params = walk.params;
    Struct* parent_params = walk.parent_params;
    const int depth = walk.depth;
    const uint32_t name = script::as_token(*token) == script::QbToken::kMemberFunction
                              ? script::member_entry_at(token + 1)->callsign_
                              : script::fetch_word32(token + 1);
    token += script::kTokenWithWordBytes;
    if (script::as_token(*token) == script::QbToken::kEquals) {
        return token;
    }
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    if (!symbol) {
        return token;
    }
    switch (symbol->type()) {
    case script::QbValueKind::kScriptBody:
        params->get_clear();
        token = script::parse_arguments(params, token, parent_params);
        if (name == target) {
            callback(params, call.address());
        } else {
            token = script::skip_to_end_of_statement(token);
        }
        for_each_script_call({.script = name, .target = target}, callback, params, depth + 1);
        break;
    case script::QbValueKind::kNativeFunc:
        if (name != target) {
            token = script::skip_to_end_of_statement(token);
            break;
        }
        params->get_clear();
        token = script::parse_arguments(params, token, parent_params);
        callback(params, call.address());
        break;
    case script::QbValueKind::kNativeMethod:
        if (name == kSetObjectException && name != target) {
            // NOT ORIGINAL - the handler of an exception kept on the object is followed as SetEventHandler's scr= is
            // (THUG2's Obj_SetException, a script, sets its handler with SetEventHandler - the walk followed it there).
            params->get_clear();
            token = script::parse_arguments(params, token, parent_params);
            uint32_t handler = 0;
            params->read_hash_value(kScr, &handler, 0);
            if (handler != 0U) {
                for_each_script_call({.script = handler, .target = target}, callback, nullptr, depth + 1);
            }
            break;
        }
        if (name != target) {
            token = script::skip_to_end_of_statement(token);
            break;
        }
        params->get_clear();
        token = script::parse_arguments(params, token, parent_params);
        callback(params, call.address());
        if (name == kEndGap) {
            uint32_t gap_script = 0;
            if (params->read_hash_value(kGapScript, &gap_script, 0)) {
                for_each_script_call({.script = gap_script, .target = target}, callback, nullptr, depth + 1);
            }
        }
        break;
    default:
        break;
    }
    return token;
}

} // namespace

// 0x0045C950
void for_each_script_call(CallSearch search, ScriptCallCallback callback, Struct* parent_params, int depth)
{
    const uint32_t script = search.script;
    const uint32_t target = search.target;
    if (depth > kDeepestLevel) {
        return;
    }
    script::ScriptStore* cache = script::script_store();
    const uint8_t* code = cache->fetch_script(script);
    if (!code) {
        return; // NOT ORIGINAL - a name that isn't a script (a gapscript= or scr= naming none): the original read null
    }
    script::Tokens token = script::tokens_at(code);
    gsl::owner<Struct*> params = nullptr;
    if (void* memory = script::spawn_param_bag()) {
        params = memory::construct_in<script::Struct>(memory);
    }
    token = script::skip_to_end_of_statement(token); // (past the script's first line)
    for (;;) {
        const script::Tokens call = token;
        switch (script::as_token(*token)) {
        case script::QbToken::kName:
        case script::QbToken::kMemberFunctionName:
        case script::QbToken::kMemberFunction: {
            // A name at the start of a statement (or one already looked up): a script is followed into, a C or
            // member function that is `target` handed to the callback; EndGap's gapscript= is followed too.
            token = follow_name_call(token, {.call = call,
                                             .target = target,
                                             .callback = callback,
                                             .params = params,
                                             .parent_params = parent_params,
                                             .depth = depth});
            break;
        }
        case script::QbToken::kNativeFunction: {
            // A C function already looked up: SetEventHandler's scr= is followed.
            const script::NativeFunction function = script::native_function_at(token + 1);
            token += script::kTokenWithWordBytes;
            if (function != &commands::cfunc_set_event_handler) {
                token = script::skip_to_end_of_statement(token);
                break;
            }
            params->get_clear();
            token = script::parse_arguments(params, token, parent_params);
            uint32_t handler = 0;
            params->read_hash_value(kScr, &handler, 0);
            if (handler != 0U) {
                for_each_script_call({.script = handler, .target = target}, callback, nullptr, depth + 1);
            }
            break;
        }
        case script::QbToken::kDot:
            // NOT ORIGINAL - the name after a `.` is a member's key (`(a[i]).pause`), never a call: stepped over with
            // the dot. The original took it for one when it was a script's, a C or member function's name - a
            // function's skipped to its statement's end from inside the expression's parentheses, the closing `)`
            // left the count below 0 and the walk read on past the script's code. THUG2's own scripts have six such
            // keys (catmenu, createatrick, pro_anims: member functions' names, all inside parentheses) in scripts no
            // trigger reaches; the overlay's career pause menu has one a level's triggers do.
            token = script::step_over_token(token);
            switch (script::as_token(*token)) {
            case script::QbToken::kName:
            case script::QbToken::kMemberFunctionName:
            case script::QbToken::kMemberFunction:
                token = script::step_over_token(token);
                break;
            default:
                break;
            }
            break;
        case script::QbToken::kLoopRepeat:
            token = script::skip_to_end_of_statement(script::step_over_token(token));
            break;
        case script::QbToken::kShortIf:
            token = script::step_over_token(token);
            if (script::as_token(*token) == script::QbToken::kNot) {
                token = script::step_over_token(token);
            }
            if (script::as_token(*token) == script::QbToken::kOpenParenthesis) {
                token = script::skip_to_end_of_statement(token);
            }
            break;
        case script::QbToken::kScriptEnd:
            cache->release_script(script);
            if (params) {
                params->get_clear();
                script::delete_struct(params);
            }
            return;
        default:
            token = script::step_over_token(token);
            break;
        }
    }
}

// 0x0045CCA0
void for_each_node_script_call(NodeCallSearch search, ScriptCallCallback callback)
{
    const uint32_t script_param = search.param;
    const uint32_t target = search.target;
    script::clear_script_flag_6f_2564();
    hub()->start_walk(0);
    while (Struct* node = hub()->get_next_node()) {
        uint32_t script = 0;
        if (node->read_hash_value(script_param, &script, 0)) {
            // NOT ORIGINAL - the script's declared calls (declared_calls.h), not its code: the original walked the
            // script here (for_each_script_call)
            declared_calls::for_each_call(script, target, callback);
        }
    }
    hub()->end_walk();
    script::set_script_flag_6f_2564();
}

// 0x0045C1D0
void start_node_walk(uint32_t name) { hub()->start_walk(name); }
// 0x0045C1F0
Struct* get_next_node() { return hub()->get_next_node(); }
// 0x0045C200
void end_node_walk() { hub()->end_walk(); }
// 0x0045C210
Array* get_last_node_array() { return hub()->get_last_node_array(); }
// 0x0045C220
script::Array* get_node_owner_nodes() { return hub()->get_owner_nodes(); }
// 0x0045C230
uint32_t get_last_node_array_name() { return hub()->get_last_node_array_name(); }

} // namespace level_nodes
