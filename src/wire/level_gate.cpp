// NOT ORIGINAL - the online level gate's data and decisions. See level_gate.h.

#include "wire/level_gate.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

#include "formats/byte_stream.h"
#include "wire/gamenet_messages.h"

namespace online::level_gate {

namespace {

constexpr int kHexBase = 16;

bool is_blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

// The next word of `line` (blanks skipped), `line` moved past it.
std::string_view next_word(std::string_view& line)
{
    size_t start = 0;
    while (start < line.size() && is_blank(line[start])) {
        ++start;
    }
    size_t end = start;
    while (end < line.size() && !is_blank(line[end])) {
        ++end;
    }
    const std::string_view word = line.substr(start, end - start);
    line.remove_prefix(end);
    return word;
}

bool read_hex(std::string_view word, uint32_t* out)
{
    if (word.size() > 2 && word[0] == '0' && (word[1] == 'x' || word[1] == 'X')) {
        word.remove_prefix(2);
    }
    if (word.empty()) {
        return false;
    }
    uint32_t value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value, kHexBase);
    if (error != std::errc{} || end != word.data() + word.size()) {
        return false;
    }
    *out = value;
    return true;
}

bool read_kind(std::string_view word, LevelKind* out)
{
    if (word == "thug2") {
        *out = LevelKind::kThug2;
    } else if (word == "thugpro") {
        *out = LevelKind::kThugpro;
    } else if (word == "ours") {
        *out = LevelKind::kOurs;
    } else {
        return false;
    }
    return true;
}

} // namespace

LevelTable LevelTable::parse(std::string_view text, int* bad)
{
    LevelTable table;
    int unread = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        std::string_view rest = line;
        const std::string_view first = next_word(rest);
        if (first.empty() || first[0] == '#') {
            continue;
        }
        LevelRecord record;
        if (!read_hex(first, &record.load) || !read_kind(next_word(rest), &record.kind) ||
            !read_hex(next_word(rest), &record.print) || (record.kind == LevelKind::kOurs && record.print == 0)) {
            ++unread;
            continue;
        }
        if (record.kind != LevelKind::kOurs) {
            record.print = 0;
        }
        table.add(record);
    }
    if (bad) {
        *bad = unread;
    }
    return table;
}

const LevelRecord* LevelTable::find(uint32_t load) const
{
    const auto found = std::ranges::find(records_, load, &LevelRecord::load);
    return found == records_.end() ? nullptr : &*found;
}

std::vector<LevelRecord> LevelTable::announced() const
{
    std::vector<LevelRecord> out;
    for (const LevelRecord& record : records_) {
        if (record.kind != LevelKind::kThug2) {
            out.push_back(record);
        }
    }
    return out;
}

const LevelRecord* PeerLevels::find(uint32_t load) const
{
    const auto found = std::ranges::find(levels, load, &LevelRecord::load);
    return found == levels.end() ? nullptr : &*found;
}

Verdict can_play(const LevelTable& host, uint32_t level, const PeerLevels& peer)
{
    const LevelRecord* record = host.find(level);
    if (!record || record->kind == LevelKind::kThug2) {
        return Verdict::kPlayable; // (not gated: THUG2's own rules)
    }
    if (peer.kind == PeerKind::kThugpro) {
        return record->kind == LevelKind::kThugpro ? Verdict::kPlayable : Verdict::kMissing;
    }
    if (peer.kind != PeerKind::kOurs) {
        return Verdict::kMissing; // (a THUG2 player: THUG2's own levels only)
    }
    const LevelRecord* has = peer.find(level);
    if (!has) {
        return Verdict::kMissing;
    }
    if (record->kind == LevelKind::kThugpro) {
        return Verdict::kPlayable; // (THUGPRO's: agreed through the register, whatever the files' bytes)
    }
    return has->print == record->print ? Verdict::kPlayable : Verdict::kDifferent;
}

