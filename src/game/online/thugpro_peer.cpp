// NOT ORIGINAL - the THUGPRO peer mode (see thugpro_peer.h). Approach and layouts from Morten1337's thugpro_proxy and
// thugpro scripts (used with his permission; rewritten in this project's terms, nothing copied).

#include "game/online/thugpro_peer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <array>
#include <span>

#include "base/core/checksums.h"
#include "engine/gfx/screen.h"
#include "engine/gfx/tod_manager.h"
#include "game/online/chat.h"
#include "game/online/gamenet_manager.h"
#include "engine/net/net_app.h"
#include "engine/net/net_dispatcher.h"
#include "game/online/online_identity.h"
#include "game/online/remote_flags.h"
#include "game/skate/career_cfuncs.h"
#include "game/skate/game_mode.h"
#include "engine/script/nodes.h"
#include "engine/objects/object_cfuncs.h"
#include "game/commands/game_cfuncs.h"
#include "game/commands/world_cfuncs.h"
#include <vector>
#include "wire/play_messages.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/skate/skate_net.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "engine/gfx/engine_glue.h"
#include "game/skate/skate_module.h"
#include "engine/script/fwd.h"
#include "engine/script/context.h"
#include "engine/script/cell.h"
#include "game/online/fwd.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/rig.h"
#include "game/online/server_list.h"
#include "game/online/score_list.h"
#include "game/online/buddy_man.h"
#include "game/online/stats_man.h"
#include "engine/gfx/weather.h"
#include "wire/gamenet_messages.h"
#include "formats/byte_stream.h"
#include "base/core/parse_number.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "base/core/field_reader.h"
#include "base/core/no_destroy.h"
#include "game/online/net_game_state.h"
#include "wire/message_ids.h"

namespace script {
class Struct;
class Script;
} // namespace script
namespace commands {
bool cfunc_create(script::Struct* params, script::Context context); // 0x005A4FF0 (node_object_cfuncs.cpp)
bool cfunc_kill(script::Struct* params, script::Context context);   // 0x005A5030
} // namespace commands

