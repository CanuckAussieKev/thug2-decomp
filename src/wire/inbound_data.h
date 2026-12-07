#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

#include "wire/inbound_rules.h"

// NOT ORIGINAL - round FIX-DATA's part of the received messages' rules (wire/inbound_rules.h): the numbers a message
// carries, the images and park maps it carries, and who may send it.
//
// - Numbers: a float field (Width::kF32, made by frange) must be finite and within its range; a rule's run of floats
//   (MessageRule::floats_at / float_count - positions, velocities, pushes) each finite and within kWorldLimit. The
//   ranges are the senders' own: the original's senders never send more (see the rules' comments in
//   inbound_rules.cpp), and what they would do with more is loop for ever (an animation's speed), loop 2^31 times a
//   draw (a spin's sine power) or convert a NaN to an integer.
// - A face (0x7E): formats/face_skin_format.h - the image a CAS face's, its points inside it, its overlay's name under
//   images\.
// - A park map (0x6C): formats/park_map_format.h park_map_problem - the pieces' names and cells, the floor, the area.
// - Senders: a skater message's object must be the sender's own skater on the server (Check::kSendersSkater - the
//   server relays it to every player), and the park map / rails only come from the player who chooses the game
//   (kNeedsSenderHost: the same player the host options 0x60 - 0x66 are taken from).
namespace online::inbound {

// The largest a received position, velocity or push may be (world units). The object updates carry a skater's
// position in 16 bits (whole units at most - THUGPRO's big levels - so within +-32768); projectiles and tags start
// at a skater, velocities and pushes are a few thousand units a second. 2^20 is far beyond all of them and keeps the
// handlers' float -> integer conversions defined.
constexpr float kWorldLimit = 1048576.0F;

// A float field within lo..hi (and finite).
constexpr FieldRule frange(uint16_t at, float lo, float hi)
{
    return {.at = at,
            .width = Width::kF32,
            .check = Check::kRange,
            .lo = std::bit_cast<int32_t>(lo),
            .hi = std::bit_cast<int32_t>(hi)};
}

// A float field's check: kPass, or kNotFinite / kOutOfRange.
Reason check_float(const FieldRule& field, uint32_t bits);
// A run of `count` floats from `at` (inside `body`): each finite and within kWorldLimit.
Reason check_floats(std::span<const uint8_t> body, size_t at, size_t count, uint32_t* value);
// The face from `part_at` (Shape::kFace).
Reason check_face(std::span<const uint8_t> body, size_t part_at, uint32_t* value);
// The park map (Shape::kParkMapData).
Reason check_park_map(std::span<const uint8_t> body, const Lookups& lookups, uint32_t* value);

} // namespace online::inbound
