// The skate module's network side, the server's part and the rest of the client's (0x00569560-0x0056C91F): the two
// main-loop tasks (the other skaters' updates to each client, the scores every two seconds), the handlers that relay
// a client's messages to the others (as they are, to the skaters near it, sequenced), the scavenger hunt's counts,
// the graffiti / face textures passed on, the client's state-history messages, projectiles and cheats; and the skate
// module's LeaveServer / send_cheats / broadcast_points. From the disassembly; see skate_net.h.

#include "game/skate/skate_net.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <array>
#include <span>
#include <gsl/assert>

#include "platform/run_log.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/memory/task_list.h"
#include "game/goals/objective.h"
#include "game/goals/goal_manager.h"
#include "base/maths/vec4.h"
#include "game/online/net_outbound.h"
#include "game/online/gamenet_manager.h"
#include "game/online/hub_roster.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/engine_texture.h"
#include "engine/net/net_app.h"
#include "engine/net/net_client.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_dispatcher.h"
#include "engine/net/net_lists.h"
#include "game/online/player_info.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/objects/entity_hub.h"
#include "engine/objects/smtptr.h"
#include "game/world/trick_objects.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "game/commands/game_cfuncs.h"
#include "engine/script/qb.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/sound/surface_kind.h"
#include "game/skate/career.h"
#include "game/skate/game_mode.h"
#include "game/skate/point_tally.h"
#include "game/skate/skate_module.h"
#include "game/rider/rider.h"
#include "game/rider/skater_state.h"
#include "game/rider/state_history.h"
#include "game/rider/tagging.h"
#include "base/util/bitstream.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/model.h"
#include "engine/gfx/anim_blend.h"
#include "engine/objects/compositemgr.h"
#include "game/rider/skater_score.h"
#include "engine/objects/model_component.h"
#include "formats/byte_stream.h"
#include "wire/gamenet_messages.h"
#include "wire/skate_net_messages.h"
#include "wire/skater_messages.h"
#include "wire/play_messages.h"
#include "game/online/remote_flags.h"
#include "game/online/remote_scripts.h"
#include "game/online/thugpro_peer.h"
#include "engine/script/net_origin.h"
#include "engine/gfx/tod_manager.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "game/online/net_game_state.h"
#include "base/core/checksums.h"
#include "wire/message_ids.h"
#include "wire/net_wire.h"

