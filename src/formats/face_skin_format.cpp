// NOT ORIGINAL - a skater's face's bytes checked. See face_skin_format.h.

#include "formats/face_skin_format.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "base/core/raw_view.h"
#include "formats/byte_stream.h"
#include "formats/image_format.h"

namespace face_skin_format {

bool face_image_ok(std::span<const uint8_t> image)
{
    util::ByteReader reader(image);
    image_format::ImageHeader header;
    if (!image_format::read_image_header(reader, &header)) {
        return false;
    }
    image_format::ImagePlan plan;
    return header.format == kFaceFormat && header.width == kFaceSide && header.height == kFaceSide &&
           header.image_width == kFaceSide && header.image_height == kFaceSide &&
           header.unknown14 == 0 && // (no HD UI marker: a face is never upscaled)
           image_format::plan_image(header, true, &plan) &&
           image.size() >= image_format::kHeaderSize + image_format::kPaletteCapacity + plan.texel_bytes;
}

Problem face_points_problem(std::span<const uint8_t> points, uint32_t side)
{
    util::ByteReader reader(points);
    for (std::size_t i = 0; i < kPointCount; ++i) {
        const int32_t x = reader.i32();
        const int32_t y = reader.i32();
        if (x < 0 || y < 0 || std::cmp_greater_equal(x, side) || std::cmp_greater_equal(y, side)) {
            return Problem::kPoints;
        }
    }
    const uint8_t has_colour = reader.u8(); // (a bool: 0 or 1)
    reader.seek(kColourAt);
    const float hue = reader.f32();
    const float saturation = reader.f32();
    const float value = reader.f32();
    if (!reader.ok() || points.size() < kPointsBytes) {
        return Problem::kTooShort;
    }
    if (has_colour > 1) {
        return Problem::kColour;
    }
    if (has_colour != 0) {
        for (const float part : {hue, saturation, value}) {
            if (!std::isfinite(part) || std::fabs(part) > kColourLimit) {
                return Problem::kColour;
            }
        }
    }
    return Problem::kNone;
}

bool overlay_name_ok(std::string_view name)
{
    if (name.starts_with('\\') || name.starts_with('/') || name.find(':') != std::string_view::npos ||
        name.find("..") != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) { return static_cast<unsigned char>(c) >= 0x20; });
}

Problem face_problem(std::span<const uint8_t> face)
{
    if (face.size() < kMinFaceBytes) {
        return Problem::kTooShort;
    }
    if (!face_image_ok(face.first(kImageBytes))) {
        return Problem::kImage;
    }
    if (const Problem points = face_points_problem(face.subspan(kPointsAt, kPointsBytes), kFaceSide);
        points != Problem::kNone) {
        return points;
    }
    const std::span<const uint8_t> name = face.subspan(kOverlayNameAt);
    const std::span<const uint8_t> field = name.first(std::min(name.size(), kOverlayNameSize));
    const auto end = std::ranges::find(field, uint8_t{0});
    if (end == field.end()) {
        return Problem::kOverlayName; // (no NUL inside the field)
    }
    const std::string_view text(raw::chars(field.data()), static_cast<std::size_t>(end - field.begin()));
    return overlay_name_ok(text) ? Problem::kNone : Problem::kOverlayName;
}

} // namespace face_skin_format