namespace online::thugpro {

namespace {
constexpr int kHexBase = 16;
constexpr unsigned kFlagsByteMask = 0xFF;
constexpr unsigned kFlagsByteShift = 8;
constexpr int kLevelOptionCount = 8;
constexpr int kProSetCount = 8;
constexpr float kRainRate = 16.0F;
constexpr float kSnowRate = 5.0F;

// Names.
constexpr uint32_t kOn = 0xF649D637;                // on
constexpr uint32_t kOff = 0xD443A2BC;               // off
constexpr uint32_t kLevel = 0x651533EC;             // level
constexpr uint32_t kPrefix = 0x6C4E7971;            // prefix
constexpr uint32_t kName = 0xA1DC81F9;              // name
constexpr uint32_t kFlag = 0x2E0B1465;              // flag
constexpr uint32_t kGraffMode = 0x9C11209D;         // GraffMode (the overlay's tag-scoring global)
constexpr uint32_t kTagScoringFlag = 0xAEBBAE47;    // FLAG_TOGGLE_GRAFF_MODE
constexpr uint32_t kClientToggleCheat = 0x3CF9E86D; // client_toggle_cheat
constexpr uint32_t kNullScript = 0x0F7E902C;        // NullScript (checked at run time: none, no pro sets)
constexpr uint32_t kSkater = 0x5B8AB877;            // Skater (the local skater)
constexpr uint32_t kLoadMainMenu = 0xE92ECAFE;      // load_mainmenu (the skate shop)
constexpr uint32_t kLoadSk5ed = 0xE8B4B836;         // load_sk5ed (the park editor)
constexpr uint32_t kLoadSk5edGameplay = 0xB664035D; // load_sk5ed_gameplay (a created park)
constexpr uint32_t kWeatherRain = 0x48AD7552;       // rain
constexpr uint32_t kWeatherSnow = 0xC97C5A4C;       // snow (and clear 0x1A4E0EF9 - or anything else: none)

constexpr int kHandleBroadcast = 0xFF;
constexpr int kSettleFrames = 30; // frames with the level up before the options are applied

int& override()
{
    static int override{-1};
    return override;
}

bool read_peer_mode()
{
    if (_stricmp(net::get_game_name(), "thugpro") == 0) {
        return true;
    }
    return build_info::fetch_flag("online", "thugpro_peer", false);
}

uint32_t read_machine_id()
{
    constexpr size_t kTextSize = 32;
    std::array<char, kTextSize> text{};
    build_info::fetch_text("online", "thugpro_machine_id", "", text.data(), sizeof(text));
    auto id = static_cast<uint32_t>(std::strtoul(text.data(), nullptr, kHexBase));
    std::random_device random;
    while (id == 0) {
        id = static_cast<uint32_t>(random());
    }
    return id;
}

// A string into a field: cut to fit, NUL-ended; the rest of the field left as it is (strncpy_s would fill it
// with 0xFE in a debug build - on the wire).
void copy_field(char* out, size_t size, const char* in)
{
    const size_t length = in ? strnlen(in, size - 1) : 0;
    if (length != 0U) {
        std::memcpy(out, in, length);
    }
    core::at(std::span<char>(out, size), length) = '\0';
}

// --- THUGPRO's level lists (register TP-R4) ---

// THUGPRO's THPS4 levels (its Levels.q `Game = THPS4`) and THUG1's New York: where its pro-set flags count
// (gameflow: LEVEL_ORIGINAL_GAME = THPS4 or LevelIs Load_NY).
constexpr auto kProSetLevels = std::to_array<const char*>({
    "Load_practice", "Load_sch", "Load_alc", "Load_sf2", "Load_kon", "Load_lon",
    "Load_jnk",      "Load_zoo", "Load_cnv", "Load_hof", "Load_NY",
});

// THUGPRO's toggle_*_params: the pro sets' node prefixes (PROSET1..7, then the competition's geometry).
struct ProSetPrefixes {
    const char* geo;
    const char* trg;
    const char* trg2; // (G_COMP only)
    const char* geo_not_;
    const char* trg_not_;
};
constexpr std::array<ProSetPrefixes, 8> kProSets = {{
    {.geo = "Proset1", .trg = "TRG_Proset1", .trg2 = nullptr, .geo_not_ = "PROSET1NOT", .trg_not_ = "TRG_PROSET1NOT"},
    {.geo = "Proset2", .trg = "TRG_Proset2", .trg2 = nullptr, .geo_not_ = "PROSET2NOT", .trg_not_ = "TRG_PROSET2NOT"},
    {.geo = "Proset3", .trg = "TRG_Proset3", .trg2 = nullptr, .geo_not_ = "PROSET3NOT", .trg_not_ = "TRG_PROSET3NOT"},
    {.geo = "Proset4", .trg = "TRG_Proset4", .trg2 = nullptr, .geo_not_ = "PROSET4NOT", .trg_not_ = "TRG_PROSET4NOT"},
    {.geo = "Proset5", .trg = "TRG_Proset5", .trg2 = nullptr, .geo_not_ = "PROSET5NOT", .trg_not_ = "TRG_PROSET5NOT"},
    {.geo = "Proset6", .trg = "TRG_Proset6", .trg2 = nullptr, .geo_not_ = "PROSET6NOT", .trg_not_ = "TRG_PROSET6NOT"},
    {.geo = "Proset7", .trg = "TRG_Proset7", .trg2 = nullptr, .geo_not_ = "PROSET7NOT", .trg_not_ = "TRG_PROSET7NOT"},
    {.geo = "G_COMP", .trg = "TRG_G_COMP", .trg2 = "TRG_COMP", .geo_not_ = "G_COMPNOT", .trg_not_ = "TRG_G_COMPNOT"},
}};

} // namespace

bool peer_mode()
{
    if (override() >= 0) {
        return override() != 0;
    }
    static const bool kPeerMode = read_peer_mode();
    return kPeerMode;
}

void set_peer_mode_override(int mode) { override() = mode; }

uint32_t get_machine_id()
{
    static const uint32_t kMachineId = read_machine_id();
    return kMachineId;
}

// --- Layouts ---

uint32_t encode_chat(std::span<uint8_t, kChatMessageSize> out, ChatSender sender, const char* name,
                     const char* text)
{
    const auto machine_id = sender.machine_id_;
    const auto obj_id = sender.obj_id_;
    ChatMessage message;
    message.machine_id_ = machine_id;
    message.obj_id_ = obj_id;
    copy_field(message.name.data(), sizeof(message.name), name);
    copy_field(message.text.data(), sizeof(message.text), text);
    util::ByteWriter writer(out);
    write_chat_message(writer, message);
    return static_cast<uint32_t>(writer.position());
}

bool decode_chat(const uint8_t* data, uint32_t length, bool thugpro, ChatLine* out)
{
    // THUGPRO: id, object, name, text - at most its 149 bytes (so text <= 127). THUG2: object, name, text - at most
    // its 0x94 bytes (text <= 130). The text ends inside the message (so the message is longer than its header), the
    // name inside its field.
    if (!data) {
        return false;
    }
    util::ByteReader reader(data, length);
    std::memset(out, 0, sizeof(*out));
    if (thugpro) {
        ChatMessage message;
        if (!read_chat_message(reader, &message)) {
            return false;
        }
        out->machine_id_ = message.machine_id_;
        out->obj_id_ = message.obj_id_;
        std::memcpy(out->name.data(), message.name.data(), sizeof(out->name));
        std::memcpy(out->text.data(), message.text.data(), sizeof(message.text));
        return true;
    }
    if (length <= online::kChatHeaderSize || length > online::kChatSize) {
        return false;
    }
    Chat message;
    if (!read_chat(reader, &message) || std::strlen(message.name.data()) >= static_cast<size_t>(kNameSize) ||
        (reader.remaining() == 0 && core::at(std::span<const uint8_t>(data, length), length - 1) != 0)) {
        return false;
    }
    out->obj_id_ = message.color;
    std::memcpy(out->name.data(), message.name.data(), sizeof(out->name));
    std::memcpy(out->text.data(), message.text.data(), sizeof(out->text) - 1);
    return true;
}

uint8_t get_level_options(const HostListing& info) { return static_cast<uint8_t>(info.flags & kFlagsByteMask); }
uint8_t get_pro_sets(const HostListing& info) { return static_cast<uint8_t>((info.flags >> kFlagsByteShift) & kFlagsByteMask); }
uint64_t make_flags(uint8_t level_options, uint8_t pro_sets)
{
    return static_cast<uint64_t>(level_options) | (static_cast<uint64_t>(pro_sets) << kFlagsByteShift);
}

bool decode_server_info(const uint8_t* data, uint32_t length, HostListing* out)
{
    if (!data) {
        return false;
    }
    util::ByteReader reader(data, length);
    return read_server_info(reader, out);
}

const char* change_level_name(uint32_t level, const char* list_name)
{
    switch (level) {
    case kLoadMainMenu:
        return "Skateshop\n";
    case kLoadSk5ed:
        return "Park Editor\n";
    case kLoadSk5edGameplay:
        return "Custom Park\n";
    default:
        return list_name ? list_name : "Unknown\n";
    }
}

void extend_change_level(const LevelSwitch& level, const char* name, std::span<uint8_t, kChangeLevelThugproSize> out)
{
    util::ByteWriter writer(out);
    write_change_level(writer, level, name);
}

// --- Effects ---

bool is_time_of_day(uint32_t state) { return gfx::next_tod_state(state) != 0; }

bool pro_set_level(uint32_t level_load)
{
    return std::ranges::any_of(kProSetLevels,
                               [&](const char* load) { return checksums::hash_from_text(load) == level_load; });
}

void apply_pro_set(int index, bool on, uint32_t level_load, Effects& effects)
{
    // THUGPRO's toggle_geo_nomenu (its KillAllTextureSplats first left out: decals only).
    const ProSetPrefixes& prefixes = core::at(kProSets, index);
    effects.kill_prefix(prefixes.geo);
    effects.kill_prefix(prefixes.trg);
    if (prefixes.trg2) {
        effects.kill_prefix(prefixes.trg2);
    }
    effects.kill_prefix(prefixes.geo_not_);
    effects.kill_prefix(prefixes.trg_not_);
    effects.create_prefix(prefixes.geo_not_);
    effects.create_prefix(prefixes.trg_not_);
    if (!on) {
        return;
    }
    effects.create_prefix(prefixes.geo);
    effects.create_prefix(prefixes.trg);
    if (prefixes.trg2) {
        effects.create_prefix(prefixes.trg2);
    }
    effects.kill_prefix(prefixes.geo_not_);
    effects.kill_prefix(prefixes.trg_not_);
    effects.kill_prefix("TRG_G_COMP_Spectator");
    if (level_load == checksums::hash_from_text("Load_sch")) {
        effects.kill_name(checksums::hash_from_text("G_COMP_Ramp04"));
    }
}

void apply_level_flags(uint8_t options, uint8_t sets, const char* level_prefix, uint32_t level_load, Effects& effects)
{
    // THUGPRO's level start (its GameFlow, every level but the main menu): HandleProtrickObjects in its THPS4 levels
    // and New York - every pro set toggled by its flag -, then HandleLevelOptionObjects - every
    // <level>_LEVEL_CHANGE_0n that exists run `on` or `off` by its flag. An option not set is run `off`: the toggle's
    // off branch is the level's state in a network game (NJ_LEVEL_CHANGE_02 off kills the Proset1 quarter pipe its
    // setup made).
    if (pro_set_level(level_load)) {
        for (int i = 0; i < kProSetCount; ++i) {
            apply_pro_set(i, ((sets >> i) & 1) != 0, level_load, effects);
        }
    }
    if (level_prefix && (*level_prefix != '\0')) {
        for (int option = 1; option <= kLevelOptionCount; ++option) {
            constexpr size_t kNameSize = 96;
            std::array<char, kNameSize> name{};
            text::format_to(name, "%s_LEVEL_CHANGE_0%d", level_prefix, option);
            effects.launch_script(checksums::hash_from_text(name.data()), (options & (1 << (option - 1))) != 0);
        }
    }
}

void apply_server_info(const HostListing& info, const char* level_prefix, uint32_t level_load, Effects& effects)
{
    effects.set_time_of_day(info.time_of_day_);
    effects.set_weather(info.weather);
    apply_level_flags(get_level_options(info), get_pro_sets(info), level_prefix, level_load, effects);
}

namespace {

// A node command (Kill, Create, AppendNodeParams, CreateFromStructure...) with `params`, run from a spawned NullScript
// (Kill reads its script's object for some classes: it needs a real script); its result (false: no NullScript).
bool run_node_command(script::NativeFunction command, script::Struct* params)
{
    if (!script::script_exists(kNullScript)) {
        get_log("thugpro: no NullScript - level objects not changed");
        return false;
    }
    script::Script* script = script::spawn_script(kNullScript, nullptr, {.node = -1});
    if (!script) {
        return false;
    }
    const bool result = command(params, script::Context(script));
    script::kill_spawned_script(script);
    return result;
}

// The game's side of the effects.
class GameEffects final : public Effects {
public:
    void set_time_of_day(uint32_t state) override
    {
        if (!is_time_of_day(state)) {
            state = gfx::kAfternoon; // (THUGPRO's thugpro_change_time_of_day: anything else is afternoon)
        }
        gfx::CtodManager* manager = gfx::tod_manager();
        if (!manager || !manager->can_set_tod_instant(state)) {
            get_log("thugpro: time of day %08X not set (no time-of-day states in this level)", state);
            return;
        }
        if (manager->current_state() == state) {
            return;
        }
        manager->set_tod_instant(state);
    }
    void set_weather(uint32_t weather) override
    {
        // THUGPRO's set_current_weather_values: THUG2's rain / snow (the weather object 0x006FA7C8: +0x10 the
        // rain's rate, +0x40 the snow's, +0x58 rain (1) or snow (0)). "default" leaves the level's own weather
        // (THUGPRO clears it: it has its own per-level weather settings - ours are THUG2's).
        if (weather == kWeatherDefault) {
            return;
        }
        render::WeatherSystem* object = render::weather();
        if (!object) {
            return;
        }
        float& rain_rate = object->rain_rate();
        float& snow_rate = object->snow_rate();
        bool& rain = object->rain_on();
        if (weather == kWeatherRain) {
            rain = true;
            rain_rate = kRainRate;
            snow_rate = 0.0F;
        } else if (weather == kWeatherSnow) {
            rain = false;
            snow_rate = kSnowRate;
            rain_rate = 0.0F;
        } else { // clear, or anything else
            rain_rate = 0.0F;
            snow_rate = 0.0F;
        }
    }
    bool launch_script(uint32_t script, bool on) override
    {
        if (!script::script_exists(script)) {
            return false;
        }
        gsl::owner<script::Struct*> params = new_params();
        params->put_name_key(checksums::Name{0U}, on ? kOn : kOff);
        script::launch_script(script, params, nullptr, false, nullptr);
        delete_params(params);
        return true;
    }
    void kill_prefix(const char* prefix) override
    {
        object_command(&commands::cfunc_kill, kPrefix, prefix, 0);
    }
    void create_prefix(const char* prefix) override
    {
        object_command(&commands::cfunc_create, kPrefix, prefix, 0);
    }
    void kill_name(uint32_t name) override
    {
        object_command(&commands::cfunc_kill, kName, nullptr, name);
    }

private:
    static gsl::owner<script::Struct*> new_params() { return script::new_struct(); }
    static void delete_params(script::Struct* params)
    {
        if (!params) {
            return;
        }
        params->get_clear();
        script::delete_struct(params);
    }
    // The script commands Kill (0x005A5030) and Create (0x005A4FF0) - prefix= or name= (run_node_command).
    static void object_command(script::NativeFunction command, uint32_t key, const char* text, uint32_t checksum)
    {
        gsl::owner<script::Struct*> params = new_params();
        if (text) {
            params->append_word(key, text);
        } else {
            params->put_name_key(checksums::Name{key}, checksum);
        }
        run_node_command(command, params);
        delete_params(params);
    }
};

// The level structure being played: its `level` (the skate module's +0x380: the structure's name).
const char* current_level_prefix()
{
    auto* skate = modules::Skate::sole();
    if (!skate) {
        return nullptr;
    }
    script::Struct* structure = script::read_sub_struct(modules::Skate::sole()->level_params());
    const char* prefix = nullptr;
    if (!structure || !structure->fetch_text(kLevel, &prefix, 0)) {
        return nullptr;
    }
    return prefix;
}

// The network game's level and, on a client of a THUGPRO host, the received options.
struct Session {
    bool have = false;    // server info (or an update) received
    bool applied = false; // the level's flags (or the received options) applied since the level's last load
    bool changes_run = false; // the level's <level>_LevelChanges run since its last load or reset (once: run_level_changes)
    HostListing info = {.time_of_day_ = gfx::kAfternoon, .weather = kWeatherDefault, .flags = 0};
    uint32_t level = 0; // the network level (load script) and the skater it was applied with
    void* skater = nullptr;
    int settle = 0; // frames the level has been up
    modules::StageCounts seen; // the skate module's stage counts at the last frame (a load / reset since: they differ)
};
Session& session()
{
    static core::NoDestroy<Session> session;
    return session.get();
}

// The host's options (the chat commands): sent in server info.
struct HostOptions {
    uint32_t weather = kWeatherDefault;
    uint8_t level_options_ = 0;
    uint8_t pro_sets_ = 0;
};
HostOptions& host()
{
    static core::NoDestroy<HostOptions> host;
    return host.get();
}



bool level_up() { return session().settle >= kSettleFrames; }

void run_level_changes(const char* prefix, uint8_t options, uint8_t sets);

// THUGPRO's start after the level's flags: its level changes, once a load or reset.
void run_level_changes_once(const char* prefix, uint8_t options, uint8_t sets)
{
    if (!session().changes_run) {
        session().changes_run = true;
        run_level_changes(prefix, options, sets);
    }
}

void apply_session()
{
    GameEffects effects;
    const char* prefix = current_level_prefix();
    const HostListing& info = session().info;
    get_log("thugpro: host options applied in %s: time of day %08X, weather %08X, level options %02X, pro sets %02X",
            prefix ? prefix : "(no level structure)", info.time_of_day_, info.weather, get_level_options(info),
            get_pro_sets(info));
    apply_server_info(info, prefix, online::online_hub()->level(), effects);
    run_level_changes_once(prefix, get_level_options(info), get_pro_sets(info));
    session().applied = true;
}

// A network level's start with no host options received (we host, or the host is not THUGPRO's): the level's flags
// as THUGPRO's start runs them - our own options as host in this mode (all off after a load: reset_host_flags),
// else all off.
void apply_level_start(bool hosting)
{
    GameEffects effects;
    const char* prefix = current_level_prefix();
    const uint8_t options = hosting ? host().level_options_ : 0;
    const uint8_t sets = hosting ? host().pro_sets_ : 0;
    get_log("thugpro: level start in %s: level options %02X, pro sets %02X", prefix ? prefix : "(no level structure)",
            options, sets);
    apply_level_flags(options, sets, prefix, online::online_hub()->level(), effects);
    run_level_changes_once(prefix, options, sets);
    session().applied = true;
}

uint32_t get_word(net::InboundMsgCtx* context)
{
    util::ByteReader reader(context->body(), context->body_size());
    const uint32_t value = reader.u32();
    return reader.ok() ? value : 0;
}

// Server info for `app`'s connection `handle`, before THUG2's start info.
void queue_server_info(net::AppHost* app, int handle)
{
    const HostListing info = host_server_info();
    std::array<uint8_t, kServerInfoSize> bytes{};
    util::ByteWriter writer(bytes.data(), sizeof(bytes));
    write_server_info(writer, info);
    net::NetMessageInfo desc;
    desc.set_ident(kThugproServerInfo);
    desc.set_byte_count(sizeof(bytes));
    desc.set_content(bytes.data());
    desc.set_rank(net::NetMessageInfo::kHighestRank);
    desc.set_queue(net::NetMessageInfo::kLanePriority);
    desc.set_group_id(online::MessageGroup::kGame);
    app->put_on_outbox(handle, &desc);
}

// A broadcast message's id and its value.
struct Broadcast {
    MessageId id{};
    uint32_t value{};
};

// A 4-byte update to every player (the host's own client ignores it).
void get_broadcast(Broadcast broadcast)
{
    const auto id = broadcast.id;
    const auto value = broadcast.value;
    Hub* manager = online::online_hub();
    if (!(manager && manager->in_net_game() && manager->get_on_server()) || !manager->host()) {
        return;
    }
    net::NetMessageInfo desc;
    desc.set_ident(id);
    std::array<uint8_t, 4> bytes{};
    util::ByteWriter writer(bytes.data(), sizeof(bytes));
    writer.u32(value);
    desc.set_byte_count(sizeof(bytes));
    desc.set_content(bytes.data());
    desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    desc.set_group_id(online::MessageGroup::kGame);
    manager->host()->put_on_outbox(kHandleBroadcast, &desc);
}

// NOT ORIGINAL (round TPADD) - a toggle cheat (0x7F) naming `name` on or off to `app`'s connection `handle`
// (kHandleBroadcast: every player); `first`: on the priority lane, ahead of the start info it goes with.
void put_toggle(net::AppHost* app, int handle, uint32_t name, bool on, bool first)
{
    std::array<uint8_t, kToggleCheatSize> bytes{};
    util::ByteWriter writer(bytes.data(), sizeof(bytes));
    write_toggle_cheat(writer, ToggleCheat{.cheat = name, .on = on});
    net::NetMessageInfo desc;
    desc.set_ident(MessageId::kToggleCheat);
    desc.set_byte_count(sizeof(bytes));
    desc.set_content(bytes.data());
    if (first) {
        desc.set_rank(net::NetMessageInfo::kHighestRank);
        desc.set_queue(net::NetMessageInfo::kLanePriority);
    } else {
        desc.set_queue(net::NetMessageInfo::kLaneOrdered);
    }
    desc.set_group_id(online::MessageGroup::kGame);
    app->put_on_outbox(handle, &desc);
}

// As host in a network game: a host flag to every player (THUGPRO's BroadcastOmnigon cheat_flag=<name>).
void broadcast_toggle(uint32_t name, bool on)
{
    Hub* manager = online::online_hub();
    if (manager && manager->in_net_game() && manager->get_on_server() && manager->host()) {
        put_toggle(manager->host(), kHandleBroadcast, name, on, false);
    }
}

// As host, at each network level's load: every level option and pro set off, the ones that were on broadcast off -
// THUGPRO's host does so in load_level (Levels.q: BroadcastOmnigon cheat_flag=SERVER_LEVEL_CHANGE_0n_ON /
// SERVER_PROSETn_GEO_ON / SERVER_G_COMP_GEO_ON off when InNetGame and OnServer).
void reset_host_flags()
{
    for (const remote_flags::HostFlag& flag : remote_flags::thugpro_flags()) {
        const bool option = flag.kind == remote_flags::Kind::kLevelOption;
        if (!option && flag.kind != remote_flags::Kind::kProSet) {
            continue;
        }
        const auto bit = static_cast<uint8_t>(1U << static_cast<unsigned>(option ? flag.index - 1 : flag.index));
        if (((option ? host().level_options_ : host().pro_sets_) & bit) != 0) {
            broadcast_toggle(flag.name, false);
        }
    }
    if ((host().level_options_ | host().pro_sets_) != 0) {
        get_log("thugpro: new network level - the host's level options and pro sets off");
    }
    host().level_options_ = 0;
    host().pro_sets_ = 0;
}

// Whether the global flag `name` (a script value of the overlay's) is set here; false when it isn't one.
bool host_flag_on(uint32_t name)
{
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kFlag}, name);
    return commands::cfunc_get_global_flag(params.get(), script::Context());
}

