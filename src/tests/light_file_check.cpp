// NOT ORIGINAL - thug2_light_file_check.exe: a level's light file (engine/gfx/light_file.h, round LD1) without the game -
// written and read back to the same text, every kind of colour, brightness, switch and surface; the files it refuses
// (no brightness, a bad switch, another version, an object's surface without its triangles); a light's luminance and
// radiance - a v34 lamp drafted (its flux and its surface's luminance) shows the radiance the relit data showed; the
// triangles named by their centroids (the nearest within the match distance, each once); the light cards' hide / show
// over the rule; (round LD3) the faces' code and a fixture's shape (SAME LAMP EVERYWHERE); (round LD4c) a fixture's smooth
// regions and its part put on a turned copy; (round GLAZING) painted windows'
// glass and light-only seals; (round REMASTER2) placed fixtures - the file's `fixtures` and a light on one's lens, a
// batten's mesh (closed toward the room, wound outward, its strip the same triangles), and the illuminance samples
// against the inverse square law and an endless ceiling's pi x L. Exit code 0 when every check passes.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/draft/lamp_fixtures.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/light_fixture.h"
#include "engine/gfx/rt_scene.h"
#include "tests/no_error_dialogs.h"

namespace {

namespace rt = render::rt;

int& failures()
{
    static int count = 0;
    return count;
}

void expect(bool ok, const std::string& what)
{
    if (!ok) {
        ++failures();
        std::printf("FAIL: %s\n", what.c_str());
    } else {
        std::printf("ok: %s\n", what.c_str());
    }
}

bool close_to(float a, float b, float relative)
{
    return std::abs(a - b) <= relative * std::max({std::abs(a), std::abs(b), 1e-20F});
}

float luma(const std::array<float, 3>& c) { return (0.2126F * c[0]) + (0.7152F * c[1]) + (0.0722F * c[2]); }

rt::LightFile sample_file()
{
    rt::LightFile file;
    file.scene = 0x4b7e41e2U;
    file.level = "TR";
    file.sun_given = true;
    file.sun_toward = {0.6F, 0.8F, 0.0F};
    file.sun_from = "draft: the bake's sun fit";
    rt::LightEntry troffer;
    troffer.id = "ceiling-panel-3";
    troffer.surfaces.push_back({.sector = 0xa23778beU, .material = 0x155f0711U, .texture = 0x20f23e10U,
                                .triangles = {{239.0F, -309.5F, -4069.0F}, {241.2F, -309.5F, -4070.0F}}});
    troffer.kelvin_given = true;
    troffer.kelvin = 5400.0F;
    troffer.flux_lm = 42000.0F;
    troffer.emitting_m2 = 1.25F;
    troffer.faces = rt::LightFaces::kFront;
    troffer.pattern = rt::LightPattern::kTexels;
    troffer.on = {.kind = rt::LightSwitchKind::kAlways};
    troffer.draft = "{ \"source\": \"solved\", \"confidence\": \"high\", \"lamp\": 3 }";
    file.lights.push_back(troffer);
    rt::LightEntry sign;
    sign.id = "sign-7";
    sign.surfaces.push_back({.sector = 0x1ef53cb3U, .material = 0xedc9ca04U});
    sign.surfaces.push_back({.object = true, .material = 0x00000001U, .texture = 0x00000002U, .triangles = {{1.0F, 2.0F, 3.0F}}});
    sign.rgb = {0.2F, 1.0F, 0.3F};
    sign.luminance_nits = 870.0F;
    sign.faces = rt::LightFaces::kBoth;
    sign.pattern = rt::LightPattern::kWhole;
    sign.on = {.kind = rt::LightSwitchKind::kNode, .node = 0x36ed8862U};
    file.lights.push_back(sign);
    rt::LightEntry street;
    street.id = "street";
    street.surfaces.push_back({.sector = 0x11111111U, .material = 0x22222222U, .texture = 0x33333333U});
    street.rgb = {1.0F, 0.8F, 0.5F};
    street.flux_lm = 10000.0F;
    street.emitting_m2 = 0.05F;
    street.on = {.kind = rt::LightSwitchKind::kPhotocell, .photocell = 0.000562F};
    file.lights.push_back(street);
    rt::LightEntry dusk = street;
    dusk.id = "dusk";
    dusk.on = {.kind = rt::LightSwitchKind::kDark};
    dusk.by_hand = true; // (round LD4b: a hand edit, switched off - kept in the file)
    dusk.off = true;
    file.lights.push_back(dusk);
    file.outside_none = true;
    file.hide = {"7f51d464", "1ef53cb3:edc9ca04"};
    file.show = {"abcdef01"};
    file.unplaced = "[{ \"node\": \"00626477\", \"at\": [1, 2, 3] }]";
    return file;
}

void round_trip()
{
    const rt::LightFile file = sample_file();
    const std::string text = rt::write_light_file(file);
    rt::LightFile read;
    std::string why;
    const bool ok = rt::read_light_file(text, &read, &why);
    expect(ok, "a written file reads back (" + why + ")");
    if (!ok) {
        return;
    }
    expect(rt::write_light_file(read) == text, "written again: the same text");
    expect(read.scene == file.scene && read.level == "TR", "its scene and level");
    expect(read.sun_given && close_to(read.sun_toward[0], 0.6F, 1e-4F) && close_to(read.sun_toward[1], 0.8F, 1e-4F),
           "its sun's direction");
    expect(read.lights.size() == 4, "its four lights");
    if (read.lights.size() != 4) {
        return;
    }
    const rt::LightEntry& t = read.lights[0];
    expect(t.kelvin_given && t.kelvin == 5400.0F && t.flux_lm == 42000.0F && t.emitting_m2 == 1.25F,
           "a black body's light: its temperature, flux and emitting area");
    expect(t.surfaces.size() == 1 && t.surfaces[0].triangles.size() == 2 && t.surfaces[0].sector == 0xa23778beU &&
               t.surfaces[0].texture == 0x20f23e10U,
           "a surface with its triangles");
    expect(t.pattern == rt::LightPattern::kTexels && t.faces == rt::LightFaces::kFront &&
               t.on.kind == rt::LightSwitchKind::kAlways,
           "texels, front, always");
    expect(t.draft.find("\"solved\"") != std::string::npos, "the draft's note kept");
    const rt::LightEntry& s = read.lights[1];
    expect(s.surfaces.size() == 2 && s.surfaces[1].object && s.surfaces[0].triangles.empty(),
           "two surfaces: a sector's whole material, an object's triangles");
    expect(!s.kelvin_given && s.luminance_nits == 870.0F && s.faces == rt::LightFaces::kBoth &&
               s.pattern == rt::LightPattern::kWhole && s.on.kind == rt::LightSwitchKind::kNode && s.on.node == 0x36ed8862U,
           "a coloured sign: rgb, its luminance, both faces, the whole surface, a light node's switch");
    expect(read.outside_none && !read.lights[0].by_hand && !read.lights[0].off && read.lights[3].by_hand && read.lights[3].off,
           "round LD4b: outside none, a hand mark and an off light kept");
    expect(rt::light_luminance(read.lights[3], 2.0) == 0.0F && rt::light_luminance(read.lights[2], 2.0) > 0.0F,
           "an off light sends nothing, its twin does");
    {
        std::string bad;
        rt::LightFile ignored;
        expect(!rt::read_light_file("{\"version\":1,\"scene\":\"4b7e41e2\",\"outside\":\"sky\",\"lights\":[]}", &ignored, &bad),
               "an outside other than none is refused");
        rt::LightFile plain;
        expect(rt::read_light_file(rt::write_light_file(sample_file()), &plain, &bad) && plain.outside_none &&
                   rt::write_light_file(plain).find("\"outside\": \"none\"") != std::string::npos,
               "outside none is written");
    }
    expect(read.lights[2].on.kind == rt::LightSwitchKind::kPhotocell && close_to(read.lights[2].on.photocell, 0.000562F, 1e-5F),
           "a photocell");
    expect(read.lights[3].on.kind == rt::LightSwitchKind::kDark, "dark");
    expect(read.hide.size() == 2 && read.show.size() == 1, "the cards' lists");
    expect(read.unplaced.find("00626477") != std::string::npos, "the unplaced lights kept");
    expect(rt::light_file_name(0x4b7e41e2U) == "4b7e41e2.json", "the file's name");
}

void refused()
{
    const auto refuses = [](const std::string& text, const char* what) {
        rt::LightFile out;
        std::string why;
        const bool ok = rt::read_light_file(text, &out, &why);
        expect(!ok && !why.empty(), std::string("refused: ") + what + " (" + why + ")");
    };
    const std::string head = "{ \"version\": 1, \"scene\": \"4b7e41e2\", \"lights\": [ ";
    const std::string surface = "\"surface\": { \"sector\": \"1\", \"material\": \"2\" }";
    refuses("{ \"version\": 2, \"scene\": \"4b7e41e2\" }", "another version");
    refuses("{ \"version\": 1 }", "no scene");
    refuses(head + "{ " + surface + ", \"colour\": { \"kelvin\": 3000 } } ] }", "no brightness");
    refuses(head + "{ " + surface + ", \"colour\": { \"kelvin\": 3000 }, \"flux_lm\": 100 } ] }", "a flux without its area");
    refuses(head + "{ " + surface + ", \"colour\": { \"kelvin\": 3000 }, \"luminance_nits\": 9, \"switch\": \"never\" } ] }",
            "a bad switch");
    refuses(head + "{ \"surface\": { \"object\": true, \"material\": \"2\" }, \"colour\": { \"kelvin\": 3000 }, "
                   "\"luminance_nits\": 9 } ] }",
            "an object without its triangles");
    refuses(head + "{ " + surface + ", \"colour\": { \"rgb\": [0, 0, 0] }, \"luminance_nits\": 9 } ] }", "a black colour");
    refuses(head + "{ \"colour\": { \"kelvin\": 3000 }, \"luminance_nits\": 9 } ] }", "a light without a surface");
    refuses(head + "{ " + surface + ", \"colour\": { \"kelvin\": 3000 }, \"luminance_nits\": 9, \"faces\": \"up\" } ] }",
            "bad faces");
    refuses("{ \"version\": 1, \"scene\": \"4b7e41e2\", ", "a cut file");
    rt::LightFile empty;
    expect(rt::read_light_file("{ \"version\": 1, \"scene\": \"00000001\" }", &empty, nullptr) && empty.lights.empty() &&
               !empty.sun_given,
           "a level with no lights and no sun of its own");
}

void brightness()
{
    rt::LightEntry light;
    light.flux_lm = 10000.0F;
    light.emitting_m2 = 0.5F;
    light.rgb = {1.0F, 0.5F, 0.25F};
    // (round PHOTOMETRY) the luminance over the area the light is drawn over (the renderer's measure), not the file's
    // emitting_m2: the flux is what the world sends
    constexpr double kDrawn = 2.0;
    const float l = rt::light_luminance(light, kDrawn);
    expect(close_to(l, 10000.0F / (3.14159265F * 2.0F), 1e-6F), "luminance = flux / (pi x the area drawn), whatever emitting_m2 says");
    expect(rt::light_luminance(light, 0.0) == 0.0F, "nothing drawn: no luminance");
    const std::array<float, 3> c = rt::light_chromaticity(light);
    expect(close_to(luma(c), 1.0F, 1e-5F) && close_to(c[0] / c[1], 2.0F, 1e-5F), "an rgb colour's chromaticity: luma 1, its hue");
    constexpr float kUnit = 3.0e4F;
    const std::array<float, 3> r = rt::light_radiance(light, kDrawn, kUnit);
    expect(close_to(luma(r), l / kUnit, 1e-5F), "radiance: luminance over the unit's");
    light.luminance_nits = 500.0F;
    expect(rt::light_luminance(light, kDrawn) == 500.0F, "luminance_nits wins over the flux");
    light.kelvin_given = true;
    light.kelvin = 2700.0F;
    const std::array<float, 3> warm = rt::light_chromaticity(light);
    const std::array<float, 3> body = rt::blackbody_colour(2700.0F);
    expect(close_to(luma(warm), 1.0F, 1e-5F) && close_to(warm[0] / warm[2], body[0] / body[2], 1e-5F) && warm[0] > warm[2],
           "a black body's chromaticity (2 700 K warm)");
    // a v34 lamp drafted: its light (a colour x intensity), its flux and its surface's luminance - the file's light (its
    // colour the light's hue, the flux, emitting_m2 flux / (pi L)) drawn over that area shows the relit data's radiance
    // (light x luminance / unit / luma(light)); drawn over another area its flux is kept, not its luminance
    const std::array<float, 3> v34_light{3.0F, 2.0F, 1.0F};
    constexpr float kLumens = 25000.0F;
    constexpr float kLuminance = 12345.0F;
    const float y = luma(v34_light);
    const std::array<float, 3> v34_shown{v34_light[0] * kLuminance / kUnit / y, v34_light[1] * kLuminance / kUnit / y,
                                         v34_light[2] * kLuminance / kUnit / y};
    rt::LightEntry drafted;
    drafted.rgb = {1.0F, 2.0F / 3.0F, 1.0F / 3.0F};
    drafted.flux_lm = kLumens;
    drafted.emitting_m2 = rt::light_emitting_area(kLumens, kLuminance);
    const std::array<float, 3> shown = rt::light_radiance(drafted, drafted.emitting_m2, kUnit);
    expect(close_to(shown[0], v34_shown[0], 1e-5F) && close_to(shown[1], v34_shown[1], 1e-5F) && close_to(shown[2], v34_shown[2], 1e-5F),
           "a drafted v34 lamp drawn over its emitting_m2 shows the relit data's radiance");
    const std::array<float, 3> wider = rt::light_radiance(drafted, 2.0 * drafted.emitting_m2, kUnit);
    expect(close_to(wider[0], 0.5F * shown[0], 1e-5F) && close_to(wider[2], 0.5F * shown[2], 1e-5F),
           "drawn over twice its emitting_m2: half the radiance - the flux kept");
    expect(rt::light_emitting_area(100.0F, 0.0F) == 0.0F, "no luminance: no area");
}

void switches()
{
    expect(rt::light_switch_sky({.kind = rt::LightSwitchKind::kAlways}) >= 1.0e30F, "always: the lamps' always-on sky");
    expect(rt::light_switch_sky({.kind = rt::LightSwitchKind::kDark}) == 0.0F, "dark: the open sky's lamps");
    expect(rt::light_switch_sky({.kind = rt::LightSwitchKind::kPhotocell, .photocell = 0.25F}) == 0.25F, "a photocell's level");
    expect(rt::light_game_light({.kind = rt::LightSwitchKind::kNode, .node = 7U}) == 7U &&
               rt::light_game_light({.kind = rt::LightSwitchKind::kAlways}) == 0U,
           "a light node's switch is the game's light");
    // (round LD3) a light's faces are its own: the light store's code and how many faces send
    expect(rt::light_faces_code(rt::LightFaces::kFront) == 1U && rt::light_faces_code(rt::LightFaces::kBack) == 2U &&
               rt::light_faces_code(rt::LightFaces::kBoth) == 3U,
           "faces as the light store's code (front 1, back 2, both 3)");
    expect(rt::light_face_count(rt::LightFaces::kBoth) == 2.0 && rt::light_face_count(rt::LightFaces::kFront) == 1.0 &&
               rt::light_face_count(rt::LightFaces::kBack) == 1.0,
           "both faces send twice the area");
}

// (round LD3 - SAME LAMP EVERYWHERE) a fixture's shape: the same moved and turned about the vertical, not another fixture
void shapes()
{
    // a lamp head: a square lens (two triangles) and a fin rising beside it
    const std::vector<rt::LightTriangle> head{
        {{{0.0F, 0.0F, 0.0F}, {10.0F, 0.0F, 0.0F}, {10.0F, 0.0F, 6.0F}}},
        {{{0.0F, 0.0F, 0.0F}, {10.0F, 0.0F, 6.0F}, {0.0F, 0.0F, 6.0F}}},
        {{{10.0F, 0.0F, 0.0F}, {12.0F, 12.0F, 0.0F}, {10.0F, 0.0F, 6.0F}}},
    };
    const auto placed = [&head](float angle, std::array<float, 3> at) {
        std::vector<rt::LightTriangle> out = head;
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        for (rt::LightTriangle& t : out) {
            for (std::array<float, 3>& p : t) {
                const float x = (p[0] * c) - (p[2] * s);
                const float z = (p[0] * s) + (p[2] * c);
                p = {x + at[0], p[1] + at[1], z + at[2]};
            }
        }
        std::reverse(out.begin(), out.end()); // (a copy's triangles in another order)
        return out;
    };
    const rt::LightShape own = rt::light_shape(head);
    expect(rt::same_light_shape(own, rt::light_shape(placed(1.1F, {500.0F, -40.0F, 2000.0F})), rt::kLightShapeTolerance),
           "a copy moved and turned about the vertical is the same fixture");
    std::vector<rt::LightTriangle> taller = head;
    taller[2][1][1] = 16.0F; // (its fin higher)
    expect(!rt::same_light_shape(own, rt::light_shape(taller), rt::kLightShapeTolerance), "another fixture isn't");
    expect(!rt::same_light_shape(own, rt::light_shape(std::vector<rt::LightTriangle>(head.begin(), head.begin() + 2)),
                                 rt::kLightShapeTolerance),
           "nor is a part of it");
    // a copy turned over (upside down: the vertical axis flipped) is another fixture - a lamp hangs one way
    std::vector<rt::LightTriangle> flipped = head;
    for (rt::LightTriangle& t : flipped) {
        for (std::array<float, 3>& p : t) {
            p[1] = -p[1];
        }
    }
    expect(!rt::same_light_shape(own, rt::light_shape(flipped), rt::kLightShapeTolerance), "nor one turned upside down");
}

// (round LD4c - part of a fixture) An open pentagonal shade - five sides of two triangles each, no lens - with a cap on top
// and a bracket rising from the cap's middle: the smooth region round a side by its edge angle, and the part put on a copy
// turned about the vertical by its place in the fixture.
std::vector<rt::LightTriangle> shade()
{
    constexpr float kRadius = 10.0F;
    constexpr float kTall = 20.0F;
    const auto rim = [](int k, float y) {
        const float a = (2.0F * 3.14159265F * static_cast<float>(k % 5) / 5.0F) + 0.3F;
        return std::array<float, 3>{kRadius * std::cos(a), y, kRadius * std::sin(a)};
    };
    std::vector<rt::LightTriangle> out;
    for (int k = 0; k < 5; ++k) { // the sides (0 - 9)
        out.push_back({{rim(k, 0.0F), rim(k + 1, 0.0F), rim(k + 1, kTall)}});
        out.push_back({{rim(k, 0.0F), rim(k + 1, kTall), rim(k, kTall)}});
    }
    const std::array<float, 3> middle{0.0F, kTall, 0.0F};
    for (int k = 0; k < 5; ++k) { // the cap (10 - 14)
        out.push_back({{middle, rim(k + 1, kTall), rim(k, kTall)}});
    }
    // the bracket (15, 16): upright on the cap's edge from its middle to the first corner
    const std::array<float, 3> corner = rim(0, kTall);
    const std::array<float, 3> high{0.0F, kTall + 10.0F, 0.0F};
    const std::array<float, 3> corner_high{corner[0], kTall + 10.0F, corner[2]};
    out.push_back({{middle, corner, corner_high}});
    out.push_back({{middle, corner_high, high}});
    return out;
}

// (round REMASTER) The rays that say whether a light's face sends its light out of its fixture.
void way_out()
{
    // a floor's triangle wound as the game draws its top: its front is up (rt_scene.h kFrontFaceSign)
    const rt::LightTriangle up{{{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 3.0F}, {3.0F, 0.0F, 0.0F}}};
    std::vector<rt::WayOutRay> rays;
    rt::way_out_rays(up, rt::LightFaces::kFront, &rays);
    expect(rays.size() == 1 + rt::kWayOutRound, "a front light: its normal and the rays round it");
    bool lifted = true;
    bool leaning = true;
    for (const rt::WayOutRay& ray : rays) {
        lifted = lifted && std::abs(ray.origin[1] - (rt::kFrontFaceSign * rt::kWayOutLift)) < 1e-5F && std::abs(ray.origin[0] - 1.0F) < 1e-5F;
        const float length = std::sqrt((ray.direction[0] * ray.direction[0]) + (ray.direction[1] * ray.direction[1]) +
                                       (ray.direction[2] * ray.direction[2]));
        leaning = leaning && std::abs(length - 1.0F) < 1e-4F && ray.direction[1] * rt::kFrontFaceSign > 0.49F;
    }
    expect(lifted, "every ray starts at the centroid, lifted off the face it sends from");
    expect(leaning, "every ray is a unit one within 60 degrees of the face's normal");
    expect(std::abs(rays.front().direction[1] - rt::kFrontFaceSign) < 1e-5F, "the first ray is the normal itself");
    std::vector<rt::WayOutRay> back;
    rt::way_out_rays(up, rt::LightFaces::kBack, &back);
    expect(back.size() == rays.size() && std::abs(back.front().direction[1] + rays.front().direction[1]) < 1e-5F &&
               std::abs(back.front().origin[1] + rays.front().origin[1]) < 1e-5F,
           "a back light: the same rays from the other side - a lamp tagged inside out sends them into itself");
    std::vector<rt::WayOutRay> both;
    rt::way_out_rays(up, rt::LightFaces::kBoth, &both);
    expect(both.size() == 2 * rays.size(), "both faces: each side's rays");
    std::vector<rt::WayOutRay> none;
    rt::way_out_rays({{{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {2.0F, 0.0F, 0.0F}}}, rt::LightFaces::kBoth, &none);
    expect(none.empty(), "a triangle without area sends nothing");
}

void fixture_parts()
{
    const std::vector<rt::LightTriangle> lamp = shade();
    std::vector<std::size_t> region;
    rt::smooth_region(lamp, 3, 80.0F, &region);
    expect(region == std::vector<std::size_t>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
           "an 80 degree edge angle takes the shade's sides (72 degrees apart), not the cap or the bracket (90 degrees)");
    rt::smooth_region(lamp, 3, 40.0F, &region);
    expect(region == std::vector<std::size_t>{2, 3}, "a 40 degree edge angle takes the one side");
    rt::smooth_region(lamp, 12, 40.0F, &region);
    expect(region == std::vector<std::size_t>{10, 11, 12, 13, 14}, "the flat cap is one region");
    rt::smooth_region(lamp, 3, rt::kSmoothRegionDegrees * 10.0F, &region);
    expect(region.size() == lamp.size(), "180 degrees or more: the whole piece");
    // a copy turned 0.7 radians about the vertical and moved, its triangles listed backwards: the sides found there
    const float c = std::cos(0.7F);
    const float s = std::sin(0.7F);
    const auto turned = [&](const std::array<float, 3>& p) {
        return std::array<float, 3>{(p[0] * c) + (p[2] * s) + 400.0F, p[1] - 30.0F, (p[2] * c) - (p[0] * s) + 900.0F};
    };
    std::vector<rt::LightTriangle> copy;
    for (auto t = lamp.rbegin(); t != lamp.rend(); ++t) {
        copy.push_back({{turned((*t)[0]), turned((*t)[1]), turned((*t)[2])}});
    }
    const std::vector<std::size_t> sides{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    std::vector<std::size_t> mapped;
    const bool found = rt::map_fixture_part(lamp, sides, copy, rt::kLightShapeTolerance, &mapped);
    bool same = found && mapped.size() == sides.size();
    for (std::size_t i = 0; same && i < mapped.size(); ++i) {
        same = mapped[i] == lamp.size() - 1 - sides[i]; // (the copy's own of each side triangle)
    }
    expect(same, "the part put on a turned copy: the same triangles of it, by their place in the fixture");
    std::vector<rt::LightTriangle> other = copy;
    other[0][2][1] += 6.0F; // (its bracket taller: another fixture)
    expect(!rt::map_fixture_part(lamp, sides, other, rt::kLightShapeTolerance, &mapped), "another fixture takes no part");
}

void triangles()
{
    const std::vector<std::array<float, 3>> centroids{
        {0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {10.0F, 0.0F, 0.0F}, {20.0F, 0.0F, 0.0F}};
    std::vector<std::size_t> matched;
    const std::vector<std::array<float, 3>> exact{{10.0F, 0.0F, 0.0F}};
    rt::match_light_triangles(exact, centroids, &matched);
    expect(matched.size() == 1 && matched[0] == 2, "a centroid finds its triangle");
    const std::vector<std::array<float, 3>> close{{20.0F, 1.5F, 0.0F}, {25.0F, 0.0F, 0.0F}};
    rt::match_light_triangles(close, centroids, &matched);
    expect(matched[0] == 3 && matched[1] == SIZE_MAX, "within the match distance found, beyond it not");
    const std::vector<std::array<float, 3>> pair{{0.9F, 0.0F, 0.0F}, {0.1F, 0.0F, 0.0F}};
    rt::match_light_triangles(pair, centroids, &matched);
    expect(matched[0] == 1 && matched[1] == 0, "two near centroids each take their own triangle");
    const std::vector<std::array<float, 3>> twice{{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}};
    rt::match_light_triangles(twice, std::vector<std::array<float, 3>>{{0.0F, 0.0F, 0.0F}}, &matched);
    expect(matched[0] == 0 && matched[1] == SIZE_MAX, "a triangle is taken once (the second listing is stale)");
}

void cards()
{
    rt::LightFile file;
    file.hide = {rt::light_card_key(0, 0x7f51d464U), rt::light_card_key(0x1ef53cb3U, 0xedc9ca04U)};
    file.show = {rt::light_card_key(0, 0xabcdef01U)};
    expect(rt::light_card_key(0, 0x7f51d464U) == "7f51d464" && rt::light_card_key(1, 2) == "00000001:00000002",
           "the cards' keys");
    expect(rt::light_card_hidden_by(file, 5, 0x7f51d464U, false), "a listed material hidden everywhere");
    expect(rt::light_card_hidden_by(file, 0x1ef53cb3U, 0xedc9ca04U, false) &&
               !rt::light_card_hidden_by(file, 0x1ef53cb4U, 0xedc9ca04U, false),
           "a sector's volume hidden in that sector only");
    expect(rt::light_card_hidden_by(file, 9, 9, true) && !rt::light_card_hidden_by(file, 9, 9, false),
           "the rule's verdict where the file says nothing");
    expect(!rt::light_card_hidden_by(file, 9, 0xabcdef01U, true), "show keeps a card the rule hides");
}

} // namespace

// (round GLAZING) A painted window's glass and a light-only seal: read, written back the same, refused when malformed; the
// glass texels by rects and by a colour key; a seal's polygon fanned.
void glazing_and_seals()
{
    rt::LightFile file = sample_file();
    rt::LightGlazing panes;
    panes.id = "clerestory";
    panes.material = 0x950a972bU;
    panes.texture = 0xf953ecf7U;
    panes.rects = {{0.125F, 0.1F, 0.3F, 0.35F}, {0.4F, 0.1F, 0.6F, 0.35F}};
    panes.by_hand = true;
    file.glazing.push_back(panes);
    rt::LightGlazing keyed;
    keyed.id = "blue-glass";
    keyed.material = 0x12345678U;
    keyed.key_given = true;
    keyed.key = {50.0F, 60.0F, 110.0F};
    keyed.within = 40.0F;
    keyed.draft = "{ \"glass\": 0.435 }";
    file.glazing.push_back(keyed);
    rt::LightSeal gable;
    gable.id = "gable-south";
    gable.polygon = {{-2950.5F, 1856.0F, -2525.5F}, {-3487.7F, 2031.6F, -2525.5F}, {-4046.9F, 2057.5F, -2525.5F},
                     {-4633.6F, 2031.6F, -2525.5F}, {-5170.7F, 1856.0F, -2525.5F}};
    gable.by_hand = true;
    file.seals.push_back(gable);
    const std::string text = rt::write_light_file(file);
    rt::LightFile read;
    std::string why;
    expect(rt::read_light_file(text, &read, &why), "a file with glazing and seals reads back (" + why + ")");
    expect(rt::write_light_file(read) == text, "glazing and seals written again: the same text");
    expect(read.glazing.size() == 2 && read.glazing[0].rects.size() == 2 && read.glazing[0].by_hand &&
               read.glazing[0].texture == 0xf953ecf7U && read.glazing[1].key_given && read.glazing[1].within == 40.0F &&
               read.glazing[1].texture == 0U && read.glazing[1].draft.find("0.435") != std::string::npos,
           "the glazing: rects, a key, the hand mark, the draft's note");
    expect(read.seals.size() == 1 && read.seals[0].polygon.size() == 5 && read.seals[0].by_hand, "the seal's polygon");
    expect(rt::glazing_of(read, 0x950a972bU, 0xf953ecf7U) != nullptr && rt::glazing_of(read, 0x950a972bU, 1U) == nullptr &&
               rt::glazing_of(read, 0x12345678U, 7U) != nullptr && rt::glazing_of(read, 5U, 0xf953ecf7U) == nullptr,
           "a glazing found by its material and texture (none named: any texture)");
    // a 10 x 10 texture: texel (2, 2)'s centre is (0.25, 0.25) - in the first rect; (5, 5) is (0.55, 0.55) - in none
    expect(rt::glass_texel(read.glazing[0], 2, 2, 10, 10, {0, 0, 0}) &&
               !rt::glass_texel(read.glazing[0], 5, 5, 10, 10, {50, 60, 110}),
           "glass by rect: a texel's centre inside");
    expect(rt::glass_texel(read.glazing[1], 0, 0, 4, 4, {60, 70, 100}) &&
               !rt::glass_texel(read.glazing[1], 0, 0, 4, 4, {200, 200, 200}),
           "glass by key: within the distance");
    const std::vector<rt::LightTriangle> fan = rt::seal_triangles(read.seals[0]);
    expect(fan.size() == 3 && fan[2][2][0] == -5170.7F, "a five-corner seal: three triangles from its first corner");
    const auto refuses = [](const std::string& tail, const char* what) {
        rt::LightFile out;
        std::string bad;
        const bool ok = rt::read_light_file("{ \"version\": 1, \"scene\": \"4b7e41e2\", " + tail + " }", &out, &bad);
        expect(!ok && !bad.empty(), std::string("refused: ") + what + " (" + bad + ")");
    };
    refuses("\"glazing\": [ { \"material\": \"1\" } ]", "a glazing without its glass");
    refuses("\"glazing\": [ { \"material\": \"1\", \"glass\": { \"rects\": [[0.5, 0, 0.4, 1]] } } ]", "an empty rect");
    refuses("\"glazing\": [ { \"glass\": { \"key\": [1, 2, 3], \"within\": 4 } } ]", "a glazing without its material");
    refuses("\"seals\": [ { \"polygon\": [[0, 0, 0], [1, 0, 0]] } ]", "a seal of two corners");
}

// (round GLAZING) The drafter's rules FOUNLIGHT2 applied by hand to Foundry: its hot metal (full-bright orange vertex
// colours over a grey gradient) no lamp, its pendant reflectors high bays, its quarter pipe's painted band no fitting.
void drafter_rules()
{
    const auto bytes = [](float r, float g, float b) { return std::array<float, 3>{r / 128.0F, g / 128.0F, b / 128.0F}; };
    expect(rt::hot_material(bytes(115, 101, 16), 0.0F, false) && rt::hot_material(bytes(117, 75, 11), 0.06F, false) &&
               rt::hot_material(bytes(120, 82, 22), 0.06F, false) && rt::hot_material(bytes(112, 71, 28), 0.06F, false),
           "hot material: Foundry's molten pool, furnace bars, trench and ladle");
    expect(!rt::hot_material(bytes(128, 128, 128), 0.06F, false) && !rt::hot_material(bytes(127, 127, 50), 0.07F, false),
           "not hot material: a white light, the high bay's yellowish fitting");
    expect(!rt::hot_material(bytes(117, 75, 11), 0.27F, false) && !rt::hot_material(bytes(117, 75, 11), 0.06F, true) &&
               !rt::hot_material(bytes(60, 38, 6), 0.06F, false),
           "not hot material: an orange texture's own colour, a light node's head, a dim orange (shaded, not glowing)");
    // (round FOUNLOOK2) its temperature from its own colour: Planck's luminance, and the colours read back
    const double at1450 = rt::blackbody_luminance(1450.0F);
    const double at1750 = rt::blackbody_luminance(1750.0F);
    expect(at1450 > 4200.0 && at1450 < 4600.0 && at1750 > 76000.0 && at1750 < 84000.0,
           "a black body's luminance: ~4 450 cd/m^2 at 1450 K, ~80 000 at 1750 K");
    constexpr double kUnitNits = 35000.0; // (about the game's unit: rt_sky.h unit_illuminance / pi)
    const rt::HotGlow pool = rt::hot_glow(bytes(115, 101, 16), kUnitNits);
    const rt::HotGlow bars = rt::hot_glow(bytes(117, 75, 11), kUnitNits);
    const rt::HotGlow trench = rt::hot_glow(bytes(120, 82, 22), kUnitNits);
    expect(bars.kelvin >= 1667.0F && bars.kelvin <= 1800.0F && trench.kelvin >= 1667.0F && trench.kelvin <= 1800.0F,
           "hot glow: the furnace bars and the trench read as molten iron's pour (1 667 - 1 800 K)");
    expect(pool.kelvin > bars.kelvin + 100.0F && pool.kelvin < 2200.0F && pool.nits > bars.nits,
           "hot glow: the yellow pool hotter and brighter than the orange bars, below 2 200 K");
    expect(std::abs(bars.nits - static_cast<float>(rt::blackbody_luminance(bars.kelvin) * rt::kHotEmissivity)) < 1.0F,
           "hot glow: its luminance the black body's x the emissivity");
    expect(rt::hot_glow({0.0F, 0.0F, 0.0F}, kUnitNits).kelvin == 0.0F, "hot glow: black has no temperature");
    expect(rt::high_bay_fitting(rt::LampFixture::kBulb, true, 9.4F) &&
               !rt::high_bay_fitting(rt::LampFixture::kBulb, false, 9.4F) &&
               !rt::high_bay_fitting(rt::LampFixture::kBulb, true, 5.8F) &&
               !rt::high_bay_fitting(rt::LampFixture::kSign, true, 12.0F),
           "a high bay: roofed and its copies hung 7.62 m up - not outdoors, not low, not a sign");
    expect(rt::painted_band(146.0F / 255.0F, 400.0F, 1.5F) && !rt::painted_band(254.0F / 255.0F, 400.0F, 1.5F) &&
               !rt::painted_band(110.0F / 255.0F, 3.0F, 1.0F),
           "a painted band (146, on a 400 m^2 panel) no fitting; a tube (254) one; a street light's dim head (its own "
           "small material) one");
}

// (round REMASTER2) Placed fixtures: the file's entries, a light on a fixture's lens, the batten's mesh.
void placed_fixtures()
{
    const std::string text = R"({ "version": 1, "scene": "17534f73", "level": "sj",
      "lights": [ { "id": "row-1", "surface": { "fixture": "row-1" }, "colour": { "kelvin": 4000 },
                    "flux_lm": 9000, "emitting_m2": 1.5, "faces": "front", "pattern": "whole", "switch": "always", "by": "hand" } ],
      "fixtures": [ { "id": "row-1", "kind": "batten", "at": [100, -754, 20], "along": [0.6, 0, 0.8],
                      "length": 96, "width": 20, "depth": 7, "by": "hand" } ] })";
    rt::LightFile file;
    std::string why;
    expect(rt::read_light_file(text, &file, &why), "fixtures: a file with a placed batten and a light on its lens is read (" + why + ")");
    expect(file.fixtures.size() == 1 && file.fixtures.front().id == "row-1" && file.fixtures.front().by_hand &&
               file.fixtures.front().down[1] == -1.0F && file.fixtures.front().length == 96.0F,
           "fixtures: its place, size and hand mark kept; no \"down\" given hangs straight down");
    expect(file.lights.size() == 1 && file.lights.front().surfaces.front().fixture == "row-1" &&
               file.lights.front().surfaces.front().sector == rt::light_fixture_sector("row-1") &&
               file.lights.front().surfaces.front().material == rt::kLightFixtureLens &&
               file.lights.front().surfaces.front().texture == 0U && !file.lights.front().surfaces.front().object,
           "fixtures: a light's `fixture` surface is that fixture's sector and its lens material");
    expect(rt::light_fixture_sector("row-1") != rt::light_fixture_sector("row-2") && rt::light_fixture_sector("row-1") != 0U &&
               rt::light_fixture_sector("ROW-1") == rt::light_fixture_sector("row-1"),
           "fixtures: a sector's name is its id's (as the game's names: no case)");
    rt::LightFile again;
    const std::string written = rt::write_light_file(file);
    expect(rt::read_light_file(written, &again, &why) && rt::write_light_file(again) == written &&
               written.find("\"fixture\": \"row-1\"") != std::string::npos && written.find("\"fixtures\"") != std::string::npos,
           "fixtures: written and read back to the same text, the light still naming its fixture");
    rt::LightFile plain;
    plain.scene = 1;
    expect(rt::write_light_file(plain).find("fixtures") == std::string::npos, "fixtures: a file without any is written as before");
    const auto refuses = [&](const std::string& from, const std::string& to, const std::string& what) {
        std::string changed = text;
        const std::size_t at = changed.find(from);
        if (at != std::string::npos) {
            changed.replace(at, from.size(), to);
        }
        rt::LightFile out;
        std::string reason;
        expect(at != std::string::npos && !rt::read_light_file(changed, &out, &reason), "fixtures refused: " + what + " (" + reason + ")");
    };
    refuses("\"fixture\": \"row-1\"", "\"fixture\": \"row-9\"", "a light on a fixture the file doesn't place");
    refuses("\"kind\": \"batten\"", "\"kind\": \"chandelier\"", "a kind the game can't build");
    refuses("\"length\": 96", "\"length\": 0", "no length");
    refuses("\"along\": [0.6, 0, 0.8]", "\"along\": [0, -1, 0]", "a length straight along its hang");
    refuses("\"by\": \"hand\" } ] }", "\"by\": \"hand\" }, { \"id\": \"ROW-1\", \"kind\": \"batten\", \"at\": [0, 0, 0], "
            "\"along\": [1, 0, 0], \"length\": 9, \"width\": 2, \"depth\": 1 } ] }", "two fixtures of one name");

    // the batten's mesh
    const rt::LightFixture& batten = file.fixtures.front();
    rt::FixtureMesh mesh;
    expect(rt::fixture_mesh(batten, &mesh) && !mesh.body.faces.empty() && !mesh.lens.faces.empty(), "batten: a mesh of a body and a lens");
    const std::array<float, 3> inside{batten.at[0], batten.at[1] - (batten.depth * 0.5F), batten.at[2]}; // (its middle)
    bool outward = true;
    bool in_box = true;
    bool normals = true;
    std::array<float, 3> low{1e9F, 1e9F, 1e9F};
    std::array<float, 3> high{-1e9F, -1e9F, -1e9F};
    for (const rt::FixturePart* part : {&mesh.body, &mesh.lens}) {
        for (const std::vector<uint16_t>& face : part->faces) {
            const auto& a = core::at(part->vertices, core::at(face, 0));
            const auto& b = core::at(part->vertices, core::at(face, 1));
            const auto& c = core::at(part->vertices, core::at(face, 2));
            const std::array<float, 3> e1{b.position[0] - a.position[0], b.position[1] - a.position[1], b.position[2] - a.position[2]};
            const std::array<float, 3> e2{c.position[0] - a.position[0], c.position[1] - a.position[1], c.position[2] - a.position[2]};
            const std::array<float, 3> n{(e1[1] * e2[2]) - (e1[2] * e2[1]), (e1[2] * e2[0]) - (e1[0] * e2[2]), (e1[0] * e2[1]) - (e1[1] * e2[0])};
            const float size = std::sqrt((n[0] * n[0]) + (n[1] * n[1]) + (n[2] * n[2]));
            normals = normals && size > 0.0F &&
                      ((n[0] * a.normal[0]) + (n[1] * a.normal[1]) + (n[2] * a.normal[2])) / size > 0.999F;
            for (const uint16_t corner : face) {
                const auto& p = core::at(part->vertices, corner).position;
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(low, k) = std::min(core::at(low, k), core::at(p, k));
                    core::at(high, k) = std::max(core::at(high, k), core::at(p, k));
                }
            }
        }
    }
    // (every lens face - the wrap, the caps' sides and ends - faces away from the fitting's middle)
    for (const std::vector<uint16_t>& face : mesh.lens.faces) {
        std::array<float, 3> centre{};
        for (const uint16_t corner : face) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(centre, k) += core::at(core::at(mesh.lens.vertices, corner).position, k) / static_cast<float>(face.size());
            }
        }
        const auto& n = core::at(mesh.lens.vertices, face.front()).normal;
        outward = outward && (((centre[0] - inside[0]) * n[0]) + ((centre[1] - inside[1]) * n[1]) + ((centre[2] - inside[2]) * n[2])) > 0.0F;
    }
    in_box = high[1] <= batten.at[1] + 0.001F && low[1] >= batten.at[1] - (batten.depth * rt::kBattenCapGrow) - 0.001F;
    expect(normals, "batten: every face wound as its normal ((b - a) x (c - a) out of the fitting)");
    expect(outward, "batten: the lens faces away from the fitting's middle - a light on it sends from `front`");
    expect(in_box, "batten: nothing of it above its mounting face, nothing deeper than its caps");
    const float reach = std::sqrt(((high[0] - low[0]) * (high[0] - low[0])) + ((high[2] - low[2]) * (high[2] - low[2])));
    expect(reach > batten.length && reach < batten.length + (2.0F * batten.width), "batten: as long as its length, along its `along`");
    // the strip: the same triangles, wound the same
    for (const rt::FixturePart* part : {&mesh.body, &mesh.lens}) {
        const std::vector<uint16_t> strip = rt::fixture_strip(*part);
        const std::vector<rt::LightTriangle> wanted = rt::fixture_triangles(*part);
        std::size_t found = 0;
        bool wound = true;
        for (std::size_t i = 0; i + 2 < strip.size(); ++i) {
            std::array<uint16_t, 3> t{core::at(strip, i), core::at(strip, i + 1), core::at(strip, i + 2)};
            if (t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
                continue;
            }
            if ((i % 2) == 1) {
                std::swap(t[0], t[1]);
            }
            ++found;
            const auto& a = core::at(part->vertices, t[0]);
            const auto& b = core::at(part->vertices, t[1]);
            const auto& c = core::at(part->vertices, t[2]);
            const std::array<float, 3> e1{b.position[0] - a.position[0], b.position[1] - a.position[1], b.position[2] - a.position[2]};
            const std::array<float, 3> e2{c.position[0] - a.position[0], c.position[1] - a.position[1], c.position[2] - a.position[2]};
            const std::array<float, 3> n{(e1[1] * e2[2]) - (e1[2] * e2[1]), (e1[2] * e2[0]) - (e1[0] * e2[2]), (e1[0] * e2[1]) - (e1[1] * e2[0])};
            wound = wound && ((n[0] * a.normal[0]) + (n[1] * a.normal[1]) + (n[2] * a.normal[2])) > 0.0F;
        }
        expect(found == wanted.size() && wound, "batten: a part's strip is its faces' triangles, each wound as its face");
    }
    const double lens = rt::fixture_lens_m2(batten);
    const double around = (2.0 * (0.36 * 7.0)) + (2.0 * std::hypot(0.15 * 20.0, 0.34 * 7.0)) + (0.7 * 20.0);
    const double between = around * (96.0 - (2.0 * 96.0 * rt::kBattenCap)) * 0.0254 * 0.0254;
    const double ends = 2.0 * 20.0 * 7.0 * rt::kBattenCapGrow * rt::kBattenCapGrow * 0.0254 * 0.0254;
    expect(lens > between + (0.8 * ends) && lens < between + ends + (2.0 * around * 1.1 * 96.0 * rt::kBattenCap * 0.0254 * 0.0254),
           "batten: its lens's area the section's length round x its length between the caps, and the two caps");
    double summed = 0.0;
    for (const rt::LightTriangle& t : rt::fixture_triangles(mesh.lens)) {
        const std::array<float, 3> e1{t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]};
        const std::array<float, 3> e2{t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]};
        summed += 0.5 * std::sqrt(std::pow((e1[1] * e2[2]) - (e1[2] * e2[1]), 2.0F) + std::pow((e1[2] * e2[0]) - (e1[0] * e2[2]), 2.0F) +
                                  std::pow((e1[0] * e2[1]) - (e1[1] * e2[0]), 2.0F));
    }
    expect(std::abs(lens - (summed * 0.0254 * 0.0254)) < 1e-4, "batten: that area is its lens's triangles' - what a light on it is drawn over");
    rt::LightFixture flat = batten;
    flat.along = {0.0F, -2.0F, 0.0F};
    expect(!rt::fixture_mesh(flat, &mesh), "batten: no mesh when its length runs along its hang");
}

