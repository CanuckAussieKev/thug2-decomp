// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor's rules for making and sharing
// levels and for placing (editor/level_editor_make_rules.h, round EDMAKE), offline:
//   - edited copies: a new copy's key is never the level's own, another taken key or 0; the files that go with a copy
//     (every "<key>.<rest>" but the layout's own) renamed for the new key; names tidied and kept apart;
//   - the share file: written and read back whole (every part, an empty line, a line that reads "end"), a part of a
//     kind this build doesn't know kept, a cut-short file / a newer version / a stray line refused with the line;
//     base64 both ways;
//   - array and radial duplicates: the places and turns, and the repeat step that makes each from the source;
//   - mirroring: places and headings reflected (each heading's facing checked against the reflection); which scales turn a piece inside out, the strip that winds every triangle the other way (checked
//     triangle by triangle against the strip's own winding rule), a face's corners flipped;
//   - edge and face snapping, the grid's height, the held piece's turn and raise;
//   - the play options kept in range.
// Run from editor_check.cpp's main (make_checks()).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "editor/level_editor.h"
#include "editor/level_editor_make_rules.h"

namespace {

namespace mr = frontend::level_editor::make_rules;
using frontend::level_editor::V3;

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

bool near(float a, float b, float within = 1e-3F) { return std::fabs(a - b) <= within; }
bool near(V3 a, V3 b, float within = 1e-3F) { return near(a.x, b.x, within) && near(a.y, b.y, within) && near(a.z, b.z, within); }

void check_copies()
{
    constexpr uint32_t kScene = 0x34E098ECU;
    std::vector<uint32_t> taken = {};
    const uint32_t first = mr::fresh_copy_key(kScene, [&](uint32_t key) { return key == kScene; });
    expect(first != 0U && first != kScene, "a new copy's key is not the level's own scene");
    taken.push_back(first);
    const uint32_t second = mr::fresh_copy_key(kScene, [&](uint32_t key) {
        return key == kScene || std::find(taken.begin(), taken.end(), key) != taken.end();
    });
    expect(second != 0U && second != first && second != kScene, "the next copy's key is another one");
    expect(mr::fresh_copy_key(kScene, [](uint32_t) { return true; }) == 0U, "every key taken: none");
    expect(mr::fresh_copy_key(kScene, [&](uint32_t key) { return key == kScene; }) == first,
           "the same level and folder give the same key (deterministic)");

    expect(mr::sidecar_for("34E098EC.cameras.txt", kScene, 0x0000ABCDU) == std::optional<std::string>("0000ABCD.cameras.txt"),
           "a copy's cameras go with it");
    expect(mr::sidecar_for("34e098ec.trails.txt", kScene, 0x0000ABCDU) == std::optional<std::string>("0000ABCD.trails.txt"),
           "a key's hex digits in lower case are the copy's too");
    expect(mr::sidecar_for("34E098EC.My Snapshot.txt", kScene, 1U) == std::optional<std::string>("00000001.My Snapshot.txt"),
           "a snapshot goes with it");
    expect(mr::sidecar_for("34E098EC.card.png", kScene, 1U).has_value(), "the card's picture goes with it");
    for (const char* own : {"34E098EC.txt", "34E098EC.txt.bak", "34E098EC.autosave.txt", "34E098EC.autosave.later.txt",
                            "34E098EC.unreadable.txt", "34E098EC.unreadable-3.txt", "34E098EC.txt.tmp"}) {
        expect(!mr::sidecar_for(own, kScene, 1U).has_value(), std::string("the layout's own file stays: ") + own);
    }
    expect(!mr::sidecar_for("ABCDEF01.cameras.txt", kScene, 1U).has_value(), "another copy's file isn't this one's");
    expect(!mr::sidecar_for("34E098EC", kScene, 1U).has_value() && !mr::sidecar_for("34E098EC.", kScene, 1U).has_value(),
           "a bare key is no file of the copy");

    expect(mr::tidy_name("  My   Park\t ") == "My Park", "a name's spaces tidied");
    expect(mr::tidy_name(std::string("a\x01" "b")) == "ab", "control characters dropped");
    expect(mr::tidy_name(std::string(60, 'x')).size() == mr::kNameMost, "a name cut to its longest");
    expect(mr::tidy_name(std::string(39, 'x') + "\xC3\xA9") == std::string(39, 'x'), "never cut inside a letter");
    expect(mr::free_name("Bowl", {"bowl", "Bowl 2"}) == "Bowl 3", "a name kept apart from the others, case aside");
    expect(mr::free_name("Bowl", {"Park"}) == "Bowl", "a free name stays");
}

void check_share()
{
    mr::Share share;
    share.base_load = "Load_BO";
    share.base_scene = 0x34E098ECU;
    share.name = "Boston Bowl";
    share.parts.push_back({.kind = "layout", .name = "", .lines = {"thug2-decomp layout 2", "scene 34E098EC", "", "end"}});
    share.parts.push_back({.kind = "file", .name = "cameras.txt", .lines = {"camera 1 2 3"}});
    share.parts.push_back({.kind = "pack", .name = "pp_la_fire_tender LA Fire_Tender", .lines = {}});
    share.parts.push_back({.kind = "sets", .name = "", .lines = {"a later kind's line"}});
    const std::string text = mr::share_text(share);
    mr::Share back;
    int line = 0;
    std::string why;
    expect(mr::read_share(text, &back, &line, &why), "a share file reads back");
    expect(back.base_load == "Load_BO" && back.base_scene == 0x34E098ECU && back.name == "Boston Bowl", "its level and name");
    bool same = back.parts.size() == share.parts.size();
    for (std::size_t i = 0; same && i < back.parts.size(); ++i) {
        same = core::at(back.parts, i).kind == core::at(share.parts, i).kind &&
               core::at(back.parts, i).name == core::at(share.parts, i).name &&
               core::at(back.parts, i).lines == core::at(share.parts, i).lines;
    }
    expect(same, "every part whole - an empty line and a line reading \"end\" inside a part kept");
    expect(back.parts.size() == 4 && back.parts.back().kind == "sets", "a kind this build doesn't know is kept as read");

    mr::Share refused;
    expect(!mr::read_share(text.substr(0, text.rfind("end")), &refused, &line, &why) && why.find("cut short") != std::string::npos,
           "a file cut short inside a part is refused");
    expect(!mr::read_share("thug2-decomp shared level 9\nbase Load_BO 34E098EC\n", &refused, &line, &why) &&
               why.find("newer") != std::string::npos && line == 1,
           "a newer version is refused, said");
    expect(!mr::read_share("thug2-decomp layout 2\n", &refused, &line, &why), "a layout isn't a share file");
    expect(!mr::read_share("thug2-decomp shared level 1\nbase Load_BO 34E098EC\npart layout\nstray\nend\n", &refused, &line, &why) &&
               line == 4,
           "a part's line without its \"| \" is refused at its line");
    expect(!mr::read_share("thug2-decomp shared level 1\nname x\n", &refused, &line, &why), "a share without its level is refused");
    expect(mr::read_share("thug2-decomp shared level 1\r\nbase Load_BO 34E098EC\r\n# a note\r\nlater thing\r\n", &refused, &line, &why),
           "CRLF, comments and a later version's lines between parts read");

    expect(mr::share_file_name("Boston Bowl!") == "Boston_Bowl.thug2level", "a share file's name from the level's");
    expect(mr::share_file_name("***") == "level.thug2level", "nothing usable: \"level\"");

    const std::vector<uint8_t> bytes = {0x00, 0xFF, 0x10, 0x89, 0x50, 0x4E, 0x47};
    for (std::size_t n = 0; n <= bytes.size(); ++n) {
        const std::vector<uint8_t> part(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n));
        std::vector<uint8_t> round;
        expect(mr::from_base64(mr::to_base64(part), &round) && round == part, "base64 both ways, " + std::to_string(n) + " bytes");
    }
    expect(mr::to_base64(std::vector<uint8_t>{'M', 'a', 'n'}) == "TWFu", "base64 as RFC 4648");
    std::vector<uint8_t> none;
    expect(!mr::from_base64("TWF", &none) && !mr::from_base64("TW=u", &none) && !mr::from_base64("T*Fu", &none),
           "not base64: refused");
    expect(mr::pack_id("LA", "Fire_Tender") == "pp_la_fire_tender", "a pack's id from its level and piece");
    // (EDSETS2) layers and parents as parts of their own
    const std::vector<std::string> layout = {"thug2-decomp layout 2", "scene 34E098EC", "layer Props h s:035DBFA2",
                                             "group G s:035DBFA2", "parent s:035C6739 n:0C3333B2", ""};
    const mr::LayoutParts split = mr::split_layout(layout);
    expect(split.layers == std::vector<std::string>{"layer Props h s:035DBFA2"} &&
               split.parents == std::vector<std::string>{"parent s:035C6739 n:0C3333B2"} && split.layout.size() == 4,
           "a layout's layer and parent lines split into their own parts");
    const std::vector<std::string> joined = mr::join_layout(split);
    expect(mr::split_layout(joined).layers == split.layers && mr::split_layout(joined).parents == split.parents &&
               joined.size() == layout.size() && joined.back().empty(),
           "the parts put back together: every line, the blank end last");
    mr::LayoutParts stray = split;
    stray.layers.emplace_back("group X s:035DBFA2");
    expect(mr::join_layout(stray).size() == layout.size(), "a line of another kind in the layers part is left out");
}

