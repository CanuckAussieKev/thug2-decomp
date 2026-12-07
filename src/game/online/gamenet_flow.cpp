// The network game's course (online::Hub): back to the lobby, a game started (message 0x34), a join cancelled,
// and the manager's tasks for the observer, auto-serve, the join's state and the server's start of a game
// (0x0053AF90, 0x0053B0D0, 0x0053BED0-0x0053C320, 0x0053C6E0). See gamenet_manager.h.

#include <cstdint>
#include <cstring>
#include <array>

#include "engine/pad_input/input_hub.h"
#include "base/core/enum_ops.h"
#include "base/core/stubs.h"
#include "engine/memory/task_list.h"
#include "game/online/gamenet_observer.h" // IWYU pragma: keep - the observer templates instantiated here need pad_input::Responder
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "base/maths/random.h"
#include "game/online/buddy_man.h"
#include "game/online/gamenet_commands.h"
#include "game/online/gamenet_handler_util.h"
#include "game/online/gamenet_manager.h"
#include "game/online/hub_join.h"
#include "game/online/hub_roster.h"
#include "wire/gamenet_messages.h"
#include "formats/byte_stream.h"
#include "game/online/gamenet_lobby.h"
#include "engine/net/net_app.h"
#include "engine/net/net_conn.h"
#include "platform/run_log.h"
#include "engine/net/net_lists.h"
#include "game/online/stats_man.h"
#include "engine/script/preferences.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/sys/stopwatch.h"
#include "engine/assets/resource_registry.h"
#include "game/goals/goal_manager.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/rig.h"
#include "game/park_editing/goal_editor.h"
#include "game/online/server_list.h"
#include "game/online/score_list.h"
#include "engine/sys/mlp.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "game/online/net_game_state.h"
#include "wire/net_wire.h"
#include "wire/message_ids.h"
#include "game/online/player_info.h"

