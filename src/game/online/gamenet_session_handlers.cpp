// The network manager's session handlers (online::Hub): the server's answer to a LAN search, the host's options,
// the game's state for a joining player, the level change and the start of a game. See gamenet_handlers.h.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <cstdio>
#include <cstring>
#include <array>
#include <span>

#include "game/online/player_info.h"
#include "base/core/enum_ops.h"
#include "engine/memory/manager.h"
#include "engine/memory/task_list.h"
#include "game/online/gamenet_commands.h"
#include "game/online/gamenet_handler_util.h"
#include "game/online/gamenet_handlers.h"
#include "game/online/gamenet_manager.h"
#include "game/online/level_gate.h"
#include "platform/run_log.h"
#include "game/online/hub_roster.h"
#include "wire/gamenet_messages.h"
#include "formats/byte_stream.h"
#include "engine/net/net_app.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_manager.h"
#include "engine/objects/entity.h"
#include "game/world/trick_objects.h"
#include "engine/script/cscript.h"
#include "engine/script/preferences.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "game/rider/rider.h"
#include "engine/sys/stopwatch.h"
#include "game/park_editing/rail_editor.h"
#include "engine/assets/resource_registry.h"
#include "game/goals/objective.h"
#include "game/goals/goal_manager.h"
#include "game/goals/goal_ped.h"
#include "game/skate/point_tally.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/rig.h"
#include "game/park_editing/goal_editor.h"
#include "game/online/score_list.h"
#include "game/online/buddy_man.h"
#include "game/online/stats_man.h"
#include "engine/sys/mlp.h"
#include "game/rider/skater_score.h"
#include "game/online/gamenet_lists.h"
#include "wire/play_messages.h"
#include "base/core/ints.h"
#include "engine/memory/arena_alloc.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "game/online/net_game_state.h"
#include "base/core/checksums.h"
#include "wire/message_ids.h"
#include "wire/link_seal.h"

namespace {
// Requests a client sends the host (wire/ has MessageId::kStartRequest 0x60 and MessageId::kKickRequest 0x61 of this family).
constexpr uint32_t kServerQueryBodyBytes = 0xC;
constexpr size_t kServerInfoIdCount = 8;
constexpr int kMillisecondsPerSecond = 1000;
constexpr uint32_t kLevelChangeDelay = 3000;     // ms
constexpr uint32_t kParkLevelChangeDelay = 1000; // ms more
constexpr int kLevelChangeNoticeTime = 5000;     // ms

// Names (the checksums of their text).
constexpr uint32_t kBooleanTypes = 0x7FE33468U;       // boolean_types
constexpr uint32_t kCaptureOptions = 0x5D67D0BEU;     // capture_options
constexpr uint32_t kCtfGameType = 0x15421B73U;        // ctf_game_type
constexpr uint32_t kCtfType = 0x15EA4F9EU;            // ctf_type
constexpr uint32_t kFireballDifficulty = 0xCE238F5DU; // fireball_difficulty
constexpr uint32_t kFireballLevelInfo = 0xD7E42AF4U;  // fireball_level_info
constexpr uint32_t kFriendlyFire = 0xE959C43AU;       // friendly_fire
constexpr uint32_t kGameType = 0x9834C4FAU;           // game_type
constexpr uint32_t kGoals = 0x38DBE1D0U;              // goals
constexpr uint32_t kOnOffTypes = 0x8BA3F08BU;         // on_off_types
constexpr uint32_t kPlayerCollision = 0x043EE978U;    // player_collision
constexpr uint32_t kScoreReset = 0x162E8C3AU;         // score_reset
constexpr uint32_t kSkillLevel = 0x403DA0D0U;         // skill_level
constexpr uint32_t kSkillLevelInfo = 0x48DAE9CBU;     // skill_level_info
constexpr uint32_t kTargetScoreOptions = 0x52CE135DU; // target_score_options
constexpr uint32_t kTeamGraffitiMode = 0xA8774BF7U;   // team_graffiti_mode
constexpr uint32_t kTimeLimit = 0xC51BF6E3U;          // time_limit
constexpr uint32_t kTimeLimitOptions = 0x834A7C01U;   // time_limit_options

} // namespace

