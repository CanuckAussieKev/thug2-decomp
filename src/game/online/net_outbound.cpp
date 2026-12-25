// NOT ORIGINAL - the outbound network check in the game. See net_outbound.h.

#include "game/online/net_outbound.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "engine/assets/resource_registry.h"
#include "engine/ext/extension.h"
#include "engine/file/data_overlay.h"
#include "formats/byte_stream.h"
#include "engine/file/disk_files.h"
#include "engine/file/thugpro_cas.h"
#include "engine/gfx/frame_source.h"
#include "engine/memory/manager.h"
#include "engine/net/net_app.h"
#include "engine/net/net_conn.h"
#include "engine/script/param_struct.h"
#include "engine/script/struct_buffer.h"
#include "game/online/gamenet_manager.h"
#include "game/online/level_gate.h"
#include "game/online/net_game_state.h"
#include "game/online/remote_flags.h"
#include "game/online/thugpro_peer.h"
#include "game/skate/appearance_guard.h"
#include "platform/run_log.h"
#include "wire/gamenet_messages.h"
#include "wire/level_gate.h"
#include "wire/message_ids.h"
#include "wire/outbound_rules.h"

namespace online::outbound {

namespace {

constexpr uint32_t kSkaterAnims = 0x9FE476E2; // THPS6_human (the set skater animations are played under: 0x0056A450)
constexpr std::string_view kValuesFile = "\\net_values.txt";
constexpr size_t kLoggedLimit = 4096;

// --- what the other games are ---

Peer& host_kind()
{
    static Peer peer = Peer::kUnknown;
    return peer;
}
net::Conn*& relay_origin()
{
    static net::Conn* conn = nullptr;
    return conn;
}

Peer from_gate(level_gate::PeerKind kind)
{
    switch (kind) {
    case level_gate::PeerKind::kThugpro:
        return Peer::kThugpro;
    case level_gate::PeerKind::kOurs:
        return Peer::kOurs;
    default:
        return Peer::kThug2;
    }
}

const level_gate::PeerLevels& levels_of_kind(Peer peer)
{
    static const level_gate::PeerLevels kThug2Levels{.kind = level_gate::PeerKind::kThug2, .levels = {}, .total = 0};
    static const level_gate::PeerLevels kThugproLevels{
        .kind = level_gate::PeerKind::kThugpro, .levels = {}, .total = 0};
    return peer == Peer::kThugpro ? kThugproLevels : kThug2Levels;
}

bool hosting(net::AppHost* app)
{
    const Hub* hub = online::online_hub();
    return hub != nullptr && hub->get_on_server() && app == hub->host();
}

// --- what they have ---

ValueTable read_values()
{
    std::string text;
    const std::string path = frontend::data_overlay::get_folder() + std::string(kValuesFile);
    if (!fs::read_text(path, &text)) {
        get_log("outbound check (TP-R15): no %s - only animations from the overlay known as ours", path.c_str());
        return {};
    }
    int bad = 0;
    ValueTable table = ValueTable::parse(text, &bad);
    get_log("outbound check (TP-R15): %s - %zu structures / scripts and %zu skater parts only ours%s", path.c_str(),
            table.name_count(), table.part_count(), bad != 0 ? " - some lines unread" : "");
    return table;
}

const ValueTable*& values_override()
{
    static const ValueTable* table = nullptr;
    return table;
}

class GameReceiver final : public Receiver {
public:
    GameReceiver(Peer peer, const level_gate::PeerLevels& levels) : peer_(peer), levels_(levels) {}
    [[nodiscard]] Peer peer() const override { return peer_; }
    [[nodiscard]] bool chat_layout_thugpro() const override
    {
        return outbound::chat_layout_thugpro(peer_, thugpro::peer_mode());
    }
    [[nodiscard]] bool has(Domain domain, uint32_t value) const override
    {
        switch (domain) {
        case Domain::kLevel:
            return level_gate::can_play(level_gate::own_table(), value, levels_) == level_gate::Verdict::kPlayable;
        case Domain::kAnimation:
            return !assets::anim_is_ours(kSkaterAnims + value) &&
                   render::get_anim_data(kSkaterAnims + value, 0) != nullptr;
        case Domain::kDetails:
            return script::read_sub_struct(value) != nullptr && !own_values().ours_name(value);
        case Domain::kScript:
            return script::resolve_symbol(value) != nullptr && !own_values().ours_name(value);
        case Domain::kFlag:
            // (THUGPRO's host flags are THUGPRO's names; THUG2's players have only the game's own)
            return (peer_ == Peer::kThugpro && remote_flags::thugpro_flag(value) != nullptr) ||
                   (script::resolve_symbol(value) != nullptr && !own_values().ours_name(value) &&
                    remote_flags::thugpro_flag(value) == nullptr);
        case Domain::kGameMode:
            return thug2_game_mode(value);
        default:
            return false;
        }
    }

private:
    Peer peer_;
    const level_gate::PeerLevels& levels_;
};

// A THUG2 player's view of our part lists: THUGPRO's parts (TP-R10) and the overlay's own aren't in its game.
bool not_thug2_part(uint32_t desc) { return objects::thugpro_cas::is_added_part(desc) || own_values().ours_part(desc); }
// A THUGPRO player's: THUGPRO's parts are its own; the overlay's aren't.
bool not_thugpro_part(uint32_t desc) { return own_values().ours_part(desc); }

void log_once(MessageId id, Peer peer, const Verdict& verdict)
{
    static std::set<std::tuple<uint8_t, uint8_t, uint32_t>> logged;
    const auto key = std::make_tuple(static_cast<uint8_t>(id), static_cast<uint8_t>(peer), verdict.value);
    if (logged.size() < kLoggedLimit && logged.insert(key).second) {
        get_log("outbound check (TP-R15): message 0x%02X to a %s player: %s (%s 0x%08X)", static_cast<uint8_t>(id),
                peer_name(peer), verdict.outcome == Outcome::kWithheld ? "not sent" : "changed", verdict.why,
                verdict.value);
    }
}

// The appearance's offset in the messages that carry one (0: none).
size_t appearance_offset(MessageId id)
{
    switch (id) {
    case MessageId::kPlayerArrived:
        return kPlayerArrivedHeaderSize;
    case MessageId::kJoinRequest:
        return kJoinInfoHeaderSize;
    default:
        return 0;
    }
}

} // namespace

const ValueTable& own_values()
{
    if (values_override()) {
        return *values_override();
    }
    static const ValueTable kTable = read_values();
    return kTable;
}
void set_values_override(const ValueTable* table) { values_override() = table; }

void note_join_proceed(const uint8_t* body, uint32_t size, bool off_machine)
{
    const Hub* hub = online::online_hub();
    if (!off_machine || level_gate::has_host_tail(body, size)) {
        host_kind() = Peer::kOurs;
    } else if (!thugpro::peer_mode()) {
        host_kind() = Peer::kThug2; // (a THUGPRO host refuses a client without its trailer: reason 6)
    } else if (hub != nullptr && hub->in_internet_mode()) {
        host_kind() = Peer::kThugpro; // (its lobby lists THUGPRO's hosts and ours - ours have the tail)
    } else {
        host_kind() = Peer::kUnknown; // (a LAN game in the mode: THUG2's or THUGPRO's)
    }
}
void forget_host() { host_kind() = Peer::kUnknown; }
Peer host_peer() { return host_kind(); }

RelayOrigin::RelayOrigin(net::Conn* conn) : previous_(relay_origin()) { relay_origin() = conn; }
RelayOrigin::~RelayOrigin() { relay_origin() = previous_; }

Peer peer_of(net::AppHost* app, net::Conn* conn)
{
    if (!conn || !conn->is_off_machine()) {
        return Peer::kOurs;
    }
    if (hosting(app)) {
        return from_gate(level_gate::peer_levels(conn->hdl()).kind);
    }
    return host_kind();
}

bool fix_appearance(std::vector<uint8_t>& bytes, size_t offset, Peer to)
{
    if (to == Peer::kOurs || bytes.size() <= offset) {
        return false;
    }
    objects::appearance_guard::Catalog catalog = objects::appearance_guard::game_catalog();
    catalog.excluded = to == Peer::kThugpro ? not_thugpro_part : not_thug2_part;
    memory::Hub* manager = memory::Hub::get_pull();
    manager->enter_heap_scope(manager->script_heap());
    bool changed = false;
    {
        const script::StructPtr appearance = script::make_struct();
        const std::span<uint8_t> in = std::span(bytes).subspan(offset);
        const uint8_t* end = script::decode_from_bytes(appearance.get(), in.data(), in.size());
        const auto used = static_cast<size_t>(end - in.data());
        if (used <= in.size() && objects::appearance_guard::sanitise(appearance.get(), catalog) != 0) {
            // The appearance written again (the rest - the face flag, trick style, specials, info - as it was).
            std::vector<uint8_t> rewritten(kAppearanceSize);
            const uint32_t size = script::emit_into_buffer(appearance.get(), rewritten.data(),
                                                           static_cast<uint32_t>(rewritten.size()), true, nullptr);
            if (size != 0 && size <= rewritten.size()) {
                std::vector<uint8_t> out(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
                out.insert(out.end(), rewritten.begin(), rewritten.begin() + size);
                out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(used), in.end());
                bytes = std::move(out);
                changed = true;
            }
        }
    }
    memory::Hub::get_pull()->leave_heap_scope();
    return changed;
}

bool prepare(MessageId id, std::span<const uint8_t> body, const Receiver& to, Peer origin, bool host, Prepared* out)
{
    const Peer peer = to.peer();
    out->bytes.assign(body.begin(), body.end());
    out->verdict = {};
    // THUGPRO's level name after change level, to its players (TP-R5: THUG2 and ours read the first 8 bytes only).
    if (host && id == MessageId::kLevelSwitch && peer == Peer::kThugpro && body.size() == kLevelSwitchSize) {
        util::ByteReader reader(body.data(), body.size());
        LevelSwitch change;
        if (read_level_switch(reader, &change)) {
            std::array<uint8_t, thugpro::kChangeLevelThugproSize> extended{};
            thugpro::extend_change_level(
                change, thugpro::change_level_name(change.level, Hub::level_list_name(change.level)), extended);
            out->bytes.assign(extended.begin(), extended.end());
        }
    }
    // (round EDMAKE3) The level editor's copy the session loads, to our own players (a LAN session's edited level:
    // they load the same copy or refuse it - net_guards.cpp; THUG2's and THUGPRO's read the first 8 bytes only and
    // never get it).
    // (round EDMAKE4) Both messages that tell a client the level carry it: the level switch (the players there when the
    // level changes) and the session brief (a player joining - SkateNet::on_run_start_msg loads its level).
    if (host && peer == Peer::kOurs &&
        ((id == MessageId::kLevelSwitch && body.size() == kLevelSwitchSize) ||
         (id == MessageId::kSessionBrief && body.size() == kSessionBriefSize))) {
        util::ByteReader reader(body.data(), body.size());
        uint32_t level = 0;
        if (id == MessageId::kLevelSwitch) {
            LevelSwitch change;
            level = read_level_switch(reader, &change) ? change.level : 0U;
        } else {
            SessionBrief brief;
            level = read_session_brief(reader, &brief) ? brief.level : 0U;
        }
        ext::SessionCopy session;
        if (level != 0U && ext::session_copy(level, &session)) {
            edited::LevelCopy copy{.key = session.key, .hash = session.hash};
            std::memcpy(copy.name.data(), session.name.c_str(), std::min(session.name.size(), copy.name.size() - 1));
            std::array<uint8_t, edited::kTrailerSize> trailer{};
            util::ByteWriter writer(trailer.data(), trailer.size());
            if (edited::write_copy_trailer(writer, copy)) {
                out->bytes.assign(body.begin(), body.end());
                out->bytes.insert(out->bytes.end(), trailer.begin(), trailer.end());
            }
        }
    }
    // Chat in the receiver's layout (TP-R2).
    if (id == MessageId::kChat) {
        const bool from = chat_layout_thugpro(origin, thugpro::peer_mode());
        const bool want = chat_layout_thugpro(peer, thugpro::peer_mode());
        if (from != want) {
            std::array<uint8_t, thugpro::kChatMessageSize> converted{};
            const size_t size = convert_chat(body, from, want, thugpro::get_machine_id(), converted);
            if (size == 0) {
                out->verdict = {.outcome = Outcome::kWithheld,
                                .why = "chat it can't read",
                                .value = static_cast<uint32_t>(body.size())};
                return false;
            }
            out->bytes.assign(converted.begin(), converted.begin() + static_cast<std::ptrdiff_t>(size));
        }
    }
    out->verdict = check_message(id, out->bytes, to);
    if (out->verdict.outcome == Outcome::kWithheld) {
        return false;
    }
    if (const size_t offset = appearance_offset(id); offset != 0 && fix_appearance(out->bytes, offset, peer)) {
        out->verdict = {.outcome = Outcome::kChanged, .why = "skater parts", .value = 0};
    }
    return true;
}

bool wanted(net::AppHost* app, const net::NetMessageInfo* desc)
{
    if (!online::online_hub() || !app) {
        return false; // (no network session: the original)
    }
    const MessageId id = desc->ident();
    return rule_for(id) != nullptr || id == MessageId::kChat || id == MessageId::kPlayerArrived ||
           id == MessageId::kJoinRequest || desc->compression() != 0 || !receiver_knows(Peer::kThug2, id);
}

void send(net::AppHost* app, net::Conn* conn, const net::NetMessageInfo* desc)
{
    const Peer peer = peer_of(app, conn);
    const MessageId id = desc->ident();
    const bool host = hosting(app);
    if (peer == Peer::kOurs && rule_for(id) == nullptr && id != MessageId::kChat && desc->compression() == 0) {
        net::NetMessageInfo same = *desc;
        app->put_on_outbox(conn->hdl(), &same);
        return;
    }
    // THUGPRO's server info before each start info, to its players (and ours in the mode) - TP-R3.
    if (host && id == MessageId::kSessionBrief &&
        (peer == Peer::kThugpro || (peer == Peer::kOurs && thugpro::peer_mode()))) {
        thugpro::send_server_info(app, conn->hdl());
    }
    // NOT ORIGINAL (round TPADD, TP-R17): THUGPRO's host flags (its rules, its tag scoring) before each start info to
    // THUGPRO's players and ours - THUG2's have none of them.
    if (host && id == MessageId::kSessionBrief && conn->is_off_machine() &&
        (peer == Peer::kThugpro || peer == Peer::kOurs)) {
        thugpro::send_host_flags(app, conn->hdl());
    }
    const level_gate::PeerLevels& levels =
        host && conn->is_off_machine() ? level_gate::peer_levels(conn->hdl()) : levels_of_kind(peer);
    const GameReceiver to(peer, levels);
    const Peer origin = relay_origin() ? peer_of(app, relay_origin()) : Peer::kOurs;
    Prepared prepared;
    const std::span<const uint8_t> body =
        desc->content() ? std::span(static_cast<const uint8_t*>(desc->content()), desc->byte_count())
                        : std::span<const uint8_t>();
    const bool sent = prepare(id, body, to, origin, host, &prepared);
    if (prepared.verdict.outcome != Outcome::kSend) {
        log_once(id, peer, prepared.verdict);
    }
    if (!sent) {
        return;
    }
    net::NetMessageInfo out = *desc;
    out.set_content(prepared.bytes.data()); // (copied when queued)
    out.set_byte_count(static_cast<uint16_t>(prepared.bytes.size()));
    out.set_compression(compression_for(peer, desc->compression(), prepared.bytes.size(), thugpro::peer_mode()));
    app->put_on_outbox(conn->hdl(), &out);
}

void install() { net::set_outbound_check({.wanted = wanted, .send = send}); }

} // namespace online::outbound