namespace modules {

namespace {

// NOT ORIGINAL (handle_relay_sequenced): whether a client's script message may be passed on (remote_scripts.h).
bool admit_relayed_script(net::InboundMsgCtx* context)
{
    if (context->type_code() == online::MessageId::kRunScript) {
        util::ByteReader reader(context->body(), context->body_size());
        online::RunScript message;
        if (!online::read_run_script(reader, &message)) {
            return false;
        }
        return online::remote_scripts::admit_run(message, nullptr, false);
    }
    if (context->type_code() == online::MessageId::kSpawnScript) {
        util::ByteReader reader(context->body(), context->body_size());
        online::SpawnScript message;
        // NOT ORIGINAL (round FIX-TEXT, RT-A-08): and within the client's budget
        return online::read_spawn_script(reader, &message) && online::remote_scripts::admit_spawn(message) &&
               online::remote_scripts::within_spawn_budget(std::bit_cast<uintptr_t>(context->sender_conn()),
                                                           online::remote_scripts::kClientSpawns);
    }
    return true;
}

constexpr std::size_t kRelayBufferBytes = 0x1000;
constexpr int kScoreSyncMs = 2000;               // how often the points are sent to everyone
constexpr float kProjectileMaxScale = 10.0F;     // a projectile's limits, past which it is not passed on
constexpr int kProjectileMaxRadius = 0xF0;
constexpr double kNearbyDistance = 1800.0;       // a message for nearby players only goes this far
constexpr int kHuntNearEnd = 5;                  // the hunt announces five objects left
constexpr int kHuntPlacementsPerPlayer = 5;
constexpr int kPartDeckGraphic = 8;              // the graffiti parts bit of the deck's graphic
constexpr std::size_t kFaceSkinBytes = 0x449C;
constexpr uint32_t kWobble1On = 0x4121999AU;  // 10.1
constexpr uint32_t kWobble1Off = 0x3D23D70AU; // 0.04
constexpr uint32_t kWobble2On = 0x41A00000U;  // 20
constexpr uint32_t kWobble2Off = 0x3B102DE0U; // 0.0022
constexpr uint32_t kWobble3On = 0x41200000U;  // 10
constexpr uint32_t kWobble3Off = 0x3ADED289U; // 0.0017
constexpr int kWobble4Shift = 5;
constexpr uint32_t kWobble4On = 0x3F800000U;  // 1
constexpr uint32_t kWobble4Off = 0x3FC00000U; // 1.5
constexpr int kBroadcastRank = 0xFF;
constexpr int kCheatsCheckBytes = 8;
constexpr unsigned kMillisecondsPerSecond = 1000U;
uint8_t& net_relay_object_id()
{
    static uint8_t net_relay_object_id{};
    return net_relay_object_id;
}
constexpr float kRelayTimeScale{0.000244140625F}; // (2^-12: the relayed times and positions)

using online::PlayerRecord;

// Names.
constexpr uint32_t kNetLobby = 0x1C471C60;               // NetLobby (a game mode)
constexpr uint32_t kFirefight = 0x3D6D444F;              // firefight
constexpr uint32_t kNetFirefight = 0xBFF33600;           // netfirefight
constexpr uint32_t kNetGoalAttack = 0xEC200EAA;          // netgoalattack
constexpr uint32_t kShouldModulateColor = 0x11941568;    // should_modulate_color
constexpr uint32_t kSkaterScore = 0xD262802F;            // SkaterScore (the component)
constexpr uint32_t kTagging = 0x5B512EDC;                // Tagging (the component)
constexpr uint32_t kModel = 0x286A8D26;                  // model (the component)
constexpr uint32_t kAnimBlender = 0x7149B753;            // animblender (the component)
constexpr uint32_t kScavengerCollectPeriod = 0xD4F04E7F; // scavenger_collect_period (a goal)
constexpr uint32_t kCreateServerQuitDialog = 0x1D3A6D04; // CreateServerQuitDialog
constexpr uint32_t kPatchCleanup = 0xFF5C39B6;           // PatchCleanup
constexpr uint32_t kHatLogo = 0x5B288E0B;                // hat_logo
constexpr uint32_t kFrontLogo = 0x23A1DF80;              // front_logo
constexpr uint32_t kBackLogo = 0xD0C656A2;               // back_logo
constexpr uint32_t kDeckGraphic = 0x07CB4FA9;            // deck_graphic
constexpr uint32_t kAll = 0xC4E78E22;                    // ALL
constexpr uint32_t kOn = 0xF649D637;                     // on
constexpr uint32_t kCheatFlag = 0xAE94C183;              // cheat_flag
constexpr uint32_t kClientToggleCheat = 0x3CF9E86D;      // client_toggle_cheat
constexpr uint32_t kThugproHostFlagChanged = 0xA83E24FD; // thugpro_host_flag_changed (the overlay's)
constexpr uint32_t kOwnerId = 0x81C39E06;                // owner_id
constexpr uint32_t kAmmoType = 0x1D1A8B59;               // ammo_type
constexpr uint32_t kX = 0x7323E97C;                      // x
constexpr uint32_t kY = 0x0424D9EA;                      // y
constexpr uint32_t kZ = 0x9D2D8850;                      // z
constexpr uint32_t kScaledX = 0xBDED7A76;                // scaled_x
constexpr uint32_t kScaledY = 0xCAEA4AE0;                // scaled_y
constexpr uint32_t kScaledZ = 0x53E31B5A;                // scaled_z
constexpr uint32_t kRadius = 0xC48391A5;                 // radius
constexpr uint32_t kScale = 0x13B9DA7B;                  // scale
constexpr uint32_t kPos = 0x7F261953;                    // Pos
constexpr uint32_t kVel = 0x0C4C809E;                    // vel
constexpr uint32_t kFireball = 0xD039432C;               // fireball
constexpr uint32_t kClientLaunchFireball = 0xAA2B5552;   // ClientLaunchFireball
constexpr uint32_t kClientLaunchProjectile = 0x866C26A9; // ClientLaunchProjectile

// The cheats send_cheats tells a player about, in order (CHEAT_ALWAYS_SPECIAL twice, as the original).
constexpr auto kSentCheats = std::to_array<uint32_t>({
    0xEEFECF1B, // CHEAT_ALWAYS_SPECIAL
    0xB38341C9, // CHEAT_PERFECT_MANUAL
    0xCD09E062, // CHEAT_PERFECT_RAIL
    0x69A1CE96, // CHEAT_PERFECT_SKITCH
    0xEEFECF1B, // CHEAT_ALWAYS_SPECIAL
    0x6B0F24BC, // CHEAT_STATS_13
    0x520A66EF, // FLAG_G_EXPERT_MODE_NO_REVERTS
    0xEBA89179, // FLAG_G_EXPERT_MODE_NO_WALKING
    0xC4FFC672, // FLAG_G_EXPERT_MODE_NO_MANUALS
    0xD5982173, // NO_G_DISPLAY_BALANCE
});


objects::ObjectHubBase* entity_hub_handle()
{
    return static_cast<objects::ObjectHubBase*>(objects::object_hub_slot().get());
}

PlayerRecord* by_connection(net::Conn* conn) { return online::online_hub()->roster().find_player_by_sender(conn); }
PlayerRecord* by_object_id(int id)
{
    return online::online_hub()->roster().find_player_slot_by_obj(static_cast<uint16_t>(id));
}

// A walk over the network manager's players (begin_player_walk / step_player_walk).
struct PlayerSearch : online::PlayerSearch {
    PlayerRecord* get_first(bool observers)
    {
        return static_cast<PlayerRecord*>(online::online_hub()->roster().begin_player_walk(this, observers));
    }
    PlayerRecord* get_next(bool observers)
    {
        return static_cast<PlayerRecord*>(online::online_hub()->roster().step_player_walk(this, observers));
    }
};

// A message on the server app to `player`, sequenced in `group`.
void get_sequence(net::NetMessageInfo& desc, online::MessageGroup group)
{
    desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    desc.set_group_id(group);
}
void enqueue(net::AppHost* app, PlayerRecord* player, net::NetMessageInfo* desc)
{
    const int handle = player->get_link_handle();
    app->put_on_outbox(handle, desc);
}
net::AppHost* server_app() { return online::online_hub()->host(); }

objects::Rider* skater_of(PlayerRecord* player) { return player->rider(); }

// A skater's state history (+0x27C) and its newest state / message.
objects::RiderFrameLog* get_history(const objects::Entity* object)
{
    return core::down_cast<const objects::Rider>(object)->state_history();
}
int& message_count(objects::RiderFrameLog* history) { return history->message_count(); }
// The newest message slot made a message of `id`, stamped with the newest state's time.
objects::StateHistoryMessage* new_message(objects::RiderFrameLog* history, online::MessageId id)
{
    objects::StateHistoryMessage* message = history->get_latest_message();
    message->ident_ = id;
    auto* state = history->fetch_newest_snapshot();
    change_moment(*message, get_time(*state));
    return message;
}
float get_scaled(uint32_t value, float constant) { return static_cast<float>(static_cast<double>(value) * constant); }

// The relay message: the received one as it is.
void relay(net::NetMessageInfo& desc, const net::InboundMsgCtx* context)
{
    desc.set_byte_count(static_cast<uint16_t>(context->body_size()));
    desc.set_content(context->body());
    desc.set_ident(context->type_code());
}

// The score's total, where the original read it without a check (no score: through null).
int score_total(PointTally* score)
{
    Expects(score != nullptr);
    return score->get_total_score();
}

} // namespace

// --- the server's tasks ---------------------------------------------------------------------------------------------

// 0x00569BB0
void SkateNet::server_task(tasks::Task<Skate>* /*task*/)
{
    PlayerSearch search;
    net::AppHost* server = server_app();
    std::array<uint8_t, kRelayBufferBytes> buffer{};
    for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
        RelayStream out;
        if (!player->conn()->is_off_machine()) {
            continue;
        }
        out.feed_.bind_output_buffer(buffer.data(), sizeof(buffer));
        out.unknown18_ = static_cast<uint32_t>(player->conn()->hdl());
        out.sent_ = player;
        uint32_t mask = 0;
        int count = 0;
        // (round the skaters from the one after the last sent, as many as the connection takes in one message)
        const int start = (player->get_last_sent_skater() + 1) % 8;
        for (int i = 0; i < online::kPlayerSlotCount; ++i) {
            const int id = (i + start) % 8;
            PlayerRecord* other = by_object_id(id);
            if (!other) {
                continue;
            }
            other = by_object_id(static_cast<int>(skater_of(other)->ident()));
            if (!other || other == player) {
                continue;
            }
            const objects::Rider* skater = skater_of(other);
            auto* history = get_history(skater);
            const int states = history->state_count();
            if (states == 0) {
                continue;
            }
            const uint16_t newest = core::at(history->states(), (states - 1) % objects::RiderFrameLog::kEntries).time;
            if (newest == core::at(player->sent().time_, skater->ident())) {
                continue;
            }
            mask |= 1U << id;
            if (++count >= player->get_skaters_per_update()) {
                break;
            }
        }
        if (count == 0) {
            continue;
        }
        out.feed_.write_bits({.value = mask, .count = online::kPlayerSlotCount});
        for (int i = 0; i < online::kPlayerSlotCount; ++i) {
            if ((mask & (1U << i)) == 0U) {
                continue;
            }
            write_object_update(static_cast<objects::Entity*>(skater_of(by_object_id(i))), &out);
            player->set_last_sent_skater(i);
        }
        out.feed_.drain();
        const int size = out.feed_.get_byte_count();
        if (size != 0) {
            net::NetMessageInfo desc;
            desc.set_content(buffer.data());
            desc.set_byte_count(static_cast<uint16_t>(size));
            desc.set_ident(online::MessageId::kObjectUpdates);
            enqueue(server, player, &desc);
        }
    }
}

// 0x0056BE10
void SkateNet::score_task(tasks::Task<Skate>* task)
{
    Skate* skate = task->content();
    const online::Hub* net = online::online_hub();
    if (!online::Hub::keeps_score()) {
        return;
    }
    const net::AppHost* server = server_app();
    if (server->clock() - net->fetch_score_sync_stamp() >= kScoreSyncMs) {
        skate->broadcast_points(false);
    }
}

// --- the server's handlers ------------------------------------------------------------------------------------------

// 0x00569E20
int SkateNet::handle_trick_objects(net::InboundMsgCtx* context)
{
    const online::Hub* net = online::online_hub();
    PlayerRecord* player = by_connection(context->sender_conn());
    if (!player) {
        return 4;
    }
    const PointTally* score = skater_of(player)->get_points_total();
    // (the message: wire/skater_messages.h; NOT ORIGINAL: one whose count is more than it holds is dropped - the
    // original read the names on past its end and passed the count on to be copied into a fixed buffer)
    util::ByteReader reader(context->body(), context->body_size());
    auto message = std::make_unique<online::TrickObjectsMessage>();
    if (!online::read_trick_objects(reader, message.get())) {
        return 4;
    }
    if (message->one == 1 && message->game_id == net->get_game_id()) {
        score->note_tagged_prop(message->player, static_cast<int>(message->score), std::span<uint32_t>(message->objects.data(), message->count), true);
    }
    return 1;
}

