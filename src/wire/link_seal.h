#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// NOT ORIGINAL - the session seal between our own games (round FIX-LINK; the red team's RT-C-05 / -06 / -07, RT-D-3).
// THUG2's transport knows a peer by its UDP address alone, so anyone who can send datagrams with a player's source
// address speaks for that player (disconnects, kicks, reliable messages, clock stamps). Between two games of ours each
// connection gets a random 64-bit token from the host - in the tail after THUG2's join proceed (wire/level_gate.h),
// which only our clients read - and from then every datagram on that connection, both ways, starts with it:
//
//   u8 kSealId (201), u16 kSealTokenSize (8), u64 token        (little-endian, kSealSize = 11 bytes)
//
// framed as a message so that a reader that doesn't strip it still walks the packet correctly. The receiving transport
// strips it before the packet reaches the dispatcher; a datagram on a sealed connection without the token, or with
// another token, is dropped whole. Forging a player's messages then takes the token, i.e. seeing the traffic.
//
// THUG2's and THUGPRO's games never see a seal: a host of ours seals a connection only after its client sent the token
// it was given (only our clients read the tail), and our client seals only towards a host whose proceed carried a
// token. Their connections stay what they were (their address is their identity).
namespace wire::link_seal {

constexpr uint8_t kSealId = 201;          // (THUG2's ids end at 0x9A, THUGPRO's at 159, ours: 155-159 and 200)
constexpr uint16_t kSealTokenSize = 8;
constexpr size_t kSealSize = 1 + 2 + kSealTokenSize;

// The seal for `token` at the start of `out` (kSealSize bytes; false when `out` is shorter).
bool write_seal(std::span<uint8_t> out, uint64_t token);

// What a datagram starts with.
enum class Opening : uint8_t {
    kPlain,  // no seal (THUG2's own framing)
    kSealed, // a seal: *token read, the rest of the packet after it
};
Opening read_seal(std::span<const uint8_t> packet, uint64_t* token);

// What a connection's receiving side does with a datagram, given the connection's state: whether it has a token at all
// (`token` 0: none - a THUG2 / THUGPRO peer, or not yet given one), and whether the peer has proved it (`required`).
enum class Verdict : uint8_t {
    kPass,  // as it is (no token on this connection: THUG2's rules)
    kStrip, // the seal matched: the packet after it; the connection is sealed from now on
    kDrop,  // a sealed connection without its token, or the wrong token
};
Verdict judge(std::span<const uint8_t> packet, uint64_t token, bool required);

} // namespace wire::link_seal

namespace wire {
// NOT ORIGINAL (round FIX-LINK): an IPv4 address (network byte order, as the transport keeps it) that is never routed on
// the internet - a private network's (10/8, 172.16/12, 192.168/16), the loopback (127/8) or link-local (169.254/16).
bool is_private_address(uint32_t ip);
} // namespace wire
