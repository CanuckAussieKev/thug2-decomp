// NOT ORIGINAL - thug2_editor_check.exe (src/editor/check): the level editor's rules that need no game (editor/level_editor_rules.h,
// the chains' graph rules in editor/level_editor_chains.h) checked on their own:
//   - Scale about the Centre: the places spread from where the drag started, so a scale held at its limit leaves them
//     where they are (the old way - from the last update's places - pushed them on each update);
//   - a move kept on an axis (surface and vertex snapping along a typed axis or an arrow);
//   - chains: no loop of fewer than three points (Link to Point, drawing onto a point), links made only at the ends,
//     every link to a deleted point sent on or dropped, the ends found in one pass, the Problems checker's lone points,
//     two-point loops and links naming no node;
//   - fresh names made one after another try each number once;
//   - a thumbnail that failed to draw is tried again; one drawn is not;
//   - a Content Browser drop waits for its own piece, in its own level;
//   - Select Similar's mesh signature: the same mesh moved and turned matches, another doesn't;
//   - duplicate / missing names, letter case aside;
//   - a CTF flag set's two halves found from either;
//   - the clipboard's anchor (Paste at the cursor), names compared letter case aside;
//   - a turn as one axis and angle (Replace Selection's free turn), against Rodrigues' formula;
//   - a gap's other end: a deleted one is none;
//   - the rules that keep the user's work (work_checks.cpp);
//   - the shell's: the Log's lines, a long list's "more" line, the string table, the import's figure (ui_checks.cpp).
#include <array>
#include <cstdlib>
#include <initializer_list>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef _MSC_VER
#include <crtdbg.h>
#endif
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "editor/level_editor.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_rules.h"
#include "editor/level_editor_script_rules.h"
#include "editor/level_editor_layer_rules.h"
#include "editor/level_editor_set_rules.h"
#include "editor/level_editor_triggers.h"

int work_checks(); // work_checks.cpp
int ui_checks();   // ui_checks.cpp
int make_checks(); // make_checks.cpp
int script_checks();                     // script_checks.cpp
int script_text_checks();                // script_text_checks.cpp
int typing_checks();                     // typing_checks.cpp
int content_checks();                    // content_checks.cpp
bool print_sample(frontend::level_editor::script_rules::Lang lang); // script_checks.cpp
int q_checks();                          // q_checks.cpp (round QEDIT)