// A host flag set or cleared here as the players' games do it: the overlay's client_toggle_cheat (its effects too).
void toggle_here(uint32_t name, bool on)
{
    const script::StructPtr params = script::make_struct();
    if (on) {
        params->put_name_key(checksums::Name{kOn}, 0);
    }
    params->put_name_key(checksums::Name{0xAE94C183U}, name); // cheat_flag
    script::launch_script(kClientToggleCheat, params.get(), nullptr, false, nullptr);
}

// --- THUGPRO's level changes ---------------------------------------------------------------------------------------
// NOT ORIGINAL (round TPFIX) - a network level's <level>_LevelChanges, when the level has one (THUGPRO's level files of
// THUG1's levels that our ports load - TPN-THUG1-4: fl, hi, ny, sc2, vc): what each entry changes in the level, as
// THUGPRO's start applies it in a network game (its GameFlow's thugpro_init_dynamic_level_changes, thugpro_dynamic.q).
// Applied here: kill / create (name or nodes), create_prefix_netonly, remove_script / replace_script / replace_test (the
// node's parameters appended, the node made again), RunScript, moveto (the node made a level object at a place, the
// old one killed unless `clone`). An entry with a FLAG runs only while that host flag is set; freeskate_only and dated
// entries never run here. Left out: what THUGPRO makes from its own models and scripts (ProximObject /
// ProximNodeObject / SoundEmitter / static / ammo_pickup / InitModelFromProfile / UVWibble / billboards) and MoveNode
// (no level with a loaded array has one) - counted in the log.