void check_arrays()
{
    const V3 pos{.x = 100.0F, .y = 0.0F, .z = 0.0F};
    const std::vector<mr::CopyPlace> row = mr::array_places(pos, {.x = 50.0F, .y = 10.0F, .z = 0.0F}, 3);
    expect(row.size() == 3 && near(row.back().pos, {.x = 250.0F, .y = 30.0F, .z = 0.0F}) && row.back().turn == 0.0F,
           "an array: the offset again each copy");
    expect(mr::array_places(pos, {}, 500).size() == static_cast<std::size_t>(mr::kMostCopies), "at most 64 copies");

    const V3 centre{};
    const std::vector<mr::CopyPlace> ring = mr::radial_places(pos, centre, 3, 360.0F);
    expect(ring.size() == 3 && near(ring.at(1).pos, {.x = -100.0F, .y = 0.0F, .z = 0.0F}, 1e-2F) &&
               near(ring.at(1).turn, 3.14159265F),
           "a whole turn: four places round it, the source one of them (the second copy opposite)");
    expect(near(ring.at(0).pos, {.x = 0.0F, .y = 0.0F, .z = -100.0F}, 1e-2F),
           "turned as turn_about_up turns (+z towards +x): +x goes to -z");
    const std::vector<mr::CopyPlace> arc = mr::radial_places(pos, centre, 2, 90.0F);
    expect(arc.size() == 2 && near(arc.back().turn, 1.5707963F) && near(arc.back().pos, {.x = 0.0F, .y = 0.0F, .z = -100.0F}, 1e-2F),
           "part of a turn: the last copy at its end");
    bool made = true;
    for (const mr::CopyPlace& place : ring) {
        const V3 offset = mr::unturned_offset(pos, place);
        made = made && near(pos + frontend::level_editor::turn_about_up(offset, place.turn), place.pos, 1e-2F);
    }
    expect(made, "the repeat step from the source lands each copy at its place");
}