namespace {

namespace le = frontend::level_editor;
namespace rules = le::rules;
namespace chains = le::chains;
using le::V3;

// (a failed check or a crash ends the run with its exit code - never a dialog that waits for someone: the same as
// src/tests/no_error_dialogs.h, which this program of the editor's layer can't include)
void no_error_dialogs()
{
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
#endif
}

int g_failures = 0;
int g_passes = 0;

void expect(bool ok, const std::string& what)
{
    if (ok) {
        ++g_passes;
    } else {
        ++g_failures;
    }
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

bool close_to(float a, float b, float within = 1e-4F) { return std::fabs(a - b) <= within; }
bool close_to(V3 a, V3 b, float within = 1e-4F) { return close_to(a.x, b.x, within) && close_to(a.y, b.y, within) && close_to(a.z, b.z, within); }

constexpr std::array<V3, 3> kWorld = {{{.x = 1.0F, .y = 0.0F, .z = 0.0F}, {.x = 0.0F, .y = 1.0F, .z = 0.0F}, {.x = 0.0F, .y = 0.0F, .z = 1.0F}}};

void check_scale_spread()
{
    const V3 pivot = {.x = 0.0F, .y = 0.0F, .z = 0.0F};
    const V3 start = {.x = 10.0F, .y = 0.0F, .z = 0.0F};
    // The drag asks for 3x, but the objects stop at 2x (their limit): each update asks again.
    const float limit = 2.0F;
    V3 old_way = start;
    float applied = 1.0F;
    V3 new_way = start;
    for (int update = 0; update < 5; ++update) {
        const float wanted = 3.0F;
        const float ratio = wanted / applied;          // (what the update asks of the scale now)
        const float reached = std::fmin(limit, applied * ratio);
        old_way = old_way * (wanted / applied);        // (the old way: the places by the asked ratio, from where they are)
        applied = reached;
        new_way = rules::spread_from_pivot(start, pivot, kWorld, {.x = reached, .y = reached, .z = reached});
    }
    expect(close_to(new_way, {.x = 20.0F, .y = 0.0F, .z = 0.0F}), "scale held at its limit: the place stays at 2x");
    expect(!close_to(old_way, {.x = 20.0F, .y = 0.0F, .z = 0.0F}), "the old way drifts past the limit (the bug)");
    // Per axis, along turned axes.
    const float c = std::sqrt(0.5F);
    const std::array<V3, 3> turned = {{{.x = c, .y = 0.0F, .z = c}, {.x = 0.0F, .y = 1.0F, .z = 0.0F}, {.x = -c, .y = 0.0F, .z = c}}};
    const V3 placed = rules::spread_from_pivot({.x = c, .y = 1.0F, .z = c}, pivot, turned, {.x = 2.0F, .y = 3.0F, .z = 1.0F});
    expect(close_to(placed, {.x = 2.0F * c, .y = 3.0F, .z = 2.0F * c}), "scale about the centre along the selection's axes");
}

void check_along_axis()
{
    const V3 got = rules::along_axis({.x = 1.0F, .y = 2.0F, .z = 3.0F}, {.x = 0.0F, .y = 1.0F, .z = 0.0F}, {.x = 9.0F, .y = 7.0F, .z = -4.0F});
    expect(close_to(got, {.x = 1.0F, .y = 7.0F, .z = 3.0F}), "a snap kept on the Y axis moves only along Y");
}

void check_chains()
{
    constexpr uint32_t kA = 1;
    constexpr uint32_t kB = 2;
    constexpr uint32_t kC = 3;
    constexpr uint32_t kD = 4;
    {
        chains::Graph graph = {{kA, {kB}}, {kB, {}}};
        expect(!chains::get_link(&graph, kB, kA), "Link to Point: a two-point loop is refused");
        expect(!chains::join_link(&graph, kB, kA), "drawing onto a point: a two-point loop is refused");
        expect(graph.at(kB).empty(), "the refused link left the chain as it was");
        expect(!chains::get_link(&graph, kA, kA), "a point isn't linked to itself");
    }
    {
        chains::Graph graph = {{kA, {kB}}, {kB, {kC}}, {kC, {}}};
        expect(chains::get_link(&graph, kC, kA), "three points: the chain may close into a loop");
    }
    {
        // A middle point isn't linked onwards (that would fork the chain).
        chains::Graph graph = {{kA, {kB}}, {kB, {kC}}, {kC, {}}, {kD, {}}};
        expect(!chains::get_link(&graph, kB, kD), "Link to Point: a middle point is refused");
        expect(chains::get_link(&graph, kC, kD), "Link to Point: the last point links on");
    }
    {
        chains::Graph graph = {{kA, {kB}}, {kB, {kC}}, {kC, {}}, {kD, {}}};
        const std::vector<uint32_t> ends = chains::chain_ends(graph);
        const std::set<uint32_t> got(ends.begin(), ends.end());
        expect(got == std::set<uint32_t>{kA, kC, kD}, "the ends in one pass: first, last and a lone point");
        expect(chains::lone_points(graph) == std::vector<uint32_t>{kD}, "a lone point found");
    }
    {
        chains::Graph graph = {{kA, {kB}}, {kB, {kA}}, {kC, {kD}}, {kD, {}}};
        const auto loops = chains::two_point_loops(graph);
        expect(loops.size() == 1 && loops.front() == std::pair<uint32_t, uint32_t>{kA, kB}, "a two-point loop found once");
    }
    {
        // A ped's path names the deleted point: sent on to the point after it, or dropped when there's none.
        std::vector<uint32_t> links = {kB, kD};
        expect(chains::redirect_links(&links, kB, kC) && links == std::vector<uint32_t>{kC, kD},
               "a link to a deleted point goes on to the next one");
        links = {kB, kC};
        expect(chains::redirect_links(&links, kB, kC) && links == std::vector<uint32_t>{kC}, "no link named twice");
        links = {kB, kB};
        expect(chains::redirect_links(&links, kB, 0) && links.empty(), "the last point deleted: the link dropped");
        links = {kD};
        expect(!chains::redirect_links(&links, kB, kC), "a list that doesn't name it is left alone");
    }
    {
        const chains::Graph links = {{kA, {kB, 99}}, {kB, {}}};
        const auto dangling = chains::dangling_links(links, {kA, kB});
        expect(dangling.size() == 1 && dangling.front() == std::pair<uint32_t, uint32_t>{kA, 99}, "a link to no node found");
    }
    {
        // (EDSETS) Reverse: the whole chain turned round, from any of its points; another chain left alone
        chains::Graph graph = {{kA, {kB}}, {kB, {kC}}, {kC, {}}, {kD, {}}};
        chains::reverse_chain(&graph, kB);
        expect(graph.at(kC) == std::vector<uint32_t>{kB} && graph.at(kB) == std::vector<uint32_t>{kA} &&
                   graph.at(kA).empty() && graph.at(kD).empty() && chains::is_first(graph, kC) && chains::is_last(graph, kA),
               "a reversed chain runs from its last point to its first");
        chains::reverse_chain(&graph, kA);
        expect(graph.at(kA) == std::vector<uint32_t>{kB} && graph.at(kB) == std::vector<uint32_t>{kC},
               "reversed twice: as it was");
    }
}

void check_fresh_names()
{
    std::set<std::string> taken = {"ed_rail01", "ed_rail02", "ed_rail04"};
    int asked = 0;
    auto is_taken = [&](const std::string& name) {
        ++asked;
        return taken.contains(name);
    };
    int next = 1;
    std::vector<std::string> made;
    for (int i = 0; i < 3; ++i) {
        const std::string name = rules::fresh_name_from("ed_rail", is_taken, &next);
        taken.insert(name);
        made.push_back(name);
    }
    expect(made == std::vector<std::string>{"ed_rail03", "ed_rail05", "ed_rail06"}, "fresh names fill the gaps in order");
    expect(asked == 6, "each number tried once (" + std::to_string(asked) + " asks)");
    asked = 0;
    next = 1;
    for (int i = 0; i < 500; ++i) {
        taken.insert(rules::fresh_name_from("ed_point", is_taken, &next));
    }
    expect(asked == 500, "500 names in a row: 500 asks, not 125,000");
    expect(taken.contains("ed_point500") && taken.contains("ed_point01"), "past 99: three digits");
}

void check_thumbs()
{
    rules::ThumbCell cell;
    expect(rules::thumb_due(cell, 10, 300), "a new cell is drawn");
    rules::note_thumb(&cell, false, 10);
    expect(!cell.drawn && !rules::thumb_due(cell, 100, 300), "a failed cell waits");
    expect(rules::thumb_due(cell, 310, 300), "a failed cell is tried again (it was marked drawn before)");
    rules::note_thumb(&cell, true, 310);
    expect(cell.drawn && !rules::thumb_due(cell, 10000, 300), "a drawn cell isn't drawn again");
}

void check_drops()
{
    const rules::DropTicket ticket = {.piece = "rail_a", .level_loads_ = 3};
    expect(rules::drop_fate(ticket, "rail_a", true, 3) == rules::DropFate::kPlace, "its piece cut out: placed");
    expect(rules::drop_fate(ticket, "bench_b", true, 3) == rules::DropFate::kWait,
           "another piece cut out: the drop waits (it was placed with the other's)");
    expect(rules::drop_fate(ticket, "rail_a", false, 3) == rules::DropFate::kLost, "its cut-out failed: let go, said");
    expect(rules::drop_fate(ticket, "rail_a", true, 4) == rules::DropFate::kStale, "another level up: not placed there");
}

V3 turned_by(V3 axis, float radians, V3 v)
{
    // Rodrigues: v cos + (k x v) sin + k (k.v)(1 - cos)
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const V3 cross = {.x = axis.y * v.z - axis.z * v.y, .y = axis.z * v.x - axis.x * v.z, .z = axis.x * v.y - axis.y * v.x};
    return v * c + cross * s + axis * (le::get_dot(axis, v) * (1.0F - c));
}

le::Orientation turn_of(V3 axis, float radians)
{
    le::Orientation turn;
    for (int i = 0; i < 3; ++i) {
        core::at(turn.axes, i) = turned_by(axis, radians, core::at(kWorld, i));
    }
    return turn;
}

void check_mesh_signature()
{
    const std::vector<V3> box = {{.x = 0, .y = 0, .z = 0}, {.x = 2, .y = 0, .z = 0}, {.x = 2, .y = 1, .z = 0}, {.x = 0, .y = 1, .z = 0},
                                 {.x = 0, .y = 0, .z = 3}, {.x = 2, .y = 0, .z = 3}, {.x = 2, .y = 1, .z = 3}, {.x = 0, .y = 1, .z = 3}};
    std::vector<V3> moved;
    const V3 axis = le::make_unit({.x = 1.0F, .y = 2.0F, .z = 0.5F});
    for (const V3 v : box) {
        moved.push_back(turned_by(axis, 0.7F, v) + V3{.x = 100.0F, .y = -5.0F, .z = 40.0F});
    }
    expect(rules::mesh_signature(box) == rules::mesh_signature(moved), "the same mesh moved and turned matches");
    // Another mesh with the same box (the old test: the bounds' size) - a wedge.
    std::vector<V3> wedge = box;
    core::at(wedge, 6) = {.x = 2, .y = 0.5F, .z = 3};
    expect(rules::mesh_signature(box) != rules::mesh_signature(wedge), "a different mesh doesn't");
    expect(rules::mesh_signature({}) == 0U, "no vertices: 0");
}

void check_names()
{
    expect(rules::duplicate_names({"Gap A", "gap a", "B", "GAP A", "B"}) == std::vector<std::string>{"gap a", "B"},
           "duplicates, letter case aside, each once");
    expect(rules::missing_names({"Kicker", "Roof gap"}, {"roof GAP"}) == std::vector<std::string>{"Kicker"}, "missing gaps found");
    const std::vector<std::string> names = {"TRG_CTF_Red", "TRG_CTF_Red_Base", "TRG_CTF_Blue", "ed_crown01"};
    auto is_flag = [](const std::string& name) { return name.starts_with("TRG_CTF_") && !name.ends_with("_Base"); };
    expect(rules::flag_set_partner(names, "TRG_CTF_Red", is_flag) == "TRG_CTF_Red_Base", "a flag's base");
    expect(rules::flag_set_partner(names, "TRG_CTF_Red_Base", is_flag) == "TRG_CTF_Red", "a base's flag");
    expect(rules::flag_set_partner(names, "TRG_CTF_Blue", is_flag).empty(), "a flag without a base: none");
    expect(rules::flag_set_partner(names, "ed_crown01", is_flag).empty(), "not a flag set: none");
}

void check_clip_anchor()
{
    const V3 at = {.x = 12.5F, .y = -3.25F, .z = 1000.0F};
    V3 back{};
    const std::string line = "# thug2-decomp clipboard - 3 things from nj" + rules::clip_anchor_text(at);
    expect(rules::read_clip_anchor(line, &back) && close_to(back, at, 1e-3F), "a clip says where it stood");
    expect(rules::read_clip_anchor(line + "\r", &back) && close_to(back, at, 1e-3F),
           "a clip read back from the Windows clipboard (its line ends in \\r)");
    expect(!rules::read_clip_anchor("# thug2-decomp clipboard - 3 things from nj", &back), "an old clip: pasted in place");
    expect(!rules::read_clip_anchor("# thug2-decomp clipboard - 1 things from x @ 1 two 3", &back), "a bad anchor is none");
    expect(rules::compare_names("rail_B", "RAIL_a") > 0 && rules::compare_names("Abc", "abcd") < 0 &&
               rules::compare_names("SKY", "sky") == 0,
           "names in order, letter case aside");
}

void check_axis_angle()
{
    const std::vector<std::pair<V3, float>> cases = {
        {{.x = 0.0F, .y = 1.0F, .z = 0.0F}, 0.3F},
        {le::make_unit({.x = 1.0F, .y = 1.0F, .z = 0.0F}), 1.2F},
        {le::make_unit({.x = -0.2F, .y = 0.4F, .z = 0.9F}), 2.9F},
        {{.x = 1.0F, .y = 0.0F, .z = 0.0F}, 3.14159265F},
        {le::make_unit({.x = 0.0F, .y = 1.0F, .z = 1.0F}), 3.14159265F},
    };
    for (const auto& [axis, radians] : cases) {
        V3 got_axis{};
        float got = 0.0F;
        const bool turned = rules::axis_angle_of(turn_of(axis, radians), &got_axis, &got);
        // (half a turn about k is half a turn about -k)
        const bool same = turned && close_to(got, radians, 1e-3F) &&
                          (close_to(got_axis, axis, 1e-3F) || (radians > 3.14F && close_to(got_axis * -1.0F, axis, 1e-3F)));
        // The turn rebuilt from what came out matches the one given.
        bool rebuilt = turned;
        for (int i = 0; turned && i < 3; ++i) {
            rebuilt = rebuilt && close_to(turned_by(got_axis, got, core::at(kWorld, i)), turned_by(axis, radians, core::at(kWorld, i)), 1e-3F);
        }
        expect(same && rebuilt, "axis and angle of a turn of " + std::to_string(radians));
    }
    V3 axis{};
    float radians = 0.0F;
    expect(!rules::axis_angle_of(le::Orientation{}, &axis, &radians), "no turn: none");
}

void check_gap_partner()
{
    namespace tr = le::triggers;
    std::vector<tr::Added> added(3);
    core::at(added, 0).spec.kind = tr::Kind::kGapStart;
    core::at(added, 0).spec.gap = "Roof";
    core::at(added, 0).alive = true;
    core::at(added, 1).spec.kind = tr::Kind::kGapEnd;
    core::at(added, 1).spec.gap = "roof";
    core::at(added, 1).alive = false; // (deleted: its spec stays for undo)
    core::at(added, 2).spec.kind = tr::Kind::kKill;
    core::at(added, 2).alive = true;
    expect(tr::live_partner(added, 0) < 0, "a gap whose end was deleted has no end");
    core::at(added, 1).alive = true;
    expect(tr::live_partner(added, 0) == 1 && tr::live_partner(added, 1) == 0, "both ends live: paired, letter case aside");
    expect(tr::live_partner(added, 2) < 0, "a kill box has no partner");
}


// (EDSETS2) layers and parenting: members' text, one layer per thing, the records, no loops, the children taken along.
void check_layers()
{
    namespace og = frontend::level_editor::organize;
    using og::Member;
    const Member rail{.kind = 'n', .id = 0x1234ABCDU};
    const Member box{.kind = 'o', .id = 0x00000010U};
    const Member piece{.kind = 's', .id = 0xDEADBEEFU};
    Member read{};
    expect(og::member_text(piece) == "s:DEADBEEF" && og::member_of_text("s:DEADBEEF", &read) && read == piece,
           "a member's text round-trips");
    expect(!og::member_of_text("x:DEADBEEF", &read) && !og::member_of_text("s:DEADBEE", &read),
           "a bad member's text is refused");
    std::vector<og::Layer> layers;
    std::string why;
    expect(og::make_layer(&layers, " Props ", &why) && layers.size() == 1 && layers.front().name == "Props",
           "a layer made, its name trimmed");
    expect(!og::make_layer(&layers, "Props", &why) && !why.empty(), "a second layer of the same name is refused");
    expect(!og::make_layer(&layers, "  ", &why), "a layer needs a name");
    expect(og::make_layer(&layers, "Rails", &why), "a second layer made");
    og::put_in_layer(&layers, 0, {box, piece});
    og::put_in_layer(&layers, 1, {rail, piece});
    expect(og::layer_of(layers, piece) == 1 && og::layer_of(layers, box) == 0 && layers.front().members.size() == 1,
           "a thing is in one layer at most: moving it takes it out of the other");
    og::put_in_layer(&layers, 9, {rail});
    expect(og::layer_of(layers, rail) < 0, "an index past the layers takes a thing out of every layer");
    layers.at(1).shown = false;
    layers.at(1).locked = true;
    const std::string record = og::layer_record(layers.at(1), "Rails");
    expect(record == "Rails hl s:DEADBEEF", "a hidden, locked layer's record");
    expect(og::layer_record(layers.front(), "Props") == "Props - o:00000010", "a plain layer's record");
    og::Layer back;
    std::vector<og::Layer> none;
    expect(og::read_layer_record("Rails", "hl", "s:DEADBEEF", none, &back) && back == layers.at(1),
           "a layer's record read back as written");
    expect(og::read_layer_record("Empty", "-", "-", none, &back) && back.members.empty() && back.shown && !back.locked,
           "an empty layer read back");
    expect(!og::read_layer_record("Rails", "hl", "s:DEADBEEF", layers, &back),
           "a second layer of a name already read is refused");
    expect(!og::read_layer_record("More", "-", "s:DEADBEEF", layers, &back),
           "a layer naming a thing already in another is refused");
    expect(!og::read_layer_record("More", "x", "-", none, &back), "unknown layer flags are refused");

    std::vector<og::Parent> parents;
    expect(!og::set_parent(&parents, box, box, &why), "a thing can't be its own parent");
    expect(og::set_parent(&parents, piece, box, &why) && og::set_parent(&parents, rail, piece, &why),
           "a chain of parents: rail -> piece -> box");
    expect(!og::set_parent(&parents, box, rail, &why) && !why.empty(), "a parent that would make a loop is refused");
    expect(og::descendants(parents, {box}) == std::vector<Member>{piece, rail}, "a parent's children and theirs");
    expect(og::descendants(parents, {box, piece}) == std::vector<Member>{rail},
           "children already in the selection aren't taken twice");
    expect(og::descendants(parents, {rail}).empty(), "a thing with no children takes none");
    expect(og::set_parent(&parents, rail, box, &why) && *og::parent_of(parents, rail) == box && parents.size() == 2,
           "a new parent replaces the old one");
    og::clear_parent(&parents, rail);
    expect(og::parent_of(parents, rail) == nullptr && og::descendants(parents, {box}) == std::vector<Member>{piece},
           "a cleared parent lets the child go");
}

// (EDSETS) sets: names, membership by the engine's prefix rule, renames in a layout's text, a goal's start / end ops
// and the records.
void check_sets()
{
    namespace sr = frontend::level_editor::set_rules;
    std::string why;
    expect(sr::valid_set_name("Ramps2", &why) && why.empty(), "a set name of letters and digits is good");
    expect(!sr::valid_set_name("", &why) && !why.empty(), "an empty set name is refused, with a reason");
    expect(!sr::valid_set_name("2Ramps"), "a set name starting with a digit is refused");
    expect(!sr::valid_set_name("My_Set"), "a set name with _ is refused (the prefix stops at the first _)");
    expect(!sr::valid_set_name("TRG") && !sr::valid_set_name("ed") && !sr::valid_set_name("ED"),
           "TRG and ed can't be set names");
    expect(!sr::valid_set_name("ABCDEFGHIJKLMNOPQRSTU"), "21 letters is too long");
    expect(sr::is_member("Ramps_rail01", "Ramps") && sr::is_member("ramps_piece01", "RAMPS"),
           "<set>_<stem> is a member, letter case aside");
    expect(!sr::is_member("Rampsrail01", "Ramps") && !sr::is_member("Ramps_", "Ramps") &&
               !sr::is_member("Ramps2_rail01", "Ramps"),
           "only <set>_ and something after it is a member");
    const std::vector<std::string> sets = {"Ramps", "RampsBig"};
    expect(sr::set_of("RampsBig_rail01", sets) == "RampsBig" && sr::set_of("Ramps_rail01", sets) == "Ramps" &&
               sr::set_of("ed_rail01", sets).empty(),
           "a node's set by its prefix");
    expect(sr::stem_of("ed_rail01", sets) == "rail01" && sr::stem_of("Ramps_rail01", sets) == "rail01" &&
               sr::stem_of("Other01", sets) == "Other01",
           "a node's stem without ed_ or its set");
    expect(sr::name_in_set("ed_proxim03", "Ramps", sets) == "Ramps_proxim03" &&
               sr::name_out_of_set("Ramps_proxim03", sets) == "ed_proxim03" &&
               sr::name_in_set("Ramps_rail02", "RampsBig", sets) == "RampsBig_rail02",
           "a node's name into, out of and between sets");
    int count = 0;
    const std::string text = "point ed_rail01 1 2 3\nlinks ed_rail01 ed_rail010\nlabel 0x1A2B3C4D \"x\"\nlock 1a2b3c4d\n"
                             "trigger ed_rail01Script ED_RAIL01\n";
    const std::string renamed = sr::renamed_in_text(text, "ed_rail01", "Ramps_rail01", 0x1A2B3C4DU, 0x00000F0FU, &count);
    expect(renamed == "point Ramps_rail01 1 2 3\nlinks Ramps_rail01 ed_rail010\nlabel 0x00000F0F \"x\"\nlock 00000F0F\n"
                      "trigger ed_rail01Script Ramps_rail01\n" &&
               count == 5,
           "a rename changes the whole name and its checksum, not longer words");
    sr::GoalSets owned{.appear = {"Ramps"}, .hidden = {"Wall"}, .keep = true};
    expect(!sr::empty(owned) && sr::links_problem(owned).empty(), "a goal owning two sets is fine");
    const std::vector<sr::SetOp> start = sr::start_ops(owned);
    expect(start.size() == 2 && core::at(start, 0).create && core::at(start, 0).set == "Ramps" && !core::at(start, 1).create &&
               core::at(start, 1).set == "Wall",
           "a goal starting makes its Appears sets and takes away its Hidden ones");
    const std::vector<sr::SetOp> end = sr::end_ops(owned, [](const std::string& set) { return set == "Wall"; });
    expect(end.size() == 2 && !core::at(end, 0).create && core::at(end, 0).set == "Ramps" && core::at(end, 1).create && core::at(end, 1).set == "Wall",
           "a goal ending puts each set back as the level starts it");
    sr::GoalSets twice{.appear = {"Ramps"}, .hidden = {"ramps"}, .keep = false};
    expect(!sr::links_problem(twice).empty(), "a set that both appears and hides is a problem");
    sr::Set set;
    expect(sr::set_record({.name = "Ramps", .starts_on = false}) == "nodeset Ramps off" &&
               sr::read_set_record("nodeset Ramps off", &set) && set.name == "Ramps" && !set.starts_on,
           "a set's record written and read back");
    expect(sr::read_set_record("nodeset Wall on", &set) && set.starts_on, "on at the start read back");
    expect(!sr::read_set_record("nodeset Wall maybe", &set) && !sr::read_set_record("nodeset 2x on", &set) &&
               !sr::read_set_record("nodeset Wall on extra", &set),
           "a malformed set record is refused");
    std::string piece;
    expect(sr::piece_record("Ramps_piece01") == "setpiece Ramps_piece01" &&
               sr::read_piece_record("setpiece Ramps_piece01", &piece) && piece == "Ramps_piece01",
           "a set piece's record written and read back");
    // (B18) a gap renamed in a goal's list of gaps: every mention, letter case aside, nothing else
    std::vector<std::string> gaps = {"Roof Gap", "Kicker", "roof gap"};
    expect(frontend::level_editor::rules::renamed_in_list(&gaps, "ROOF GAP", "Big Roof") == 2 &&
               gaps == std::vector<std::string>{"Big Roof", "Kicker", "Big Roof"},
           "a gap renamed is renamed in the goal's gaps");
    expect(!sr::read_piece_record("setpiece", &piece) && !sr::read_piece_record("setpiece a b", &piece),
           "a malformed piece record is refused");
}
} // namespace

int main(int argc, char** argv)
{
    no_error_dialogs();
    // (`--sample-ts` / `--sample-q`: the script rules' sample file printed in TypeScript / Q, nothing else -
    // tools/editor_script.test.ts and tools/editor_q.test.ts compile them)
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() == 2 && std::string_view(core::at(args, 1)) == "--sample-ts") {
        return print_sample(frontend::level_editor::script_rules::Lang::kTs) ? 0 : 1;
    }
    if (args.size() == 2 && std::string_view(core::at(args, 1)) == "--sample-q") {
        return print_sample(frontend::level_editor::script_rules::Lang::kQ) ? 0 : 1;
    }
    // (`--typing`: the Script panel's typing alone - typing_checks.cpp)
    if (args.size() == 2 && std::string_view(core::at(args, 1)) == "--typing") {
        return typing_checks();
    }
    check_scale_spread();
    check_along_axis();
    check_chains();
    check_fresh_names();
    check_thumbs();
    check_drops();
    check_mesh_signature();
    check_names();
    check_clip_anchor();
    check_axis_angle();
    check_gap_partner();
    check_sets();
    check_layers();
    const int work_failures = work_checks();
    const int ui_failures = ui_checks();
    const int make_failures = make_checks();
    const int script_failures = script_checks() + script_text_checks() + typing_checks() + q_checks();
    const int content_failures = content_checks();
    std::printf("%d passed, %d failed\n", g_passes, g_failures);
    return g_failures == 0 && work_failures == 0 && ui_failures == 0 && make_failures == 0 && script_failures == 0 &&
                   content_failures == 0
               ? 0
               : 1;
}
