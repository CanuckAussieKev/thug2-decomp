// The network manager's message handlers about the game itself (online::Hub): new players, the crown, CTF teams,
// goal attack goals, the created rails and goals arriving, eliminations, join refusals. See gamenet_handlers.h.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <array>
#include <gsl/assert>

#include "game/online/player_info.h"
#include "base/core/enum_ops.h"
#include "engine/memory/manager.h"
#include "engine/memory/task_list.h"
#include "game/online/gamenet_handler_util.h"
#include "game/online/gamenet_handlers.h"
#include "game/online/gamenet_manager.h"
#include "game/online/hub_join.h"
#include "game/online/hub_roster.h"
#include "engine/net/net_app.h"
#include "engine/net/net_dispatcher.h"
#include "engine/objects/game_objects.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "game/skate/profile_manager.h"
#include "game/park_editing/rail_editor.h"
#include "game/park_editing/goal_editor.h"
#include "game/park_editing/park.h"
#include "game/goals/objective.h"
#include "game/goals/goal_manager.h"
#include "game/goals/goal_ped.h"
#include "game/online/fwd.h"
#include "engine/script/fwd.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/rig.h"
#include "game/online/server_list.h"
#include "game/online/score_list.h"
#include "game/online/buddy_man.h"
#include "game/online/stats_man.h"
#include "wire/gamenet_messages.h"
#include "formats/byte_stream.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "game/park_editing/park_editing_state.h"
#include "wire/message_ids.h"