// The triangles a strip draws, each as the strip's rule winds it (even ones a b c, odd ones b a c), degenerate ones out.
std::vector<std::array<uint16_t, 3>> strip_triangles(const std::vector<uint16_t>& strip)
{
    std::vector<std::array<uint16_t, 3>> out;
    for (std::size_t i = 2; i < strip.size(); ++i) {
        const uint16_t a = strip.at(i - 2);
        const uint16_t b = strip.at(i - 1);
        const uint16_t c = strip.at(i);
        if (a == b || b == c || a == c) {
            continue;
        }
        out.push_back(i % 2 == 0 ? std::array<uint16_t, 3>{a, b, c} : std::array<uint16_t, 3>{b, a, c});
    }
    return out;
}

// Whether two triangles are the same corners wound the other way.
bool reversed(const std::array<uint16_t, 3>& t, const std::array<uint16_t, 3>& u)
{
    for (int r = 0; r < 3; ++r) {
        if (t.at(0) == u.at(static_cast<std::size_t>(r)) && t.at(1) == u.at(static_cast<std::size_t>((r + 2) % 3)) &&
            t.at(2) == u.at(static_cast<std::size_t>((r + 1) % 3))) {
            return true;
        }
    }
    return false;
}

// A heading's facing (as turn_about_up turns +z).
V3 facing(float heading) { return frontend::level_editor::turn_about_up({.x = 0.0F, .y = 0.0F, .z = 1.0F}, heading); }

