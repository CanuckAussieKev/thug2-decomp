#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// NOT ORIGINAL (the layout is the original's) - a skater's face as a profile keeps it and message 0x7E carries it
// (gfx::FaceSkin, engine/gfx/face_texture.h; the message: the face after the player's object id when the server
// streams it on):
//
//   +0x0000  the image (0x4420 bytes, image_format's layout: a 0x20-byte header, the 0x400-byte palette, 128 x 128
//            8-bit indices - every face the game has, Data/images/faces, is that)
//   +0x4420  the face points (0x38 bytes): left eye, right eye, nose, lips (two i32 each: x, y in the image), has
//            h / s / v (u8; 3 bytes padding), h, s, v (f32), width, height (i32)
//   +0x4458  the overlay texture's file name (under images\, without ".img.xbx"), NUL-terminated
//
// What a face must be before the game makes a texture of it and edits it (the network's rule for 0x7E -
// wire/inbound_data.h): the image a CAS face (format, sizes - the texture loader's own refusal of what it can't
// decode is image_format::plan_image), the points inside that image (gfx::fit_face_texture moves and stretches the
// image about them), the colour finite and within a turn, the overlay's name a plain name under images\.
namespace face_skin_format {

constexpr std::size_t kImageBytes = 0x4420;
constexpr std::size_t kPointsBytes = 0x38;
constexpr std::size_t kOverlayNameSize = 0x40; // (with its NUL)
constexpr std::size_t kPointsAt = kImageBytes;
constexpr std::size_t kOverlayNameAt = kImageBytes + kPointsBytes;
// The smallest face: the image, the points and an empty name's NUL.
constexpr std::size_t kMinFaceBytes = kOverlayNameAt + 1;
constexpr std::size_t kMaxFaceBytes = kOverlayNameAt + kOverlayNameSize;

// In the points.
constexpr std::size_t kPointCount = 4; // left eye, right eye, nose, lips
constexpr std::size_t kHasColourAt = 0x20;
constexpr std::size_t kColourAt = 0x24; // h, s, v

// A CAS face's image.
constexpr uint32_t kFaceSide = 128;
constexpr uint32_t kFaceFormat = 0x13; // (8-bit indices into a palette)
// The colour's limit: a hue turns at most once (PcTexture::shift_hue_sat_value wraps once); no face the game makes
// has a colour at all (has h / s / v is false in every one).
constexpr float kColourLimit = 360.0F;

enum class Problem : uint8_t { kNone, kTooShort, kImage, kPoints, kColour, kOverlayName };

// The image's header a CAS face's (`image`: at least the header).
bool face_image_ok(std::span<const uint8_t> image);
// The points (kPointsBytes) inside a side x side image, the colour (when there is one) finite and within the limit.
Problem face_points_problem(std::span<const uint8_t> points, uint32_t side);
// A file name under images\: no drive, no root, no "..".
bool overlay_name_ok(std::string_view name);
// The whole face (image, points, the name's NUL inside its field and within `face`).
Problem face_problem(std::span<const uint8_t> face);

} // namespace face_skin_format
