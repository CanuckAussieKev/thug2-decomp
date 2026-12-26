// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor's rules for new things and surfaces
// (editor/level_editor_content_rules.h, round EDCONTENT), offline:
//   - B30: shared collision of more than one part's faces split into parts by place - every face in exactly one part,
//     no part over the limit, each part a slab along the widest axis;
//   - F15: the face terrain and mesh surface records written and read back, malformed ones refused; texture
//     co-ordinate edits and vertex colour tint / paint worked out;
//   - G6: a level's .qb file (made here byte by byte, as NeverScript compiles one) read without defining anything:
//     its node array, its shared structures put in place, its scripts and name table; the kinds by rule; the fields a
//     new thing takes (nothing pointing into the source level); the assets it names; the `make` record's head.
// `--qb <file>`: a real level file read and summed up (nothing checked). Run from editor_check.cpp's main.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "editor/level_editor.h"
#include "editor/level_editor_content_rules.h"

namespace {

namespace cr = frontend::level_editor::content_rules;
namespace fields = frontend::level_editor::fields;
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

uint32_t h(const char* text) { return checksums::hash_from_text(text); }

void check_parts()
{
    expect(cr::part_count(0) == 0 && cr::part_count(1) == 1 && cr::part_count(2048) == 1 && cr::part_count(2049) == 2 &&
               cr::part_count(5000) == 3,
           "the parts a piece's collision needs (2048 faces each)");
    std::vector<V3> few = {{.x = 5, .y = 0, .z = 0}, {.x = 1, .y = 0, .z = 0}};
    expect(cr::chunk_order(few) == std::vector<int>{0, 1}, "one part's faces stay as gathered");
    // 5000 faces scattered over a long piece (along z), in a mixed-up order
    std::vector<V3> centres;
    for (int i = 0; i < 5000; ++i) {
        const int k = (i * 7919) % 5000;
        centres.push_back({.x = static_cast<float>(k % 13), .y = static_cast<float>(k % 3), .z = static_cast<float>(k) * 2.0F});
    }
    const std::vector<int> order = cr::chunk_order(centres);
    std::set<int> seen(order.begin(), order.end());
    expect(order.size() == centres.size() && seen.size() == centres.size(), "every face in exactly one part (none cut)");
    bool slabs = true;
    for (int part = 0; part + 1 < cr::part_count(static_cast<int>(order.size())); ++part) {
        float last_of_part = -1e30F;
        for (int i = part * cr::kPartFaces; i < (part + 1) * cr::kPartFaces; ++i) {
            last_of_part = std::max(last_of_part, core::at(centres, core::at(order, i)).z);
        }
        const int next = (part + 1) * cr::kPartFaces;
        slabs = slabs && core::at(centres, core::at(order, next)).z >= last_of_part;
    }
    expect(slabs, "each part a slab along the widest axis (z here): no part reaches into the next");
}

void check_terrain()
{
    const std::string text = cr::write_terrain({{.sector = 0x12AB34CDU, .faces = {{3, 20}, {9, 0}}}, {.sector = 1U, .faces = {}}});
    expect(text == "faceterrain 12AB34CD 3:20,9:0\n", "the face terrain record written (an empty sector left out): " + text);
    std::istringstream in(text.substr(std::strlen("faceterrain ")));
    cr::FaceTerrain read;
    expect(cr::read_terrain(in, &read) && read.sector == 0x12AB34CDU && read.faces.size() == 2 &&
               read.faces.at(0) == std::pair<uint16_t, uint16_t>{3, 20},
           "and read back");
    for (const char* bad : {"12AB34CD 3:20,3:4", "12AB34CD x:1", "12AB34CD 3:70000", "12AB34C 3:1", "12AB34CD", "12AB34CD 1:1 extra"}) {
        std::istringstream b(bad);
        expect(!cr::read_terrain(b, &read), std::string("a malformed face terrain record refused: ") + bad);
    }
}

// Records count a sector's meshes in its scene file's order; a geometry also holds meshes the load made (grass
// layers, after their ground mesh with its load index): file mesh k is the first geometry mesh of index k.
void check_file_meshes()
{
    const std::vector<uint16_t> plain = {0, 1, 2};
    expect(cr::file_meshes(plain) == std::vector<int>{0, 1, 2}, "a geometry of only the file's meshes: the same order");
    const std::vector<uint16_t> grass = {0, 1, 1, 1, 2, 3, 3};
    expect(cr::file_meshes(grass) == std::vector<int>{0, 1, 4, 5},
           "grass layers after their ground mesh are left out: file mesh 2 is the geometry's fifth");
    const std::vector<uint16_t> gap = {0, 2};
    expect(cr::file_meshes(gap) == std::vector<int>{0}, "an index past the next file mesh isn't one of the file's");
    expect(cr::file_meshes({}).empty(), "no meshes: none");
}

void check_surfaces()
{
    cr::MeshSurface s;
    s.sector = 0xCAFEF00DU;
    s.mesh = 2;
    expect(cr::surface_vacant(s), "a mesh changed in nothing is vacant (left out)");
    s.material = 0x11223344U;
    s.has_uv = true;
    s.uv = {.du = 0.5F, .dv = -0.25F, .su = 2.0F, .sv = 1.0F, .degrees = 90.0F};
    s.has_colour = true;
    s.colour_rgba = 0xFF4080FFU;
    s.mode = cr::ColourMode::kPaint;
    const std::string text = cr::write_surface(s);
    expect(text == "surface CAFEF00D 2 mat=11223344 uv=0.5,-0.25,2,1,90 col=FF4080FF paint\n", "the surface record written: " + text);
    std::istringstream in(text.substr(std::strlen("surface ")));
    cr::MeshSurface read;
    expect(cr::read_surface(in, &read) && read == s, "and read back the same");
    for (const char* bad : {"CAFEF00D 2 uv=1,1,0,1,0", "CAFEF00D 2 mat=0", "CAFEF00D 2 hue=3", "CAFEF00D x", "CAFEF00D 2 paint",
                            "CAFEF00D 2 uv=1,1,1"}) {
        std::istringstream b(bad);
        expect(!cr::read_surface(b, &read), std::string("a malformed surface record refused: ") + bad);
    }
    float u = 1.0F;
    float v = 0.0F;
    cr::apply_uv(s.uv, &u, &v); // (2, 0) turned a quarter: (0, 2), moved: (0.5, 1.75)
    expect(std::fabs(u - 0.5F) < 1e-5F && std::fabs(v - 1.75F) < 1e-5F, "a texture co-ordinate scaled, turned, moved");
    u = 0.3F;
    v = 0.7F;
    cr::apply_uv({}, &u, &v);
    expect(u == 0.3F && v == 0.7F && cr::uv_identity({}), "no edit leaves it");
    // stored 0xAARRGGBB: alpha 0x80, r 0x40, g 0x80, b 0xFF
    const uint32_t stored = 0x804080FFU;
    expect(cr::apply_colour(cr::ColourMode::kTint, 0x80808080U, stored) == stored, "tint by 0x80 in every channel keeps the colour");
    expect(cr::apply_colour(cr::ColourMode::kTint, 0xFF0000FFU, stored) == 0xFF800000U,
           "tint red: green and blue gone, red and alpha doubled (alpha clamped)");
    expect(cr::apply_colour(cr::ColourMode::kPaint, 0x10203040U, stored) == 0x80102030U, "paint sets red, green, blue, keeps alpha");
}

// A .qb file made byte by byte.
struct Qb {
    std::vector<uint8_t> bytes;
    void b(uint8_t v) { bytes.push_back(v); }
    void w(uint32_t v)
    {
        for (int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
    }
    void f(float v)
    {
        uint32_t word = 0;
        std::memcpy(&word, &v, 4);
        w(word);
    }
    void name(const char* text) { b(0x16); w(h(text)); }
    void eq() { b(0x07); }
    void eol() { b(0x01); }
    void key(const char* k, const char* value) { name(k); eq(); name(value); eol(); }
    void str(const char* k, const char* text)
    {
        name(k);
        eq();
        b(0x1B);
        w(static_cast<uint32_t>(std::strlen(text) + 1));
        for (const char* c = text; *c != 0; ++c) {
            b(static_cast<uint8_t>(*c));
        }
        b(0);
        eol();
    }
    void vec(const char* k, float x, float y, float z) { name(k); eq(); b(0x1E); f(x); f(y); f(z); eol(); }
    void table(const char* text)
    {
        b(0x2B);
        w(h(text));
        for (const char* c = text; *c != 0; ++c) {
            b(static_cast<uint8_t>(*c));
        }
        b(0);
    }
};

Qb sample_level()
{
    Qb q;
    // TT_NodeArray = [ ... ]
    q.name("TT_NodeArray");
    q.eq();
    q.b(0x05);
    q.eol();
    // a ped with the shared structure ncomp_Pedestrian_1 and a script of its level
    q.b(0x03);
    q.vec("Pos", 1, 2, 3);
    q.key("Name", "TT_Ped01");
    q.key("Class", "Pedestrian");
    q.name("ncomp_Pedestrian_1");
    q.eol();
    q.key("TriggerScript", "TT_Ped01Script");
    q.key("Extra_Anims", "animload_Ped_M_Pissed");
    q.b(0x04);
    q.eol();
    // a particle system
    q.b(0x03);
    q.key("Name", "TT_Smoke");
    q.key("Class", "ParticleObject");
    q.key("Texture", "hi_cp_smoke");
    q.name("StartRGB");
    q.eq();
    q.b(0x05);
    q.b(0x17);
    q.w(88);
    q.b(0x09);
    q.b(0x17);
    q.w(82);
    q.b(0x06);
    q.eol();
    q.b(0x04);
    q.eol();
    // a moving object linked to a waypoint, in a cluster of its level
    q.b(0x03);
    q.key("Name", "TT_Cart");
    q.key("Class", "GameObject");
    q.str("model", "gameobjects\\cart\\cart.mdl");
    q.key("Cluster", "TT_Ped01");
    q.name("Links");
    q.eq();
    q.b(0x05);
    q.b(0x17);
    q.w(3);
    q.b(0x06);
    q.eol();
    q.b(0x04);
    q.eol();
    // a bouncy one, and a rail node (not a thing)
    q.b(0x03);
    q.key("Name", "TT_Ball");
    q.key("Class", "GameObject");
    q.str("model", "gameobjects\\ball\\ball.mdl");
    q.name("bouncy");
    q.eol();
    q.b(0x04);
    q.b(0x03);
    q.key("Name", "TT_Rail");
    q.key("Class", "RailNode");
    q.b(0x04);
    q.b(0x06);
    q.eol();
    // a script with tokens of every size in it, then the shared structure
    q.b(0x23);
    q.name("TT_Ped01Script");
    q.eol();
    q.b(0x1B);
    q.w(3);
    q.b('$');
    q.b('$');
    q.b(0);
    q.b(0x2F);
    q.w(1);
    for (int i = 0; i < 6; ++i) {
        q.b(0x24); // ('$' bytes inside a random table: not the script's end)
    }
    q.b(0x47);
    q.b(0x24);
    q.b(0x00);
    q.b(0x24);
    q.eol();
    q.name("ncomp_Pedestrian_1");
    q.eq();
    q.b(0x03);
    q.key("Type", "Rollerblader");
    q.key("AnimName", "animload_THPS6_human");
    q.key("profile", "Ped_rollerblader");
    q.name("CreatedAtStart");
    q.eol();
    q.b(0x04);
    q.eol();
    q.table("TT_NodeArray");
    q.table("hi_cp_smoke");
    q.b(0x00);
    return q;
}

void check_level_file()
{
    const Qb q = sample_level();
    cr::SourceFile file;
    std::string error;
    const bool ok = cr::read_level_file(q.bytes, &file, &error);
    expect(ok && file.node_array == h("TT_NodeArray") && file.nodes.size() == 5, "a level file's node array read: " + error);
    if (!ok || file.nodes.size() != 5) {
        return;
    }
    expect(file.scripts == std::vector<uint32_t>{h("TT_Ped01Script")}, "its script found and stepped over whole ('$' in its data)");
    expect(file.names.contains(h("hi_cp_smoke")) && file.names.at(h("hi_cp_smoke")) == "hi_cp_smoke", "its name table read");
    const cr::SourceNode& ped = file.nodes.at(0);
    const fields::Edit* type = cr::field_of(ped, h("Type"));
    expect(ped.name == h("TT_Ped01") && type && type->value.checksum == h("Rollerblader") &&
               cr::field_of(ped, h("CreatedAtStart")) != nullptr,
           "the shared structure's fields put in the node's place");
    expect(cr::kind_of(cr::facts_of(ped)) == cr::Kind::kPed && cr::kind_of(cr::facts_of(file.nodes.at(1))) == cr::Kind::kParticles &&
               cr::kind_of(cr::facts_of(file.nodes.at(2))) == cr::Kind::kMoving &&
               cr::kind_of(cr::facts_of(file.nodes.at(3))) == cr::Kind::kBouncy &&
               cr::kind_of(cr::facts_of(file.nodes.at(4))) == cr::Kind::kNone,
           "kinds by rule: ped, particles, moving (links), bouncy, a rail is no thing");
    cr::NodeFacts still = cr::facts_of(file.nodes.at(2));
    still.linked = false;
    expect(cr::kind_of(still) == cr::Kind::kPickup, "a game object with a model and no path: a pickup");
    const std::vector<fields::Edit> taken = cr::portable_fields(ped, file);
    auto has = [&](const std::vector<fields::Edit>& list, const char* key) {
        return std::ranges::any_of(list, [&](const fields::Edit& e) { return e.key == h(key); });
    };
    expect(!has(taken, "Name") && !has(taken, "Pos") && !has(taken, "TriggerScript") && has(taken, "Class") &&
               has(taken, "profile") && has(taken, "Extra_Anims"),
           "a new ped takes its definition but its name, place and its level's own script");
    const std::vector<fields::Edit> cart = cr::portable_fields(file.nodes.at(2), file);
    expect(!has(cart, "Cluster") && !has(cart, "Links") && has(cart, "model"),
           "nothing that names the source level's nodes (its cluster, its path)");
    const fields::Edit* model = cr::field_of(file.nodes.at(2), h("model"));
    expect(model && model->value.kind == fields::Kind::kChars && model->value.text == "gameobjects\\cart\\cart.mdl", "a string read");
    const fields::Edit* rgb = cr::field_of(file.nodes.at(1), h("StartRGB"));
    expect(rgb && rgb->value.kind == fields::Kind::kIntegers && rgb->value.list == std::vector<uint32_t>{88, 82},
           "an integer array read");
    const cr::Assets ped_assets = cr::assets_of(taken);
    expect(ped_assets.anim_scripts == std::vector<uint32_t>{h("animload_THPS6_human"), h("animload_Ped_M_Pissed")} &&
               ped_assets.particle_textures.empty(),
           "a ped's animation sets (AnimName, Extra_Anims)");
    const cr::Assets smoke = cr::assets_of(cr::portable_fields(file.nodes.at(1), file));
    expect(smoke.particle_textures == std::vector<uint32_t>{h("hi_cp_smoke")} && smoke.anim_scripts.empty(),
           "a particle system's texture");
    expect(cr::definition_key(taken) == cr::definition_key(cr::portable_fields(ped, file)) &&
               cr::definition_key(taken) != cr::definition_key(cart),
           "one definition per class, type, profile, model and texture");
    Qb broken = q;
    broken.bytes.resize(20);
    expect(!cr::read_level_file(broken.bytes, &file, &error), "a cut-short file refused: " + error);
    Qb none;
    none.key("Foo", "Bar");
    expect(!cr::read_level_file(none.bytes, &file, &error) && error == "no node array", "a file with no node array refused");
}

void check_made()
{
    cr::Made made;
    made.name = 0x00ABCDEFU;
    made.level = "BO";
    made.source = 0x12345678U;
    made.pos = {.x = 1.5F, .y = -2, .z = 300};
    made.yaw = 0.25F;
    const std::string head = cr::write_made_head(made);
    expect(head == "make 00ABCDEF BO 12345678 pos=1.5,-2,300 yaw=0.25", "the make record's head: " + head);
    std::istringstream in(head.substr(5) + " f.Class=n:Pedestrian");
    cr::Made read;
    std::vector<std::string> rest;
    expect(cr::read_made_head(in, &read, &rest) && read.name == made.name && read.level == "BO" && read.source == made.source &&
               read.pos.z == 300.0F && read.yaw == 0.25F && rest == std::vector<std::string>{"f.Class=n:Pedestrian"},
           "and read back, its fields left for the game side");
    for (const char* bad : {"00000000 BO 12345678 pos=1,2,3 yaw=0", "00ABCDEF BO 12345678 yaw=0", "00ABCDEF BO 1234 pos=1,2,3 yaw=0",
                            "00ABCDEF BO 12345678 pos=1,2,3 yaw=0 what"}) {
        std::istringstream b(bad);
        expect(!cr::read_made_head(b, &read, &rest), std::string("a malformed make record refused: ") + bad);
    }
}

// (round EDCONTENT3) A LevelObject is drawn by the scene sector of its name: a thing without a model field - every
// bouncy thing of the game's levels is one (the library found none before: "nothing to draw"). Its record keeps the
// object pack its sector comes from.
void check_drawn_by_sector()
{
    auto name_field = [](const char* key, const char* value) {
        fields::Edit edit;
        edit.key = h(key);
        edit.value.kind = fields::Kind::kName;
        edit.value.checksum = h(value);
        return edit;
    };
    fields::Edit bouncy;
    bouncy.key = h("bouncy");
    bouncy.value.kind = fields::Kind::kBitMark;
    bouncy.value.on = true;
    cr::SourceNode ball{.name = h("BO_Bouncy_Ball01"), .fields = {name_field("Class", "LevelObject"), bouncy}};
    expect(cr::kind_of(cr::facts_of(ball)) == cr::Kind::kBouncy, "a bouncy LevelObject without a model: bouncy (its sector draws it)");
    cr::SourceNode bench{.name = h("Bench"), .fields = {name_field("Class", "LevelObject")}};
    expect(cr::kind_of(cr::facts_of(bench)) == cr::Kind::kObject, "a LevelObject without a model or a path: an object");
    cr::SourceNode script{.name = h("Thing"), .fields = {name_field("Class", "GameObject"), bouncy}};
    expect(cr::kind_of(cr::facts_of(script)) == cr::Kind::kNone, "a game object without a model: still nothing to draw");
    cr::Made made;
    made.name = 0x00ABCDEFU;
    made.level = "TR";
    made.source = 0x12345678U;
    made.pack = "pp_tr_tr_cone_objects";
    const std::string head = cr::write_made_head(made);
    expect(head == "make 00ABCDEF TR 12345678 pos=0,0,0 yaw=0 pack=pp_tr_tr_cone_objects", "a record with its pack: " + head);
    std::istringstream in(head.substr(5));
    cr::Made read;
    std::vector<std::string> rest;
    expect(cr::read_made_head(in, &read, &rest) && read.pack == made.pack, "and its pack read back");
    std::istringstream empty("00ABCDEF TR 12345678 pos=0,0,0 yaw=0 pack=");
    expect(!cr::read_made_head(empty, &read, &rest), "an empty pack= refused");
    const std::vector<uint32_t> sectors = {h("pp_tr_cone_objects"), h("pp_tr_cone_objects_1")};
    const std::vector<std::string> names = {"TR_Cone_01", "0x0000BEEF"};
    expect(cr::sector_from(sectors, names, h("TR_Cone_01")) == sectors.at(0) && cr::sector_from(sectors, names, 0xBEEFU) == sectors.at(1) &&
               cr::sector_from(sectors, names, h("TR_Cone_02")) == 0U,
           "an object pack's sector for a source, named or by its hex; none for another");
}

// Sets (EDCONTENT2): a bouncy set is the things of one level whose names share a stem, placed about its anchor.
void check_sets()
{
    expect(cr::set_stem("BO_Bouncy_Ball01") == "BO_Bouncy_Ball", "a set's stem: trailing digits off");
    expect(cr::set_stem("TR_Cone_02") == "TR_Cone", "and the '_' before them");
    expect(cr::set_stem("Barrel") == "Barrel" && cr::set_stem("123") == "123", "a name without digits, or all digits: itself");
    const V3 anchor = cr::pin_anchor_point({{.x = 0, .y = 5, .z = 0}, {.x = 10, .y = 2, .z = 4}, {.x = 4, .y = 9, .z = -4}});
    expect(anchor.x == 5.0F && anchor.y == 2.0F && anchor.z == 0.0F, "a set's anchor: the middle across, the lowest height");
}

// Sounds (EDCONTENT2): the LoadSound statements of a level's scripts, and the sounds a script plays by name.
void check_sounds()
{
    Qb q;
    const auto text = [&q](const char* chars) {
        q.b(0x1B);
        q.w(static_cast<uint32_t>(std::strlen(chars) + 1));
        for (const char* c = chars; *c != 0; ++c) {
            q.b(static_cast<uint8_t>(*c));
        }
        q.b(0);
    };
    const auto number = [&q](const char* k, float value) {
        q.name(k);
        q.eq();
        q.b(0x1A);
        q.f(value);
    };
    q.b(0x23);
    q.name("TT_LoadingSounds");
    q.eol();
    q.name("LoadSound");
    text("TT\\Birds01");
    number("vol", 50.0F);
    number("dropoff", 150.0F);
    q.name("PosUpdateWithDoppler");
    q.eol();
    q.name("LoadSound");
    text("Shared\\Hits\\HitMetalCan");
    q.name("FLAG_PERM");
    q.eol();
    q.name("LoadSound");
    text("Other\\BIRDS01"); // (the same sound again - the engine keys it by its file's name)
    q.eol();
    q.name("LoadSound");
    q.b(0x2D); // (<file>: passed on - nothing to know it by)
    q.name("file");
    q.eol();
    q.name("PlaySound");
    q.name("Birds01");
    number("vol", 10.0F);
    q.eol();
    q.name("Obj_PlaySound");
    q.name("HitMetalCan");
    q.eol();
    q.name("PlaySound");
    q.name("Birds01");
    q.eol();
    q.b(0x24);
    q.eol();
    q.b(0x00);
    const std::vector<cr::SoundLoad> loads = cr::read_sound_loads(q.bytes);
    expect(loads.size() == 2, "a file's LoadSound statements: each sound once, one passed on left out (" + std::to_string(loads.size()) + ")");
    if (loads.size() == 2) {
        const cr::SoundLoad& birds = loads.at(0);
        expect(birds.file == "TT\\Birds01" && birds.name == h("Birds01") && !birds.permanent,
               "a sound's file, and its key: the file's name without its folders");
        expect(birds.args.size() == 3 && birds.args.at(0).key == h("vol") && birds.args.at(0).value.numbers[0] == 50.0F &&
                   birds.args.at(1).key == h("dropoff") && birds.args.at(2).key == 0U &&
                   birds.args.at(2).value.checksum == h("PosUpdateWithDoppler"),
               "its arguments as written (volume, dropoff, a bare flag)");
        expect(loads.at(1).permanent && loads.at(1).name == h("HitMetalCan"), "a FLAG_PERM sound: marked permanent");
    }
    expect(cr::read_sounds_played(q.bytes) == std::vector<uint32_t>{h("Birds01"), h("HitMetalCan")},
           "the sounds its scripts play by name, each once");
    expect(cr::sound_name("a/b\\Splash") == h("splash"), "a sound's key: past the last folder, either slash");
}

} // namespace


int content_checks()
{
    g_checked = 0;
    g_failed = 0;
    check_parts();
    check_terrain();
    check_file_meshes();
    check_surfaces();
    check_level_file();
    check_made();
    check_sets();
    check_drawn_by_sector();
    check_sounds();
    std::printf("content rules: %d passed, %d failed\n", g_checked - g_failed, g_failed);
    return g_failed;
}