void check_mirror()
{
    const V3 middle{.x = 100.0F, .y = 0.0F, .z = -50.0F};
    expect(near(mr::mirror_place({.x = 130.0F, .y = 7.0F, .z = 5.0F}, middle, 0), {.x = 70.0F, .y = 7.0F, .z = 5.0F}) &&
               near(mr::mirror_place({.x = 130.0F, .y = 7.0F, .z = 5.0F}, middle, 2), {.x = 130.0F, .y = 7.0F, .z = -105.0F}),
           "a place mirrored across the plane through the middle");
    bool facings = true;
    for (const float heading : {0.0F, 0.5F, 1.5707963F, 2.5F, -1.0F, 3.1F}) {
        const V3 before = facing(heading);
        const V3 across_x = facing(mr::mirror_heading(heading, 0));
        const V3 across_z = facing(mr::mirror_heading(heading, 2));
        facings = facings && near(across_x, {.x = -before.x, .y = 0.0F, .z = before.z}) &&
                  near(across_z, {.x = before.x, .y = 0.0F, .z = -before.z});
    }
    expect(facings, "a heading mirrored: its facing reflected across the plane (X and Z)");
    expect(!mr::turns_inside_out({.x = 1.0F, .y = 1.0F, .z = 1.0F}), "a plain scale doesn't turn a piece inside out");
    expect(mr::turns_inside_out({.x = -1.0F, .y = 1.0F, .z = 1.0F}), "one axis mirrored does");
    expect(!mr::turns_inside_out({.x = -1.0F, .y = 1.0F, .z = -2.0F}), "two mirrored axes are a half turn");
    expect(near(mr::mirrored({.x = 2.0F, .y = 1.0F, .z = 1.0F}, 0), {.x = -2.0F, .y = 1.0F, .z = 1.0F}) &&
               near(mr::mirrored(mr::mirrored({.x = 2.0F, .y = 1.0F, .z = 1.0F}, 2), 2), {.x = 2.0F, .y = 1.0F, .z = 1.0F}),
           "mirrored along an axis, and back");
    for (const std::vector<uint16_t>& strip : {std::vector<uint16_t>{0, 1, 2, 3, 4, 5}, std::vector<uint16_t>{0, 1, 2, 3, 4},
                                               std::vector<uint16_t>{0, 1, 2, 2, 5, 5, 6, 7, 8}}) {
        const auto before = strip_triangles(strip);
        const auto after = strip_triangles(mr::flipped_strip(strip));
        bool all = before.size() == after.size() && !before.empty();
        for (std::size_t i = 0; all && i < before.size(); ++i) {
            all = reversed(before.at(i), after.at(i));
        }
        expect(all, "the flipped strip draws every triangle the other way round (" + std::to_string(strip.size()) + " indices)");
    }
    expect(mr::flipped_strip(std::vector<uint16_t>{}).empty(), "an empty strip stays empty");
    std::array<uint32_t, 3> corners = {7, 8, 9};
    mr::flip_face_corners(corners);
    expect(corners == std::array<uint32_t, 3>{7, 9, 8}, "a face's corners flipped");
}

