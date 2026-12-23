#pragma once

// NOT ORIGINAL - a placed light fitting's geometry (round REMASTER2, docs/design/lights-data.md 5.3): the mesh a light
// file's `fixtures` entry (light_file.h LightFixture) stands for, built from its numbers alone. Pure: no game, no device
// (render_pc/light_fixtures.h makes the level's sectors from it).
//
// A fitting is two parts, each a material of its own (light_file.h kLightFixtureBody / kLightFixtureLens): the body -
// what holds the lamp, painted steel and plastic, lit by the room - and the lens - the surface the lamp's light leaves
// by, the one a light names (`"surface": { "fixture": id }`). Both are closed toward the room and wound outward
// ((b - a) x (c - a) x rt_scene.h kFrontFaceSign points out of the fitting), so a light on the lens sends from `front`.
//
// The batten (LightFixtureKind::kBatten): a surface-mounted fluorescent wraparound as a sports hall's or an arena
// concourse's ceiling carries them - a steel channel flush on the ceiling over the whole length, an end cap at each end,
// and between the caps a prismatic lens wrapped round the tubes: flat under them, chamfered to upright sides that stop
// short of the ceiling, where the channel's side shows. In its own frame (u along its length, v across, w down from the
// ceiling; `at` the middle of the mounting face):
//
//        ceiling  ---------------------------  w = 0
//                    |    channel     |           (kBattenChannelWidth x width, kBattenChannelDepth x depth)
//                 +--+----------------+--+     w = kBattenLensTop x depth
//                 |        lens          |
//                  \                    /      w = kBattenLensKnee x depth
//                   +------------------+       w = depth        (kBattenLensFloor x width wide)
//
// An end cap is the lens's section grown by kBattenCapGrow, kBattenCap x length long (at most kBattenCapMost x width),
// closed at its end and reaching up to the ceiling: the diffuser's own moulded end, opal as the lens and lit by the
// same tubes - part of the lens (a cap of painted steel faces away from every lamp of its row and draws as a black
// block at each end of a lit fitting); its back face round the lens, the rim, is the body's.
#include <array>
#include <cstdint>
#include <vector>

#include "engine/gfx/light_file.h"

namespace render::rt {

inline constexpr float kBattenChannelWidth = 0.84F;
inline constexpr float kBattenChannelDepth = 0.36F;
inline constexpr float kBattenLensTop = 0.30F;
inline constexpr float kBattenLensKnee = 0.66F;
inline constexpr float kBattenLensFloor = 0.70F;
inline constexpr float kBattenCap = 0.02F;
inline constexpr float kBattenCapMost = 0.5F;
inline constexpr float kBattenCapGrow = 1.04F;

// The fitting's colours as its vertices carry them (the level's vertex colours: B, G, R, A bytes, 128 full - A8R8G8B8
// 0xAARRGGBB): the body's off-white paint, the lens's clear white.
inline constexpr uint32_t kFixtureBodyColour = 0x80808080U;
inline constexpr uint32_t kFixtureLensColour = 0x80808080U;

struct FixtureVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
};
// A part: its vertices and its faces - each a flat polygon of three corners or more (indices into `vertices`), wound so
// (b - a) x (c - a) points out of the fitting.
struct FixturePart {
    std::vector<FixtureVertex> vertices;
    std::vector<std::vector<uint16_t>> faces;
};
struct FixtureMesh {
    FixturePart body;
    FixturePart lens;
};

// The fixture's mesh where it stands (world units). False: its directions span no frame, or its size isn't over 0.
bool fixture_mesh(const LightFixture& fixture, FixtureMesh* out);
// A part's faces as triangles (each face fanned from its first corner), their corners' positions.
[[nodiscard]] std::vector<LightTriangle> fixture_triangles(const FixturePart& part);
// A part's faces as one triangle strip (the level format's: degenerate triangles between the faces, every face begun at
// an even index so its winding holds): a face's corners zigzagged from its first - 0, 1, n-1, 2, n-2 ...
[[nodiscard]] std::vector<uint16_t> fixture_strip(const FixturePart& part);
// The lens's emitting area in m^2 (world units are inches): what a light on it is drawn over.
[[nodiscard]] double fixture_lens_m2(const LightFixture& fixture);

} // namespace render::rt