bool entry_has(script::Struct* entry, const char* key)
{
    const uint32_t name = checksums::hash_from_text(key);
    return entry->has_bare_flag(name) || entry->has_entry_named(name);
}

uint32_t entry_name(script::Struct* entry, const char* key)
{
    uint32_t value = 0;
    entry->read_hash_value(checksums::hash_from_text(key), &value, 0);
    return value;
}

// The entry's nodes: `node`, else the names in `nodes`.
std::vector<uint32_t> entry_nodes(script::Struct* entry)
{
    std::vector<uint32_t> out;
    if (const uint32_t one = entry_name(entry, "node"); one != 0) {
        out.push_back(one);
        return out;
    }
    script::Array* list = nullptr;
    if (entry->fetch_list(checksums::hash_from_text("nodes"), &list, 0) && list &&
        list->kind_tag() == script::QbValueKind::kName) {
        for (uint32_t i = 0; i < list->extent(); ++i) {
            out.push_back(list->fetch_part(i));
        }
    }
    return out;
}

bool node_alive(uint32_t node)
{
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kName}, node);
    return run_node_command(&commands::cfunc_is_alive, params.get());
}

void node_by_name(script::NativeFunction command, uint32_t node)
{
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kName}, node);
    run_node_command(command, params.get());
}