// 0x00569E90
int SkateNet::handle_game_stats(net::InboundMsgCtx* context)
{
    const online::Hub* net = online::online_hub();
    PlayerRecord* player = by_connection(context->sender_conn());
    if (!player) {
        return 4;
    }
    util::ByteReader reader(context->body(), context->body_size());
    online::PointsMessage message;
    if (!online::read_points(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    if (goals::game_mode()->get_name_key() == kNetLobby || net->get_game_id() != message.game_id) {
        return 4;
    }
    player->set_best_combo(message.points);
    return 1;
}

// 0x00569EF0
int SkateNet::handle_combo_score(net::InboundMsgCtx* context)
{
    const online::Hub* net = online::online_hub();
    PlayerRecord* player = by_connection(context->sender_conn());
    if (!player || !skater_of(player)) {
        return 4;
    }
    util::ByteReader reader(context->body(), context->body_size());
    online::PointsMessage message;
    if (!online::read_points(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    if (net->get_game_id() != message.game_id) {
        return 4;
    }
    const int combo = message.points;
    PointTally* score = skater_of(player)->get_points_total();
    if (combo > score->top_chain()) {
        score->set_top_chain(combo);
    }
    goals::MatchRules* mode = goals::game_mode();
    if (mode->is_true(kShouldModulateColor) || !mode->keeps_move_points()) {
        return 1;
    }
    if (mode->keeps_running_total()) {
        score->set_grand_total(score->get_total_score() + combo);
        return 1;
    }
    if (mode->keeps_best_chain() && score->get_total_score() < combo) {
        score->set_grand_total(combo);
    }
    return 1;
}

// 0x00569FD0
int SkateNet::handle_player_value48(net::InboundMsgCtx* context)
{
    PlayerRecord* player = by_connection(context->sender_conn());
    if (!player) {
        return 4;
    }
    util::ByteReader reader(context->body(), context->body_size());
    online::BoardVehicle message;
    if (!online::read_board_vehicle(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    player->set_drive_control_mode(static_cast<int32_t>(message.control_type));
    return 1;
}

// 0x0056A000
int SkateNet::handle_relay(net::InboundMsgCtx* context)
{
    // NOT ORIGINAL: the sender's game, for the outbound check (its chat layout and values - net_outbound.h)
    const online::outbound::RelayOrigin origin(context->sender_conn());
    PlayerSearch search;
    PlayerRecord* sender = by_connection(context->sender_conn());
    if (!sender) {
        return 4;
    }
    for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
        net::NetMessageInfo desc;
        if (player == sender) {
            continue;
        }
        relay(desc, context);
        switch (context->type_code()) {
        case online::MessageId::kLookUpObjectB:
        case online::MessageId::kChat:
        case online::MessageId::kBoardVehicle:
            get_sequence(desc, online::MessageGroup::kGame);
            break;
        case online::MessageId::kPlaceTag:
            get_sequence(desc, online::MessageGroup::kGraffiti);
            break;
        case online::MessageId::kProjectile: {
            // a projectile in firefight: its owner and the sender's latency put in (once in range)
            const uint32_t mode = goals::game_mode()->get_name_key();
            if (mode != kFirefight && goals::game_mode()->get_name_key() != kNetFirefight) {
                break;
            }
            // (the message: wire/play_messages.h; NOT ORIGINAL: one too short is passed on as it is - the
            // original read and wrote past its end)
            util::ByteReader reader(context->body(), context->body_size());
            online::Projectile projectile;
            if (!online::read_projectile(reader, &projectile)) {
                break;
            }
            if (!(projectile.scale <= kProjectileMaxScale) || projectile.radius > kProjectileMaxRadius) {
                break;
            }
            util::ByteWriter rewrite(context->body(), context->body_size());
            rewrite.seek(online::kProjectileOwnerAt);
            rewrite.u8(static_cast<uint8_t>(skater_of(sender)->ident()));
            rewrite.seek(online::kProjectileTimeAt);
            rewrite.i32(context->sender_conn()->get_mean_ping());
            break;
        }
        default:
            break;
        }
        enqueue(context->receiver_app(), player, &desc);
    }
    return 1;
}

// 0x0056A170
int SkateNet::handle_relay_nearby(net::InboundMsgCtx* context)
{
    // NOT ORIGINAL: the sender's game, for the outbound check (its chat layout and values - net_outbound.h)
    const online::outbound::RelayOrigin origin(context->sender_conn());
    PlayerSearch search;
    PlayerRecord* sender = by_connection(context->sender_conn());
    if (!sender) {
        return 4;
    }
    const objects::Rider* from = skater_of(sender);
    if (!from) {
        return 4;
    }
    for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
        if (player == sender) {
            continue;
        }
        if (player->is_observer() == 0) {
            const objects::Rider* to = skater_of(player);
            if (!to) {
                continue;
            }
            // (x87: the differences and the sum unrounded)
            const double dx = static_cast<double>(to->at_point().x) - from->at_point().x;
            const double dy = static_cast<double>(to->at_point().y) - from->at_point().y;
            const double dz = static_cast<double>(to->at_point().z) - from->at_point().z;
            const double distance = std::sqrt((dz * dz) + (dy * dy) + (dx * dx));
            if (!(distance < kNearbyDistance)) {
                continue;
            }
        }
        net::NetMessageInfo desc;
        relay(desc, context);
        enqueue(context->receiver_app(), player, &desc);
    }
    return 1;
}

// 0x0056A2D0
int SkateNet::handle_relay_sequenced(net::InboundMsgCtx* context)
{
    // NOT ORIGINAL: the sender's game, for the outbound check (its chat layout and values - net_outbound.h)
    const online::outbound::RelayOrigin origin(context->sender_conn());
    online::Hub* net = online::online_hub();
    PlayerSearch search;
    PlayerRecord* sender = by_connection(context->sender_conn());
    if (!sender) {
        return 4;
    }
    // NOT ORIGINAL - a script message is passed on (and kept for joiners) only when it would run here: a client's
    // run-script (0x48) never - only a host sends one -, a spawn-script (0x49) when admitted (remote_scripts.h). The
    // original passed on any - our players, THUG2's and THUGPRO's all ran them.
    if (!admit_relayed_script(context)) {
        return 4;
    }
    for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
        net::NetMessageInfo desc;
        if (player == sender) {
            continue;
        }
        relay(desc, context);
        get_sequence(desc, online::MessageGroup::kGame);
        enqueue(context->receiver_app(), player, &desc);
    }
    // a script run on every machine (0x49): the server queues its own (NOT ORIGINAL: not one too short - the original
    // read past its end)
    if (context->type_code() == online::MessageId::kSpawnScript) {
        util::ByteReader reader(context->body(), context->body_size());
        online::SpawnScript script;
        if (online::read_spawn_script(reader, &script) && script.permanent) {
            net->script_queue().queue_script(
                {.node = script.node, .object_id_ = script.object_id, .script = script.name});
        }
    }
    return 1;
}

// 0x0056A3E0
int SkateNet::handle_joined(net::InboundMsgCtx* context)
{
    PlayerRecord* player = by_connection(context->sender_conn());
    if (player) {
        player->clear_just_joined();
    }
    return 1;
}

// 0x0056AD10
int SkateNet::handle_scavenger_collected(net::InboundMsgCtx* context)
{
    online::Hub* net = online::online_hub();
    PlayerSearch search;
    auto* msg = context->body();
    // NOT ORIGINAL: one too short for the item's id (passed on below), or from no player (read through null in the
    // original), is dropped
    if (context->body_size() < 4) {
        return 4;
    }
    PlayerRecord* collector = by_connection(context->sender_conn());
    if (!collector) {
        return 4;
    }
    if (skater_of(collector)) {
        auto* component = skater_of(collector)->fetch_module(kSkaterScore);
        PointTally* score = core::down_cast<objects::RiderPointKeeper>(component)->points_held();
        if (score) {
            score->set_grand_total(score->get_total_score() + 1);
        }
        int total = 0;
        for (PlayerRecord* player = search.get_first(false); player; player = search.get_next(false)) {
            total += player->num_placed();
        }
        goals::MatchRules* mode = goals::game_mode();
        // (NOT ORIGINAL: a skater without a score counts none - the original read through null)
        const int own = score ? score_total(score) : 0;
        const int collected = (mode->is_squad_match() != 0) ? net->get_squad_points(collector->team()) : own;
        net::NetMessageInfo desc;
        std::array<uint8_t, 2> left{};
        if (collected == total) {
            // all collected: the collect period over everywhere
            desc = net::NetMessageInfo();
            net::AppHost* server = server_app();
            desc.set_ident(online::MessageId::kHuntCollectEnd);
            get_sequence(desc, online::MessageGroup::kGame);
            for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
                if (player->is_own_player() == 0) {
                    enqueue(server, player, &desc);
                }
            }
            goals::Objective* goal = goals::get_objective_board()->get_goal(kScavengerCollectPeriod, 1);
            if (goal && goal->is_operative()) { // (NOT ORIGINAL: no such goal - read through null)
                goal->expire();
            }
        } else {
            // five or one left: told to everyone (0x95: the player or the team, how many)
            uint8_t count = 0;
            if (collected == total - kHuntNearEnd &&
                !commands::cfunc_in_split_screen_game(nullptr, script::Context())) {
                count = kHuntNearEnd;
            } else if (own == total - 1 &&
                       !commands::cfunc_in_split_screen_game(nullptr, script::Context())) {
                count = 1;
            }
            if (count != 0U) {
                desc = net::NetMessageInfo();
                net::AppHost* server = server_app();
                core::at(left, 0) = (goals::game_mode()->is_squad_match() != 0)
                                        ? static_cast<uint8_t>(collector->team())
                                        : static_cast<uint8_t>(skater_of(collector)->ident());
                core::at(left, 1) = count;
                desc.set_content(left.data());
                desc.set_ident(online::MessageId::kHuntItemsLeft);
                get_sequence(desc, online::MessageGroup::kGame);
                desc.set_byte_count(2);
                for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
                    enqueue(server, player, &desc);
                }
            }
        }
    }
    // the object picked up: told to the collector's team mates
    if (goals::game_mode()->is_squad_match() != 0) {
        net::NetMessageInfo desc;
        net::AppHost* server = server_app();
        for (PlayerRecord* player = search.get_first(false); player; player = search.get_next(false)) {
            if (player == collector || player->team() != collector->team()) {
                continue;
            }
            desc.set_content(msg);
            desc.set_ident(online::MessageId::kHuntItemPickedUp);
            get_sequence(desc, online::MessageGroup::kGame);
            desc.set_byte_count(4);
            enqueue(server, player, &desc);
        }
    }
    return 1;
}

// 0x0056B0B0
int SkateNet::handle_scavenger_dropped(net::InboundMsgCtx* context)
{
    PlayerSearch search;
    PlayerRecord* dropper = by_connection(context->sender_conn());
    if (!dropper) {
        return 4;
    }
    if (dropper->num_placed() > kHuntPlacementsPerPlayer ||
        (dropper->num_placed() == kHuntPlacementsPerPlayer && (dropper->is_own_player() == 0))) {
        return 4;
    }
    util::ByteReader reader(context->body(), context->body_size());
    std::array<float, 4> position{};
    if (!online::read_hunt_position(reader, position)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    if (dropper->is_own_player() == 0) {
        core::at(dropper->placed(), dropper->num_placed()) = {.x = core::at(position, 0), .y = core::at(position, 1), .z = core::at(position, 2), .w = core::at(position, 3)};
    }
    if (dropper->is_own_player() == 0) {
        ++dropper->num_placed();
    }
    int dropped = 0;
    int players = 0;
    for (PlayerRecord* player = search.get_first(false); player; player = search.get_next(false)) {
        dropped += player->num_placed();
        ++players;
    }
    if (dropped == players * kHuntPlacementsPerPlayer) {
        // every player's five dropped: the hunt goes on (0x92 to everyone)
        net::NetMessageInfo desc;
        net::AppHost* server = server_app();
        for (PlayerRecord* player = search.get_first(true); player; player = search.get_next(true)) {
            desc.set_ident(online::MessageId::kHuntEnd);
            get_sequence(desc, online::MessageGroup::kGame);
            enqueue(server, player, &desc);
        }
    }
    return 1;
}

// 0x0056B2B0
int SkateNet::handle_graffiti_texture(net::InboundMsgCtx* context)
{
    online::Hub* net = online::online_hub();
    auto* msg = context->body();
    util::ByteReader reader(context->body(), context->body_size());
    // (a client's server: the sender; a client: the player the last 0x96 named)
    auto from = [&]() -> PlayerRecord* {
        if (net->get_on_server()) {
            return by_connection(context->sender_conn());
        }
        return by_object_id(net_relay_object_id());
    };
    // the texture's virtual slot 5 (through 0x00456B30): its texture and palette - on PC, as in the engine's
    // table, the shared "return false" stub: nothing is loaded
    auto load = [](void* /*texture*/, const void* /*texture_data*/, uint32_t /*texture_size*/, const void* /*palette*/,
                   uint32_t /*palette_size*/) {};
    switch (context->type_code()) {
    case online::MessageId::kGraffitiPlayer: { // the player the next ones are for
        const uint8_t id = reader.u8();
        if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
            return 4;
        }
        net_relay_object_id() = id;
        break;
    }
    case online::MessageId::kGraffitiPalette: { // the palette
        PlayerRecord* player = from();
        if (player) {
            load(player->get_graffiti_texture(), nullptr, 0, msg, context->body_size());
        }
        break;
    }
    case online::MessageId::kGraffitiTexture: { // the texture
        PlayerRecord* player = from();
        if (!player) {
            break;
        }
        load(player->get_graffiti_texture(), msg, context->body_size(), nullptr, 0);
        player->set_custom_tag(true);
        break;
    }
    case online::MessageId::kGraffitiParts: { // which board parts show it - the last: passed on to the others by a server
        bool on_server = false;
        PlayerRecord* player = nullptr;
        if (net->get_on_server()) {
            player = by_connection(context->sender_conn());
            on_server = true;
        } else {
            player = by_object_id(net_relay_object_id());
        }
        uint32_t parts = 0;
        if (player && !skater_of(player)) { // NOT ORIGINAL: a player without a skater (read through null)
            return 4;
        }
        if (player) {
            parts = reader.u32();
            if (!reader.ok()) { // NOT ORIGINAL: too short - dropped
                return 4;
            }
            if ((parts & 1) != 0U) {
                skater_of(player)->show_board_element(kHatLogo);
            }
            if ((parts & 2) != 0U) {
                skater_of(player)->show_board_element(kFrontLogo);
            }
            if ((parts & 4) != 0U) {
                skater_of(player)->show_board_element(kBackLogo);
            }
            if ((parts & kPartDeckGraphic) != 0U) {
                skater_of(player)->show_board_element(kDeckGraphic);
            }
        }
        if (!on_server || !player) {
            break;
        }
        PlayerSearch search;
        net::AppHost* app = context->receiver_app();
        for (PlayerRecord* other = search.get_first(true); other; other = search.get_next(true)) {
            net::NetMessageInfo desc;
            if ((other->is_own_player() != 0) || other == player || other->conn()->get_link_speed_class() == 1) {
                continue;
            }
            auto id = static_cast<uint8_t>(skater_of(player)->ident());
            desc.set_content(&id);
            desc.set_ident(online::MessageId::kGraffitiPlayer);
            desc.set_byte_count(1);
            get_sequence(desc, online::MessageGroup::kGraffiti);
            enqueue(app, other, &desc);
            // (the texture's palette and pixels: through the geoms' jumps 0x0048DF20 / 0x0048DF30 and 0x0048DF00 /
            // 0x0049F3A0 - the same stub in the engine's and the PC's tables: none)
            void* palette = render::BitmapTexture::get_palette();
            const uint32_t palette_size = render::BitmapTexture::get_palette_size();
            app->send_bulk_to_conn(other->conn(), {.msg_id_ = online::MessageId::kGraffitiPalette, .size = static_cast<uint16_t>(palette_size)}, palette, "CAG Palette", online::MessageGroup::kGraffiti,
                                   false, true); // "CAG Palette"
            void* pixels = render::BitmapTexture::get_pixels();
            const uint32_t pixels_size = render::BitmapTexture::get_pixels_size();
            app->send_bulk_to_conn(other->conn(), {.msg_id_ = online::MessageId::kGraffitiTexture, .size = static_cast<uint16_t>(pixels_size)}, pixels, "CAG Texture", online::MessageGroup::kGraffiti,
                                   false, true); // "CAG Texture"
            uint32_t sent_parts = parts;
            desc.set_content(&sent_parts);
            desc.set_ident(online::MessageId::kGraffitiParts);
            desc.set_byte_count(4);
            get_sequence(desc, online::MessageGroup::kGraffiti);
            enqueue(app, other, &desc);
        }
        break;
    }
    default:
        break;
    }
    return 1;
}

// 0x0056B5D0
int SkateNet::handle_face_texture(net::InboundMsgCtx* context)
{
    const online::Hub* net = online::online_hub();
    auto* data = context->body();
    uint32_t size = context->body_size();
    PlayerRecord* player = nullptr;
    if (net->get_on_server()) {
        player = by_connection(context->sender_conn());
    } else {
        // (a client: the player's object id first; NOT ORIGINAL: an empty one dropped - the original's size went
        // round)
        if (size == 0U) {
            return 4;
        }
        const uint8_t id = *data;
        data = std::next(data);
        --size;
        player = by_object_id(id);
    }
    // (NOT ORIGINAL: the texture is made once the player and skater are known - the original made it first and leaked
    // it when there were none, a block of 0x449C bytes a message; and a heap too full for it drops the message)
    if (!player) {
        return 4;
    }
    objects::Rider* skater = skater_of(player);
    if (!skater) {
        return 4;
    }
    void* memory = memory::alloc_zeroed(kFaceSkinBytes);
    void* texture = memory ? memory::construct_in<gfx::FaceSkin>(memory) : nullptr;
    if (!texture) {
        return 4;
    }
    static_cast<gfx::FaceSkin*>(texture)->read_from(std::span<const uint8_t>(data, size));
    static_cast<gfx::FaceSkin*>(texture)->mark_usable(true);
    auto* model = skater->fetch_module(kModel);
    core::down_cast<objects::MeshInstanceModule>(model)->mesh_instance()->replace_face_texture(texture,
                                                                                           "CS_NSN_facemap.png", kAll);
    get_log("network: a face (%u bytes) on skater %u", size, skater->ident()); // (NOT ORIGINAL: one a player and join)
    if (net->get_on_server()) {
        // the server keeps the face and streams it to the others
        PlayerSearch search;
        net::AppHost* app = context->receiver_app();
        PlayerRecord* sender = by_connection(context->sender_conn());
        sender->set_face_texture_data(context->body(), context->body_size());
        // (NOT ORIGINAL: none kept - the heap full - none streamed)
        for (PlayerRecord* other = sender->get_face_texture_data() ? search.get_first(true) : nullptr; other;
             other = search.get_next(true)) {
            if ((other->is_own_player() != 0) || other == sender) {
                continue;
            }
            // (NOT ORIGINAL: no more than the kept copy holds - the original streamed 0x4499 bytes of it whatever
            // the face's size)
            const uint32_t kept = context->body_size() + 1 < 0x4499 ? context->body_size() + 1 : 0x4499;
            app->send_bulk_to_conn(other->conn(), {.msg_id_ = online::MessageId::kFaceTexture, .size = static_cast<uint16_t>(kept)}, sender->get_face_texture_data(),
                                   "Face Data", online::MessageGroup::kFaceData, false, true); // "Face Data"
        }
    }
    // (freed without its destructor, as the original)
    memory::Hub::dealloc(texture);
    return 1;
}

// --- the client's handlers ------------------------------------------------------------------------------------------

// 0x00569560
int SkateNet::on_level_switch_msg(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    const uint32_t level = reader.u32();
    if (!reader.ok()) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    static_cast<Skate*>(context->content())->change_level(level);
    return 1;
}

// 0x0056A410
int SkateNet::handle_history_value(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    online::BoardVehicle message;
    if (!online::read_board_vehicle(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    objects::Rider* skater =
        static_cast<Skate*>(context->content())->get_rider_by_number(static_cast<uint32_t>(message.skater_id));
    if (!skater) {
        return 4;
    }
    auto* history = core::down_cast<objects::RiderFrameLog>(skater->fetch_module(objects::RiderFrameLog::kType));
    history->set_vehicle_control_type(message.control_type);
    return 1;
}

namespace {

// A relayed message's skater: the object (by its id, read signed) when it is one of the skaters.
objects::Entity* relayed_skater(Skate* skate, uint8_t id)
{
    if (!objects::ObjectHubBase::look_up_entity(static_cast<uint32_t>(static_cast<int8_t>(id)))) {
        return nullptr;
    }
    return static_cast<objects::Entity*>(skate->get_rider_by_number(static_cast<uint32_t>(static_cast<int8_t>(id))));
}

// An animation's blend period relayed: in a network game only the camera's own player's (else 0).
float relayed_blend_period(float scaled_time, const objects::Entity* target)
{
    online::Hub* net = online::online_hub();
    if (net->in_net_game()) {
        // (only the camera's own player's)
        PlayerRecord* player = net->roster().find_player_slot_by_obj(static_cast<uint16_t>(target->ident()));
        PlayerRecord* camera = net->fetch_viewed_player();
        if (!camera || player != camera) {
            scaled_time = 0.0F;
        }
    }
    return scaled_time;
}

// The wobble details' five settings picked by the message's bits: two bits, then one each.
void set_wobble_details(objects::StateHistoryMessage* message, uint32_t bits)
{
    // five settings picked by the bits: two bits, then one each
    static const std::array<float, 4> kFirst = {
        {std::bit_cast<float>(0x3D4CCCCDU), std::bit_cast<float>(0x3DCCCCCDU), std::bit_cast<float>(kWobble1On),
         0.0F}}; // 0.05, 0.1, 10.1, 0 (0x00645D6C, 0x00645D74, 0x006486B8, 0x0066D520)
    core::at(message->wobble_details_, 0) = core::at(kFirst, bits & 3);
    core::at(message->wobble_details_, 1) =
        ((bits >> 2 & 1) != 0U) ? std::bit_cast<float>(kWobble1On)
                                : std::bit_cast<float>(kWobble1Off); // 10.1 / 0.04 (0x006486B8 / 0x006486B4)
    core::at(message->wobble_details_, 2) =
        ((bits >> 3 & 1) != 0U) ? std::bit_cast<float>(kWobble2On)
                                : std::bit_cast<float>(kWobble2Off); // 20 / 0.0022 (0x006486AC / 0x006486B0)
    core::at(message->wobble_details_, 3) =
        ((bits >> 4 & 1) != 0U) ? std::bit_cast<float>(kWobble3On)
                                : std::bit_cast<float>(kWobble3Off); // 10 / 0.0017 (0x00646710 / 0x006486A8)
    core::at(message->wobble_details_, 4) =
        ((bits >> kWobble4Shift & 1) != 0U) ? std::bit_cast<float>(kWobble4On)
                                            : std::bit_cast<float>(kWobble4Off); // 1 / 1.5 (0x006453A8 / 0x00646744)
}

} // namespace

// 0x0056A450
int SkateNet::handle_skater_messages(net::InboundMsgCtx* context)
{
    auto* skate = static_cast<Skate*>(context->content());
    // the object (by the message's object id, read signed) and, for some, the skater too
    // (NOT ORIGINAL: only a skater - the original took any object with the id, then read it as a skater; the same
    // object for a skater's id)
    auto object = [&](uint8_t id) -> const objects::Entity* { return relayed_skater(skate, id); };
    auto skater = [&](uint8_t id) { return relayed_skater(skate, id); };
    // (the messages: wire/skater_messages.h; NOT ORIGINAL: one too short for its fields is dropped - the
    // original read on past its end)
    util::ByteReader reader(context->body(), context->body_size());
    const objects::Entity* target = nullptr;
    objects::StateHistoryMessage* message = nullptr;
    int result = 1;
    switch (context->type_code()) {
    case online::MessageId::kPlayAnim: {
        online::PlayAnimMessage sent;
        if (!online::read_play_anim(reader, &sent)) {
            return 4;
        }
        target = object(sent.object_id);
        if (!target) {
            return 1;
        }
        float scaled_time = get_scaled(sent.blend_period, kRelayTimeScale);
        scaled_time = relayed_blend_period(scaled_time, target);
        message = new_message(get_history(target), online::MessageId::kPlayAnim);
        message->name_ = sent.anim;
        message->from_ = get_scaled(sent.from, kRelayTimeScale);
        message->object_id_ = sent.object_id;
        message->blend_period_ = scaled_time;
        message->loop_type_ = sent.loop_type;
        message->to_ = get_scaled(sent.to, kRelayTimeScale);
        message->speed_ = get_scaled(sent.speed, kRelayTimeScale);
        break;
    }
    case online::MessageId::kWobbleTarget: {
        online::PairMessage sent; // (the object id, the target x 255)
        if (!online::read_pair(reader, &sent)) {
            return 4;
        }
        target = object(sent.first);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kWobbleTarget);
        message->object_id_ = sent.first;
        message->wobble_target_ = get_scaled(sent.second, gfx::kOneOver255);
        break;
    }
    case online::MessageId::kBoardRotated: {
        online::PairMessage sent; // (the object id, rotated)
        if (!online::read_pair(reader, &sent)) {
            return 4;
        }
        target = object(sent.first);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kBoardRotated);
        message->object_id_ = sent.first;
        message->rotated_ = sent.second != 0;
        break;
    }
    case online::MessageId::kWobbleDetails: {
        online::PairMessage sent; // (the details' bits, the object id)
        if (!online::read_pair(reader, &sent)) {
            return 4;
        }
        target = object(sent.second);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kWobbleDetails);
        message->object_id_ = sent.second;
        const uint32_t bits = sent.first;
        set_wobble_details(message, bits);
        break;
    }
    case online::MessageId::kLoopType: {
        online::PairMessage sent; // (the object id, the loop type)
        if (!online::read_pair(reader, &sent)) {
            return 4;
        }
        target = object(sent.first);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kLoopType);
        message->object_id_ = sent.first;
        message->loop_type_ = sent.second;
        break;
    }
    case online::MessageId::kHideGeom: {
        online::HideGeomMessage sent;
        if (!online::read_hide_geom(reader, &sent)) {
            return 4;
        }
        target = object(sent.object_id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kHideGeom);
        message->object_id_ = sent.object_id;
        message->name_ = sent.name;
        message->hidden_ = sent.hide;
        break;
    }
    case online::MessageId::kAnimSpeed: {
        online::AnimSpeedMessage sent;
        if (!online::read_anim_speed(reader, &sent)) {
            return 4;
        }
        target = object(sent.object_id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kAnimSpeed);
        message->object_id_ = sent.object_id;
        message->speed_ = std::bit_cast<float>(sent.speed_bits);
        break;
    }
    case online::MessageId::kFlip: {
        // (also handled by 0x0056C8C0: 4 lets that run)
        online::PairMessage sent; // (the object id, flipped)
        if (!online::read_pair(reader, &sent)) {
            return 4;
        }
        target = skater(sent.first);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kFlip);
        message->flipped_ = sent.second != 0;
        message->object_id_ = sent.first;
        result = 4;
        break;
    }
    case online::MessageId::kSpinModel: {
        online::SpinModelMessage sent;
        if (!online::read_spin_model(reader, &sent)) {
            return 4;
        }
        target = skater(sent.object_id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kSpinModel);
        message->object_id_ = sent.object_id;
        message->spin_period_ = sent.period;
        message->spin_power_ = sent.power;
        message->spin_start_ = static_cast<float>(sent.start);
        message->spin_range_ = static_cast<float>(sent.range);
        message->spin_hold_ = sent.hold != 0;
        message->spin_axes_ = sent.axes;
        break;
    }
    case online::MessageId::kCancelSpins: {
        const uint8_t id = reader.u8();
        if (!reader.ok()) {
            return 4;
        }
        target = skater(id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kCancelSpins);
        message->object_id_ = id;
        break;
    }
    case online::MessageId::kCreateSpecialItem: {
        online::SpecialItemMessage sent;
        if (!online::read_special_item(reader, &sent)) {
            return 4;
        }
        target = skater(sent.object_id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kCreateSpecialItem);
        message->object_id_ = sent.object_id;
        message->bone_ = sent.bone;
        message->item_slot_ = int{sent.slot};
        message->name_ = sent.params;
        break;
    }
    case online::MessageId::kDestroySpecialItem: {
        online::SpecialItemMessage sent;
        if (!online::read_special_item(reader, &sent)) {
            return 4;
        }
        target = skater(sent.object_id);
        if (!target) {
            return 1;
        }
        message = new_message(get_history(target), online::MessageId::kDestroySpecialItem);
        message->object_id_ = sent.object_id;
        message->item_slot_ = int{sent.slot};
        break;
    }
    default:
        return 1;
    }
    ++message_count(get_history(target));
    return result;
}