void check_snapping()
{
    expect(near(mr::nearest_on_segment({}, {.x = 10.0F, .y = 0.0F, .z = 0.0F}, {.x = 4.0F, .y = 3.0F, .z = 0.0F}),
                {.x = 4.0F, .y = 0.0F, .z = 0.0F}),
           "the nearest point on an edge");
    expect(near(mr::nearest_on_segment({}, {.x = 10.0F, .y = 0.0F, .z = 0.0F}, {.x = 14.0F, .y = 3.0F, .z = 0.0F}),
                {.x = 10.0F, .y = 0.0F, .z = 0.0F}),
           "past its end: its end");
    const std::array<V3, 3> triangle = {{{}, {.x = 10.0F, .y = 0.0F, .z = 0.0F}, {.x = 0.0F, .y = 0.0F, .z = 10.0F}}};
    expect(near(mr::nearest_on_edges(triangle, {.x = 6.0F, .y = 0.0F, .z = 5.0F}), {.x = 5.5F, .y = 0.0F, .z = 4.5F}),
           "inside a triangle: the nearest of its edges (the long one)");
    const std::vector<V3> box = {{.x = -5.0F, .y = 0.0F, .z = -5.0F}, {.x = 5.0F, .y = 20.0F, .z = 5.0F}};
    const V3 pos{.x = 0.0F, .y = 0.0F, .z = 0.0F};
    expect(near(mr::flush_on_face(pos, box, {.x = 30.0F, .y = 50.0F, .z = 0.0F}, {.x = 0.0F, .y = 1.0F, .z = 0.0F}),
                {.x = 30.0F, .y = 50.0F, .z = 0.0F}),
           "face snapping onto a floor: its bottom on it, as surface snapping");
    expect(near(mr::flush_on_face(pos, box, {.x = 100.0F, .y = 10.0F, .z = 0.0F}, {.x = -1.0F, .y = 0.0F, .z = 0.0F}),
                {.x = 95.0F, .y = 10.0F, .z = 0.0F}),
           "onto a wall facing -x: the box's +x side against it");
    expect(near(mr::flush_on_face(pos, box, {.x = 0.0F, .y = 100.0F, .z = 0.0F}, {.x = 0.0F, .y = -1.0F, .z = 0.0F}),
                {.x = 0.0F, .y = 80.0F, .z = 0.0F}),
           "under a ceiling: its top against it");
    expect(near(mr::snap_height(37.0F, 10.0F, 25.0F), 35.0F) && near(mr::snap_height(37.0F, 10.0F, 0.0F), 37.0F),
           "a height on the grid from the grid's height");
    V3 hit{};
    expect(mr::on_grid_plane({.origin = {.x = 0.0F, .y = 100.0F, .z = 0.0F}, .dir = {.x = 1.0F, .y = -1.0F, .z = 0.0F}}, 50.0F, &hit) &&
               near(hit, {.x = 50.0F, .y = 50.0F, .z = 0.0F}),
           "the cursor's ray meets the grid's plane");
    expect(!mr::on_grid_plane({.origin = {.x = 0.0F, .y = 100.0F, .z = 0.0F}, .dir = {.x = 0.0F, .y = 1.0F, .z = 0.0F}}, 50.0F, &hit),
           "a ray away from the plane meets it nowhere");

    const mr::GridView fine = mr::grid_view(5.0F);
    const mr::GridView none = mr::grid_view(0.0F);
    const mr::GridView coarse = mr::grid_view(500.0F);
    expect(near(fine.spacing, 5.0F) && near(fine.radius, 75.0F) && near(none.spacing, 100.0F) &&
               near(coarse.radius, mr::kGridRadiusMost),
           "the grid shown follows the Grid Size (30 lines across, at most 3000 out)");
    const V3 at{.x = 100.0F, .y = 0.0F, .z = 50.0F};
    const std::array<float, 16> turn = mr::turn_matrix_about(at, 1.5707963F);
    const V3 p{.x = 130.0F, .y = 7.0F, .z = 50.0F};
    // (a point times the row-vector matrix)
    const V3 q{.x = (p.x * turn.at(0)) + (p.y * turn.at(4)) + (p.z * turn.at(8)) + turn.at(12),
               .y = (p.x * turn.at(1)) + (p.y * turn.at(5)) + (p.z * turn.at(9)) + turn.at(13),
               .z = (p.x * turn.at(2)) + (p.y * turn.at(6)) + (p.z * turn.at(10)) + turn.at(14)};
    expect(near(q, at + frontend::level_editor::turn_about_up(p - at, 1.5707963F), 1e-2F) &&
               near(q, {.x = 100.0F, .y = 7.0F, .z = 20.0F}, 1e-2F),
           "the held piece's ghost turned about its spot as the drop turns it");
    mr::Held held;
    mr::turn_held(&held, 1);
    mr::turn_held(&held, 1);
    mr::turn_held(&held, 3);
    expect(held.quarters == 1, "R turns the held piece a quarter at a time, round past four");
    mr::turn_held(&held, -2);
    expect(held.quarters == 3, "and back");
    mr::raise_held(&held, 2.0F, 25.0F);
    mr::raise_held(&held, -1.0F, 25.0F);
    expect(near(held.raise, 25.0F), "the wheel raises it a grid step a notch");
    mr::raise_held(&held, -5.0F, 25.0F);
    expect(near(held.raise, 0.0F), "never below the surface it is held over");
    held.raise = 10.0F;
    expect(near(mr::held_spot({.x = 37.0F, .y = 5.0F, .z = -12.0F}, held, 25.0F, true), {.x = 25.0F, .y = 15.0F, .z = 0.0F}),
           "the held spot on the grid's lines, raised");
    expect(near(mr::held_spot({.x = 37.0F, .y = 5.0F, .z = -12.0F}, held, 25.0F, false), {.x = 37.0F, .y = 15.0F, .z = -12.0F}),
           "not snapping: where the cursor is, raised");
}