namespace online {

using namespace detail;

namespace {

constexpr uint32_t kRootWindow = 0x56A1EAE3; // root_window (a screen element)
constexpr uint32_t kMenuState = 0xCDC00E63;  // menu_state (a tag)
constexpr uint32_t kOn = 0xF649D637;         // on

// The root window (its smart pointer let go at once: the raw pointer kept, as the original).
objects::Entity* find_root_window()
{
    frontend::ElementPtr found;
    return frontend::UiTree::fetch_part(&found, kRootWindow, 0)->get_pull();
}

// Names.
constexpr uint32_t kNetLobby = 0x1C471C60;       // netlobby
constexpr uint32_t kLevel = 0x651533EC;          // level (the network preference)
constexpr uint32_t kGameType = 0x9834C4FA;       // game_type
constexpr uint32_t kChecksum = 0x21902065;       // checksum
constexpr uint32_t kTime = 0x906B67BA;           // time
constexpr uint32_t kHorseTimeLimit = 0xC146142E; // horse_time_limit
constexpr uint32_t kTimeLimit = 0xC51BF6E3;      // time_limit
constexpr uint32_t kTargetScore = 0x71CD53A2;    // target_score
constexpr uint32_t kScore = 0xCD66C8AE;          // score
constexpr uint32_t kCtfGameType = 0x15421B73;    // ctf_game_type
constexpr uint32_t kTimedCtf = 0x938AB24B;       // timed_ctf
constexpr uint32_t kScoreReset = 0x162E8C3A;     // score_reset
constexpr uint32_t kBooleanTrue = 0xF81BC89B;    // boolean_true
constexpr uint32_t kGoals = 0x38DBE1D0;          // goals (the created goals chosen)
constexpr uint32_t kHorse = 0x9D65D0E7;          // horse
constexpr uint32_t kNetCtf = 0x6C5FF266;         // netctf
// Game types without a time limit (0 sent): netgoalattack, king, netking, netscorechallenge, scorechallenge, firefight,
// netfirefight.
constexpr auto kUntimedTypes = std::to_array<uint32_t>({0xEC200EAA, 0x5D32129C, 0x6EF8FDA0, 0x1498240A,
                                      0xF135ECB6, 0x3D6D444F, 0xBFF33600});

// Scripts.
constexpr uint32_t kLoadPendingPlayers = 0x895819F7;         // LoadPendingPlayers
constexpr uint32_t kStartNetworkGame = 0x6CD351C5;           // StartNetworkGame
constexpr uint32_t kCreateConnectingDialog = 0xA107181A;     // CreateConnectingDialog
constexpr uint32_t kCreateJoiningDialog = 0xB0637172;        // CreateJoiningDialog
constexpr uint32_t kCreateTryingPasswordDialog = 0x4E2ED110; // CreateTryingPasswordDialog
constexpr uint32_t kEnteredNetworkGame = 0xFF898BE6;         // entered_network_game
constexpr uint32_t kDialogBoxExit = 0x666B6A9D;              // dialog_box_exit
constexpr uint32_t kCreateJoinRefusedDialog = 0x92528E98;    // CreateJoinRefusedDialog
constexpr uint32_t kReason = 0xC44777F3;                     // reason
constexpr uint32_t kCurrentMenuAnchor = 0xF53D1D83;          // current_menu_anchor
constexpr uint32_t kCreateWaitForPlayersDialog = 0xEF32B8DE; // CreateWaitForPlayersDialog
constexpr uint32_t kGameWillStart = 0x9DB2FD76;              // net_message_game_will_start
constexpr uint32_t kHomieStatusChatting = 4;                 // (the presence status while in the lobby)

constexpr uint32_t kLinkLostDialogAnchor = 0xE8E406BC;              // link_lost_dialog_anchor
constexpr uint32_t kDialogBoxAnchor = 0x3B56E746;                   // dialog_box_anchor
constexpr uint32_t kCreateLinkUnpluggedDialog = 0x751DE012;         // create_link_unplugged_dialog
constexpr uint32_t kCreateLinkUnpluggedFrontEndDialog = 0xCFA1CF26; // create_link_unplugged_front_end_dialog
constexpr uint32_t kShowJoinTimeoutNotice = 0x3F7009B4;             // ShowJoinTimeoutNotice
constexpr uint32_t kCreateLostConnectionDialog = 0xDA9AFFBF;        // CreateLostConnectionDialog
constexpr uint32_t kLoadMainMenu = 0xE92ECAFE;                      // (the skate module's next level: the main menu)
constexpr uint32_t kLinkCheckInterval = 1000;
constexpr uint32_t kSilentTimeout = 20000;  // ms without a word from a connection in the game
constexpr uint32_t kJoiningTimeout = 60000; // ... from one still joining
constexpr int kMaxResends = 20;
constexpr int kDropTimedOut = 1;
constexpr int kDropDropped = 5;

constexpr uint32_t kAutoServeWait = 2000; // ms after the host mode is set
constexpr uint32_t kAutoServeIdle = 5000; // ms in the lobby
constexpr int kPanelTime = 2000;
constexpr int kGameIdRange = 0xFF;

// PlayerRecord flags (+0x1D0).
// JoinerRecord flags (+0x20).

tasks::PileUp* get_logic_tasks() { return (&assets::get_main_loop_manager()->logic_tasks()); }
prefs::Preferences* net_game_options(Hub* hub) { return &hub->settings().net_options(); }
// The preferences of the game being set up: the network game's, else the skate module's (split screen, 0x00564D80).
prefs::Preferences* game_preferences(Hub* hub)
{
    return hub->in_net_game() ? net_game_options(hub) : get_skate()->get_split_view_settings();
}
uint32_t preference_checksum(prefs::Preferences* prefs, uint32_t name, uint32_t field)
{
    uint32_t value = 0;
    prefs->fetch_setting(name)->read_hash_value(field, &value, 1);
    return value;
}
Hub* task_manager(tasks::Task<Hub>* task) { return task->content(); }

} // namespace

// 0x0053AF90
void Hub::reset_to_lobby()
{
    int teams = 0;
    if (get_on_server()) {
        level_ = preference_checksum(net_game_options(this), kLevel, kChecksum);
        teams = settings_.get_num_teams();
    } else {
        teams = get_game_mode()->current_num_teams();
    }
    game_type_ = kNetLobby;
    get_game_mode()->apply_match_style(kNetLobby); // the game mode
    get_game_mode()->set_num_teams(teams);
    match_ended_ = false;
    roster_.clear_roster();
    if (PlayerRecord* king = is_crown_rule_active(this)) {
        king->give_crown(false);
    }
    PlayerSearch search;
    for (PlayerRecord* player = start_roster_sweep(this, &search, true); player; player = step_roster_sweep(this, &search, true)) {
        player->clear_flags(); // carries no flag
    }
    script_queue_.clear_queued_scripts();
    lobby_since_ = frame_clock::get_time(); // (back in the lobby: auto-serve waits from here)
}

namespace {
// NOT ORIGINAL grouping - gamenet_flow.cpp's state (the original's globals). Made on first use, never destroyed
// (gamenet_flow_state()).
struct GamenetFlowState {
    bool waiting_shown_{};
    uint32_t auto_serve_checked_{};
};

GamenetFlowState& gamenet_flow_state()
{
    static core::NoDestroy<GamenetFlowState> state;
    return state.get();
}

} // namespace

// 0x0053B0D0
void Hub::start_network_game()
{
    PlayerSearch search;
    net::NetMessageInfo desc;
    prefs::Preferences* prefs = game_preferences(this);
    net::AppHost* server = host_;
    remove_all_new_players();
    game_type_ = preference_checksum(game_preferences(this), kGameType, kChecksum);
    choose_start_points(); // the skaters' starting points shuffled
    std::memset(team_objects_.data(), 0, sizeof(team_objects_));
    const uint32_t game_type = game_type_;
    const uint32_t time_limit = prefs->get_setting_value({.preference = game_type == kHorse ? kHorseTimeLimit : kTimeLimit, .field = kTime});
    level_ = preference_checksum(net_game_options(this), kLevel, kChecksum);
    // (the message: gamenet_messages.h; the original left its unused word at +0x10 as the stack held it)
    StartGame info;
    info.game_type = game_type_;
    info.fireball_level = static_cast<uint32_t>(settings_.get_fireball_level());
    bool untimed = false;
    for (const uint32_t type : kUntimedTypes) {
        untimed = untimed || info.game_type == type;
    }
    if (untimed) {
        info.time_limit = 0;
    } else if (info.game_type == kNetCtf) { // (capture the flag: only the timed kind)
        info.time_limit = prefs->get_preference_checksum({.preference = kCtfGameType, .field = kChecksum}) == kTimedCtf ? time_limit : 0;
    } else {
        info.time_limit = time_limit;
    }
    info.reset_scores = prefs->get_preference_checksum({.preference = kScoreReset, .field = kChecksum}) == kBooleanTrue ? 1 : 0;
    info.stop_at_zero = is_untimed_game() ? 1 : 0;
    info.target_score = prefs->get_setting_value({.preference = kTargetScore, .field = kScore});
    info.teams = static_cast<uint32_t>(settings_.get_num_teams());
    uint32_t value = 0;
    game_preferences(this)->fetch_setting(kGoals)->read_hash_value("checksum", &value, 1);
    info.goals = value;
    info.team_graffiti_mode = get_team_graffiti_mode();
    info.game_id = static_cast<uint8_t>(maths::rnd(kGameIdRange) + 1);
    while (info.game_id == ended_game_id_) {
        info.game_id = static_cast<uint8_t>(maths::rnd(kGameIdRange) + 1);
    }
    info.crown_start_slot = static_cast<int8_t>(crown_start_);
    static_assert(sizeof(info.start_points) == sizeof(start_points_));
    std::memcpy(info.start_points.data(), start_points_.data(), sizeof(info.start_points));
    std::array<uint8_t, kStartGameSize> bytes{};
    util::ByteWriter writer(bytes.data(), sizeof(bytes));
    write_start_game(writer, info);
    desc.set_content(bytes.data());
    desc.set_byte_count(static_cast<uint16_t>(writer.position()));
    desc.set_ident(MessageId::kStartGame);
    desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    desc.set_group_id(MessageGroup::kGame);
    for (PlayerRecord* player = start_roster_sweep(this, &search, true); player; player = step_roster_sweep(this, &search, true)) {
        player->set_best_combo(0);
        player->clear_flags(); // carries no flag
        player->flag_bits() &= ~PlayerFlag::kCaptureBlocked;
        server->put_on_outbox(player_handle(player), &desc);
        if (!in_net_game()) {
            break; // (split screen: the first player only)
        }
    }
    if (PlayerRecord* king = is_crown_rule_active(this)) {
        king->give_crown(false);
    }
    last_leader_ = nullptr;  // the last leader
    last_leading_team_ = -1; // the last leading team
    script_queue_.clear_queued_scripts();
    roster_.clear_roster();
    net_game_state().set_cheat_flag(false);
    if (managers_.rating_service()->update_logged_in()) {
        managers_.rating_service()->start_game();
    }
}

// 0x0053C6E0
void Hub::cancel_join()
{
    net::NetMessageInfo desc;
    if (join_.join_phase() == EntryPhase::kCancelled || join_.join_phase() == EntryPhase::kOver ||
        join_.join_phase() == EntryPhase::kRefused) {
        return;
    }
    net::AppHost* client = client_app_;
    desc.set_ident(net::wire::MessageId::kDisconnRequest);
    send_to_server(client, &desc);
    client->transmit(false);
    disconnect_clients();
    tasks_.join_expiry_job()->drop_out();
    remove_all_new_players();
    if (managers_.presence_service()->authenticated()) { // (logged in to the presence)
        managers_.presence_service()->change_standing(kHomieStatusChatting, script::fetch_text("homie_status_chatting"),
                                                      managers_.lobby_service()->room_name().data());
    }
}

// 0x0053BED0
void Hub::observer_task(tasks::Task<PlayerRecord>* /*unused*/)
{
    Hub* manager = net_game_state().online_hub();
    if (manager->spectate_request_ == 1) { // (the next player asked for)
        manager->spectate_player(manager->next_cam_player());
        manager->spectate_request_ = 0;
    }
}

// 0x00536890
void Hub::observer_input(pad_input::Responder<Hub>* input)
{
    Hub* manager = input->content();
    objects::Entity* root = find_root_window();
    if (root) {
        // Not while a menu is up: the root window's menu_state tag on.
        script::StructPtr tags = script::make_struct();
        root->copy_tags_to(tags.get());
        uint32_t menu_state = 0; // (left as it was on the stack when the root window has no menu_state: the original)
        tags->read_hash_value(kMenuState, &menu_state, 0);
        tags.reset();
        if (menu_state == kOn) {
            return;
        }
    }
    // (the controller's button pressed: the next player)
    if ((input->control_data()->makes() & pad_input::kMaskCross) != 0U) {
        manager->spectate_request_ = 1;
    }
}

// 0x0053BF00
void Hub::auto_serve_task(tasks::Task<Hub>* task)
{
    Hub* manager = task_manager(task);
    if (frame_clock::get_time() - net_game_state().auto_serve_start() < kAutoServeWait ||
        get_game_type() != kNetLobby || manager->roster().count_players() < 2 || manager->awaiting_start_ ||
        frame_clock::get_time() - manager->lobby_since_ <= kAutoServeIdle) {
        return;
    }
    get_run(kLoadPendingPlayers);
    get_run(kStartNetworkGame);
    manager->awaiting_start_ = true;
}

// 0x0053BF90
void Hub::join_progress_tick(tasks::Task<Hub>* task)
{
    Hub* manager = task_manager(task);
    switch (manager->join().join_phase()) {
    case EntryPhase::kConnecting: // 1
        get_run(kCreateConnectingDialog);
        manager->join().set_join_phase(EntryPhase::kNone);
        break;
    case EntryPhase::kJoining: // 2 (none for the host's own client)
        if (!manager->client_app_->is_host_local()) {
            get_run(kCreateJoiningDialog);
        }
        manager->join().set_join_phase(EntryPhase::kNone);
        break;
    case EntryPhase::kJoiningWithPassword: // 3
        get_run(kCreateTryingPasswordDialog);
        manager->join().set_join_phase(EntryPhase::kTryingPassword);
        break;
    case EntryPhase::kJoined: { // joined
        NewPlayerSearch search;
        const JoinerRecord* info = first_new_player(manager, &search);
        for (; info && !core::any(info->flag_bits() & PlayerFlag::kLocal); info = next_new_player(manager, &search)) {
        }
        if (info && core::any(info->flag_bits() & PlayerFlag::kObserver)) { // the local player joined to observe
            modules::Skate::drop_skater_from_roster(get_skate()->get_home_rider()); // the local skater removed
            manager->spectate_player(nullptr);
        }
        get_run(kEnteredNetworkGame);
        manager->join().set_join_phase(EntryPhase::kEntered);
        break;
    }
    case EntryPhase::kOver: // the join over
        get_run(kDialogBoxExit);
        manager->tasks_.join_expiry_job()->drop_out();
        manager->tasks_.join_phase_job()->drop_out();
        break;
    case EntryPhase::kRefused: { // 9
        script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{kReason}, manager->refused_reason_);
        manager->tasks_.join_phase_job()->drop_out();
        get_run(kCreateJoinRefusedDialog, params.get());
        params.reset();
        break;
    }
    case EntryPhase::kCancelled: // cancelled
        manager->tasks_.join_phase_job()->drop_out();
        break;
    default:
        break;
    }
}