namespace online {

using namespace detail;

namespace {
constexpr size_t kPlayerNameLength = 15; // the name fits the label's 16 bytes
constexpr int kNewPlayerDelayFrames = 10;
constexpr int kCrownNodeWalkLimit = 50;

// Names.
constexpr uint32_t kNetMessageNewPlayer = 0x640D3C87;     // net_message_new_player
constexpr uint32_t kDroppedCrownYou = 0xD10CDB7C;         // net_message_dropped_crown_you
constexpr uint32_t kDroppedCrownOther = 0x484CE1C7;       // net_message_dropped_crown_other
constexpr uint32_t kType = 0x7321A8D6;                    // Type
constexpr uint32_t kCrownSpawnNode = 0xAF86421B;          // (a node type: where the crown may appear)
constexpr uint32_t kChecksum = 0x21902065;                // checksum
constexpr uint32_t kLaunchFcfsNotification = 0xEB123AF2;  // launch_fcfs_notification
constexpr uint32_t kTeam = 0x3B1F59E0;                    // Team
constexpr uint32_t kString0 = 0xA4B08520;                 // String0
constexpr uint32_t kString1 = 0xD3B7B5B6;                 // String1
constexpr uint32_t kFlagReturned = 0x3B1F2478;            // flag_returned
constexpr uint32_t kDestroyCtfPanelMessage = 0x514A53A6;  // destroy_ctf_panel_message
constexpr uint32_t kHideCtfArrow = 0x1C318F8C;            // hide_ctf_arrow
constexpr uint32_t kLoadMainMenu = 0xE92ECAFE;            // Load_MainMenu
constexpr uint32_t kShowTimeout = 0x19ECA78E;             // show_timeout
constexpr uint32_t kCancelJoinServer = 0x60B653DB;        // cancel_join_server
constexpr uint32_t kDoNotCreateGoalPeds = 0x88001327;     // DoNotCreateGoalPeds
constexpr uint32_t kInitialiseCreatedGoals = 0x6F4180D0;  // InitialiseCreatedGoals
constexpr uint32_t kGoalSummary = 0x40FC9B60;             // goal_summary
constexpr uint32_t kViewSelectedGoalsMenu = 0x8DF3084E;   // wait_and_create_view_selected_goals_menu
constexpr uint32_t kJoinedTeamYou = 0x92EFAD9E;           // joined_team_you
constexpr uint32_t kJoinedTeamOther = 0x9D62E743;         // joined_team_other
constexpr uint32_t kWarnAllSameTeam = 0x16C9B0DC;         // warn_all_same_team
constexpr uint32_t kNumGoalsLeft = 0x684A8396;            // NumGoalsLeft
constexpr uint32_t kCompletedGoal = 0xFFB3D309;           // goal_attack_completed_goal
constexpr uint32_t kCompletedGoalSameTeam = 0xF4748E47;   // goal_attack_completed_goal_other_same_team
constexpr uint32_t kStartedGoalSameTeam = 0xA77758DE;     // goal_attack_started_goal_other_same_team
constexpr uint32_t kPlayerName = 0x9196D920;              // PlayerName
constexpr uint32_t kGoalText = 0xB8A88B50;                // GoalText
constexpr uint32_t kEliminatedNone = 0x4BA23859;          // EliminatedNone
constexpr uint32_t kEliminatedYou = 0x35E06259;           // EliminatedYou
constexpr uint32_t kEliminatedOther = 0x1202DEE4;         // EliminatedOther
constexpr uint32_t kReason = 0xC44777F3;                  // reason
constexpr uint32_t kFullObservers = 0xDDE5676F;           // net_reason_full_observers
constexpr uint32_t kJustDialog = 0xF6694E96;              // just_dialog
constexpr uint32_t kCreateJoinRefusedDialog = 0x92528E98; // CreateJoinRefusedDialog


constexpr int kPanelTime = 2000;


// The rail editor (0x004F4970); the goal editor is ObjectiveAuthoring::get_pull (0x004E8470).
void* get_rail_editor() { return park_editing::RailAuthoring::sole(); }

// Leaving for the main menu while the created data couldn't come: the join cancelled with a time-out notice.
void cancel_join(Hub* manager, bool notify_first)
{
    gsl::owner<script::Struct*> params = nullptr;
    if (notify_first) {
        params = script::new_struct();
        params->put_name_key(checksums::Name{0U}, kShowTimeout);
    }
    manager->tasks().join_phase_job()->drop_out();
    manager->join().set_entry_phase(EntryPhase::kJoining);
    if (!notify_first) {
        params = script::new_struct();
        params->put_name_key(checksums::Name{0U}, kShowTimeout);
    }
    get_run(kCancelJoinServer, params);
    script::free_struct(params);
}

} // namespace

// 0x0052DB80
int on_player_added_msg(net::InboundMsgCtx* context)
{
    Hub* manager = manager_of(context);
    // (the message: gamenet_messages.h; NOT ORIGINAL: one too short for its header is dropped - the original read
    // past it -, and the appearance is read from a copy as long as the most a message holds)
    util::ByteReader reader(context->body(), context->body_size());
    PlayerArrived arrived;
    if (!read_player_arrived(reader, &arrived)) {
        return kDone;
    }
    JoinerRecord record; // (on the stack; its constructor: a skater profile)
    JoinerRecord* info = &record;
    // (15 characters at most, the rest zeroed)
    std::memset(info->label().data(), 0, sizeof(info->label()));
    std::memcpy(info->label().data(), arrived.name.data(), strnlen(arrived.name.data(), kPlayerNameLength));
    info->set_entity_key(static_cast<uint8_t>(arrived.object_id)); // the object id
    info->set_conn(nullptr);                                       // the connection
    info->flag_bits() = core::flags_from<PlayerFlag>(arrived.flags); // flags
    info->set_team(int{arrived.team});                             // the team
    info->set_profile_id(arrived.profile_id);
    info->set_skill_points(arrived.rating);
    info->set_accumulated_score(arrived.accumulated_score);
    info->set_drive_control_mode(arrived.drive_scheme);
    info->set_score(arrived.score);
    if (!core::any(info->flag_bits() & (PlayerFlag::kLocal | PlayerFlag::kObserver))) {
        static std::array<uint8_t, kAppearanceSize> appearance;
        const size_t size = reader.remaining() < kAppearanceSize ? reader.remaining() : kAppearanceSize;
        std::memset(appearance.data(), 0, sizeof(appearance));
        reader.bytes(appearance.data(), size);
        info->account()->decode_from_bytes(appearance.data(), sizeof(appearance)); // the appearance into its profile
    }
    int delay = 0;
    if (manager->cleared_to_start()) {
        manager->build_net_notice(false, kNetMessageNewPlayer, info->label().data(), nullptr, nullptr, nullptr, false,
                                  kPanelTime);
        delay = kNewPlayerDelayFrames;
    }
    manager->add_joining_player(info, delay); // the new player (added in `delay` frames)
    return kContinue;                         // (the record's destructor on the way out)
}

// 0x0052E870
int handle_crown_spawn(net::InboundMsgCtx* context)
{
    Hub* manager = manager_of(context);
    util::ByteReader reader(context->body(), context->body_size());
    char spot = static_cast<char>(reader.u8());
    if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
        return kDone;
    }
    PlayerRecord* king = is_crown_rule_active(manager);
    if (king) {
        king->give_crown(false); // no longer the king
    }
    if (king && is_own_player(king)) {
        manager->build_net_notice(false, kDroppedCrownYou, nullptr, nullptr, player_skater(king), nullptr, false, kPanelTime);
    } else if (manager->in_net_game()) {
        manager->build_net_notice(false, kDroppedCrownOther, nullptr, nullptr, nullptr, nullptr, false, kPanelTime);
    } else if (king && player_skater(king)) {
        // the other local player (id 1 if this one's is 0, else 0)
        const PlayerRecord* other =
            find_player_slot_by_obj(manager, static_cast<uint16_t>(get_skater_id(player_skater(king)) == 0));
        if (other) {
            manager->build_net_notice(false, kDroppedCrownOther, nullptr, nullptr, player_skater(other), nullptr, false, kPanelTime);
        }
    }
    auto* crown = static_cast<objects::CrownObject*>(manager->get_crown_holder());
    if (!crown) {
        return kContinue;
    }
    // The crown to the spot'th crown node (counted on across up to 49 walks of the nodes).
    bool placed = false;
    for (int walks = 1; walks != kCrownNodeWalkLimit && !placed; ++walks) {
        level_nodes::start_node_walk(0);
        for (script::Struct* node = level_nodes::get_next_node(); node; node = level_nodes::get_next_node()) {
            uint32_t type = 0;
            node->read_hash_value(kType, &type, 0);
            if (type != kCrownSpawnNode) {
                continue;
            }
            if (spot == 0) {
                maths::Vec4 position;
                level_nodes::fetch_place(node, &position);
                crown->at_point() = position;
                placed = true;
                break;
            }
            --spot;
        }
        level_nodes::end_node_walk();
    }
    crown->take_off();
    return kContinue;
}