// 0x0056ABD0
int SkateNet::handle_player_left(net::InboundMsgCtx* context)
{
    online::Hub* net = online::online_hub();
    // (the message: wire/play_messages.h - the object id, the reason)
    util::ByteReader reader(context->body(), context->body_size());
    const int id = int{reader.i8()};
    const int reason = int{reader.i8()};
    if (!reader.ok()) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    PlayerRecord* player = net->roster().find_player_slot_by_obj(static_cast<uint16_t>(id));
    // NOT ORIGINAL: our own player isn't removed by another's message (the server says so with 0x51 / 0x56; the
    // original freed our own record and skater, still in use), and a player without a skater has none to drop (read
    // through null)
    if (player && player->is_own_player() != 0) {
        return 4;
    }
    if (player) {
        objects::Rider* skater = player->rider();
        net->evict_player(player, reason);
        if (skater) {
            modules::Skate::drop_skater_from_roster(skater);
        }
    } else {
        // (one still joining)
        online::JoinerRecord* joining = net->roster().fetch_incoming_player_by_obj(static_cast<uint16_t>(id));
        if (joining) {
            net->remove_new_player(joining);
        }
    }
    net->send_ready_response();
    return 1;
}

// 0x0056AC50
int SkateNet::handle_server_quit(net::InboundMsgCtx* /*context*/)
{
    online::Hub* net = online::online_hub();
    script::launch_script(kCreateServerQuitDialog, nullptr, nullptr, false, nullptr);
    net->remove_players();
    net->disconnect_clients();
    return 3;
}

