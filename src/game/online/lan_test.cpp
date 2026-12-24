// Host or join a LAN game without the menus (game/online/lan_test.h).

#include "game/online/lan_test.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/ext/extension.h"
#include "engine/file/data_overlay.h"
#include "engine/gfx/screen.h"
#include "engine/memory/memory_report.h"
#include "engine/net/net_app.h"
#include "engine/net/net_manager.h"
#include "engine/objects/entity.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/sys/editor_mode.h"
#include "engine/sys/mlp.h"
#include "game/skate/skate_module.h"
#include "game/front_end/front_end.h"
#include "game/front_end/start_level.h"
#include "game/online/chat.h"
#include "game/online/gamenet_manager.h"
#include "game/online/net_game_state.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/utf8_text.h"

namespace online::lan_test {

namespace {

constexpr int kMenuSettleFrames = 60;  // the main menu up this long before a start-up request runs
constexpr int kWaitReportFrames = 3600; // a start that hasn't come up after this many frames is logged once
constexpr int kMemoryReportFrames = 3600; // the LAN game's memory report: once a minute
constexpr int kLanNetworkMode = 1;     // SetNetworkMode: 1 LAN, 2 internet
constexpr int kJoinModePlay = 0;
constexpr std::size_t kValueSize = 256;
constexpr std::size_t kChatLineLimit = 120;
constexpr uint32_t kSkater = 0x5B8AB877; // Skater (the local skater's alias)

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

bool is_script(uint32_t name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    return (symbol != nullptr) && symbol->type() == script::QbValueKind::kScriptBody;
}


enum class Want : uint8_t { kNothing, kHost, kJoin };
enum class Phase : uint8_t { kIdle, kStarting, kUp };

// NOT ORIGINAL grouping - what was asked for and where it stands (the original's globals). Made on first use, never
// destroyed (state()).
struct State {
    Want want_ = Want::kNothing;      // a start-up request waiting for the main menu
    std::string level_, mode_, address_;
    int settled_ = 0;                  // the front end's frames with the menu's scripts loaded
    bool requests_read_ = false;
    Phase phase_ = Phase::kIdle;
    bool hosting_ = false;
    int starting_frames_ = 0;
    bool reported_late_ = false;
    uint32_t logged_level_ = 0;
    int logged_players_ = -1;
    int memory_frames_ = 0; // (frames since the LAN game's last memory report)
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

std::string from_ini(const char* key)
{
    return platform::ini_text(game_folder_path("thug2-decomp.ini").c_str(), "network", key, "", kValueSize - 1);
}

std::vector<std::string> split_words(const std::string& text)
{
    std::vector<std::string> words;
    std::size_t at = 0;
    while ((at = text.find_first_not_of(" \t", at)) != std::string::npos) {
        const std::size_t end = text.find_first_of(" \t", at);
        words.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
        at = end == std::string::npos ? text.size() : end;
    }
    return words;
}

// The prerequisites of every start: the game state allows a LAN game to be set up. "" if it does.
std::string start_refusal()
{
    const net::Hub* net_core = net::Hub::sole();
    if (net_core != nullptr && net_core->is_online()) {
        return "the game is online";
    }
    Hub* hub = online_hub();
    if (hub == nullptr) {
        return "no network game manager";
    }
    if (hub->in_net_game()) {
        return "a network game is on already";
    }
    if (hub->in_internet_mode()) {
        return "the network mode is the internet's";
    }
    return {};
}

// The state the menus' paths leave before either flow: LAN mode, no GameSpy, the preferences taken up, the net game type.
std::string prepare(Hub* hub)
{
    hub->set_network_mode(kLanNetworkMode);
    if (hub->is_local_network_play() == 0 || hub->in_internet_mode()) {
        return "the LAN network mode didn't take";
    }
    net_game_state().set_online_active(false); // (the menus' host_chosen: GSDisableNet - nothing is reported to GameSpy)
    hub->use_network_preferences();
    hub->set_join_mode(kJoinModePlay);
    script::launch_script(name_hash("change_gamemode_net"), nullptr, nullptr, false, "change_gamemode_net");
    return {};
}

// SetPreferencesFromUI prefs=network field="<field>" checksum=<value> string="<text>" (what the host options' items run).
void set_network_preference(const char* field, uint32_t value, const char* text)
{
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{name_hash("prefs")}, name_hash("network"));
    params->append_word(name_hash("field"), script::QbValueKind::kString, field);
    params->put_name_key(checksums::Name{name_hash("checksum")}, value);
    params->append_word(name_hash("string"), script::QbValueKind::kString, text);
    script::launch_script(name_hash("SetPreferencesFromUI"), params.get(), nullptr, false, "SetPreferencesFromUI");
}

std::string load_name(const std::string& level)
{
    return _strnicmp(level.c_str(), "load_", frontend::begin_level::kLoadPrefixLength) == 0 ? level : "Load_" + level;
}

bool lobby_up()
{
    return render::current_level() != 0 || objects::find_object(kSkater) != nullptr;
}

void arm(bool hosting)
{
    state().phase_ = Phase::kStarting;
    state().hosting_ = hosting;
    state().starting_frames_ = 0;
    state().reported_late_ = false;
    state().logged_level_ = 0;
    state().logged_players_ = -1;
}

// -lan-loopback / [network] lan_loopback=1: every socket on 127.0.0.1 only (no firewall question, nothing off this PC).
// Read at start-up, before any socket is made.
void read_loopback()
{
    if (loopback_requested()) {
        net::AppHost::set_bind_loopback_only(true);
        get_log("lan test: sockets bind 127.0.0.1 only; the start-up GameSpy availability check was skipped");
    }
}

void read_requests()
{
    state().requests_read_ = true;
    const std::string& line = sys::startup_command_line();
    bool found = false;
    constexpr std::size_t kMostWords = 2;
    // (the command line wins over the ini; -host-lan before -join-lan)
    std::vector<std::string> words = option_words(line, "host-lan", kMostWords, &found);
    if (found) {
        state().want_ = Want::kHost;
        state().level_ = words.size() > 0 ? words[0] : "";
        state().mode_ = words.size() > 1 ? words[1] : "";
        return;
    }
    words = option_words(line, "join-lan", 1, &found);
    if (found) {
        state().want_ = Want::kJoin;
        state().address_ = words.empty() ? "" : words[0];
        return;
    }
    const std::string host_text = from_ini("host_lan");
    if (!host_text.empty() && host_text != "0") {
        words = split_words(host_text);
        state().want_ = Want::kHost;
        if (host_text != "1") {
            state().level_ = words.size() > 0 ? words[0] : "";
            state().mode_ = words.size() > 1 ? words[1] : "";
        }
        return;
    }
    const std::string join_text = from_ini("join_lan");
    if (!join_text.empty() && join_text != "0") {
        state().want_ = Want::kJoin;
        state().address_ = split_words(join_text).empty() ? "" : split_words(join_text)[0];
    }
}

bool menu_ready(modules::FrontEnd* front_end)
{
    const bool own_menu = sys::editor_mode::on() || !frontend::data_overlay::is_present();
    const bool menu_scripts =
        is_script(name_hash("main_menu_skate_now")) || (own_menu && is_script(name_hash("main_menu_exit")));
    return render::current_level() == 0 && !(front_end != nullptr && front_end->is_paused()) && menu_scripts;
}

void follow_start(Hub* hub)
{
    State& st = state();
    if (st.phase_ == Phase::kStarting) {
        ++st.starting_frames_;
        if (in_lan_game() && hub != nullptr && hub->cleared_to_start() && objects::find_object(kSkater) != nullptr &&
            (!st.hosting_ || hub->get_on_server())) {
            st.phase_ = Phase::kUp;
            get_log("lan test: %s up - %s", st.hosting_ ? "the host is" : "the client is",
                    st.hosting_ ? "serving" : "joined");
        } else if (st.starting_frames_ >= kWaitReportFrames && !st.reported_late_) {
            st.reported_late_ = true;
            get_log("lan test: still starting after %d frames (in a net game %d)", kWaitReportFrames,
                    hub != nullptr && hub->in_net_game() ? 1 : 0);
        }
    }
    if (st.phase_ == Phase::kUp && in_lan_game()) {
        // (each level the game moves to, once)
        if (const modules::Skate* skate = modules::Skate::sole(); skate != nullptr && skate->level() != st.logged_level_) {
            st.logged_level_ = skate->level();
            const char* name = Hub::level_list_name(skate->level());
            get_log("lan test: level %s (0x%08X)", name != nullptr ? name : "?", skate->level());
        }
        if (const int players = player_count(); players != st.logged_players_) {
            st.logged_players_ = players;
            get_log("lan test: %d player(s) in the game", players);
        }
        // (what the network game's level costs the memory manager - the heaps' use, peaks and the main block's
        // low-water mark - every minute while it runs, as start_level's report of a level started with -level: a
        // network game loads other animations and assets than a single-player one)
        if (++st.memory_frames_ >= kMemoryReportFrames) {
            st.memory_frames_ = 0;
            const char* name = Hub::level_list_name(st.logged_level_);
            memory::log_memory_use((std::string("in the LAN game's ") + (name != nullptr ? name : "level") + " (" +
                                    std::to_string(st.logged_players_) + " players)")
                                       .c_str());
        }
    }
}

} // namespace

bool loopback_requested()
{
    bool found = false;
    option_words(sys::startup_command_line(), "lan-loopback", 0, &found);
    const std::string loopback_text = from_ini("lan_loopback");
    return found || (!loopback_text.empty() && loopback_text != "0");
}

namespace {

class LanTestExtension final : public ext::Extension {
public:
    void prepare_input() override { read_loopback(); }
    void menu_frame(modules::FrontEnd* front_end, bool /*game_owned*/) override
    {
        if (frame_loop::frames_run() == 0) {
            return;
        }
        State& st = state();
        if (!st.requests_read_) {
            read_requests();
        }
        if (st.want_ != Want::kNothing) {
            if (!menu_ready(front_end)) {
                st.settled_ = 0;
            } else if (++st.settled_ >= kMenuSettleFrames) {
                const Want want = st.want_;
                st.want_ = Want::kNothing;
                std::string why;
                const bool ok = want == Want::kHost ? host_game(st.level_, st.mode_, &why) : join_game(st.address_, &why);
                if (!ok) {
                    get_log("lan test: %s refused - %s", want == Want::kHost ? "-host-lan" : "-join-lan", why.c_str());
                }
            }
        }
        follow_start(online_hub());
    }
};

} // namespace

bool in_lan_game()
{
    Hub* hub = online_hub();
    return hub != nullptr && hub->in_net_game() && hub->is_local_network_play() != 0 && !hub->in_internet_mode();
}

int player_count()
{
    Hub* hub = online_hub();
    return in_lan_game() && hub != nullptr ? hub->roster().count_players() : 0;
}

bool game_up() { return state().phase_ == Phase::kUp && in_lan_game(); }

bool host_game(const std::string& level, const std::string& mode, std::string* why)
{
    auto fail = [&](const std::string& text) {
        get_log("lan test: host refused - %s", text.c_str());
        if (why != nullptr) {
            *why = text;
        }
        return false;
    };
    if (const std::string refusal = start_refusal(); !refusal.empty()) {
        return fail(refusal);
    }
    std::string game_type;
    if (!mode.empty()) {
        game_type = net_mode_name(mode);
        if (game_type.empty()) {
            return fail("unknown game mode " + mode);
        }
    }
    std::string load;
    if (!level.empty()) {
        load = load_name(level);
        std::string level_why;
        if (!frontend::begin_level::level_loadable(load, &level_why)) {
            return fail(level_why);
        }
    }
    Hub* hub = online_hub();
    if (const std::string failed = prepare(hub); !failed.empty()) {
        return fail(failed);
    }
    if (!load.empty()) {
        set_network_preference("level", name_hash(load.c_str()), load.c_str() + frontend::begin_level::kLoadPrefixLength);
    }
    if (!game_type.empty()) {
        set_network_preference("game_type", name_hash(game_type.c_str()), game_type.c_str());
    }
    get_log("lan test: hosting a LAN game (level %s, mode %s)", load.empty() ? "(the preferences')" : load.c_str(),
            game_type.empty() ? "(the preferences')" : game_type.c_str());
    arm(true);
    script::spawn_script(name_hash("chosen_host_game"), nullptr);
    return true;
}

bool join_game(const std::string& address, std::string* why)
{
    auto fail = [&](const std::string& text) {
        get_log("lan test: join refused - %s", text.c_str());
        if (why != nullptr) {
            *why = text;
        }
        return false;
    };
    if (const std::string refusal = start_refusal(); !refusal.empty()) {
        return fail(refusal);
    }
    std::string ip;
    int port = 0;
    if (!parse_lan_address(address.empty() ? "127.0.0.1" : address, &ip, &port)) {
        return fail("\"" + address + "\" isn't a loopback / private / link-local IPv4 address (LAN only)");
    }
    Hub* hub = online_hub();
    if (const std::string failed = prepare(hub); !failed.empty()) {
        return fail(failed);
    }
    get_log("lan test: joining the LAN game at %s:%d", ip.c_str(), port);
    arm(false);
    // (what choosing a server in the LAN list runs: cfunc_choose_server's reply - the port, the address, the most players)
    script::StructPtr params = script::make_struct();
    params->add_component_of_type(0, script::QbValueKind::kInteger, static_cast<uint32_t>(port));
    params->append_word(0, script::QbValueKind::kString, ip.c_str());
    params->put_int(checksums::Name{name_hash("MaxPlayers")}, kDefaultMaxPlayers);
    script::spawn_script(name_hash("net_chosen_join_server"), params.get());
    return true;
}

bool chat(const std::string& text, std::string* why)
{
    if (!in_lan_game()) {
        if (why != nullptr) {
            *why = "no LAN game is on";
        }
        return false;
    }
    if (text.empty()) {
        if (why != nullptr) {
            *why = "no text";
        }
        return false;
    }
    get_log("lan test: chat sent: %s", text.substr(0, kChatLineLimit).c_str());
    send_chat_message(online_hub(), text.c_str());
    return true;
}

bool change_level(const std::string& level, const std::string& copy, std::string* why)
{
    auto fail = [&](const std::string& text) {
        if (why != nullptr) {
            *why = text;
        }
        return false;
    };
    if (!in_lan_game()) {
        return fail("no LAN game is on");
    }
    const std::string load = load_name(level);
    std::string level_why;
    if (!frontend::begin_level::level_loadable(load, &level_why)) {
        return fail(level_why);
    }
    script::StructPtr params = script::make_struct();
    params->add_component_of_type(name_hash("level"), script::QbValueKind::kName, name_hash(load.c_str()));
    if (!copy.empty()) {
        // (round EDMAKE4: an edited copy - the level select's EDITED LEVELS entry, level_select_change_level with
        // edited_layout: its first line, LevelEditor_PickLevel, makes the copy the session's level, then the change)
        if (copy == "edited") {
            params->put_name_key(checksums::Name{0U}, name_hash("edited_layout")); // (the bare flag)
        } else {
            char* end = nullptr;
            const unsigned long key = std::strtoul(copy.c_str(), &end, 16);
            if (end == copy.c_str() || *end != '\0' || key == 0UL) {
                return fail("lan_level <level> [edited | <copy key, hex>]");
            }
            params->put_name_key(checksums::Name{name_hash("edited_layout")}, static_cast<uint32_t>(key));
        }
        get_log("lan test: asking for the level %s, its edited copy %s", load.c_str(), copy.c_str());
        script::launch_script(name_hash("level_select_change_level"), params.get(), nullptr, false,
                              "level_select_change_level");
        return true;
    }
    // (the level select's own path, really_change_level: the server changes the level itself - change_level -, a
    // first-come-first-served host asks the server - FCFSRequestChangeLevel, which the server takes only from that
    // player; round LANFIX: the request alone did nothing on the server)
    get_log("lan test: asking for the level %s", load.c_str());
    script::launch_script(name_hash("really_change_level"), params.get(), nullptr, false, "really_change_level");
    return true;
}

void note_chat_line(const char* line)
{
    if (in_lan_game() && line != nullptr) {
        get_log("lan test: chat received: %s", std::string(line).substr(0, kChatLineLimit).c_str());
    }
}

ext::Extension& extension()
{
    static LanTestExtension instance;
    return instance;
}

} // namespace online::lan_test