// 0x0053C1F0
void Hub::start_game_task(tasks::Task<Hub>* task)
{
    Hub* manager = task_manager(task);
    bool& waiting_shown = gamenet_flow_state().waiting_shown_;
    if (manager->roster().count_other_players() > 0) { // players still loading
        if (manager->get_on_server()) {
            if (!waiting_shown) {
                frontend::ElementPtr menu;
                frontend::UiTree::fetch_part(&menu, kCurrentMenuAnchor, 0);
                if (!menu.get_pull()) { // (no menu up)
                    get_run(kCreateWaitForPlayersDialog);
                    waiting_shown = true;
                }
            }
        } else if (!waiting_shown) {
            manager->build_net_notice(true, kGameWillStart, nullptr, nullptr, nullptr, "netexceptionprops", false,
                                      kPanelTime);
            waiting_shown = true;
        }
        return;
    }
    if (cfunc_all_players_are_ready(nullptr, script::Context()) &&           // (the script command, without parameters)
        frame_clock::get_time() >= net_game_state().net_game_start_time()) { // every one ready, and the time has come
        waiting_shown = false;
        manager->start_network_game();
        manager->tasks_.start_game_job()->drop_out();
    }
}

namespace {
// NOT ORIGINAL (round FIX-LINK; the red team's RT-C-01): a connection the host accepted (a connection request) that hasn't
// sent its join request within kPreJoinLimit is closed. The original watched players' connections only, so every
// accepted request that never went on kept a record (and a share of the bandwidth) for the whole session.
constexpr uint32_t kPreJoinLimit = 20000; // ms (a joiner sends its request at once; a CD-key check takes up to ~6 s)
void drop_unjoined_links(Hub* manager)
{
    net::AppHost* host = manager->host();
    if (!host) {
        return;
    }
    const uint32_t now = frame_clock::get_time();
    net::ConnSearch search;
    for (net::Conn* conn = host->begin_conn_walk(&search); conn; conn = net::AppHost::step_conn_walk(&search)) {
        if (!conn->is_off_machine() || conn->is_outsider() || !conn->is_sound() ||
            now - conn->guard().opened_at <= kPreJoinLimit || manager->roster().has_entry_for(conn)) {
            continue;
        }
        get_log("network: connection %d sent no join request in %u s - closed", conn->hdl(), kPreJoinLimit / 1000);
        conn->mark_stale();
    }
}
} // namespace

