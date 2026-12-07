// NOT ORIGINAL - the session seal between our own games. See link_seal.h.

#include "wire/link_seal.h"

#include "formats/byte_stream.h"

namespace wire::link_seal {

bool write_seal(std::span<uint8_t> out, uint64_t token)
{
    if (out.size() < kSealSize) {
        return false;
    }
    util::ByteWriter writer(out.data(), kSealSize);
    writer.u8(kSealId);
    writer.u16(kSealTokenSize);
    writer.u32(static_cast<uint32_t>(token));
    writer.u32(static_cast<uint32_t>(token >> 32U));
    return writer.ok();
}

Opening read_seal(std::span<const uint8_t> packet, uint64_t* token)
{
    if (packet.size() < kSealSize) {
        return Opening::kPlain;
    }
    util::ByteReader reader(packet.data(), kSealSize);
    const uint8_t id = reader.u8();
    const uint16_t length = reader.u16();
    const uint64_t low = reader.u32();
    const uint64_t high = reader.u32();
    if (!reader.ok() || id != kSealId || length != kSealTokenSize) {
        return Opening::kPlain;
    }
    if (token) {
        *token = low | (high << 32U);
    }
    return Opening::kSealed;
}

Verdict judge(std::span<const uint8_t> packet, uint64_t token, bool required)
{
    if (token == 0) {
        return Verdict::kPass; // (a connection without a token: THUG2's / THUGPRO's peers, unchanged)
    }
    uint64_t carried = 0;
    if (read_seal(packet, &carried) == Opening::kSealed) {
        return carried == token ? Verdict::kStrip : Verdict::kDrop;
    }
    return required ? Verdict::kDrop : Verdict::kPass;
}

} // namespace wire::link_seal

namespace wire {
bool is_private_address(uint32_t ip)
{
    // (network byte order: the first number of the dotted address is the lowest byte)
    const uint32_t first = ip & 0xFFU;
    const uint32_t second = (ip >> 8U) & 0xFFU;
    return first == 10 || first == 127 || (first == 172 && second >= 16 && second <= 31) ||
           (first == 192 && second == 168) || (first == 169 && second == 254);
}
} // namespace wire