// 0x005300C0
int handle_fcfs_notice(net::InboundMsgCtx* context)
{
    PlayerRecord* local = find_own_player_record(manager_of(context));
    util::ByteReader reader(context->body(), context->body_size());
    const uint32_t checksum = reader.u32();
    if (!reader.ok()) { // NOT ORIGINAL: too short - dropped
        return kDone;
    }
    local->set_host_player(); // (its flag 0x200 set)
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kChecksum}, checksum);
    get_run(kLaunchFcfsNotification, params.get());
    params.reset();
    return kContinue;
}

// 0x00530CB0
int handle_flag_returned(net::InboundMsgCtx* context)
{
    Hub* manager = manager_of(context);
    util::ByteReader reader(context->body(), context->body_size());
    const uint8_t id = reader.u8();
    if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
        return kDone;
    }
    PlayerRecord* player = find_player_slot_by_obj(manager, &id);
    if (!player || (player->is_carrying_flag() == 0)) { // (carrying a flag: 0 / 1)
        return kContinue;
    }
    const int team = player->get_flag_team(); // the flag's team
    constexpr size_t kNameSize = 64;
    std::array<char, kNameSize> name{};
    team_name_key(name, team);
    script::StructPtr params = script::make_struct();
    params->put_int(checksums::Name{kTeam}, team);
    params->append_word(kString0, script::QbValueKind::kString, script::fetch_text(name.data()));
    get_run(kFlagReturned, params.get());
    params.reset();
    if (is_own_player(player)) {
        get_run(kDestroyCtfPanelMessage);
    }
    PlayerRecord* local = find_own_player_record(manager);
    if (local && !is_observer(local) && player_team(local) == team) {
        get_run(kHideCtfArrow);
    }
    player->clear_flags(); // carries no flag
    return kContinue;
}