// 0x0053EB70
void Hub::connection_task(tasks::Task<Hub>* task)
{
    Hub* manager = task_manager(task);
    auto* skate = get_skate();
    uint32_t& checked = gamenet_flow_state().auto_serve_checked_; // the link checked last
    if ((manager->is_network_game() != 0) && frame_clock::get_time() - checked > kLinkCheckInterval) {
        const bool net_game = manager->in_net_game();
        checked = frame_clock::get_time();
        // the network cable unplugged: a method of the network object (0x006EFDD8) - on the PC the shared
        // return-false stub 0x005B9E50
        if (stubs::return_false()) {
            frontend::ElementPtr dialog;
            frontend::UiTree::fetch_part(&dialog, net_game ? kLinkLostDialogAnchor : kDialogBoxAnchor, 0);
            if (!dialog.get_pull()) {
                get_run(net_game ? kCreateLinkUnpluggedDialog : kCreateLinkUnpluggedFrontEndDialog);
                return;
            }
        }
    }
    if (manager->get_on_server()) { // the players' connections watched
        drop_unjoined_links(manager);
        PlayerSearch search;
        PlayerRecord* player = start_roster_sweep(manager, &search, true);
        while (player) {
            PlayerRecord* next = step_roster_sweep(manager, &search, true);
            net::Conn* conn = player->conn();
            if (!conn->is_host_local()) {
                int reason = -1;
                if ((conn->cur_standing() & 1) != 0U) { // (in the game)
                    if (conn->get_silence_duration() > kSilentTimeout) {
                        reason = kDropTimedOut;
                    } else if (conn->get_highest_resend_count() > kMaxResends) {
                        reason = kDropDropped;
                    }
                } else if (conn->get_silence_duration() > kJoiningTimeout) {
                    reason = kDropTimedOut;
                }
                if (reason >= 0) {
                    objects::Entity* skater = player_skater(player);
                    const bool observer = is_observer(player);
                    manager->evict_player(player, reason);
                    if (!observer) {
                        modules::Skate::drop_skater_from_roster(core::down_cast<objects::Rider>(skater));
                    }
                }
            }
            player = next;
        }
        return;
    }
    // A client: the server silent too long while joining or joined.
    net::ConnSearch search;
    net::AppHost* client = manager->client_app_;
    if (!client) {
        return;
    }
    const net::Conn* conn = client->begin_conn_walk(&search);
    if (!conn ||
        !(manager->join().join_phase() == EntryPhase::kOver || manager->join().join_phase() == EntryPhase::kEntered ||
          manager->join().join_phase() == EntryPhase::kJoined) ||
        conn->get_silence_duration() <= kSilentTimeout) {
        return;
    }
    if (skate->level() == kLoadMainMenu) {
        get_run(kShowJoinTimeoutNotice);
        manager->tasks_.join_phase_job()->drop_out();
        manager->join().set_join_phase(EntryPhase::kCancelled);
    } else {
        get_run(kCreateLostConnectionDialog);
        manager->destroy_all_players();
        manager->remove_all_new_players(); // the joining players gone
        manager->disconnect_clients();     // the apps shut down
    }
}

} // namespace online
