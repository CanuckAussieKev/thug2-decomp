// NOT ORIGINAL - thug2_format_check's online level gate checks. See format_check_gate.h.

#include "tests/format_check_gate.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "formats/byte_stream.h"
#include "base/core/format.h"
#include "wire/gamenet_messages.h"
#include "wire/level_gate.h"

namespace format_check_gate {

namespace {

using online::level_gate::AnnouncementPiece;
using online::level_gate::LevelKind;
using online::level_gate::LevelRecord;
using online::level_gate::LevelTable;
using online::level_gate::PeerKind;
using online::level_gate::PeerLevels;
using online::level_gate::Verdict;

int& failures()
{
    static int failures{0};
    return failures;
}

void check(bool condition, const std::string& what)
{
    if (!condition) {
        ++failures();
        text::print("  FAIL %s\n", what.c_str());
    }
}

// The host's table (the levels' checksums are made up: the gate only compares them).
constexpr uint32_t kTraining = 0x55894059;   // THUG2's own
constexpr uint32_t kFoundry = 0x0B099CDF;    // THUGPRO has it
constexpr uint32_t kCanada = 0xD4B48511;     // ours only
constexpr uint32_t kSkateShop = 0x1234ABCD;  // ours only
constexpr uint32_t kCreatedPark = 0xB664035D; // not in the table
constexpr uint32_t kCanadaPrint = 0xC0FFEE01;
constexpr uint32_t kShopPrint = 0x5EED0002;

constexpr std::string_view kTableText = "# the online level table\n"
                                        "0x55894059 thug2 0x00000000 load_TR\n"
                                        "0x0B099CDF thugpro 0x00000000 Load_foun\r\n"
                                        "0xD4B48511 ours 0xC0FFEE01 Load_can\n"
                                        "\n"
                                        "0x1234ABCD   ours   0x5EED0002\n"
                                        "0xFFFF0000 ours 0x00000000 Load_noprint\n" // (ours without a fingerprint: refused)
                                        "0xFFFF0001 maybe 0x00000000 Load_what\n"   // (no such kind)
                                        "zz thug2 0x0\n";

PeerLevels ours(std::vector<LevelRecord> levels)
{
    PeerLevels peer;
    peer.kind = PeerKind::kOurs;
    peer.total = static_cast<uint16_t>(levels.size());
    peer.levels = std::move(levels);
    return peer;
}

void check_table()
{
    int bad = 0;
    const LevelTable table = LevelTable::parse(kTableText, &bad);
    check(table.records().size() == 4, "the table: 4 levels read");
    check(bad == 3, "the table: 3 lines refused");
    const LevelRecord* canada = table.find(kCanada);
    check(canada && canada->kind == LevelKind::kOurs && canada->print == kCanadaPrint, "the table: Canada ours");
    const LevelRecord* foundry = table.find(kFoundry);
    check(foundry && foundry->kind == LevelKind::kThugpro && foundry->print == 0, "the table: Foundry THUGPRO's");
    check(table.find(kCreatedPark) == nullptr, "the table: no created park");
    const std::vector<LevelRecord> announced = table.announced();
    check(announced.size() == 3, "announced: every level beyond THUG2's own");
    check(LevelTable::parse("").empty(), "an empty table");
}

// Every host x player case: the host is ours (its table above); the player THUG2's, THUGPRO's or ours (with the same
// levels, without some, with another version).
void check_cases()
{
    const LevelTable host = LevelTable::parse(kTableText);
    const PeerLevels thug2{};
    PeerLevels thugpro;
    thugpro.kind = PeerKind::kThugpro;
    const PeerLevels same = ours({{.load = kFoundry, .kind = LevelKind::kOurs, .print = 0},
                                  {.load = kCanada, .kind = LevelKind::kOurs, .print = kCanadaPrint},
                                  {.load = kSkateShop, .kind = LevelKind::kOurs, .print = kShopPrint}});
    const PeerLevels without = ours({{.load = kSkateShop, .kind = LevelKind::kOurs, .print = kShopPrint}});
    const PeerLevels other = ours({{.load = kFoundry, .kind = LevelKind::kOurs, .print = 0x77777777},
                                   {.load = kCanada, .kind = LevelKind::kOurs, .print = 0x99999999}});
    const PeerLevels nothing = ours({}); // (ours, with THUG2's own levels only)

    struct Case {
        const char* player;
        const PeerLevels* peer;
        uint32_t level;
        Verdict expected;
    };
    const std::array cases = {
        // THUG2's own level and a level the table hasn't: everyone
        Case{"THUG2", &thug2, kTraining, Verdict::kPlayable},
        Case{"THUGPRO", &thugpro, kTraining, Verdict::kPlayable},
        Case{"ours (nothing)", &nothing, kTraining, Verdict::kPlayable},
        Case{"THUG2", &thug2, kCreatedPark, Verdict::kPlayable},
        Case{"THUGPRO", &thugpro, kCreatedPark, Verdict::kPlayable},
        // a level THUGPRO has: THUGPRO's players and ours who have it (any fingerprint: agreed through the register)
        Case{"THUG2", &thug2, kFoundry, Verdict::kMissing},
        Case{"THUGPRO", &thugpro, kFoundry, Verdict::kPlayable},
        Case{"ours (same)", &same, kFoundry, Verdict::kPlayable},
        Case{"ours (other)", &other, kFoundry, Verdict::kPlayable},
        Case{"ours (without)", &without, kFoundry, Verdict::kMissing},
        // a level of ours only: ours with the same one
        Case{"THUG2", &thug2, kCanada, Verdict::kMissing},
        Case{"THUGPRO", &thugpro, kCanada, Verdict::kMissing},
        Case{"ours (same)", &same, kCanada, Verdict::kPlayable},
        Case{"ours (without)", &without, kCanada, Verdict::kMissing},
        Case{"ours (other)", &other, kCanada, Verdict::kDifferent},
        Case{"ours (nothing)", &nothing, kCanada, Verdict::kMissing},
        Case{"ours (without)", &without, kSkateShop, Verdict::kPlayable},
    };
    for (const Case& c : cases) {
        const Verdict got = online::level_gate::can_play(host, c.level, *c.peer);
        check(got == c.expected,
              text::format("can_play: %s on 0x%08X: %d, expected %d", c.player, c.level, static_cast<int>(got),
                                   static_cast<int>(c.expected)));
    }

    // A session: the first player who can't, and why.
    Verdict why = Verdict::kPlayable;
    const std::array session = {same, thugpro, other};
    check(online::level_gate::first_refused(host, kFoundry, session, &why) == -1 && why == Verdict::kPlayable,
          "session: Foundry for everyone");
    check(online::level_gate::first_refused(host, kCanada, session, &why) == 1 && why == Verdict::kMissing,
          "session: Canada - the THUGPRO player hasn't it");
    const std::array ours_only = {same, other};
    check(online::level_gate::first_refused(host, kCanada, ours_only, &why) == 1 && why == Verdict::kDifferent,
          "session: Canada - another version");
    check(online::level_gate::first_refused(host, kCanada, std::span<const PeerLevels>{}, &why) == -1,
          "session: nobody else - anything");

    // Without a table (an overlay made before the gate): nothing gated.
    const LevelTable none;
    check(online::level_gate::can_play(none, kCanada, thug2) == Verdict::kPlayable, "no table: not gated");
}

void check_host_tail()
{
    online::ProceedInfo proceed{};
    proceed.max_players_ = 8;
    std::array<uint8_t, online::kProceedInfoSize + online::level_gate::kHostTailSize> bytes{};
    util::ByteWriter writer(bytes.data(), bytes.size());
    online::write_proceed_info(writer, proceed);
    online::level_gate::write_host_tail(writer);
    check(writer.ok() && writer.position() == bytes.size(), "host tail: 38 bytes");
    check(online::level_gate::has_host_tail(bytes.data(), bytes.size()), "host tail: read back");
    check(!online::level_gate::has_host_tail(bytes.data(), online::kProceedInfoSize), "host tail: THUG2's 32 bytes alone");
    check(!online::level_gate::has_host_tail(bytes.data(), bytes.size() - 1), "host tail: cut short");
    // THUG2's reader of the proceed reads its 32 bytes as before (what THUG2 and THUGPRO clients do)
    util::ByteReader reader(bytes.data(), bytes.size());
    online::ProceedInfo read{};
    check(online::read_proceed_info(reader, &read) && read.max_players_ == 8, "host tail: THUG2's fields unchanged");
    std::array<uint8_t, online::kProceedInfoSize + online::level_gate::kHostTailSize> other = bytes;
    other[online::kProceedInfoSize] ^= 1U;
    check(!online::level_gate::has_host_tail(other.data(), other.size()), "host tail: another tag");
}

void check_announcement()
{
    // 250 levels: three pieces (120, 120, 10), each within a packet.
    std::vector<LevelRecord> levels;
    for (uint32_t i = 0; i < 250; ++i) {
        levels.push_back({.load = 0x1000U + i, .kind = (i % 3) == 0 ? LevelKind::kThugpro : LevelKind::kOurs,
                          .print = 0xA0000000U + i});
    }
    PeerLevels peer;
    size_t first = 0;
    int pieces = 0;
    std::vector<std::vector<uint8_t>> sent;
    do {
        std::array<uint8_t, online::level_gate::kPieceMaxSize> bytes{};
        util::ByteWriter writer(bytes.data(), bytes.size());
        const size_t count = online::level_gate::write_piece(writer, levels, first);
        check(writer.ok() && writer.position() <= online::level_gate::kPieceMaxSize, "piece: fits");
        sent.emplace_back(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(writer.position()));
        util::ByteReader reader(bytes.data(), writer.position());
        AnnouncementPiece piece;
        check(online::level_gate::read_piece(reader, &piece), "piece: read back");
        check(online::level_gate::add_piece(&peer, piece), "piece: added in order");
        first += count;
        ++pieces;
    } while (first < levels.size());
    check(pieces == 3, "announcement: 3 pieces");
    check(peer.kind == PeerKind::kOurs && peer.complete() && peer.levels.size() == 250, "announcement: complete");
    check(peer.levels[1].print == 0xA0000001U && peer.levels[0].print == 0, "announcement: fingerprints (THUGPRO's 0)");

    // Out of order: the second piece first is refused; the first again starts over; a later piece repeated is refused.
    PeerLevels late;
    AnnouncementPiece second;
    util::ByteReader second_reader(sent[1].data(), sent[1].size());
    online::level_gate::read_piece(second_reader, &second);
    check(!online::level_gate::add_piece(&late, second), "announcement: the second piece first refused");
    check(late.kind == PeerKind::kThug2, "announcement: still THUG2's");
    AnnouncementPiece head;
    util::ByteReader head_reader(sent[0].data(), sent[0].size());
    online::level_gate::read_piece(head_reader, &head);
    check(online::level_gate::add_piece(&late, head) && online::level_gate::add_piece(&late, head) &&
              late.levels.size() == online::level_gate::kPieceLevels && !late.complete(),
          "announcement: the first piece again starts over");
    check(online::level_gate::add_piece(&late, second) && !online::level_gate::add_piece(&late, second) &&
              !late.complete(),
          "announcement: a later piece repeated refused");
    // An empty table: one empty piece makes the player ours (THUG2's own levels).
    std::array<uint8_t, online::level_gate::kPieceHeaderSize> empty{};
    util::ByteWriter empty_writer(empty.data(), empty.size());
    online::level_gate::write_piece(empty_writer, {}, 0);
    PeerLevels bare;
    AnnouncementPiece none;
    util::ByteReader empty_reader(empty.data(), empty.size());
    check(online::level_gate::read_piece(empty_reader, &none) && online::level_gate::add_piece(&bare, none) &&
              bare.kind == PeerKind::kOurs && bare.complete(),
          "announcement: an empty one");
    // A count past the message is refused.
    std::vector<uint8_t> cut(sent[2].begin(), sent[2].end() - 4);
    util::ByteReader cut_reader(cut.data(), cut.size());
    AnnouncementPiece broken;
    check(!online::level_gate::read_piece(cut_reader, &broken), "announcement: cut short refused");
}

} // namespace

int run()
{
    text::print("online level gate (TP-R14)\n");
    check_table();
    check_cases();
    check_host_tail();
    check_announcement();
    return failures();
}

} // namespace format_check_gate