// 0x0056AC90
int SkateNet::handle_graffiti_objects(net::InboundMsgCtx* context)
{
    // (the message: wire/skater_messages.h; NOT ORIGINAL: one whose count is more than it holds is dropped - the
    // original read the names on past its end)
    util::ByteReader reader(context->body(), context->body_size());
    auto message = std::make_unique<online::TrickObjectsMessage>();
    if (!online::read_observed_trick_objects(reader, message.get())) {
        return 4;
    }
    online::Hub* net = online::online_hub();
    if (message->game_id != net->get_game_id()) {
        return 4;
    }
    int owner = 0;
    if (goals::game_mode()->is_squad_match() != 0) {
        PlayerRecord* player = net->roster().find_player_slot_by_obj(static_cast<uint16_t>(message->player));
        if (!player) { // NOT ORIGINAL: no such player - dropped (the original read through null)
            return 4;
        }
        owner = player->team();
    } else {
        owner = message->player;
    }
    for (uint32_t i = 0; i < message->count; ++i) {
        objects::trick_spot_hub()->set_object_graffiti_color(checksums::Name{core::at(message->objects, i)}, owner);
    }
    return 1;
}

// 0x0056B220
int SkateNet::handle_place_tag(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    online::PlaceTag message;
    if (!online::read_place_tag(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    PlayerRecord* player = by_object_id(message.object_id);
    if (!player || !skater_of(player)) { // (NOT ORIGINAL: !skater_of - a player without a skater read through null)
        return 4;
    }
    auto* tagging = core::down_cast<objects::TaggingComponent>(skater_of(player)->fetch_module(kTagging));
    if (!tagging) {
        return 4;
    }
    const maths::Vec4 start = {.x = core::at(message.start, 0), .y = core::at(message.start, 1), .z = core::at(message.start, 2), .w = core::at(message.start, 3)};
    const maths::Vec4 end = {.x = core::at(message.end, 0), .y = core::at(message.end, 1), .z = core::at(message.end, 2), .w = core::at(message.end, 3)};
    tagging->place_tag(message.sticker, start, end, message.size, false);
    return 1;
}

// 0x0056B7A0
int SkateNet::on_sparks_msg(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    const int id = int{reader.i8()};
    if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
        return 4;
    }
    // (NOT ORIGINAL: the skater with the id - the original took any object with it as a skater; the same object for
    // a skater's id)
    auto* object = static_cast<objects::Rider*>(relayed_skater(static_cast<Skate*>(context->content()), static_cast<uint8_t>(id)));
    if (!object) {
        return 1;
    }
    if (context->type_code() == online::MessageId::kSparksOn) {
        object->sparks_on();
    } else if (context->type_code() == online::MessageId::kSparksOff) {
        object->sparks_off();
    }
    return 1;
}

// 0x0056B7E0
int SkateNet::handle_look_up_object(net::InboundMsgCtx* context)
{
    // (the object looked up, nothing done with it)
    util::ByteReader reader(context->body(), context->body_size());
    const int id = int{reader.i8()};
    if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
        return 4;
    }
    objects::ObjectHubBase::look_up_entity(static_cast<uint32_t>(id));
    return 1;
}