// `node`'s parameters `extra` appended to its node, the node made again (THUGPRO's remove / replace trigger).
void renew_node(uint32_t node, script::Struct* extra)
{
    if (!level_nodes::node_exists(node)) {
        return;
    }
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{checksums::hash_from_text("node")}, node);
    params->put_sub_struct(checksums::hash_from_text("params"), extra);
    run_node_command(&commands::cfunc_append_node_params, params.get());
    if (node_alive(node)) {
        node_by_name(&commands::cfunc_kill, node);
    }
    node_by_name(&commands::cfunc_create, node);
}

// moveto: the node made a level object (with its geometry's collision) displaced by `pos` - or by pos - spos -, the
// old one killed unless `clone`.
void move_node_to(script::Struct* entry, uint32_t node)
{
    script::VectorValue pos{};
    script::VectorValue start{};
    entry->fetch_vec(checksums::hash_from_text("pos"), &pos, 0);
    if (!entry_has(entry, "relative") && entry->fetch_vec(checksums::hash_from_text("spos"), &start, 0)) {
        pos.x -= start.x;
        pos.y -= start.y;
        pos.z -= start.z;
    }
    if (!entry_has(entry, "clone") && node_alive(node)) {
        node_by_name(&commands::cfunc_kill, node);
    }
    const script::StructPtr params = script::make_struct();
    params->put_vec3(checksums::Name{checksums::hash_from_text("pos")}, pos);
    params->put_vec3(checksums::Name{checksums::hash_from_text("Angles")}, script::VectorValue{});
    params->put_name_key(checksums::Name{kName}, node);
    params->put_name_key(checksums::Name{checksums::hash_from_text("class")}, checksums::hash_from_text("LevelObject"));
    params->put_name_key(checksums::Name{0U}, checksums::hash_from_text("CreatedAtStart"));
    params->put_name_key(checksums::Name{checksums::hash_from_text("CollisionMode")},
                         checksums::hash_from_text("Geometry"));
    run_node_command(&commands::cfunc_create_from_structure, params.get());
}

// Whether host flag `flag` is set: a level option / pro set by the start's bits, anything else as a global flag here.
bool level_change_flag_on(uint32_t flag, uint8_t options, uint8_t sets)
{
    if (const remote_flags::HostFlag* host_flag = remote_flags::thugpro_flag(flag)) {
        if (host_flag->kind == remote_flags::Kind::kLevelOption) {
            return ((options >> (host_flag->index - 1)) & 1) != 0;
        }
        if (host_flag->kind == remote_flags::Kind::kProSet) {
            return ((sets >> host_flag->index) & 1) != 0;
        }
    }
    return host_flag_on(flag);
}

struct ChangeCounts {
    int applied = 0;
    int skipped = 0;   // a flag not set, free skate only, dated, not in this game mode
    int left_out = 0;  // THUGPRO-made objects, billboards, MoveNode
};

void apply_level_change(script::Struct* entry, uint8_t options, uint8_t sets, ChangeCounts& counts)
{
    if (entry_has(entry, "FLAG") && !level_change_flag_on(entry_name(entry, "FLAG"), options, sets)) {
        ++counts.skipped;
        return;
    }
    if (entry_has(entry, "freeskate_only") || entry_has(entry, "date")) {
        ++counts.skipped;
        return;
    }
    if (entry_has(entry, "not_in_ctf_or_koth")) {
        const uint32_t mode = goals::game_mode()->get_name_key();
        if (mode == checksums::hash_from_text("netking") || mode == checksums::hash_from_text("netctf")) {
            ++counts.skipped;
            return;
        }
    }
    for (const char* made : {"ProximObject", "ProximNodeObject", "InitModelFromProfile", "SoundEmitter"}) {
        if (entry_has(entry, made)) {
            ++counts.left_out;
            return;
        }
    }
    if (entry_has(entry, "RunScript")) {
        const uint32_t run = entry_name(entry, "script");
        if (run != 0 && script::script_exists(run)) {
            script::launch_script(run, nullptr, nullptr, false, nullptr);
        }
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "remove_script") || entry_has(entry, "replace_script")) {
        const script::StructPtr extra = script::make_struct();
        const uint32_t trigger = entry_has(entry, "replace_script") ? entry_name(entry, "TriggerScript") : 0U;
        extra->put_name_key(checksums::Name{checksums::hash_from_text("TriggerScript")},
                            trigger != 0 ? trigger : checksums::hash_from_text("nullscript"));
        renew_node(entry_name(entry, "node"), extra.get());
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "replace_test")) {
        const script::StructPtr extra = script::make_struct();
        extra->merge_structure(entry);
        extra->erase_module(checksums::hash_from_text("node"));
        extra->remove_flag(checksums::hash_from_text("replace_test"));
        renew_node(entry_name(entry, "node"), extra.get());
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "ammo_pickup") || entry_has(entry, "static")) {
        ++counts.left_out;
        return;
    }
    if (entry_has(entry, "create_prefix_netonly")) {
        script::Array* list = nullptr;
        if (entry->fetch_list(checksums::hash_from_text("nodes"), &list, 0) && list &&
            list->kind_tag() == script::QbValueKind::kString) {
            for (uint32_t i = 0; i < list->extent(); ++i) {
                const script::StructPtr params = script::make_struct();
                params->append_word(kPrefix, list->fetch_text(i));
                run_node_command(&commands::cfunc_create, params.get());
            }
        }
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "create")) {
        for (const uint32_t node : entry_nodes(entry)) {
            node_by_name(&commands::cfunc_create, node);
        }
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "kill")) {
        for (const uint32_t node : entry_nodes(entry)) {
            if (level_nodes::node_exists(node) && node_alive(node)) {
                node_by_name(&commands::cfunc_kill, node);
            }
        }
        ++counts.applied;
        return;
    }
    if (entry_has(entry, "moveto")) {
        move_node_to(entry, entry_name(entry, "node"));
        ++counts.applied;
        return;
    }
    ++counts.left_out; // MoveNode, UVWibble, billboards
}