void check_play_options()
{
    expect(mr::confined({.stats = 99}).stats == mr::kMostStat && mr::confined({.stats = 0}).stats == -1 &&
               mr::confined({.stats = -7}).stats == -1 && mr::confined({.stats = 6}).stats == 6,
           "play stats 1..10 or the skater's own (0 is the game's 'no override')");
    const std::vector<mr::PathPoint> path = {{.pos = {.x = 0.0F, .y = 0.0F, .z = 0.0F}},
                                             {.pos = {.x = 100.0F, .y = 0.0F, .z = 0.0F}},
                                             {.pos = {.x = 500.0F, .y = 0.0F, .z = 0.0F}, .jump = true},
                                             {.pos = {.x = 500.0F, .y = 0.0F, .z = 100.0F}}};
    expect(near(mr::along_path(path, 0.25F), {.x = 50.0F, .y = 0.0F, .z = 0.0F}) &&
               near(mr::along_path(path, 0.75F), {.x = 500.0F, .y = 0.0F, .z = 50.0F}) &&
               near(mr::along_path(path, 2.0F), {.x = 500.0F, .y = 0.0F, .z = 100.0F}) &&
               near(mr::along_path({}, 0.5F), {}),
           "a run played back moves along its path by distance, a jump taking none");
}

} // namespace

// Every check above; the number that failed.
int make_checks()
{
    check_copies();
    check_share();
    check_arrays();
    check_mirror();
    check_snapping();
    check_play_options();
    std::printf("make rules: %d checks, %d failed\n", g_checked, g_failed);
    return g_failed;
}