// 0x0056B800
int SkateNet::handle_terrain_sound(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    online::TerrainSound message;
    if (!online::read_terrain_sound(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    maths::Vec4 position;
    position.x = static_cast<float>(message.x);
    position.y = static_cast<float>(message.y);
    position.z = static_cast<float>(message.z);
    position.w = 0.0F; // (the original leaves w as the stack had it)
    auto volume = static_cast<float>(message.volume);
    auto pitch = static_cast<float>(message.pitch);
    auto value = static_cast<float>(message.value);
    surface_kind::play_terrain_sound({.table = message.table, .terrain = message.terrain}, &position, volume, pitch, value, false);
    return 1;
}

// 0x0056C330
int SkateNet::handle_run_script_now(net::InboundMsgCtx* context)
{
    online::Hub* net = online::online_hub();
    util::ByteReader reader(context->body(), context->body_size());
    online::SpawnScript message;
    if (!online::read_spawn_script(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    // NOT ORIGINAL - only a NetEnabled trigger's or gap's script of the level, run on the peer's behalf
    // (remote_scripts.h, net_origin.h); the original spawned any script or command named
    if (!online::remote_scripts::admit_spawn(message) ||
        !online::remote_scripts::within_spawn_budget(std::bit_cast<uintptr_t>(context->sender_conn()),
                                                     online::remote_scripts::kSessionSpawns)) {
        return 4;
    }
    if (!net->cleared_to_start()) {
        net->script_queue().queue_script(
            {.node = message.node, .object_id_ = message.object_id, .script = message.name});
        return 1;
    }
    objects::Entity* object = objects::ObjectHubBase::look_up_entity(message.object_id);
    const script::net_origin::Scope on_behalf(true); // (the script made now is the peer's)
    script::Script* script =
        script::spawn_script(message.name, nullptr, {.node = message.node});
    script->entity().assign_value(object);
    script::host().tick_frame(script);
    return 1;
}

// 0x0056C3D0
int SkateNet::on_projectile_msg(net::InboundMsgCtx* context)
{
    auto* skate = static_cast<Skate*>(context->content());
    util::ByteReader reader(context->body(), context->body_size());
    online::Projectile message;
    if (!online::read_projectile(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    objects::Rider* skater = skate->get_rider_by_number(static_cast<uint32_t>(message.owner_id));
    if (!skater) {
        return 4;
    }
    maths::Vec4 velocity = {.x = core::at(message.velocity, 0), .y = core::at(message.velocity, 1), .z = core::at(message.velocity, 2), .w = core::at(message.velocity, 3)};
    maths::Vec4 position = {.x = core::at(message.position, 0), .y = core::at(message.position, 1), .z = core::at(message.position, 2), .w = core::at(message.position, 3)};
    velocity.make_unit();
    uint32_t time = message.time;
    if (!online::online_hub()->get_on_server()) {
        // (a client: the server's latency added)
        net::ConnSearch search;
        net::Conn* conn = context->receiver_app()->begin_conn_walk(&search);
        time += conn->is_host_local() ? 0 : static_cast<uint32_t>(conn->ping_probe().average_latency());
    }
    // where it is now: moved along its direction for the time it took (x87: unrounded until stored)
    const double seconds = static_cast<double>(time) * static_cast<double>(goals::kGoalLifeSecondsPerMillisecond);
    position.x = static_cast<float>((velocity.x * seconds) + position.x);
    position.y = static_cast<float>(position.y + (velocity.y * seconds));
    position.z = static_cast<float>(position.z + (velocity.z * seconds));
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kOwnerId}, static_cast<uint32_t>(message.owner_id));
    params->put_name_key(checksums::Name{kAmmoType}, message.ammo_type);
    params->put_int(checksums::Name{kX}, static_cast<int>(position.x));
    params->put_int(checksums::Name{kY}, static_cast<int>(position.y));
    params->put_int(checksums::Name{kZ}, static_cast<int>(position.z));
    params->put_int(checksums::Name{kScaledX}, static_cast<int>(core::at(message.velocity, 0)));
    params->put_int(checksums::Name{kScaledY}, static_cast<int>(core::at(message.velocity, 1)));
    params->put_int(checksums::Name{kScaledZ}, static_cast<int>(core::at(message.velocity, 2)));
    params->put_int(checksums::Name{kRadius}, message.radius);
    params->push_float(checksums::Name{kScale}, message.scale);
    params->put_vec3(checksums::Name{kPos}, {.x = core::at(message.position, 0), .y = core::at(message.position, 1), .z = core::at(message.position, 2), .w = core::at(message.position, 3)});
    params->put_vec3(checksums::Name{kVel}, {.x = core::at(message.velocity, 0), .y = core::at(message.velocity, 1), .z = core::at(message.velocity, 2), .w = core::at(message.velocity, 3)});
    const uint32_t launch = message.type == kFireball ? kClientLaunchFireball : kClientLaunchProjectile;
    script::launch_script(launch, params.get(), static_cast<objects::Entity*>(skater), false, nullptr);
    params.reset();
    return 1;
}

// 0x0056C6E0
int SkateNet::on_cheat_state_msg(net::InboundMsgCtx* context)
{
    commands::cfunc_clear_omnigons(nullptr, script::Context()); // (the cheats off first: the function folded there)
    // (NOT ORIGINAL: a count more than the message holds (or than 32) turns none on - the original read on past its
    // end)
    util::ByteReader reader(context->body(), context->body_size());
    online::Cheats message;
    online::read_cheats(reader, &message);
    for (int i = 0; i < message.count; ++i) {
        // (NOT ORIGINAL, round TPADD: only a cheat or a host flag - online/remote_flags.h)
        const uint32_t cheat = core::at(message.cheats, i);
        if (!online::remote_flags::admit(cheat) || online::thugpro::apply_host_flag(cheat, true)) {
            continue;
        }
        const script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{kOn}, 0);
        params->put_name_key(checksums::Name{kCheatFlag}, cheat);
        script::launch_script(kClientToggleCheat, params.get(), nullptr, false, nullptr);
    }
    return 1;
}

// 0x0056C7E0
int SkateNet::handle_toggle_cheat(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    online::ToggleCheat message;
    if (!online::read_toggle_cheat(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    // NOT ORIGINAL (round TPADD): only a cheat or a host flag (online/remote_flags.h); THUGPRO's level options and pro
    // sets go to the THUGPRO peer mode's session (thugpro_peer.h apply_host_flag), not to a script.
    if (!online::remote_flags::admit(message.cheat) || online::thugpro::apply_host_flag(message.cheat, message.on)) {
        return 1;
    }
    script::StructPtr params = script::make_struct();
    if (message.on) {
        params->put_name_key(checksums::Name{kOn}, 0);
    }
    params->put_name_key(checksums::Name{kCheatFlag}, message.cheat);
    script::launch_script(kClientToggleCheat, params.get(), nullptr, false, nullptr);
    params.reset();
    return 1;
}

// 0x0056C8C0
int SkateNet::handle_skater_channel(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    online::PairMessage message;              // (the object id, flipped)
    if (!online::read_pair(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return 4;
    }
    const int id = int{static_cast<int8_t>(message.first)};
    // (NOT ORIGINAL: the skater with the id, as handle_skater_messages - the original took any object with it)
    objects::Entity* object = relayed_skater(static_cast<Skate*>(context->content()), message.first);
    if (!object) {
        return 1;
    }
    auto* blender = core::down_cast<objects::AnimBlenderComponent>(
        core::down_cast<objects::GameEntity>(object)->fetch_module(kAnimBlender));
    if (!blender) {
        return 1;
    }
    gfx::BlendChannel* channel = blender->find_channel(0);
    if (channel) {
        channel->set_flipped(static_cast<uint32_t>(id), message.second != 0, 0, false);
    }
    return 1;
}

// --- the skate module's side ----------------------------------------------------------------------------------------

// 0x0056B890
void Skate::leave_server()
{
    online::Hub* net = online::online_hub();
    // NOT ORIGINAL (round TPADD): the session's host flags go with it, and what they changed (the overlay's
    // thugpro_host_flag_changed: the special meter, the break timer) goes back.
    objects::RiderStoryProgress::clear_session_flags();
    if (script::script_exists(kThugproHostFlagChanged)) {
        script::launch_script(kThugproHostFlagChanged, nullptr, nullptr, false, nullptr);
    }
    script::launch_script(kPatchCleanup, nullptr, nullptr, false, nullptr);
    script::process_pending_symbols();
    if (net->get_on_server()) {
        // the server: everyone told it's over (0x32), the server and its tasks gone
        net::NetMessageInfo desc;
        net::AppHost* server = server_app();
        if (net->get_hosting_role() == 1) {
            net->tasks().remove_host_task();
        }
        desc.set_ident(online::MessageId::kServerQuit);
        desc.set_rank(kBroadcastRank);
        server->put_on_outbox(kBroadcastRank, &desc);
        server->transmit(false);
        net->destroy_server();
        core::at(server_tasks_, 0)->drop_out();
        core::at(server_tasks_, 1)->drop_out();
        net->remove_players_and_apps();
        return;
    }
    // a client: the server told it's leaving (0xB)
    net::AppHost* client = net->fetch_patron(0);
    if (client) {
        net::NetMessageInfo desc;
        desc.set_ident(net::wire::MessageId::kDisconnRequest);
        get_sequence(desc, online::MessageGroup::kGame);
        core::down_cast<net::Guest>(client)->send_to_host(&desc);
        client->transmit(false);
    }
    net->remove_players_and_apps();
}

// 0x0056B990
void Skate::send_cheats(online::PlayerRecord* player)
{
    const online::Hub* net = online::online_hub();
    net::NetMessageInfo desc;
    online::Cheats message;
    for (const uint32_t cheat : kSentCheats) {
        if (career_->is_code_on(cheat)) {
            core::at(message.cheats, message.count++) = cheat;
        }
    }
    std::array<uint8_t, 4 + (4 * online::kMaxCheats)> data{};
    util::ByteWriter writer(data.data(), sizeof(data));
    online::write_cheats(writer, message);
    desc.set_content(data.data());
    desc.set_ident(online::MessageId::kCheats);
    desc.set_byte_count(static_cast<uint16_t>(writer.position()));
    get_sequence(desc, online::MessageGroup::kGame);
    const int handle = player->get_link_handle();
    net->host()->put_on_outbox(handle, &desc);
}

// 0x0056BB70
void Skate::broadcast_points(bool final)
{
    online::Hub* net = online::online_hub();
    PlayerSearch players;
    PlayerSearch others;
    // the message (0x40, skate_net_messages.h): the time left in seconds, the cheats, final, the count, then 5 bytes
    // a skater (its id and score) - at most 52 skaters (the original's buffer)
    constexpr int kMaxSent = 52;
    for (PlayerRecord* player = players.get_first(true); player; player = players.get_next(true)) {
        auto message = std::make_unique<skate_net::ScoresMessage>();
        message->final = final;
        message->time_left =
            final ? 0U : static_cast<uint32_t>(goals::game_mode()->get_goal_time_left()) / kMillisecondsPerSecond;
        uint8_t count = 0;
        for (PlayerRecord* other = others.get_first(false); other; other = others.get_next(false)) {
            // (its own score too, when it isn't the trick score the player keeps itself)
            goals::MatchRules* mode = goals::game_mode();
            const bool all = final || mode->is_true(kShouldModulateColor) || !mode->keeps_move_points();
            if (other == player && !all) {
                continue;
            }
            const auto id = static_cast<uint8_t>(skater_of(other)->ident());
            int score = 0;
            if (goals::game_mode()->get_name_key() == kNetGoalAttack) {
                score =
                    goals::get_objective_board()->count_cleared_by_player(static_cast<int>(skater_of(other)->ident()));
            } else {
                score = net->get_entrant_points(skater_of(other)->ident());
            }
            if (count >= kMaxSent) { // (NOT ORIGINAL: the original wrote on past its buffer)
                continue;
            }
            core::at(message->entries, count).id = static_cast<int8_t>(id);
            core::at(message->entries, count).score = score;
            ++count;
        }
        if (static_cast<int8_t>(count) <= 0) {
            continue;
        }
        net::NetMessageInfo desc;
        const uint32_t cheats = get_cheats();
        message->count = count;
        message->cheats = cheats;
        std::array<uint8_t, skate_net::kScoresHeaderSize + (kMaxSent * skate_net::kScoreEntrySize)> bytes{};
        util::ByteWriter writer(bytes.data(), sizeof(bytes));
        skate_net::write_scores(writer, *message);
        desc.set_content(bytes.data());
        desc.set_ident(skate_net::MessageId::kScores);
        desc.set_byte_count(static_cast<uint16_t>(writer.position()));
        if (final || (cheats != 0U)) {
            get_sequence(desc, online::MessageGroup::kGame);
        }
        enqueue(server_app(), player, &desc);
        if ((player->is_own_player() != 0) || (player->has_finished_joining() == 0)) {
            continue;
        }
        // the cheats' check (0x80): 8 bytes, the second word whatever the stack held (zero here)
        std::array<uint32_t, 2> check = {{get_cheats() ^ skate_net::kCheatsCheckMask, 0}};
        desc.set_content(check.data());
        desc.set_ident(skate_net::MessageId::kCheatsCheck);
        get_sequence(desc, online::MessageGroup::kGame);
        desc.set_byte_count(kCheatsCheckBytes);
        enqueue(server_app(), player, &desc);
    }
    net->change_score_sync_stamp(server_app()->clock());
}

} // namespace modules