void run_level_changes(const char* prefix, uint8_t options, uint8_t sets)
{
    if (!prefix || *prefix == '\0') {
        return;
    }
    constexpr size_t kNameSize = 96;
    std::array<char, kNameSize> name{};
    text::format_to(name, "%s_LevelChanges", prefix);
    script::Array* changes = script::fetch_list(checksums::hash_from_text(name.data()));
    if (!changes || changes->kind_tag() != script::QbValueKind::kStruct) {
        return;
    }
    ChangeCounts counts;
    for (uint32_t i = 0; i < changes->extent(); ++i) {
        if (script::Struct* entry = changes->struct_at(i)) {
            apply_level_change(entry, options, sets, counts);
        }
    }
    get_log("thugpro: %s: %d applied, %d skipped (a flag not set, free skate only, dated, game mode), %d left out "
            "(THUGPRO-made objects, billboards, MoveNode)",
            name.data(), counts.applied, counts.skipped, counts.left_out);
}

// NOT ORIGINAL - the TOD manager's multiplayer unlock (tod_manager.h): THUGPRO network games.
bool unlock_time_of_day()
{
    if (!peer_mode()) {
        return false;
    }
    Hub* manager = online::online_hub();
    return (manager != nullptr) && manager->in_net_game();
}

} // namespace

void install() { gfx::set_multiplayer_unlock(unlock_time_of_day); }

const HostListing* received_server_info() { return session().have ? &session().info : nullptr; }
bool time_of_day_unlocked() { return unlock_time_of_day(); }

// --- The handlers ---

void add_client_handlers(net::AppHost* client, void* skate)
{
    net::Router& dispatcher = client->dispatcher();
    dispatcher.append_listener(kThugproServerInfo, handle_server_info, 0, skate, net::kListenerPriority);
    dispatcher.append_listener(kThugproModsAllowed, handle_mods_allowed, 0, skate, net::kListenerPriority);
    dispatcher.append_listener(kThugproUpdateTimeOfDay, handle_update_time_of_day, net::kPacketLate, skate, net::kListenerPriority);
    dispatcher.append_listener(kThugproUpdateWeather, handle_update_weather, net::kPacketLate, skate, net::kListenerPriority);
    dispatcher.append_listener(kThugproUpdateLevelOption, handle_update_level_option, net::kPacketLate, skate, net::kListenerPriority);
}

int handle_server_info(net::InboundMsgCtx* context)
{
    HostListing info;
    if (!peer_mode() ||
        !(online::online_hub() && online::online_hub()->in_net_game() && !online::online_hub()->get_on_server()) ||
        !decode_server_info(context->body(), context->body_size(), &info)) {
        return 1;
    }
    session().have = true;
    session().applied = false;
    session().info = info;
    get_log("thugpro: server info: time of day %08X, weather %08X, level options %02X, pro sets %02X",
            info.time_of_day_, info.weather, get_level_options(info), get_pro_sets(info));
    return 1;
}

int handle_update_time_of_day(net::InboundMsgCtx* context)
{
    if (!peer_mode() ||
        !(online::online_hub() && online::online_hub()->in_net_game() && !online::online_hub()->get_on_server()) ||
        context->body_size() < 4) {
        return 1;
    }
    session().have = true;
    session().info.time_of_day_ = get_word(context);
    if (level_up()) {
        GameEffects effects;
        effects.set_time_of_day(session().info.time_of_day_);
    }
    return 1;
}

int handle_update_weather(net::InboundMsgCtx* context)
{
    if (!peer_mode() ||
        !(online::online_hub() && online::online_hub()->in_net_game() && !online::online_hub()->get_on_server()) ||
        context->body_size() < 4) {
        return 1;
    }
    session().have = true;
    session().info.weather = get_word(context);
    if (level_up()) {
        GameEffects effects;
        effects.set_weather(session().info.weather);
    }
    return 1;
}

// (THUGPRO registers it and does nothing; no THUGPRO code sends it)
int handle_update_level_option(net::InboundMsgCtx* /*context*/) { return 1; }

int handle_mods_allowed(net::InboundMsgCtx* context)
{
    // THUGPRO's client leaves when the host allows no modified scripts and its own are modified. Ours aren't
    // THUGPRO's at all - so a host that allows none is left, as the server removing us (THUG2's dialog).
    if (!peer_mode() ||
        !(online::online_hub() && online::online_hub()->in_net_game() && !online::online_hub()->get_on_server()) ||
        context->body_size() < 4 || get_word(context) == 1) {
        return 1;
    }
    get_log("thugpro: the host allows no modified scripts (message 159) - leaving");
    net::InboundMsgCtx removed = *context;
    removed.set_type_code(MessageId::kRemovedYou);
    return modules::SkateNet::handle_server_removed_you(&removed);
}