// (round REMASTER2) The illuminance samples: the point method.
void illuminance()
{
    const auto lux = [](const std::vector<rt::LightTriangle>& triangles, rt::LightFaces faces, const std::array<float, 3>& point,
                        const std::array<float, 3>& normal) {
        std::vector<rt::LuxSample> samples;
        for (const rt::LightTriangle& t : triangles) {
            rt::illuminance_samples(t, faces, point, normal, &samples);
        }
        double sum = 0.0;
        for (const rt::LuxSample& s : samples) {
            sum += s.weight;
        }
        return sum;
    };
    // a square of side s at height h over the origin, facing down: wound so (b - a) x (c - a) points down
    const auto square = [](float s, float h) {
        const float r = s * 0.5F;
        return std::vector<rt::LightTriangle>{{{{-r, h, -r}, {r, h, -r}, {r, h, r}}}, {{{-r, h, -r}, {r, h, r}, {-r, h, r}}}};
    };
    const std::array<float, 3> floor{0.0F, 0.0F, 0.0F};
    const std::array<float, 3> up{0.0F, 1.0F, 0.0F};
    const double distant = lux(square(10.0F, 1000.0F), rt::LightFaces::kFront, floor, up);
    expect(std::abs(distant - (100.0 / 1.0e6)) < 1e-7, "lux: a small lamp far overhead - luminance x area / distance^2");
    expect(lux(square(10.0F, 1000.0F), rt::LightFaces::kBack, floor, up) == 0.0 &&
               std::abs(lux(square(10.0F, 1000.0F), rt::LightFaces::kBoth, floor, up) - distant) < 1e-9,
           "lux: a lamp that sends from its other face gives nothing; from both, the same");
    expect(lux(square(10.0F, 1000.0F), rt::LightFaces::kFront, floor, {0.0F, -1.0F, 0.0F}) == 0.0,
           "lux: a surface facing away gets nothing");
    const double slant = lux(square(10.0F, 1000.0F), rt::LightFaces::kFront, {1000.0F, 0.0F, 0.0F}, up);
    expect(std::abs(slant - (distant / 4.0)) < distant * 0.01, "lux: 45 degrees off the lamp's axis - cos x cos / twice the distance squared: a quarter");
    const double ceiling = lux(square(4000.0F, 100.0F), rt::LightFaces::kFront, floor, up);
    expect(std::abs(ceiling - 3.14159265) < 0.03, "lux: a glowing ceiling far wider than it is high gives pi x its luminance (cut finely near)");
    const double disc = lux(square(200.0F, 100.0F), rt::LightFaces::kFront, floor, up);
    // (a square of half-side a at height h over the point: 4 x the corner formula of a rectangle a x a)
    const double a = 100.0;
    const double h = 100.0;
    const double corner = (a / std::sqrt((a * a) + (h * h))) * std::atan(a / std::sqrt((a * a) + (h * h)));
    expect(std::abs(disc - (4.0 * corner)) < 0.02 * 4.0 * corner, "lux: a panel as wide as it is near - within 2 % of the rectangle's exact sum");
}

int main()
{
    tests::no_error_dialogs();
    round_trip();
    refused();
    glazing_and_seals();
    drafter_rules();
    brightness();
    switches();
    shapes();
    fixture_parts();
    way_out();
    placed_fixtures();
    illuminance();
    triangles();
    cards();
    rt::request_light_file_reload();
    expect(rt::light_file_reloads() == 1, "a reload asked for is counted");
    std::printf("%s - %d failed\n", failures() == 0 ? "light file check passed" : "light file check FAILED", failures());
    return failures() == 0 ? 0 : 1;
}
