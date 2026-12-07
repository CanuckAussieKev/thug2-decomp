#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace util {
class ByteReader;
class ByteWriter;
} // namespace util

// NOT ORIGINAL - the online level gate's data and decisions, pure (no game): which levels a player can play online, and
// what our games tell each other about it. The game's side (the session's players, the join, the level select, the
// changes of level) is game/online/level_gate.h. Register: thug2-thugpro-compat/thugpro/README.md, TP-R14.
//
// Online a level is known only by its load script's checksum. The data overlay's level table (net_levels.txt, made by
// the content pipeline's menu_level/net_levels.ts) gives each level of the level select a kind:
//   - THUG2's own: every player has it;
//   - THUGPRO's: a level THUGPRO plays online too (TP-R14's list) - THUGPRO players have it, our players if they have
//     it installed (our files agree with THUGPRO's through the register's other entries);
//   - ours: any other level - played only with our players who have the same one: its fingerprint (a hash of its files
//     in the overlay) the same.
// A level the table hasn't (the created park; an overlay without the table) isn't gated: THUG2's own rules.
//
// What a player has: a THUG2 player THUG2's own levels; a THUGPRO player THUGPRO's too; our player what it announces -
// every level of its table beyond THUG2's own (load, fingerprint), in pieces of message 200 sent to a host of ours
// before the join request (game/online/level_gate.h: when the host's join proceed carries our tail).
//
// The wire (little-endian; THUG2 and THUGPRO never see either):
//   79 join proceed + our tail (a host of ours): after THUG2's 32 bytes, u32 kHostTag, u16 kTailProtocol, then (tail
//     protocol 2 on - round FIX-LINK) the connection's session token, u64 (wire/link_seal.h): the client seals the
//     connection with it, and announces its levels only to a host that sent one.
//   200 level announcement (a client of ours to a host of ours, the ordered lane, before the join request 80):
//     u8 kProtocol, u8 (0), u16 total levels, u16 the first level's index here, u16 count here, then count x
//     (u32 load checksum, u32 fingerprint - 0 for THUGPRO's levels). At most kPieceLevels levels a piece (a piece fits
//     a packet: THUG2's messages are never split).
namespace online::level_gate {

constexpr uint8_t kAnnouncementId = 200; // (THUG2's ids end at 0x9A, THUGPRO's at 159)
constexpr uint16_t kProtocol = 1;     // (the announcement's)
constexpr uint16_t kTailProtocol = 2; // (the proceed tail's: 1 tag and protocol, 2 + the session token)
constexpr uint32_t kHostTag = 0x4754454E; // "NETG" in memory
constexpr size_t kHostTailSize = 14;
constexpr size_t kPieceHeaderSize = 8;
constexpr size_t kPieceLevels = 120; // 8 + 960 bytes
constexpr size_t kPieceMaxSize = kPieceHeaderSize + (kPieceLevels * 8);

enum class LevelKind : uint8_t { kThug2, kThugpro, kOurs };

struct LevelRecord {
    uint32_t load = 0;
    LevelKind kind = LevelKind::kThug2;
    uint32_t print = 0; // the fingerprint (ours only; else 0)
};

// The overlay's level table.
class LevelTable {
public:
    // net_levels.txt's text: "<load> <kind> <fingerprint> [<name>]" a line (hex numbers, kind thug2 / thugpro / ours;
    // '#' a comment). A line it can't read is left out and counted in `bad`.
    static LevelTable parse(std::string_view text, int* bad = nullptr);
    void add(const LevelRecord& record) { records_.push_back(record); }
    [[nodiscard]] const LevelRecord* find(uint32_t load) const;
    [[nodiscard]] const std::vector<LevelRecord>& records() const { return records_; }
    [[nodiscard]] bool empty() const { return records_.empty(); }
    // What a player with this table announces: every level beyond THUG2's own (load, fingerprint).
    [[nodiscard]] std::vector<LevelRecord> announced() const;

private:
    std::vector<LevelRecord> records_;
};

// What a player in the session has.
enum class PeerKind : uint8_t { kThug2, kThugpro, kOurs };
struct PeerLevels {
    PeerKind kind = PeerKind::kThug2;
    std::vector<LevelRecord> levels; // (ours: what it announced - load and fingerprint)
    uint16_t total = 0;              // (ours: the levels it said it would announce)
    [[nodiscard]] const LevelRecord* find(uint32_t load) const;
    [[nodiscard]] bool complete() const { return kind == PeerKind::kOurs && levels.size() == total; }
};

// Whether a player can play `level` in a session whose host has `host`.
enum class Verdict : uint8_t {
    kPlayable,
    kMissing,   // it hasn't the level
    kDifferent, // ours with another version of it (a different fingerprint)
};
Verdict can_play(const LevelTable& host, uint32_t level, const PeerLevels& peer);
// The first of `peers` who can't play `level` (its index; -1: everyone can), and why.
int first_refused(const LevelTable& host, uint32_t level, std::span<const PeerLevels> peers, Verdict* verdict);

// --- the wire ---
// Our tail with the connection's session token (never 0).
void write_host_tail(util::ByteWriter& writer, uint64_t token);
// Whether a join proceed (`body`, `size` bytes) comes from a host of ours (any tail protocol).
bool has_host_tail(const uint8_t* body, size_t size);
// The session token a host of ours gave this connection (tail protocol 2 on): 0 when there's none (THUG2's / THUGPRO's
// host, or an older host of ours).
uint64_t host_token(const uint8_t* body, size_t size);

struct AnnouncementPiece {
    uint16_t total = 0;
    uint16_t first = 0;
    std::vector<LevelRecord> levels; // (kind not sent: kOurs as read)
};
// The piece of `levels` starting at `first` (at most kPieceLevels of them). Returns the count written.
size_t write_piece(util::ByteWriter& writer, std::span<const LevelRecord> levels, size_t first);
bool read_piece(util::ByteReader& reader, AnnouncementPiece* piece);
// A received piece added to what an announcing player has: false (nothing added) when it isn't the next piece or says
// more than it holds. The first piece makes the player ours.
bool add_piece(PeerLevels* peer, const AnnouncementPiece& piece);

} // namespace online::level_gate