void tick_frame()
{
    Hub* manager = online::online_hub();
    const modules::StageCounts& counts = modules::stage_counts();
    if (!(manager && manager->in_net_game())) {
        if (session().have) {
            get_log("thugpro: network game over - the host's options dropped");
        }
        session() = Session();
        session().seen = counts;
        return;
    }
    // A client in this mode takes the host's options (server info); a host, or any player outside this mode, the
    // level start's own (apply_level_start).
    const bool client = peer_mode() && !manager->get_on_server();
    const bool hosting = peer_mode() && manager->get_on_server();
    if (!client && session().have) {
        session().have = false;
        session().info = Session().info;
    }
    // What makes the level's start state again: a load (the level's load script - THUGPRO's host clears its options in
    // load_level, Levels.q) or an in-place reset (a new game in the level loaded: its node array parsed again - THUGPRO's
    // GameFlow_StartRun runs the options and level changes again then, gameflow.q). Nothing else does: a long frame
    // (a hitch, the window moved) is neither.
    const bool loaded = counts.loads != session().seen.loads;
    const bool reset = loaded || counts.resets != session().seen.resets;
    session().seen = counts;
    void* skater = objects::find_object(kSkater);
    if (reset || !skater || manager->level() == kLoadMainMenu || manager->level() != session().level ||
        skater != session().skater) {
        if (reset || manager->level() != session().level || skater != session().skater) {
            session().applied = false;
            session().changes_run = false;
        }
        if (hosting && (loaded || manager->level() != session().level)) {
            reset_host_flags();
        }
        session().level = manager->level();
        session().skater = skater;
        session().settle = 0;
        if (!skater || manager->level() == kLoadMainMenu) {
            return;
        }
    }
    if (session().settle < kSettleFrames) {
        ++session().settle;
        return;
    }
    if (session().applied) {
        return;
    }
    if (client && session().have) {
        apply_session();
    } else {
        apply_level_start(hosting);
    }
}

// --- Hosting ---

HostListing host_server_info()
{
    HostListing info = {.time_of_day_ = gfx::kAfternoon, .weather = host().weather, .flags = make_flags(host().level_options_, host().pro_sets_)};
    if (const gfx::CtodManager* manager = gfx::tod_manager()) {
        const uint32_t state = manager->current_state();
        if (is_time_of_day(state)) {
            info.time_of_day_ = state;
        }
    }
    return info;
}

namespace {

// The time-of-day / weather names of the chat commands.
uint32_t state_named(const char* word, const char* const* names, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (_stricmp(word, core::at(std::span<const char* const>(names, count), i)) == 0) {
            return checksums::hash_from_text(core::at(std::span<const char* const>(names, count), i));
        }
    }
    return 0;
}

bool on_off(const char* word, bool* on)
{
    if (_stricmp(word, "on") == 0) {
        *on = true;
    } else if (_stricmp(word, "off") == 0) {
        *on = false;
    } else {
        return false;
    }
    return true;
}

void get_say(const char* line) { show_local_chat_line(line); }

// /thugpro: the machine id and the host's (on a client) or our own time of day, weather, options and pro sets.
void say_peer_state(bool client)
{
    constexpr size_t kLineSize = 160;
    std::array<char, kLineSize> line{};
    const HostListing& info = session().info;
    const char* host_options = session().have ? "the host's" : "no host options yet";
    text::format_to(line,
                    "\\c4thugpro:\\c0 machine id %08X; %s; time of day %08X, weather %08X, options %02X, pro sets "
                    "%02X",
                    get_machine_id(), client ? host_options : "ours",
                    client ? info.time_of_day_ : host_server_info().time_of_day_,
                    client ? info.weather : host().weather, client ? get_level_options(info) : host().level_options_,
                    client ? get_pro_sets(info) : host().pro_sets_);
    get_say(line.data());
}

// /tod and /weather: the state named set here and sent to the players.
void set_sky_state(bool tod, GameEffects& effects, const char* command, int words, const char* first, Hub* manager)
{
    constexpr size_t kLineSize = 160;
    std::array<char, kLineSize> line{};
    static const auto kTimes = std::to_array<const char*>({"morning", "afternoon", "evening", "night"});
    static const auto kWeathers = std::to_array<const char*>({"default", "clear", "rain", "snow"});
    const uint32_t state = tod ? state_named(first, kTimes.data(), 4) : state_named(first, kWeathers.data(), 4);
    if (words < 2 || (state == 0U)) {
        get_say(tod ? "\\c4thugpro:\\c0 /tod morning|afternoon|evening|night"
                    : "\\c4thugpro:\\c0 /weather default|clear|rain|snow");
        return;
    }
    if (tod) {
        effects.set_time_of_day(state);
        get_broadcast({.id = kThugproUpdateTimeOfDay, .value = state});
    } else {
        host().weather = state;
        effects.set_weather(state);
        get_broadcast({.id = kThugproUpdateWeather, .value = state});
    }
    text::format_to(line, "\\c4thugpro:\\c0 %s %s%s", command, first,
                    (manager && manager->in_net_game() && manager->get_on_server()) ? " (sent to the players)" : "");
    get_say(line.data());
}

// THUGPRO's name of host flag `index` of `kind` (remote_flags.h).
uint32_t host_flag_name(remote_flags::Kind kind, int index)
{
    for (const remote_flags::HostFlag& flag : remote_flags::thugpro_flags()) {
        if (flag.kind == kind && flag.index == index) {
            return flag.name;
        }
    }
    return 0;
}

// NOT ORIGINAL (round TPADD) - /rule <name> on|off: one of THUGPRO's host rules set here and sent to the players
// (its host's turn-offs menu: no air shuffle / boost plant / butt slap, the old school special, no revert speed loss,
// no manual "whoring").
struct RuleWord {
    const char* word;
    uint32_t flag;
};
constexpr auto kRuleWords = std::to_array<RuleWord>({
    {.word = "nowhore", .flag = 0xCB057400},      // SERVER_NO_WHORE
    {.word = "noairshuffle", .flag = 0x274D3D89}, // SERVER_CHEAT_DISABLE_AIRSHUFFLE
    {.word = "noboostplant", .flag = 0xD65E22FB}, // SERVER_CHEAT_DISABLE_BOOSTPLANT
    {.word = "nobuttslap", .flag = 0xC623E36C},   // SERVER_CHEAT_DISABLE_BUTTSLAP
    {.word = "oldschool", .flag = 0xD72D6375},    // SERVER_CHEAT_OLDSCHOOL_SPECIAL
    {.word = "norevertloss", .flag = 0x08D2E0D9}, // SERVER_CHEAT_NO_REVERT_SPEED_LOSS
});

void set_host_rule(int words, const char* first, const char* second)
{
    const auto found = std::ranges::find_if(kRuleWords, [&](const RuleWord& r) { return _stricmp(first, r.word) == 0; });
    bool on = false;
    if (words < 3 || found == kRuleWords.end() || !on_off(second, &on)) {
        get_say("\\c4thugpro:\\c0 /rule nowhore|noairshuffle|noboostplant|nobuttslap|oldschool|norevertloss on|off");
        return;
    }
    toggle_here(found->flag, on);
    broadcast_toggle(found->flag, on);
    constexpr size_t kLineSize = 96;
    std::array<char, kLineSize> line{};
    text::format_to(line, "\\c4thugpro:\\c0 rule %s %s", found->word, on ? "on" : "off");
    get_say(line.data());
}

} // namespace

