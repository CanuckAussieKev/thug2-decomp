// NOT ORIGINAL - round FIX-DATA's checks of received numbers, faces and park maps. See inbound_data.h.

#include "wire/inbound_data.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

#include "base/core/checked_index.h"
#include "formats/face_skin_format.h"
#include "formats/park_map_format.h"

namespace online::inbound {

namespace {

float float_at(std::span<const uint8_t> body, size_t at)
{
    uint32_t bits = 0;
    for (size_t i = 4; i-- > 0;) {
        bits = (bits << 8U) | core::at(body, at + i);
    }
    return std::bit_cast<float>(bits);
}

} // namespace

Reason check_float(const FieldRule& field, uint32_t bits)
{
    const auto value = std::bit_cast<float>(bits);
    if (!std::isfinite(value)) {
        return Reason::kNotFinite;
    }
    if (value < std::bit_cast<float>(field.lo) || value > std::bit_cast<float>(field.hi)) {
        return Reason::kOutOfRange;
    }
    return Reason::kNone;
}

Reason check_floats(std::span<const uint8_t> body, size_t at, size_t count, uint32_t* value)
{
    for (size_t i = 0; i < count; ++i) {
        const float part = float_at(body, at + (i * 4));
        if (!std::isfinite(part) || std::fabs(part) > kWorldLimit) {
            *value = std::bit_cast<uint32_t>(part);
            return std::isfinite(part) ? Reason::kOutOfRange : Reason::kNotFinite;
        }
    }
    return Reason::kNone;
}

Reason check_face(std::span<const uint8_t> body, size_t part_at, uint32_t* value)
{
    const face_skin_format::Problem problem = face_skin_format::face_problem(body.subspan(std::min(part_at, body.size())));
    *value = static_cast<uint32_t>(problem);
    return problem == face_skin_format::Problem::kNone ? Reason::kNone : Reason::kBadFace;
}

Reason check_park_map(std::span<const uint8_t> body, const Lookups& lookups, uint32_t* value)
{
    const park_editing::ParkMapProblem problem = park_editing::park_map_problem(body, lookups.park_piece_names);
    *value = static_cast<uint32_t>(problem);
    return problem == park_editing::ParkMapProblem::kNone ? Reason::kNone : Reason::kBadParkMap;
}

} // namespace online::inbound