// 0x00530E50
int handle_rails_data(net::InboundMsgCtx* context)
{
    auto* skate = get_skate();
    Hub* manager = manager_of(context);
    if ((context->wire_options() & net::kPacketChecksumMismatch) == 0U) {
        memory::Hub* memory = memory::Hub::get_pull();
        memory->enter_heap_scope(memory->bottom_up_heap());
        static_cast<park_editing::RailAuthoring*>(get_rail_editor())
            ->set_packed(context->body(), context->body_size()); // the rails read
        park_editing::park_editing_state().set_rail_editor_flag(false);
        static_cast<park_editing::RailAuthoring*>(get_rail_editor())->unpack();
        park_editing::park_editing_state().set_rail_editor_flag(true);
        memory::Hub::get_pull()->leave_heap_scope();
        return kContinue;
    }
    net::NetMessageInfo desc;
    if (skate->level() == kLoadMainMenu) {
        cancel_join(manager, true);
        return kKeep;
    }
    desc.set_ident(MessageId::kRequestRails); // again
    desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    desc.set_group_id(MessageGroup::kGame);
    send_to_server(context->receiver_app(), &desc);
    return kDone;
}

// 0x00530FF0
int on_goal_sync_msg(net::InboundMsgCtx* context)
{
    net::NetMessageInfo desc;
    Hub* manager = manager_of(context);
    if ((context->wire_options() & net::kPacketChecksumMismatch) == 0U) {
        // {u32 level, the goals as a written structure} (NOT ORIGINAL: read within the message - a short one is
        // dropped, the structure decoded no further than its end)
        util::ByteReader reader(context->body(), context->body_size());
        const uint32_t level = reader.u32();
        if (!reader.ok()) {
            return kDone;
        }
        park_editing::ObjectiveAuthoring::get_pull()->read_level_goals_from_buffer(level, reader.cursor(),
                                                                                   reader.remaining());
        script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{0U}, kDoNotCreateGoalPeds);
        get_run(kInitialiseCreatedGoals, params.get());
        params.reset();
        return kContinue;
    }
    if (modules::Skate::sole()->level() == kLoadMainMenu) {
        cancel_join(manager, false);
        return kKeep;
    }
    desc.set_ident(MessageId::kRequestGoals); // again
    desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    desc.set_group_id(MessageGroup::kGame);
    send_to_server(context->receiver_app(), &desc);
    return kDone;
}

// 0x0052E760
int on_crown_change_msg(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    const uint8_t id = reader.u8();
    if (!reader.ok()) { // NOT ORIGINAL: empty - dropped
        return kDone;
    }
    const uint8_t* msg = &id; // (the new king's object id)
    Hub* manager = manager_of(context);
    NewPlayerSearch search;
    // The crown off the old king - or off a new player waiting to be added.
    if (PlayerRecord* king = is_crown_rule_active(manager)) {
        king->give_crown(false);
    } else {
        for (JoinerRecord* added = first_new_player(manager, &search); added;
             added = next_new_player(manager, &search)) {
            if (core::any(added->flag_bits() & PlayerFlag::kKing)) {
                added->flag_bits() &= ~PlayerFlag::kKing;
                break;
            }
        }
    }
    // Onto the player of object id msg[0] - or the new player of that id.
    if (PlayerRecord* player = find_player_slot_by_obj(manager, msg)) {
        player->give_crown(true);
        return kContinue;
    }
    for (JoinerRecord* added = first_new_player(manager, &search); added; added = next_new_player(manager, &search)) {
        if (added->entity_key() == *msg) {
            added->flag_bits() |= PlayerFlag::kKing;
            break;
        }
    }
    return kContinue;
}