int first_refused(const LevelTable& host, uint32_t level, std::span<const PeerLevels> peers, Verdict* verdict)
{
    for (size_t i = 0; i < peers.size(); ++i) {
        const Verdict v = can_play(host, level, peers[i]);
        if (v != Verdict::kPlayable) {
            if (verdict) {
                *verdict = v;
            }
            return static_cast<int>(i);
        }
    }
    if (verdict) {
        *verdict = Verdict::kPlayable;
    }
    return -1;
}

void write_host_tail(util::ByteWriter& writer, uint64_t token)
{
    writer.u32(kHostTag);
    writer.u16(kTailProtocol);
    writer.u32(static_cast<uint32_t>(token));
    writer.u32(static_cast<uint32_t>(token >> 32U));
}

bool has_host_tail(const uint8_t* body, size_t size)
{
    constexpr size_t kFirstTailSize = 6; // (tail protocol 1: the tag and the protocol)
    if (!body || size < kProceedInfoSize + kFirstTailSize) {
        return false;
    }
    util::ByteReader reader(body, size);
    reader.seek(kProceedInfoSize);
    const uint32_t tag = reader.u32();
    const uint16_t protocol = reader.u16();
    return reader.ok() && tag == kHostTag && protocol >= 1;
}

uint64_t host_token(const uint8_t* body, size_t size)
{
    if (!has_host_tail(body, size) || size < kProceedInfoSize + kHostTailSize) {
        return 0;
    }
    util::ByteReader reader(body, size);
    reader.seek(kProceedInfoSize + 4);
    if (reader.u16() < kTailProtocol) {
        return 0;
    }
    const uint64_t low = reader.u32();
    const uint64_t high = reader.u32();
    return reader.ok() ? (low | (high << 32U)) : 0;
}

size_t write_piece(util::ByteWriter& writer, std::span<const LevelRecord> levels, size_t first)
{
    first = std::min(first, levels.size());
    const size_t count = std::min(kPieceLevels, levels.size() - first);
    writer.u8(static_cast<uint8_t>(kProtocol));
    writer.u8(0);
    writer.u16(static_cast<uint16_t>(levels.size()));
    writer.u16(static_cast<uint16_t>(first));
    writer.u16(static_cast<uint16_t>(count));
    for (const LevelRecord& record : levels.subspan(first, count)) {
        writer.u32(record.load);
        writer.u32(record.kind == LevelKind::kOurs ? record.print : 0);
    }
    return count;
}

bool read_piece(util::ByteReader& reader, AnnouncementPiece* piece)
{
    const uint8_t protocol = reader.u8();
    reader.u8();
    piece->total = reader.u16();
    piece->first = reader.u16();
    const uint16_t count = reader.u16();
    if (!reader.ok() || protocol < kProtocol || count > kPieceLevels || count > reader.remaining() / 8) {
        return false;
    }
    piece->levels.clear();
    for (uint16_t i = 0; i < count; ++i) {
        LevelRecord record;
        record.load = reader.u32();
        record.print = reader.u32();
        record.kind = LevelKind::kOurs;
        piece->levels.push_back(record);
    }
    return reader.ok();
}

bool add_piece(PeerLevels* peer, const AnnouncementPiece& piece)
{
    const bool first_piece = piece.first == 0;
    const size_t have = first_piece ? 0 : peer->levels.size();
    if (peer->kind == PeerKind::kOurs && !first_piece && piece.total != peer->total) {
        return false;
    }
    if (piece.first != have || have + piece.levels.size() > piece.total) {
        return false;
    }
    if (first_piece) {
        peer->kind = PeerKind::kOurs;
        peer->levels.clear();
        peer->total = piece.total;
    } else if (peer->kind != PeerKind::kOurs) {
        return false;
    }
    peer->levels.insert(peer->levels.end(), piece.levels.begin(), piece.levels.end());
    return true;
}

} // namespace online::level_gate
