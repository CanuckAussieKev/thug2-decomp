// NOT ORIGINAL - the online level gate in the game. See level_gate.h.

#include "game/online/level_gate.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/format.h"
#include "engine/file/data_overlay.h"
#include "engine/file/disk_files.h"
#include "engine/net/net_app.h"
#include "engine/net/net_client.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_dispatcher.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "formats/byte_stream.h"
#include "game/online/gamenet_manager.h"
#include "game/online/hub_roster.h"
#include "game/online/net_game_state.h"
#include "game/online/player_info.h"
#include "game/online/thugpro_join.h"
#include "platform/run_log.h"
#include "wire/gamenet_messages.h"
#include "wire/message_ids.h"

namespace online::level_gate {

namespace {

constexpr uint32_t kLevel = 0x651533EC; // level
constexpr char kTableFile[] = "\\net_levels.txt";

const LevelTable*& table_override()
{
    static const LevelTable* table = nullptr;
    return table;
}

LevelTable read_table()
{
    std::string text;
    const std::string path = frontend::data_overlay::get_folder() + kTableFile;
    if (!fs::read_text(path, &text)) {
        get_log("online level gate (TP-R14): no %s - levels not gated online", path.c_str());
        return {};
    }
    int bad = 0;
    LevelTable table = LevelTable::parse(text, &bad);
    size_t counts[3] = {};
    for (const LevelRecord& record : table.records()) {
        ++counts[static_cast<size_t>(record.kind)];
    }
    get_log("online level gate (TP-R14): %s - %zu levels (%zu THUG2's, %zu THUGPRO's too, %zu ours only)%s",
            path.c_str(), table.records().size(), counts[0], counts[1], counts[2], bad ? " - some lines unread" : "");
    return table;
}

// What each connection's player has (the host's), by connection handle.
std::map<int, PeerLevels>& peers()
{
    static std::map<int, PeerLevels> peers;
    return peers;
}

const PeerLevels& thug2_player()
{
    static const PeerLevels player{};
    return player;
}

const char* kind_name(PeerKind kind)
{
    switch (kind) {
    case PeerKind::kThugpro:
        return "THUGPRO";
    case PeerKind::kOurs:
        return "ours";
    default:
        return "THUG2";
    }
}

std::string player_words(const char* name, Verdict verdict)
{
    const char* who = (name && name[0] != '\0') ? name : "A player";
    return verdict == Verdict::kDifferent ? text::format("%s has a different version of this level", who)
                                          : text::format("%s doesn't have this level", who);
}

// Our refusal texts (made when first needed, as THUGPRO's are - thugpro_join.cpp).
struct ReasonText {
    int reason;
    const char* name;
    const char* words;
};
constexpr std::array kReasons = {
    ReasonText{.reason = kRefusedLevelMissing, .name = "net_reason_level_missing",
               .words = "This game is on a level you don't have."},
    ReasonText{.reason = kRefusedLevelDifferent, .name = "net_reason_level_different",
               .words = "This game's level is a different version from yours."},
};

} // namespace

const LevelTable& own_table()
{
    if (table_override()) {
        return *table_override();
    }
    static const LevelTable table = read_table();
    return table;
}

void set_table_override(const LevelTable* table) { table_override() = table; }

void reset_session() { peers().clear(); }

void note_connection(int handle, const void* request, uint32_t size)
{
    PeerLevels peer;
    thugpro::ConnectTrailer trailer{};
    if (thugpro::read_connect_trailer(request, size, &trailer) && trailer.release != thugpro::kReleaseThug2Decomp) {
        peer.kind = PeerKind::kThugpro;
    }
    peers()[handle] = peer;
}

int on_announcement_msg(net::InboundMsgCtx* context)
{
    net::Conn* conn = context->sender_conn();
    if (!conn) {
        return net::kResultConsumed;
    }
    // (round FIX-LINK, the red team's RT-D-3: the player's kind is settled by its join - an announcement only from a
    // connection that proved our session token (a forger with its address can't make a THUG2 / THUGPRO player "ours"
    // and lift the outbound check from it), not from THUGPRO's connection request, once, and before the join request)
    const auto found = peers().find(conn->hdl());
    Hub* hub = online_hub();
    const char* refusal = nullptr;
    if (!conn->guard().sealed_in) {
        refusal = "the connection hasn't our session token";
    } else if (found == peers().end()) {
        refusal = "no connection request on it";
    } else if (found->second.kind == PeerKind::kThugpro) {
        refusal = "THUGPRO's connection request";
    } else if (found->second.complete()) {
        refusal = "announced already";
    } else if (hub && hub->roster().has_entry_for(conn)) {
        refusal = "after the join request";
    }
    if (refusal) {
        static int last_logged = -1; // (one line per connection, not one per message)
        if (last_logged != conn->hdl()) {
            last_logged = conn->hdl();
            get_log("online level gate: a level announcement from connection %d refused (%s)", conn->hdl(), refusal);
        }
        return net::kResultConsumed;
    }
    util::ByteReader reader(context->body(), context->body_size());
    AnnouncementPiece piece;
    PeerLevels& peer = found->second;
    if (!read_piece(reader, &piece) || !add_piece(&peer, piece)) {
        get_log("online level gate: a level announcement from connection %d not read (piece at %u)", conn->hdl(),
                piece.first);
        return net::kResultConsumed;
    }
    if (peer.complete()) {
        get_log("online level gate: connection %d is ours - %u levels beyond THUG2's own", conn->hdl(), peer.total);
    }
    return net::kResultConsumed;
}

const PeerLevels& peer_levels(int handle)
{
    const auto found = peers().find(handle);
    return found == peers().end() ? thug2_player() : found->second;
}

Verdict joiner_verdict(int handle, uint32_t level, int8_t* reason)
{
    const PeerLevels& peer = peer_levels(handle);
    const Verdict verdict = can_play(own_table(), level, peer);
    if (verdict != Verdict::kPlayable) {
        // (ours: our reasons; a THUG2 or THUGPRO player: THUG2's "wrong version" - its game hasn't the level - TP-R14)
        if (reason) {
            *reason = peer.kind == PeerKind::kOurs
                          ? (verdict == Verdict::kDifferent ? kRefusedLevelDifferent : kRefusedLevelMissing)
                          : static_cast<int8_t>(JoinRefusedReason::kVersion);
        }
        get_log("online level gate (TP-R14): a %s player on connection %d can't play level 0x%08X (%s) - refused",
                kind_name(peer.kind), handle, level, verdict == Verdict::kDifferent ? "another version" : "missing");
    }
    return verdict;
}

std::string session_refusal(uint32_t level)
{
    Hub* hub = online_hub();
    if (!hub || !hub->get_on_server() || !hub->in_net_game()) {
        return {};
    }
    // NOT ORIGINAL (round FIX-TEXT, RT-D D-2): only a level the level select lists (its load script is what every
    // player's game runs for it) - ChangeLevel and a first-come-first-served player's request alike.
    if (!Hub::is_network_level(level)) {
        return "not a level the level select lists";
    }
    if (own_table().empty()) {
        return {};
    }
    // Every remote player: in the game (observers too) and still joining.
    PlayerSearch search;
    for (PlayerRecord* player = hub->roster().begin_player_walk(&search, true); player;
         player = hub->roster().step_player_walk(&search, true)) {
        if (player->is_own_player() != 0 || player->get_link_handle() == 0) {
            continue;
        }
        const Verdict verdict = can_play(own_table(), level, peer_levels(player->get_link_handle()));
        if (verdict != Verdict::kPlayable) {
            return player_words(player->label().data(), verdict);
        }
    }
    NewPlayerSearch joining;
    for (JoinerRecord* player = hub->roster().begin_joiner_walk(&joining); player;
         player = PlayerRoster::step_joiner_walk(&joining)) {
        if (!player->conn() || !player->conn()->is_off_machine()) {
            continue;
        }
        const Verdict verdict = can_play(own_table(), level, peer_levels(player->conn()->hdl()));
        if (verdict != Verdict::kPlayable) {
            return player_words(player->label().data(), verdict);
        }
    }
    return {};
}

void announce_if_ours(net::Guest* client, const uint8_t* body, uint32_t size, bool off_machine)
{
    // (round FIX-LINK, the red team's RT-D-4: only to a host that gave this connection a session token - a tail of
    // our protocol 2, not the constant 6 bytes alone; older hosts of ours and anything else hear nothing)
    if (!client || !off_machine || host_token(body, size) == 0) {
        return;
    }
    const std::vector<LevelRecord> levels = own_table().announced();
    size_t first = 0;
    int pieces = 0;
    do {
        std::array<uint8_t, kPieceMaxSize> bytes{};
        util::ByteWriter writer(bytes.data(), bytes.size());
        const size_t count = write_piece(writer, levels, first);
        net::NetMessageInfo desc;
        desc.set_content(bytes.data()); // (copied when queued)
        desc.set_byte_count(static_cast<uint16_t>(writer.position()));
        desc.set_ident(static_cast<MessageId>(kAnnouncementId));
        desc.set_queue(net::NetMessageInfo::kLaneOrdered); // (as the join request after it: it arrives first)
        client->send_to_host(&desc);
        first += count;
        ++pieces;
    } while (first < levels.size());
    get_log("online level gate (TP-R14): the host is ours - our %zu levels beyond THUG2's own announced (%d pieces)",
            levels.size(), pieces);
}

uint32_t refused_reason_text(int reason)
{
    for (const ReasonText& text : kReasons) {
        if (text.reason != reason) {
            continue;
        }
        const uint32_t name = checksums::hash_from_text(text.name);
        if (!script::find_symbol(name)) {
            script::SymbolTableEntry* symbol = script::create_symbol(name);
            symbol->set_type(script::QbValueKind::kString);
            symbol->value().set_text(script::spawn_text(text.words));
        }
        get_log("online level gate: join refused - %s", text.words);
        return name;
    }
    return 0;
}

bool cfunc_net_level_gate(script::Struct* params, script::Context context)
{
    uint32_t level = 0;
    params->read_hash_value(kLevel, &level, 0);
    const std::string why = session_refusal(level);
    if (why.empty()) {
        return true;
    }
    context.args()->append_word(checksums::hash_from_text("net_gate_reason"), why.c_str());
    return false;
}

void register_script_functions()
{
    static const std::array kFunctions = {
        script::NativeCommand{.name = "NetLevelGate", .function = &cfunc_net_level_gate},
    };
    script::install_script_functions(kFunctions);
}

} // namespace online::level_gate