// 0x00531950
int handle_selected_goals(net::InboundMsgCtx* context)
{
    auto* goals = objective_board();
    static_cast<goals::GoalManager*>(goals)->unpick_every_objective();
    // (a byte, then the goals' names up to a 0; NOT ORIGINAL: no further than the message's end - the original read
    // on until it found a 0)
    util::ByteReader reader(context->body(), context->body_size());
    const uint8_t show = reader.u8();
    for (uint32_t goal = reader.u32(); reader.ok() && (goal != 0U); goal = reader.u32()) {
        goals::Objective* entry = get_goal(goals, goal);
        if (!entry) { // NOT ORIGINAL: a goal we haven't is skipped (the original read through null)
            continue;
        }
        entry->un_beat(); // (the original's vtable +0x74)
        entry->choose_one();
    }
    if (show == 1) {
        const script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{kGoalSummary}, kGoalSummary);
        script::spawn_script(kViewSelectedGoalsMenu, params.get());
    }
    return kContinue;
}

// 0x00531A80
int handle_joined_team(net::InboundMsgCtx* context)
{
    PlayerSearch search;
    Hub* manager = manager_of(context);
    // (the player's object id, the team; NOT ORIGINAL: one too short is dropped)
    util::ByteReader reader(context->body(), context->body_size());
    std::array<uint8_t, 2> msg{};
    if (!reader.bytes(msg.data(), sizeof(msg))) {
        return kDone;
    }
    PlayerRecord* player = find_player_slot_by_obj(manager, msg.data());
    if (!player) {
        return kContinue;
    }
    player->set_team(int{static_cast<int8_t>(core::at(msg, 1))});
    constexpr size_t kNameSize = 64;
    std::array<char, kNameSize> name{};
    team_name_key(name, static_cast<int8_t>(core::at(msg, 1)));
    script::StructPtr params = script::make_struct();
    if (is_own_player(player)) {
        if (is_squad_match()) {
            params->append_word(kString0, script::QbValueKind::kString, script::fetch_text(name.data()));
            get_run(kJoinedTeamYou, params.get());
        }
    } else if (is_squad_match()) {
        params->append_word(kString0, script::QbValueKind::kString, player_name(player));
        params->append_word(kString1, script::QbValueKind::kString, script::fetch_text(name.data()));
        get_run(kJoinedTeamOther, params.get());
    }
    params.reset();
    // Everyone else on the same team: a warning.
    int others = 0;
    bool same_team = true;
    for (const PlayerRecord* other = start_roster_sweep(manager, &search, false); other;
         other = step_roster_sweep(manager, &search, false)) {
        if (other == player) {
            continue;
        }
        ++others;
        if (static_cast<int8_t>(core::at(msg, 1)) != player_team(other)) {
            same_team = false;
        }
    }
    if (same_team && others > 0 && get_game_mode()->current_num_teams() > 0) {
        get_run(kWarnAllSameTeam);
    }
    return kContinue;
}

