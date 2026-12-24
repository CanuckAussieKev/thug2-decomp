// NOT ORIGINAL - every received game message checked against its rule before its handlers run. See net_guards.h.

#include "game/online/net_guards.h"

#include <bit>
#include <cstdint>
#include <utility>
#include <span>
#include <string>
#include <unordered_set>

#include "base/core/enum_ops.h"
#include "engine/ext/extension.h"
#include "engine/gfx/frame_source.h"
#include "formats/byte_stream.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_dispatcher.h"
#include "engine/objects/entity_hub.h"
#include "engine/script/param_struct.h"
#include "engine/script/struct_buffer.h"
#include "engine/sound/surface_kind.h"
#include "game/goals/goal_manager.h"
#include "game/online/gamenet_handler_util.h"
#include "game/online/gamenet_manager.h"
#include "game/online/net_game_state.h"
#include "game/rider/special_item.h"
#include "game/skate/skate_module.h"
#include "game/skate/skate_net.h"
#include "platform/run_log.h"
#include "wire/gamenet_messages.h"
#include "wire/inbound_rules.h"
#include "wire/message_ids.h"

namespace online::guards {

static_assert(inbound::kSpecialItemSlots == objects::PickupItemHandler::kItems);

namespace {
constexpr size_t kLoggedLimit = 4096;
constexpr int kIdShift = 40;
constexpr int kReasonShift = 32;
constexpr uint32_t kHighestId = 0xFF;

constexpr uint32_t kSkaterAnims = 0x9FE476E2; // THPS6_human (the skater's animation set: THUGPRO's choice too)
constexpr uint32_t kModeInfo = 0xCA5F7FFB;    // mode_info
constexpr uint32_t kChecksum = 0x21902065;    // checksum
constexpr uint32_t kEdSaveMap = 0xBC29F55A;   // Ed_Save_Map (the park editor's piece names by saved index)

bool animation_loaded(uint32_t animation)
{
    // (0x0048CF50: the animation cache's entry for the set + animation, 0 = don't load it)
    return render::get_anim_data(kSkaterAnims + animation, 0) != nullptr;
}

// NOT ORIGINAL (round FIX-TEXT, RT-A-06): the structure a special item message (0x77) names must be a special item's
// details - a global structure that declares itself one (Class = GameObject, Type = SpecialItem: every *_details of the
// game's specialitems.qb, and any a port or THUGPRO adds the same way). Any other global structure (~6,600: particle
// settings, menus...) became the object's definition, its `name` rewritten in the global for the session.
constexpr uint32_t kClass = 0x12B4E660;       // Class
constexpr uint32_t kType = 0x7321A8D6;        // Type
constexpr uint32_t kGameObject = 0xEF59C100;  // GameObject
constexpr uint32_t kSpecialItem = 0xF27A294D; // SpecialItem
bool structure_exists(uint32_t name)
{
    script::Struct* details = script::read_sub_struct(name);
    uint32_t object_class = 0;
    uint32_t type = 0;
    return details != nullptr && details->read_hash_value(kClass, &object_class, 0) && object_class == kGameObject &&
           details->read_hash_value(kType, &type, 0) && type == kSpecialItem;
}

bool game_mode_exists(uint32_t mode)
{
    script::Array* modes = script::fetch_list(kModeInfo);
    if (!modes) {
        return false;
    }
    for (uint32_t i = 0; i < modes->extent(); ++i) {
        auto* entry = modes->struct_at(i);
        uint32_t checksum = 0;
        if (entry && entry->read_hash_value(kChecksum, &checksum, 0) && checksum == mode) {
            return true;
        }
    }
    return false;
}

bool script_exists(uint32_t name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    return (symbol != nullptr) && symbol->type() == script::QbValueKind::kScriptBody;
}

// NOT ORIGINAL (round FIX-TEXT, RT-D D-2): a level from the network is a level the level select lists (its load
// script is run as the level), not any script.
bool level_exists(uint32_t name) { return script_exists(name) && Hub::is_network_level(name); }

int leave_server(net::InboundMsgCtx* context)
{
    net::InboundMsgCtx moved = *context;
    moved.set_type_code(online::MessageId::kMovedOn);
    return modules::SkateNet::handle_server_removed_you(&moved);
}

const Lookups kGameLookups = {.animation_loaded_ = animation_loaded, .structure_exists_ = structure_exists, .game_mode_exists_ = game_mode_exists, .script_exists_ = script_exists, .level_exists_ = level_exists, .leave_server_ = leave_server};
Lookups& current_lookups()
{
    static Lookups lookups{kGameLookups};
    return lookups;
}

// --- what the rules look up in the game (inbound::Lookups; `user` is the message's context) ---

bool skater_exists(void* /*user*/, int32_t id)
{
    // (as the relay handlers find a skater: an object with the id, and the skate module's skater with it)
    modules::Skate* skate = modules::Skate::sole();
    return skate && objects::ObjectHubBase::look_up_entity(static_cast<uint32_t>(id)) &&
           skate->get_rider_by_number(static_cast<uint32_t>(id));
}

bool player_exists(void* /*user*/, int32_t id)
{
    Hub* hub = online_hub();
    if (!hub || id < 0 || std::cmp_greater(id, kHighestId)) {
        return false;
    }
    const PlayerRecord* player = hub->roster().find_player_slot_by_obj(static_cast<uint16_t>(id));
    return player && player->skater();
}

bool sender_is_player(void* user)
{
    Hub* hub = online_hub();
    const auto* context = static_cast<const net::InboundMsgCtx*>(user);
    return hub && context->sender_conn() && hub->roster().find_player_by_sender(context->sender_conn());
}

bool sender_has_skater(void* user)
{
    Hub* hub = online_hub();
    const auto* context = static_cast<const net::InboundMsgCtx*>(user);
    const PlayerRecord* player =
        hub && context->sender_conn() ? hub->roster().find_player_by_sender(context->sender_conn()) : nullptr;
    return player && player->skater();
}

// (FIX-DATA) A skater the sender may speak for: on the server its own (a client's skater messages are relayed to every
// player); on a client any in the game (the host relays every player's).
bool senders_skater(void* user, int32_t id)
{
    const auto* context = static_cast<const net::InboundMsgCtx*>(user);
    Hub* hub = online_hub();
    const bool to_server = hub && hub->host() && context->receiver_app() == hub->host();
    if (!to_server) {
        return skater_exists(user, id);
    }
    const PlayerRecord* player = context->sender_conn() ? hub->roster().find_player_by_sender(context->sender_conn()) : nullptr;
    const objects::GameEntity* skater = player ? player->skater() : nullptr;
    return skater && std::cmp_equal(skater->ident(), id) && skater_exists(user, id);
}

// (FIX-DATA) The sender is the player who chooses the game - the host options' sender (handle_host_options).
bool sender_is_host(void* user)
{
    const auto* context = static_cast<const net::InboundMsgCtx*>(user);
    Hub* hub = online_hub();
    PlayerRecord* host = hub ? hub->roster().get_host_player() : nullptr;
    return host && context->sender_conn() && host->conn() == context->sender_conn();
}

uint32_t park_piece_names()
{
    script::Array* names = script::fetch_list(kEdSaveMap);
    return names ? names->extent() : 0;
}

bool local_player_exists(void* /*user*/)
{
    Hub* hub = online_hub();
    return hub && hub->roster().get_own_player();
}

bool goal_exists(void* /*user*/, uint32_t name)
{
    goals::GoalManager* goals = goals::get_objective_board();
    return goals && goals->get_goal(name, 0);
}

bool sound_table_exists(void* /*user*/, uint32_t table)
{
    return table <= kHighestId && surface_kind::is_sound_table(static_cast<uint8_t>(table));
}

bool animation_lookup(void* /*user*/, uint32_t name) { return current_lookups().animation_loaded_(name); }
bool structure_lookup(void* /*user*/, uint32_t name) { return current_lookups().structure_exists_(name); }
bool game_mode_lookup(void* /*user*/, uint32_t name) { return current_lookups().game_mode_exists_(name); }
bool script_lookup(void* /*user*/, uint32_t name) { return current_lookups().script_exists_(name); }
// (round C4QUIT) A level our own server sent (the client's link to the server in this process) is the game's own
// choice - Load_MainMenu on every quit (level_select_change_level_quit, quit_network_game), load_cas... -, not one
// another player's game names: only another game's level is held to the network levels.
// Whether a message came from our own server (the client's link to the server in this process).
bool from_own_server(const net::InboundMsgCtx* context)
{
    return context && context->sender_conn() && context->sender_conn()->is_host_local();
}
bool level_lookup(void* user, uint32_t name)
{
    return level_allowed(name, from_own_server(static_cast<const net::InboundMsgCtx*>(user)));
}

// Each player's message logged once a reason (a player can send the same message many times a second).
void log_once(const net::InboundMsgCtx* context, const inbound::Verdict& verdict)
{
    static std::unordered_set<uint64_t> logged;
    const uint8_t id = core::to_underlying(context->type_code());
    const auto peer = std::bit_cast<uintptr_t>(context->sender_conn()); // (only a key)
    const uint64_t key = (static_cast<uint64_t>(id) << kIdShift) |
                         (static_cast<uint64_t>(core::to_underlying(verdict.reason)) << kReasonShift) |
                         static_cast<uint32_t>(peer);
    if (logged.size() < kLoggedLimit && logged.insert(key).second) {
        get_log("network guard: message 0x%02X %s 0x%08X", id, inbound::reason_text(verdict.reason), verdict.value);
    }
}

constexpr int kDispatch = -1;
constexpr int kDropped = 1; // (as a handler that took the message: the dispatch goes on with the next message)

// (round EDMAKE3) A level switch from the host: the level editor's copy it names (our host in a LAN session - its
// trailer, wire/gamenet_messages.h online::edited) or none (the level as shipped). Played only when this machine has
// that copy (its play hash the host's): told to the editor before any handler starts the load. Refused - a copy it
// hasn't, or another version of it -, the session is left before the level changes (a clear refusal, never a desync).
// (round EDMAKE4) The session brief too: a player joining is told the level by it (SkateNet::on_run_start_msg), not by
// a level switch - unchecked, a client joining a host already on an edited copy loaded the level as shipped.
int check_level_copy(net::InboundMsgCtx* context)
{
    const std::span<const uint8_t> body(context->body(), context->body_size());
    util::ByteReader reader(body);
    const bool brief = context->type_code() == MessageId::kSessionBrief;
    uint32_t level = 0;
    if (brief) {
        SessionBrief message;
        if (!read_session_brief(reader, &message)) {
            return kDispatch;
        }
        level = message.level;
    } else {
        LevelSwitch change;
        if (!read_level_switch(reader, &change)) {
            return kDispatch;
        }
        level = change.level;
    }
    edited::LevelCopy wire;
    ext::SessionCopy copy;
    const bool named = brief ? edited::read_brief_copy(body, &wire) : edited::read_level_copy(body, &wire);
    if (named) {
        copy = {.key = wire.key, .hash = wire.hash, .name = wire.name.data()};
    }
    std::string why;
    if (ext::copy_offered(level, named ? &copy : nullptr, &why)) {
        return kDispatch;
    }
    get_log("network guard: the host's level is an edited level this game can't play (%s) - the session left",
            why.c_str());
    ext::show_notice(why);
    if (from_own_server(context)) {
        return kDropped; // (our own server: never left - as the own-leave rule above)
    }
    return current_lookups().leave_server_(context);
}

} // namespace

const Lookups& game_lookups() { return kGameLookups; }

bool level_allowed(uint32_t name, bool from_own_server)
{
    return from_own_server ? current_lookups().script_exists_(name) : current_lookups().level_exists_(name);
}
void set_lookups(const Lookups& lookups) { current_lookups() = lookups; }

int check_received_message(net::InboundMsgCtx* context)
{
    Hub* hub = online_hub();
    const bool to_server = hub && hub->host() && context->receiver_app() == hub->host();
    const inbound::MessageRule* rule = inbound::find_rule(context->type_code(), to_server);
    if (!rule) {
        return kDispatch;
    }
    inbound::Lookups lookups{.user = context,
                             .skater_exists = skater_exists,
                             .player_exists = player_exists,
                             .sender_is_player = sender_is_player,
                             .sender_has_skater = sender_has_skater,
                             .local_player_exists = local_player_exists,
                             .animation_loaded = animation_lookup,
                             .structure_exists = structure_lookup,
                             .game_mode_exists = game_mode_lookup,
                             .script_exists = script_lookup,
                             .level_exists = level_lookup,
                             .goal_exists = goal_exists,
                             .sound_table_exists = sound_table_exists,
                             .senders_skater = senders_skater,
                             .sender_is_host = sender_is_host};
    script::name_list_sizes(&lookups.short_names, &lookups.medium_names);
    if (rule->shape == inbound::Shape::kParkMapData) {
        lookups.park_piece_names = park_piece_names();
    }
    const inbound::Verdict verdict =
        inbound::check_message(rule, std::span<uint8_t>(context->body(), context->body_size()), lookups);
    const bool own_leave = verdict.action == inbound::Action::kLeaveServer && from_own_server(context);
    if (verdict.reason != inbound::Reason::kNone && !own_leave) {
        log_once(context, verdict);
    }
    switch (verdict.action) {
    case inbound::Action::kPass:
        if ((context->type_code() == MessageId::kLevelSwitch || context->type_code() == MessageId::kSessionBrief) &&
            !to_server) {
            return check_level_copy(context);
        }
        return kDispatch;
    case inbound::Action::kDrop:
        return kDropped;
    case inbound::Action::kLeaveServer:
        // (round QUITNET) Leaving is the answer to another game's server only. Our own server's message is the game's
        // own (a ChangeLevel naming no level script - e.g. a quit script run without its level=): leaving our own
        // server took the guests away while the level ran on, the moved-on notice over it, and the next object to
        // send - a ped's land sound - called through the gone guest. Dropped: the game stays where it is.
        if (own_leave) {
            get_log("network guard: message 0x%02X from our own server names no level script (0x%08X) - dropped, the "
                    "server not left",
                    core::to_underlying(context->type_code()), verdict.value);
            return kDropped;
        }
        return current_lookups().leave_server_(context);
    }
    return kDispatch;
}

} // namespace online::guards