bool handle_chat_command(const char* text)
{
    if (!peer_mode() || *text != '/') {
        return false;
    }
    constexpr size_t kCommandSize = 16;
    std::array<char, kCommandSize> command = {};
    constexpr size_t kFirstSize = 24;
    std::array<char, kFirstSize> first = {};
    constexpr size_t kSecondSize = 8;
    std::array<char, kSecondSize> second = {};
    text::FieldReader fields(text); // "/%15s %23s %7s"
    (void)(fields.match('/') && fields.read_word(command) && fields.read_word(first) && fields.read_word(second));
    const int words = fields.scanned();
    if (words < 1) {
        return false;
    }
    Hub* manager = online::online_hub();
    const bool client = (manager != nullptr) && manager->in_net_game() && !manager->get_on_server();
    constexpr size_t kLineSize = 160;
    std::array<char, kLineSize> line{};
    if (_stricmp(command.data(), "thugpro") == 0) {
        say_peer_state(client);
        return true;
    }
    const bool tod = _stricmp(command.data(), "tod") == 0;
    const bool weather = _stricmp(command.data(), "weather") == 0;
    const bool option = _stricmp(command.data(), "option") == 0;
    const bool pro_set = _stricmp(command.data(), "proset") == 0;
    const bool rule = _stricmp(command.data(), "rule") == 0;
    if (!tod && !weather && !option && !pro_set && !rule) {
        return false;
    }
    if (client) {
        get_say("\\c4thugpro:\\c0 only the host sets the time of day, weather and options");
        return true;
    }
    GameEffects effects;
    if (tod || weather) {
        set_sky_state(tod, effects, command.data(), words, first.data(), manager);
        return true;
    }
    if (rule) {
        set_host_rule(words, first.data(), second.data());
        return true;
    }
    // /option n on|off, /proset n on|off: here now, to the players with the next game's server info and (NOT
    // ORIGINAL, round TPADD) at once as THUGPRO's host does - its flag broadcast (0x7F SERVER_LEVEL_CHANGE_0n_ON,
    // SERVER_PROSETn_GEO_ON / SERVER_G_COMP_GEO_ON), which its clients and ours apply mid-game.
    const int level_number = text::to_int(first.data());
    bool on = false;
    if (words < 3 || level_number < 1 || level_number > kLevelOptionCount || !on_off(second.data(), &on)) {
        get_say(option ? "\\c4thugpro:\\c0 /option <1-8> on|off" : "\\c4thugpro:\\c0 /proset <1-8> on|off (8: G_COMP)");
        return true;
    }
    auto bit = static_cast<uint8_t>(1 << (level_number - 1));
    const uint32_t load = manager ? manager->level() : 0;
    if (option) {
        host().level_options_ = static_cast<uint8_t>(on ? host().level_options_ | bit : host().level_options_ & ~bit);
        const char* prefix = current_level_prefix();
        constexpr size_t kNameSize = 96;
        std::array<char, kNameSize> name{};
        text::format_to(name, "%s_LEVEL_CHANGE_0%d", prefix ? prefix : "", level_number);
        const bool ran = (prefix != nullptr) && effects.launch_script(checksums::hash_from_text(name.data()), on);
        text::format_to(line, "\\c4thugpro:\\c0 level option %d %s%s", level_number, on ? "on" : "off",
                        ran ? "" : " (this level has no such option)");
        broadcast_toggle(host_flag_name(remote_flags::Kind::kLevelOption, level_number), on);
    } else {
        host().pro_sets_ = static_cast<uint8_t>(on ? host().pro_sets_ | bit : host().pro_sets_ & ~bit);
        const bool here = pro_set_level(load);
        if (here) {
            apply_pro_set(level_number - 1, on, load, effects);
        }
        text::format_to(line, "\\c4thugpro:\\c0 pro set %d %s%s", level_number, on ? "on" : "off",
                        here ? "" : " (only THPS4's levels and New York have them)");
        broadcast_toggle(host_flag_name(remote_flags::Kind::kProSet, level_number - 1), on);
    }
    get_say(line.data());
    return true;
}

void send_server_info(net::AppHost* app, int handle) { queue_server_info(app, handle); }

bool apply_host_flag(uint32_t name, bool on)
{
    const remote_flags::HostFlag* flag = remote_flags::thugpro_flag(name);
    if (!flag || (flag->kind != remote_flags::Kind::kLevelOption && flag->kind != remote_flags::Kind::kProSet) ||
        !peer_mode()) {
        return false;
    }
    Hub* manager = online::online_hub();
    if (!(manager && manager->in_net_game() && !manager->get_on_server())) {
        return true; // (as THUGPRO's: only a client applies them; the host made them)
    }
    // The session's options: the same bits server info carries.
    uint8_t options = get_level_options(session().info);
    uint8_t sets = get_pro_sets(session().info);
    const bool option = flag->kind == remote_flags::Kind::kLevelOption;
    const auto bit = static_cast<uint8_t>(1U << static_cast<unsigned>(option ? flag->index - 1 : flag->index));
    uint8_t& field = option ? options : sets;
    const bool was = (field & bit) != 0;
    field = static_cast<uint8_t>(on ? field | bit : field & ~bit);
    session().info.flags = make_flags(options, sets);
    get_log("thugpro: host flag %s %s", flag->label, on ? "on" : "off");
    // Applied now when the level is up and its options were applied (else they are with the rest, apply_session).
    if (was == on || !session().applied || !level_up()) {
        return true;
    }
    GameEffects effects;
    if (option) {
        const char* prefix = current_level_prefix();
        if (prefix) {
            constexpr size_t kNameSize = 96;
            std::array<char, kNameSize> script_name{};
            text::format_to(script_name, "%s_LEVEL_CHANGE_0%d", prefix, flag->index);
            effects.launch_script(checksums::hash_from_text(script_name.data()), on);
        }
    } else if (pro_set_level(manager->level())) {
        apply_pro_set(flag->index, on, manager->level(), effects);
    }
    return true;
}

void send_host_flags(net::AppHost* app, int handle)
{
    for (const remote_flags::HostFlag& flag : remote_flags::thugpro_flags()) {
        if (flag.kind == remote_flags::Kind::kHostRule || flag.kind == remote_flags::Kind::kAutoServer) {
            put_toggle(app, handle, flag.name, host_flag_on(flag.name), true);
        }
    }
    const script::SymbolTableEntry* graff = script::resolve_symbol(kGraffMode);
    const bool tags = graff && graff->type() == script::QbValueKind::kInteger && graff->value().integer() != 0;
    put_toggle(app, handle, kTagScoringFlag, tags, true);
}

} // namespace online::thugpro