namespace online {

using namespace detail;

namespace {

// Names.
constexpr uint32_t kUiString = 0x96875C0F;           // ui_string
constexpr uint32_t kServerName = 0x2A5CF019;         // server_name
constexpr uint32_t kChecksum = 0x21902065;           // checksum
constexpr uint32_t kNetLobby = 0x1C471C60;           // netlobby
constexpr uint32_t kNetScavengerHunt = 0xFC13B531;   // netscavengerhunt
constexpr uint32_t kNetElimiskate = 0x10F84276;      // netelimiskate
constexpr uint32_t kNetGraffiti = 0x5E2EA50C;        // netgraffiti
constexpr uint32_t kNetGoalAttack = 0xEC200EAA;      // netgoalattack
constexpr uint32_t kNetCtf = 0x6C5FF266;             // netctf
constexpr uint32_t kFirefight = 0x3D6D444F;          // firefight
constexpr uint32_t kNetFirefight = 0xBFF33600;       // netfirefight
constexpr uint32_t kScavenger = 0x1F3430CE;          // scavenger
constexpr uint32_t kScavengerInterval = 0x8A6B04AD;  // scavenger_interval
constexpr uint32_t kScavengerCollect = 0xD4F04E7F;   // scavenger_collect_period
constexpr uint32_t kElimiskate = 0xF6198005;         // elimiskate
constexpr uint32_t kElimiskateInterval = 0xF92E5D89; // elimiskate_interval
constexpr uint32_t kElimiskateBreak = 0xA96CE18F;    // elimiskate_break_period
constexpr uint32_t kTargetScore = 0x71CD53A2;        // target_score
constexpr uint32_t kScore = 0xCD66C8AE;              // score
constexpr uint32_t kTime = 0x906B67BA;               // time
constexpr uint32_t kLevel = 0x651533EC;              // level
constexpr uint32_t kLoadSk5edGameplay = 0xB664035D;  // load_sk5ed_gameplay (the created park)
constexpr uint32_t kChangingLevels = 0xD39572F8;     // net_message_changing_levels
constexpr uint32_t kHideConsoleWindow = 0x53610AA4;  // hide_console_window
constexpr uint32_t kChangeLevel = 0x39C58EA1;        // change_level
constexpr uint32_t kChangeLevelFlag = 0x055ACC01;    // (a flag change_level is given)
constexpr uint32_t kShowWarning = 0xD8E34EDA;        // show_warning
constexpr uint32_t kChosenStartGame = 0x1A64CB61;    // chosen_start_game
constexpr uint32_t kEndGameSelected = 0x65A12F7B;    // fcfc_end_game_selected
constexpr uint32_t kTeamMode = 0xB9D44C2F;           // team_mode
constexpr uint32_t kTeamsNone = 0x6A220326;          // teams_none
constexpr uint32_t kTeamsTwo = 0x768E5A1D;           // teams_two
constexpr uint32_t kTeamsThree = 0x4D04DFA7;         // teams_three
constexpr uint32_t kTeamsFour = 0x85736594;          // teams_four
constexpr uint32_t kDefaultTimeLimit = 0x8D38A280;   // default_time_limit
constexpr uint32_t kTargetScoreArray = 0x50E63314;   // targetScoreArray
constexpr uint32_t kHighestScoreArray = 0x1A2C22F9;  // highestScoreArray
constexpr uint32_t kVictoryConditions = 0x94A24C5E;  // victory_conditions
constexpr uint32_t kFireballLevel = 0xCE87E4E3;      // fireball_level
constexpr uint32_t kStopAtZero = 0x48E748B5;         // stop_at_zero
constexpr uint32_t kShouldResetScores = 0x0B803C5E;  // should_reset_scores
constexpr uint32_t kStartingNewNetGame = 0xA5AE5E25; // StartingNewNetGame
constexpr uint32_t kInitSelectedGoals = 0x26D9EDC1;  // InitSelectedGoals
constexpr uint32_t kSkaterScore = 0xD262802F;        // SkaterScore (a component)
constexpr uint32_t kUnlimitedTime = 0xF0E712D2;      // unlimited_time
constexpr uint32_t kGoalScript = 0x79F90D81;         // goal_script
constexpr uint32_t kNetGameTypeInfo = 0x2F94C542;    // net_game_type_info
constexpr uint32_t kMpGameTypeInfo = 0x4DA72272;     // mp_game_type_info

// Messages.

// strncpy(dest, source, 15) and the 16th byte zeroed.
void copy_name(char* dest, const char* source)
{
    const size_t length = strnlen(source, kNameSize - 1);
    std::memcpy(dest, source, length);
    std::memset(std::span<char>(dest, kNameSize).subspan(length).data(), 0, kNameSize - length);
}


// A goal running (the original's vtable +0xC).
bool goal_running(goals::Objective* goal) { return goal->is_operative(); }

// NOT ORIGINAL (round FIX-LINK, RT-C-08) - see on_server_query_msg. At most kAnswersPerSecond answers a second in all
// (a burst of kAnswerBurst), one per kAddressGapMs to one address; one per received datagram (its record's).
bool query_answer_allowed(net::Conn* conn, bool internet)
{
    constexpr uint32_t kAnswersPerSecond = 20;
    constexpr uint32_t kAnswerBurst = 20;
    constexpr uint32_t kAddressGapMs = 250;
    constexpr size_t kRecentAddresses = 16;
    struct Recent {
        uint32_t ip = 0;
        uint32_t at = 0;
    };
    static std::array<Recent, kRecentAddresses> recent{};
    static size_t next_slot = 0;
    static uint32_t tokens = kAnswerBurst;
    static uint32_t refilled_at = 0;
    if (!conn || conn->guard().queries_answered != 0) {
        return false;
    }
    const uint32_t ip = conn->remote_ip();
    if (internet && !wire::is_private_address(ip)) {
        return false;
    }
    const uint32_t now = frame_clock::get_time();
    const uint64_t refill = uint64_t{now - refilled_at} * kAnswersPerSecond / kMillisecondsPerSecond;
    if (refill > 0) {
        tokens = static_cast<uint32_t>(std::min<uint64_t>(kAnswerBurst, tokens + refill));
        refilled_at = now;
    }
    for (const Recent& entry : recent) {
        if (entry.ip == ip && entry.at != 0 && now - entry.at < kAddressGapMs) {
            return false;
        }
    }
    if (tokens == 0) {
        return false;
    }
    --tokens;
    core::at(recent, next_slot) = {.ip = ip, .at = now == 0 ? 1 : now};
    next_slot = (next_slot + 1) % kRecentAddresses;
    conn->guard().queries_answered = 1;
    return true;
}

} // namespace

// 0x0052DD40
int on_server_query_msg(net::InboundMsgCtx* context)
{
    PlayerSearch players;
    NewPlayerSearch new_players;
    if (context->body_size() != kServerQueryBodyBytes) {
        return kDone;
    }
    Hub* manager = manager_of(context);
    // NOT ORIGINAL (round FIX-LINK; the red team's RT-C-08): a 15-byte query gets a 227-byte answer, sent to the
    // query's source address - a reflector for forged sources. So: one answer per datagram (the original answered each
    // of the ~86 queries one datagram can hold), answers to one address and in all rationed (query_answer_allowed), and
    // in an internet session none to an address outside the local network (internet players browse through the
    // master server; the query is the LAN browser's and join-by-address's).
    if (!query_answer_allowed(context->sender_conn(), manager->in_internet_mode())) {
        return kDone;
    }
    const char* server_name = nullptr;
    manager->settings().get_online_settings()->fetch_setting(kServerName)->fetch_text(kUiString, &server_name, 1);
    // (the answer: gamenet_messages.h)
    util::ByteReader query(context->body(), context->body_size());
    ServerInfo info;
    std::array<char, kNameSize> name{};
    copy_name(name.data(), server_name);
    net::AppHost* server = manager->host();
    info.skill_level = static_cast<uint8_t>(manager->settings().get_difficulty_tier());
    info.num_players = static_cast<int8_t>(manager->roster().count_players());
    info.max_players = static_cast<int8_t>(manager->settings().get_player_limit());
    info.num_observers = static_cast<int8_t>(manager->count_observers());
    info.max_observers = static_cast<int8_t>(manager->settings().get_spectator_limit());
    info.max_players = std::max(info.max_players, info.num_players);
    info.max_observers = std::max(info.max_observers, info.num_observers);
    info.password = *manager->settings().fetch_secret() != '\0';
    info.in_game = get_game_type() != kNetLobby;
    info.host_mode = static_cast<uint8_t>(manager->get_hosting_role());
    info.logged_in = manager->in_internet_mode() && manager->managers().presence_service()->authenticated();
    copy_name(info.name.data(), name.data());
    // (NOT ORIGINAL: cut to their fields, terminated - the original's sprintf ran on into the next field)
    text::format_to(std::span(info.level).first(kServerInfoTextSize), "%s", manager->get_map_name(true));
    text::format_to(std::span(info.mode).first(kServerInfoTextSize), "%s", manager->get_game_type_name());
    // The players' names (not observers, unless 0x005434C0), then the new players' not among them yet.
    std::array<uint8_t, kServerInfoIdCount> ids = {};
    int id_count = 0;
    info.time = query.u32();
    // NOT ORIGINAL: no more than the message's 8 names (the original wrote on past them)
    int named = 0;
    for (PlayerRecord* player = start_roster_sweep(manager, &players, true); player;
         player = step_roster_sweep(manager, &players, true)) {
        if (is_observer(player) && (player->is_pending_observer() == 0)) {
            continue;
        }
        if (named >= kServerInfoPlayers) {
            break;
        }
        if (player_skater(player)) {
            core::at(ids, id_count++) = static_cast<uint8_t>(get_skater_id(player_skater(player)));
        }
        copy_name(core::at(info.players, named).data(), player_name(player));
        ++named;
    }
    for (const JoinerRecord* added = first_new_player(manager, &new_players); added && named < kServerInfoPlayers;
         added = next_new_player(manager, &new_players)) {
        const PlayerFlag flags = added->flag_bits();
        if (!core::any(flags & kPlayerCountedFlags) && core::any(flags & PlayerFlag::kObserver)) {
            continue;
        }
        bool known = false;
        for (int i = 0; i < id_count; ++i) {
            if (core::at(ids, i) == added->entity_key()) {
                known = true;
            }
        }
        if (known) {
            continue;
        }
        // NOT ORIGINAL: the name copied as text (the original used it as sprintf's format: a name with a % in it
        // read arguments that weren't there)
        copy_name(core::at(info.players, named).data(), added->label().data());
        ++named;
    }
    std::array<uint8_t, kServerInfoSize> bytes{};
    util::ByteWriter writer(bytes.data(), sizeof(bytes));
    write_server_info(writer, info);
    server->deliver_to({.msg_id_ = MessageId::kServerInfo, .size = static_cast<uint16_t>(writer.position())}, bytes.data(), {.ip = context->sender_conn()->remote_ip(), .port = context->sender_conn()->port_no()}, 0);
    return kContinue;
}

// 0x005301A0
int handle_host_options(net::InboundMsgCtx* context)
{
    Hub* manager = manager_of(context);
    auto* host = manager->roster().get_host_player(); // (the host's own player)
    if (!host || host->conn() != context->sender_conn()) {
        return kDone;
    }
    // (the messages: gamenet_messages.h - 0x60 the start request, 0x61 the kick request, 0x62 / 0x64 a name, 0x66 a
    // byte; NOT ORIGINAL: one too short for what it is read for is dropped - the original read past it)
    util::ByteReader reader(context->body(), context->body_size());
    // (the text / a field of the entry with that checksum in a global list)
    auto option_text = [manager](uint32_t list, uint32_t value) {
        return online::Hub::get_choice_name({.list = list, .choice = value});
    };
    auto option_field = [manager](uint32_t list, uint32_t value, uint32_t field) {
        return online::Hub::get_choice_integer({.list = list, .choice = value}, field);
    };
    switch (context->type_code()) {
    case MessageId::kStartRequest: {
        StartRequest request;
        if (!read_start_request(reader, &request)) {
            return kDone;
        }
        // The game's options, each a preference: its text and checksum.
        prefs::Preferences* prefs = manager->settings().get_online_settings();
        // (a preference set from the request: its name, the list its choices are in, the value chosen)
        struct PreferenceSet {
            uint32_t preference{};
            uint32_t list{};
            uint32_t value{};
            bool fireball = false;
        };
        auto set = [&](const PreferenceSet& choice) {
            const uint32_t preference = choice.preference;
            const uint32_t list = choice.list;
            const uint32_t value = choice.value;
            const bool fireball = choice.fireball;
            const script::StructPtr params = script::make_struct();
            const char* text = option_text(list, value);
            if (fireball) {
                option_field(list, value, kFireballLevel); // (looked up for nothing)
            }
            params->append_word(kUiString, script::QbValueKind::kString, text);
            params->add_component_of_type(kChecksum, script::QbValueKind::kName, value);
            prefs->change_setting(preference, params.get());
        };
        set({.preference = kGameType, .list = kNetGameTypeInfo, .value = request.game_type});            // game_type: net_game_type_info
        set({.preference = kSkillLevel, .list = kSkillLevelInfo, .value = request.skill_level});          // skill_level: skill_level_info
        set({.preference = kFireballDifficulty, .list = kFireballLevelInfo, .value = request.fireball_level, .fireball = true}); // fireball_difficulty: fireball_level_info
        set({.preference = kPlayerCollision, .list = kOnOffTypes, .value = request.player_collision});     // player_collision: on_off_types
        set({.preference = kFriendlyFire, .list = kOnOffTypes, .value = request.friendly_fire});        // friendly_fire: on_off_types
        set({.preference = kStopAtZero, .list = kBooleanTypes, .value = request.stop_at_zero});         // stop_at_zero: boolean_types
        set({.preference = kScoreReset, .list = kBooleanTypes, .value = request.score_reset});          // score_reset: boolean_types
        set({.preference = kCtfGameType, .list = kCtfType, .value = request.ctf_game_type});        // ctf_game_type: ctf_type
        set({.preference = kGoals, .list = kGoals, .value = request.goals});                // goals: goals
        set({.preference = kTeamGraffitiMode, .list = kTeamGraffitiMode, .value = request.team_graffiti_mode});   // team_graffiti_mode
        {                                                          // time_limit: time_limit_options, with its time
            const script::StructPtr params = script::make_struct();
            const char* text = option_text(kTimeLimitOptions, request.time_limit);
            const int time = option_field(0x834A7C01, request.time_limit, kTime);
            params->append_word(kUiString, script::QbValueKind::kString, text);
            params->add_component_of_type(kChecksum, script::QbValueKind::kName, request.time_limit);
            params->add_component_of_type(kTime, script::QbValueKind::kInteger, static_cast<uint32_t>(time));
            prefs->change_setting(kTimeLimit, params.get());
        }
        { // target_score: target_score_options, else capture_options, else time_limit_options (its time, in ms)
            const script::StructPtr params = script::make_struct();
            const char* text = option_text(kTargetScoreOptions, request.target_score);
            int score = option_field(kTargetScoreOptions, request.target_score, kScore);
            if (!text) {
                text = option_text(kCaptureOptions, request.target_score);
                score = option_field(kCaptureOptions, request.target_score, kScore);
                if (!text) {
                    text = option_text(kTimeLimitOptions, request.target_score);
                    score = option_field(kTimeLimitOptions, request.target_score, kTime) * kMillisecondsPerSecond;
                }
            }
            params->append_word(kUiString, script::QbValueKind::kString, text);
            params->add_component_of_type(kChecksum, script::QbValueKind::kName, request.target_score);
            if (score > 0) {
                params->add_component_of_type(kScore, script::QbValueKind::kInteger, static_cast<uint32_t>(score));
            }
            prefs->change_setting(kTargetScore, params.get());
        }
        get_run(kChosenStartGame);
        break;
    }
    case MessageId::kKickRequest: {
        // Kick (1) or ban the index'th player, whose name it must be.
        KickRequest request;
        if (!read_kick_request(reader, &request)) {
            return kDone;
        }
        PlayerSearch search;
        int index = 0;
        PlayerRecord* player = start_roster_sweep(manager, &search, true);
        for (; player; player = step_roster_sweep(manager, &search, true), ++index) {
            if (request.index == index) {
                break;
            }
        }
        if (!player) {
            return kDone;
        }
        if (_stricmp(request.name.data(), player_name(player)) != 0) {
            return kDone;
        }
        // NOT ORIGINAL (round FIX-LINK; the red team's RT-C-05 / -17): a first-come-first-served host kicks or bans
        // remote players only - never the server's own (its connection is local: evicting it took the server's game
        // down)
        if (!player->conn() || !player->conn()->is_off_machine()) {
            get_log("network: a kick request for the server's own player ignored");
            return kDone;
        }
        objects::Entity* skater = player_skater(player);
        const bool observer = is_observer(player);
        manager->evict_player(player, request.kick == 1 ? 3 : 4);
        if (!observer) {
            modules::Skate::drop_skater_from_roster(core::down_cast<objects::Rider>(skater));
        }
        break;
    }
    case MessageId::kChangeLevelRequest: {
        const uint32_t level = reader.u32();
        if (!reader.ok()) {
            return kDone;
        }
        // NOT ORIGINAL: a level not every player can play isn't changed to (TP-R14, level_gate.h)
        if (const std::string why = level_gate::session_refusal(level); !why.empty()) {
            get_log("online level gate: a player's change to level 0x%08X refused (%s)", level, why.c_str());
            break;
        }
        script::StructPtr params = script::make_struct();
        params->add_component_of_type(kLevel, script::QbValueKind::kName, level);
        params->put_name_key(checksums::Name{kChangeLevelFlag}, kChangeLevelFlag);
        params->put_name_key(checksums::Name{kShowWarning}, kShowWarning);
        get_run(kChangeLevel, params.get());
        params.reset();
        break;
    }
    case MessageId::kToggleGoalRequest: {
        const uint32_t goal = reader.u32();
        if (!reader.ok()) {
            return kDone;
        }
        objective_board()->flip_objective_pick(goal);
        break;
    }
    case MessageId::kEndGameRequest: {
        // End the game: everyone else told.
        PlayerSearch search;
        net::NetMessageInfo desc;
        net::AppHost* server = manager->host();
        get_run(kEndGameSelected);
        desc.set_ident(MessageId::kGameEnded);
        desc.set_queue(net::NetMessageInfo::kLaneOrdered);
        desc.set_group_id(MessageGroup::kGame);
        for (PlayerRecord* player = start_roster_sweep(manager, &search, true); player;
             player = step_roster_sweep(manager, &search, true)) {
            if (!is_own_player(player)) {
                server->put_on_outbox(player_handle(player), &desc);
            }
        }
        break;
    }
    case MessageId::kTeamCountRequest: {
        // The number of teams.
        const int teams = int{reader.i8()};
        if (!reader.ok()) {
            return kDone;
        }
        script::StructPtr count = script::make_struct();
        count->put_int(checksums::Name{0U}, teams);
        script::StructPtr params = script::make_struct();
        static const auto kTexts = std::to_array<const char*>({"None", nullptr, "2", "3", "4"});
        static const auto kTeams = std::to_array<uint32_t>({kTeamsNone, 0, kTeamsTwo, kTeamsThree, kTeamsFour});
        if (teams >= 0 && teams <= 4 && teams != 1) {
            params->append_word(kUiString, core::at(kTexts, teams));
            params->put_name_key(checksums::Name{kChecksum}, core::at(kTeams, teams));
        }
        manager->settings().get_online_settings()->change_setting(kTeamMode, params.get());
        params.reset();
        cfunc_set_num_teams(count.get(), script::Context());
        count.reset();
        break;
    }
    default: // (0x63: nothing)
        break;
    }
    return kContinue;
}

// 0x0052F4A0 is the level change's wait task (gamenet_tasks.cpp).

// 0x005311F0
int on_level_switch_msg(net::InboundMsgCtx* context)
{
    Hub* manager = manager_of(context);
    // (the message: gamenet_messages.h; NOT ORIGINAL: one too short is dropped)
    util::ByteReader reader(context->body(), context->body_size());
    LevelSwitch message;
    if (!read_level_switch(reader, &message)) {
        return kDone;
    }
    manager->script_queue().clear_queued_scripts();
    manager->set_match_ended(false);
    if (message.flag == 0U) {
        return kContinue;
    }
    auto* logic_tasks = (&assets::get_main_loop_manager()->logic_tasks());
    auto* change_task = manager->tasks().level_change_job().get();
    if (change_task->is_on_task_list()) {
        if (!manager->get_on_server()) {
            manager->set_level(message.level);
        }
        return kDone;
    }
    const uint32_t old_level = manager->level();
    manager->set_level(message.level);
    net_game_state().level_change_time() = frame_clock::get_time() + kLevelChangeDelay; // when to change
    if (manager->get_on_server()) {
        script::StructPtr params = script::make_struct();
        params->append_word(kUiString, script::QbValueKind::kString, manager->get_map_name(false));
        params->add_component_of_type(kChecksum, script::QbValueKind::kName, manager->level());
        manager->settings().get_online_settings()->change_setting(kLevel, params.get());
        params.reset();
        if (manager->level() == kLoadSk5edGameplay) {
            net_game_state().level_change_time() += kParkLevelChangeDelay;
        }
    } else if (old_level == kLoadSk5edGameplay && manager->level() != old_level) {
        park_editing::RailAuthoring::sole()->get_clear(); // the created park's rails gone
    }
    logic_tasks->queue_job(change_task);
    manager->build_net_notice(false, kChangingLevels, manager->get_map_name(true), nullptr, nullptr, nullptr, false,
                              kLevelChangeNoticeTime);
    get_run(kHideConsoleWindow);
    return kDone;
}

// 0x005313C0
int handle_start_game(net::InboundMsgCtx* context)
{
    PlayerSearch search;
    memory::Hub* memory = memory::Hub::get_pull();
    auto* skate = get_skate();
    memory->enter_heap_scope(memory->skater_info_heap());
    Hub* manager = manager_of(context);
    // (the message: gamenet_messages.h; NOT ORIGINAL: one too short is read as zeros past its end - the original read
    // on past it)
    util::ByteReader reader(context->body(), context->body_size());
    StartGame start;
    read_start_game(reader, &start);
    manager->set_start_info_words(start.start_points.data());
    manager->set_crown_start(int{start.crown_start_slot}); // the crown's spawn point
    manager->set_awaiting_start(false);
    for (PlayerRecord* player = start_roster_sweep(manager, &search, false); player;
         player = step_roster_sweep(manager, &search, false)) {
        if (!is_own_player(player)) {
            core::down_cast<objects::Rider>(player_skater(player))->conceal_skater();
            core::down_cast<objects::Rider>(player_skater(player))->reset_27c();
        }
    }
    get_game_mode()->apply_match_style(start.game_type);
    static_cast<goals::GoalManager*>(static_cast<modules::Skate*>(skate)->get_objective_board())
        ->disengage_every_objective(false);
    script::Array* types = script::fetch_list(manager->in_net_game() ? kNetGameTypeInfo : kMpGameTypeInfo);
    // The victory conditions.
    script::StructPtr victory = script::make_struct();
    if (start.time_limit == 0 && start.game_type != kNetGoalAttack) {
        victory->add_component_of_type(kDefaultTimeLimit, script::QbValueKind::kInteger, 0);
        if (start.game_type != kFirefight && start.game_type != kNetFirefight) {
            gsl::owner<script::Array*> conditions = script::new_array();
            script::duplicate_array(conditions, script::fetch_list(kTargetScoreArray));
            auto* condition = conditions->struct_at(0);
            condition->add_component_of_type(kScore, script::QbValueKind::kInteger, start.target_score);
            victory->append_array_value(kVictoryConditions, conditions);
        }
    } else {
        victory->add_component_of_type(kDefaultTimeLimit, script::QbValueKind::kInteger, start.time_limit);
        if (start.game_type == kNetCtf) {
            gsl::owner<script::Array*> conditions = script::new_array();
            script::duplicate_array(conditions, script::fetch_list(kHighestScoreArray));
            victory->append_array_value(kVictoryConditions, conditions);
        }
    }
    victory->add_component_of_type(kFireballLevel, script::QbValueKind::kInteger, start.fireball_level);
    victory->add_component_of_type(kStopAtZero, script::QbValueKind::kInteger, static_cast<uint32_t>(start.stop_at_zero));
    victory->add_component_of_type(kShouldResetScores, script::QbValueKind::kInteger,
                                   static_cast<uint32_t>(start.reset_scores));
    static_cast<modules::Skate*>(skate)->set_unknown370(static_cast<int>(start.time_limit));
    get_game_mode()->force_match_settings(victory.get());
    get_game_mode()->set_num_teams(static_cast<int>(start.teams));
    get_game_mode()->set_goals_mode(start.goals);
    get_game_mode()->set_team_graffiti_mode(start.team_graffiti_mode);
    victory.reset();
    get_run(kStartingNewNetGame);
    static_cast<modules::Skate*>(skate)->launch_game();
    manager->roster().clear_roster();
    manager->set_match_being_set_up(false);
    manager->set_cheating_noted(false);
    manager->set_final_scores_received(false);
    manager->set_last_leader(nullptr);
    // The last leading team (+0x1D4) none: the original calls the setter folded at 0x005430D0 (PlayerRecord's
    // set_ready_query_owed, the same offset) on the manager.
    manager->set_last_leading_team(-1);
    manager->set_game_id(start.game_id);
    if (start.game_type == kNetGoalAttack) {
        get_run(kInitSelectedGoals);
    }
    manager->set_match_ended(false);
    // Every player's flags and score reset.
    for (PlayerRecord* player = start_roster_sweep(manager, &search, true); player;
         player = step_roster_sweep(manager, &search, true)) {
        player->clear_flags();
        player->clear_last_hit_time();
        if (objects::Entity* skater = player_skater(player)) {
            auto* score = core::down_cast<objects::RiderPointKeeper>(
                core::down_cast<objects::GameEntity>(skater)->fetch_module(kSkaterScore)); // its score component
            if (score->points_held()) {
                score->points_held()->get_reset();
            }
        }
    }
    if (PlayerRecord* king = is_crown_rule_active(manager)) {
        king->give_crown(false);
    }
    // The mode's goal script. (The original reads each type's checksum into its argument's slot, holding the type
    // info array at first: a type without one compares that - or the previous type's checksum.)
    uint32_t checksum = 0; // (missing: 0 - the original read an argument's stack slot, an address no name has)
    for (int i = 0; i < ints::as_signed(types->extent()); ++i) {
        auto* type = types->struct_at(static_cast<uint32_t>(i));
        type->read_hash_value(kChecksum, &checksum, 1);
        if (checksum != start.game_type) {
            continue;
        }
        script::StructPtr params = script::make_struct();
        params->put_int(checksums::Name{kTime}, static_cast<int>(start.time_limit));
        params->put_int(checksums::Name{kScore}, static_cast<int>(start.target_score));
        params->put_int(checksums::Name{kUnlimitedTime}, start.time_limit == 0 ? 1 : 0);
        // (with no goal_script the original runs whatever its local held: the skate module's address)
        uint32_t script = 0; // (missing: 0 - the original read an argument's stack slot, an address no name has)
        type->read_hash_value(kGoalScript, &script, 1);
        get_run(script, params.get());
        params.reset();
        break;
    }
    memory::Hub::get_pull()->leave_heap_scope();
    return kContinue;
}

namespace {

// The session brief's game: none once the match has ended, else its type, time, target and (scavenger hunt,
// elimiskate) which of its goals runs.
void fill_brief_game(Hub* manager, SessionBrief& info)
{
    if (manager->has_match_ended()) {
        info.game_type = kNetLobby;
        info.time_left = 0;
        info.time_limit = 0;
        info.target_score = 0;
    } else {
        info.game_type = get_game_type();
        info.time_left = get_game_mode()->get_goal_time_left() / kMillisecondsPerSecond;
        info.time_limit = get_game_mode()->get_time_limit();
        info.target_score = static_cast<uint32_t>(manager->settings().get_online_settings()->get_setting_value(
            {.preference = kTargetScore, .field = kScore}));
        if (get_game_type() == kNetScavengerHunt || get_game_type() == kNetElimiskate) {
            const bool scavenger = get_game_type() == kNetScavengerHunt;
            auto* goals = objective_board();
            if (goal_running(get_goal(goals, scavenger ? kScavenger : kElimiskate))) {
                info.variant = 0;
            } else if (goal_running(get_goal(goals, scavenger ? kScavengerInterval : kElimiskateInterval))) {
                info.variant = 1;
            } else if (goal_running(get_goal(goals, scavenger ? kScavengerCollect : kElimiskateBreak))) {
                info.variant = 2;
            }
        }
    }
}

// The scripts spawned so far sent to the joining player.
void send_queued_scripts(Hub* manager, net::AppHost* server, net::NetMessageInfo& desc, PlayerRecord* player)
{
    // The scripts spawned so far (the list at +0x144): 0x49 each.
    auto* node = manager->script_queue().queued_scripts().next(); // (the queued scripts' first node)
    node = node->data() == memory::ListNode::head_marker() ? nullptr : node;
    for (auto* item = node ? static_cast<PendingScriptItem*>(node->data()) : nullptr; item;) {
        desc = net::NetMessageInfo();
        online::SpawnScript queued; // (not permanent: the joiner runs it once)
        queued.name = item->own_script();
        queued.object_id = item->entity_key();
        queued.node = item->list_link();
        std::array<uint8_t, kSpawnScriptSize> spawned{};
        util::ByteWriter spawned_writer(spawned.data(), sizeof(spawned));
        write_spawn_script(spawned_writer, queued);
        desc.set_content(spawned.data());
        desc.set_byte_count(sizeof(spawned));
        desc.set_ident(MessageId::kSpawnScript);
        desc.set_queue(net::NetMessageInfo::kLaneOrdered);
        desc.set_group_id(MessageGroup::kGame);
        server->put_on_outbox(player_handle(player), &desc);
        node = node->next()->data() == memory::ListNode::head_marker() ? nullptr : node->next();
        if (!node) {
            break;
        }
        item = static_cast<PendingScriptItem*>(node->data());
    }
}

} // namespace

// 0x00532460
int handle_send_game_state(net::InboundMsgCtx* context)
{
    const net::Hub* net = net::Hub::sole();
    auto* skate = get_skate();
    Hub* manager = manager_of(context);
    PlayerRecord* player = find_player_by_sender(manager, context->sender_conn());
    if (!player || core::any(player->flag_bits() & PlayerFlag::kToldGameState)) {
        return kContinue;
    }
    net::NetMessageInfo desc;
    frame_clock::get_time();    // (not used)
    player->flag_bits() |= PlayerFlag::kToldGameState; // told
    // (the message: gamenet_messages.h)
    SessionBrief info;
    info.max_players = static_cast<uint8_t>(manager->settings().get_player_limit());
    info.round = get_game_mode()->get_round();
    info.variant = 0;
    net::AppHost* server = manager->host();
    if (is_own_player(player)) {
        manager->set_ready_state(true); // (ready to play)
    } else {
        fill_brief_game(manager, info);
        info.game_id = manager->get_game_id();
        info.level = manager->fetch_stage();
        info.teams = get_game_mode()->current_num_teams();
        info.goals = manager->get_goals_preference();
        info.team_graffiti_mode = manager->get_team_graffiti_mode();
        info.pro_option_bits = static_cast<uint8_t>(manager->script_flag_bits());
        info.crown_start_slot = static_cast<uint8_t>(manager->crown_start());
        static_assert(sizeof(info.start_points) == sizeof(manager->start_points()));
        std::memcpy(info.start_points.data(), manager->start_points().data(), sizeof(info.start_points));
        info.not_lan = net->get_net_link_kind() != 1;
        std::array<uint8_t, kSessionBriefSize> bytes{};
        util::ByteWriter writer(bytes.data(), sizeof(bytes));
        write_session_brief(writer, info);
        desc.set_content(bytes.data());
        desc.set_byte_count(static_cast<uint16_t>(writer.position()));
        desc.set_ident(MessageId::kSessionBrief);
        desc.set_queue(net::NetMessageInfo::kLaneOrdered);
        desc.set_group_id(MessageGroup::kGame);
        server->put_on_outbox(player_handle(player), &desc);
        if (online::Hub::has_created_goals()) {
            manager->created_goals().prepare_created_goals(manager->fetch_stage());
            void* goals = manager->created_goals().get_created_goals_message();
            auto size = static_cast<uint16_t>(manager->created_goals().get_created_goals_size());
            server->send_bulk_message(player_handle(player), {.msg_id_ = MessageId::kGoalsData, .size = size}, goals, "goals data", MessageGroup::kGame,
                                      false, true);
        }
        send_queued_scripts(manager, server, desc, player);
        if (!is_own_player(player)) {
            static_cast<modules::Skate*>(skate)->send_cheats(player);
        }
        if (is_observer(player) && get_game_type() == kNetGraffiti) {
            // An observer of graffiti: the trick objects' state.
            desc = net::NetMessageInfo();
            constexpr size_t kBufferSize = 0x1100;
            static std::array<uint8_t, kBufferSize> buffer; // (the original's is on its stack)
            const int size = objects::trick_spot_hub()->write_graffiti_state(buffer);
            server->send_bulk_message(player_handle(player), {.msg_id_ = MessageId::kGraffitiColors, .size = static_cast<uint16_t>(size)}, buffer.data(),
                                      "TrickObj Buffer", MessageGroup::kGame, true, false);
        }
        // The goals chosen (goal attack): a byte, then the selected goals' names, then 0.
        desc = net::NetMessageInfo();
        auto* goals = objective_board();
        constexpr size_t kSelectedSize = 0x1000;
        static std::array<uint8_t, kSelectedSize> selected;
        core::at(selected, 0) = 0;
        size_t out = 1;
        const int count = goals->goals().num(); // (its first word, read by the getter folded at 0x00469490)
        for (int i = 0; i < count; ++i) {
            goals::Objective* goal = goals->get_objective_at(i);
            if (goal->is_picked()) {
                uint32_t name = goal->get_objective_key();
                std::memcpy(std::span<uint8_t>(selected).subspan(out, 4).data(), &name, 4);
                out += 4;
            }
        }
        std::memset(std::span<uint8_t>(selected).subspan(out, 4).data(), 0, 4);
        desc.set_content(selected.data());
        desc.set_ident(MessageId::kSelectedGoals);
        desc.set_byte_count(static_cast<uint16_t>(out + 4));
        desc.set_queue(net::NetMessageInfo::kLaneOrdered);
        desc.set_group_id(MessageGroup::kGame);
        server->put_on_outbox(player_handle(player), &desc);
        if (const PlayerRecord* king = is_crown_rule_active(manager)) {
            desc = net::NetMessageInfo();
            auto id = static_cast<uint8_t>(get_skater_id(player_skater(king)));
            desc.set_content(&id);
            desc.set_byte_count(1);
            desc.set_ident(MessageId::kKing);
            desc.set_queue(net::NetMessageInfo::kLaneOrdered);
            desc.set_group_id(MessageGroup::kGame);
            server->put_on_outbox(player_handle(player), &desc);
        }
    }
    // The end of the game's state (0x42).
    net::NetMessageInfo done;
    done.set_ident(MessageId::kGameStateSent);
    done.set_queue(net::NetMessageInfo::kLaneOrdered);
    done.set_group_id(MessageGroup::kGame);
    server->put_on_outbox(player_handle(player), &done);
    if (manager->in_net_game()) {
        manager->send_faces_to(player);
        manager->send_tag_textures_to(player);
    }
    return kContinue;
}

} // namespace online