// 0x00531C80
int handle_goal_completed(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    GoalMessage message;
    if (!read_goal_message(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return kDone;
    }
    const uint8_t* msg = &message.id; // (the player's object id)
    Hub* manager = manager_of(context);
    auto* goals = objective_board();
    goals::Objective* goal = get_goal(goals, message.goal);
    goals::Objective* current = static_cast<goals::GoalManager*>(goals)->get_engaged_objective(0);
    if (!goal) {
        return kContinue;
    }
    const PlayerRecord* player = find_player_slot_by_obj(manager, msg);
    const PlayerRecord* local = find_own_player_record(manager);
    // (NOT ORIGINAL: no such player is dropped - the original read through null; the received-message check,
    // net_guards, drops a message naming no player first)
    if (!player) {
        return kContinue;
    }
    auto* objective = goal;
    objective->set_net_stage_flag(player_team(player)); // (the original's slot 0x70)
    if (!player_skater(player)) {
        return kContinue;
    }
    objective->set_stage_flag(static_cast<int>(get_skater_id(player_skater(player)))); // (slot 0x6C)
    if (local == player) {
        const int total = static_cast<goals::GoalManager*>(goals)->count_picked_objectives();
        const int done = static_cast<goals::GoalManager*>(goals)->count_objectives_cleared();
        if (total > done) {
            const script::StructPtr params = script::make_struct();
            params->put_int(checksums::Name{kNumGoalsLeft}, total - done);
            get_run(kCompletedGoal, params.get());
        }
        if (goal->ped()) { // (NOT ORIGINAL: a goal without a pedestrian has none to remove)
            static_cast<goals::ObjectiveNpc*>(goal->ped())->remove_objective_npc();
        }
        return kContinue;
    }
    if (current) {
        current->get_top_objective_key();
        goal->get_top_objective_key();
    }
    if (!is_squad_match() || !local || player_team(local) != player_team(player)) { // (NOT ORIGINAL: !local)
        return kContinue;
    }
    // A teammate's: the goal (or the last of its chain) ended here too.
    const goals::GoalEdge* next = goal->sub_nodes();
    if (next->objective_key_ != 0U) {
        goals::Objective* last = goal;
        while (next && (next->objective_key_ != 0U)) {
            goals::Objective* following = get_goal(goals, next->objective_key_);
            if (!following) { // NOT ORIGINAL: a chain naming a goal that doesn't exist ends there (read through null)
                break;
            }
            last = following;
            next = last->sub_nodes();
        }
        last->get_win(); // (slot 0x3C)
        if (last != current && current) { // (NOT ORIGINAL: no goal engaged - the original read through null)
            current->disengage(false, true); // (slot 0x34)
        }
    } else {
        objective->get_win();
    }
    if (current && current->ped()) { // (NOT ORIGINAL: none engaged, or without a pedestrian: none removed)
        static_cast<goals::ObjectiveNpc*>(current->ped())->remove_objective_npc();
    }
    objective->mark_won(); // (slot 0x68)
    const int total = static_cast<goals::GoalManager*>(goals)->count_picked_objectives();
    const int done = static_cast<goals::GoalManager*>(goals)->count_objectives_cleared();
    if (total > done) {
        const char* text = nullptr;
        goal->get_objective_list_caption(&text);
        const script::StructPtr params = script::make_struct();
        params->put_int(checksums::Name{kNumGoalsLeft}, total - done);
        params->append_word(kPlayerName, player_name(player));
        params->append_word(kGoalText, text);
        get_run(kCompletedGoalSameTeam, params.get());
    }
    return kContinue;
}

// 0x00531F10
int handle_goal_started(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    GoalMessage message;
    if (!read_goal_message(reader, &message)) { // NOT ORIGINAL: too short - dropped
        return kDone;
    }
    const uint8_t* msg = &message.id; // (the player's object id)
    Hub* manager = manager_of(context);
    goals::Objective* goal = get_goal(objective_board(), message.goal);
    if (!goal) {
        return kContinue;
    }
    const char* text = nullptr;
    const PlayerRecord* player = find_player_slot_by_obj(manager, msg);
    const PlayerRecord* local = find_own_player_record(manager);
    // (NOT ORIGINAL: no such player, or none of our own, is dropped - the original read through null)
    if (!player || !local || player_team(local) != player_team(player)) {
        return kContinue;
    }
    goal->get_objective_list_caption(&text);
    script::StructPtr params = script::make_struct();
    params->append_word(kPlayerName, player_name(player));
    params->append_word(kGoalText, text);
    get_run(kStartedGoalSameTeam, params.get());
    params.reset();
    return kContinue;
}

// 0x00532280
int handle_eliminated(net::InboundMsgCtx* context)
{
    if (context->type_code() != MessageId::kEliminated) {
        return kContinue;
    }
    const int id = static_cast<int>(message_word(context, 0));
    if (id < 0) {
        get_run(kEliminatedNone);
        return kContinue;
    }
    PlayerRecord* player = find_player_slot_by_obj(manager_of(context), static_cast<uint16_t>(id));
    if (!player) {
        return kContinue;
    }
    player->mark_eliminated();
    modules::Skate::conceal_skater(core::down_cast<objects::Rider>(player_skater(player)), true);
    if (is_own_player(player)) {
        get_run(kEliminatedYou);
        return kContinue;
    }
    script::StructPtr params = script::make_struct();
    params->append_word(kString0, player_name(player));
    get_run(kEliminatedOther, params.get());
    params.reset();
    return kContinue;
}

// 0x00532390
int handle_observers_full(net::InboundMsgCtx* /*unused*/)
{
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kReason}, kFullObservers);
    params->put_name_key(checksums::Name{kJustDialog}, 0);
    get_run(kCreateJoinRefusedDialog, params.get());
    params.reset();
    return kContinue;
}

} // namespace online
