// NOT ORIGINAL - thug2_rt_a_check.exe (red-team round RT-A): what network data can make the script engine and the
// code it drives do, after round NETSEC - offline, no socket opened, no game data read. Each case runs the game's own
// function on what a peer can send. Cases that end the process (a checked index, a contract, a wild pointer) run in a
// child process (`--case <name>`): the parent checks that the child reached the call and how it ended.
//
// These cases documented OPEN findings (round RT-A): each expected the victim's game to end. Round FIX-TEXT fixed
// RT-A-01 / -02 / -03 and flipped them: each now returns (the text widgets are bounded, a received goal list is
// checked against its schema before it is read, and Array's element accessors are kind-checked).
//   chat_long_word   - text::next_word with a 120-character word (a chat line / console message): the word buffer's
//                      checked index ends the game (RT-A-03).
//   label_trailing_m - LabelWidget::change_caption("Bob\m") (any text element showing a name or text ending "\m"):
//                      the copy writes one byte past its buffer - a checked write ends the game (RT-A-02).
//   label_m_control  - "Bob\mA": returns (control).
//   goal_list_int    - ObjectiveAuthoring::read_level_goals_from_buffer (0x87's reader) with GoalList an INTEGER
//                      array: the integer is used as a Struct pointer (RT-A-01) - the read faults.
//   goal_nodes_14    - the same reader, one goal with 14 node_positions (13 fit): a checked index ends the game.
//   goal_text_long   - the same reader, view_goals_text of 300 characters: copy_into's contract ends the game.
//   goal_control     - the same reader, one well-formed goal: returns (control).
// In-process (no child): the 0x87 structure with GoalList=[0x41414141] survives the network decoder, and
// Array::struct_at(0) hands back 0x41414141 as a Struct* - the type confusion itself, without dereferencing it.
//   thug2_rt_a_check            (exit 0: every case behaved as recorded)

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tests/no_error_dialogs.h"
#include "base/core/checksums.h"
#include "base/core/cursor.h"
#include "base/core/str.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/net/net_app.h"
#include "engine/net/session_query.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/struct_buffer.h"
#include "engine/script/struct_schema.h"
#include "engine/ui/text_element.h"
#include "game/park_editing/goal_editor.h"
#include "game/online/gamenet_manager.h"
#include "game/online/net_guards.h"
#include "game/online/remote_scripts.h"
#include "game/online/thugpro_peer.h"
#include "wire/inbound_rules.h"
#include "wire/message_ids.h"
#include <limits>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

constexpr uint32_t kGoalList = 0x38DBE1D0;      // the goals' array in 0x87 (goal_editor.cpp kGoalListName)
constexpr uint32_t kLevel = 0x651533EC;         // level
constexpr uint32_t kGoalType = 0x6D11ED74;      // Goal_Type
constexpr uint32_t kNodePositions = 0x32DF12E0; // node_positions
constexpr uint32_t kViewGoalsText = 0x4BC5229D; // view_goals_text
constexpr uint32_t kPos = 0x7F261953;           // Pos

void set_up()
{
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    // The structure writer's two name lists (the game's data defines them; none loaded here): empty, so every name is
    // written whole.
    for (const uint32_t list : {0x35115A20U, 0x25231F42U}) {
        gsl::owner<script::Array*> names = script::new_array();
        names->configure_size_kind(0, script::QbValueKind::kName);
        script::SymbolTableEntry* symbol = script::create_symbol(list);
        symbol->set_type(script::QbValueKind::kArray);
        symbol->value() = script::Cell::of(names);
    }
}

// What a host would put in 0x87 after its u32 level: the goals structure, written as the game writes it.
std::vector<uint8_t> goals_bytes(gsl::owner<script::Struct*> goals)
{
    std::vector<uint8_t> bytes(0x2000);
    const uint32_t size = script::emit_into_buffer(goals, bytes.data(), static_cast<uint32_t>(bytes.size()), true, nullptr);
    bytes.resize(size);
    script::free_struct(goals);
    return bytes;
}

gsl::owner<script::Struct*> one_goal(int node_positions, size_t text_length)
{
    gsl::owner<script::Struct*> goal = script::new_struct();
    goal->put_name_key(checksums::Name{kLevel}, checksums::hash_from_text("Load_sch"));
    goal->put_name_key(checksums::Name{kGoalType}, checksums::hash_from_text("Score"));
    const std::string text(text_length, 'A');
    goal->append_word(kViewGoalsText, text.c_str());
    if (node_positions > 0) {
        gsl::owner<script::Array*> points = script::new_array();
        points->configure_size_kind(static_cast<uint32_t>(node_positions), script::QbValueKind::kStruct);
        for (int i = 0; i < node_positions; ++i) {
            gsl::owner<script::Struct*> point = script::new_struct();
            point->put_vec3(checksums::Name{kPos}, {.x = 1.0F, .y = 2.0F, .z = 3.0F});
            points->set_struct(static_cast<uint32_t>(i), point);
        }
        goal->append_array_ref(kNodePositions, points);
    }
    gsl::owner<script::Struct*> goals = script::new_struct();
    gsl::owner<script::Array*> list = script::new_array();
    list->configure_size_kind(1, script::QbValueKind::kStruct);
    list->set_struct(0, goal);
    goals->append_array_ref(kGoalList, list);
    return goals;
}

std::vector<uint8_t> int_goal_list_bytes()
{
    gsl::owner<script::Struct*> goals = script::new_struct();
    gsl::owner<script::Array*> list = script::new_array();
    list->configure_size_kind(1, script::QbValueKind::kInteger);
    list->set_element(0, 0x41414141U);
    goals->append_array_ref(kGoalList, list);
    return goals_bytes(goals);
}

void read_goals(const std::vector<uint8_t>& bytes)
{
    auto* editor = static_cast<park_editing::ObjectiveAuthoring*>(park_editing::ObjectiveAuthoring::fabricate());
    std::printf("REACHED\n");
    std::fflush(stdout);
    editor->read_level_goals_from_buffer(checksums::hash_from_text("Load_sch"), bytes.data(), bytes.size());
}

// --- the child: one case, "REACHED" just before the call, "RETURNED" if it comes back ----------------------------

int run_case(const std::string& name)
{
    set_up();
    if (name == "chat_long_word") {
        const std::string text(120, 'W');
        core::CStringCursor cursor(text.c_str());
        std::array<char, 0x64> word{}; // text_block.cpp kWordSize
        std::printf("REACHED\n");
        std::fflush(stdout);
        (void)text::next_word(word, cursor);
    } else if (name == "label_trailing_m" || name == "label_m_control") {
        gsl::owner<frontend::LabelWidget*> label{memory::make_owned<frontend::LabelWidget>()};
        std::printf("REACHED\n");
        std::fflush(stdout);
        label->change_caption(name == "label_trailing_m" ? "Bob\\m" : "Bob\\mA");
    } else if (name == "goal_list_int") {
        read_goals(int_goal_list_bytes());
    } else if (name == "goal_nodes_14") {
        read_goals(goals_bytes(one_goal(14, 8)));
    } else if (name == "goal_text_long") {
        read_goals(goals_bytes(one_goal(2, 300)));
    } else if (name == "goal_control") {
        read_goals(goals_bytes(one_goal(13, 8)));
    } else if (name == "goal_round_trip") {
        // (round FIX-TEXT) what the goal writer writes conforms to the schema the reader asks for
        auto* editor = static_cast<park_editing::ObjectiveAuthoring*>(park_editing::ObjectiveAuthoring::fabricate());
        const uint32_t level = checksums::hash_from_text("Load_sch");
        const std::vector<uint8_t> bytes = goals_bytes(one_goal(13, 8));
        editor->read_level_goals_from_buffer(level, bytes.data(), bytes.size());
        gsl::owner<script::Struct*> written = script::new_struct();
        std::printf("REACHED\n");
        std::fflush(stdout);
        editor->write_level_goals(level, written);
        script::Array* list = nullptr;
        const bool one = written->fetch_list(kGoalList, &list, 0) && list && list->extent() == 1;
        const bool conforms = script::schema::check(written, park_editing::received_goals_shape()).why == nullptr;
        std::printf("goal_round_trip    one goal written: %s, conforms: %s\n", one ? "yes" : "no", conforms ? "yes" : "no");
        if (!one || !conforms) {
            return 4;
        }
    } else if (name == "reader_list_int" || name == "reader_nodes_14" || name == "reader_text_long") {
        // (round FIX-TEXT) the goal reader itself, past the schema: bounded on its own
        gsl::owner<script::Struct*> goal = name == "reader_nodes_14"   ? one_goal(14, 8)
                                           : name == "reader_text_long" ? one_goal(2, 300)
                                                                        : script::new_struct();
        script::Array* list = nullptr;
        script::Struct* entry = nullptr;
        if (name == "reader_list_int") {
            gsl::owner<script::Array*> ints = script::new_array();
            ints->configure_size_kind(1, script::QbValueKind::kInteger);
            ints->set_element(0, 0x41414141U);
            goal->append_array_ref(kGoalList, ints);
        }
        goal->fetch_list(kGoalList, &list, 0);
        entry = list->struct_at(0);
        auto* editor = static_cast<park_editing::ObjectiveAuthoring*>(park_editing::ObjectiveAuthoring::fabricate());
        std::printf("REACHED\n");
        std::fflush(stdout);
        editor->goals().at(0).decode_from_struct(entry);
    } else {
        std::printf("unknown case\n");
        return 2;
    }
    std::printf("RETURNED\n");
    std::fflush(stdout);
    return 0;
}

// --- the parent ----------------------------------------------------------------------------------------------------

struct Outcome {
    bool reached = false;
    bool returned = false;
    int exit_code = 0;
};

Outcome run_child(const std::string& self, const std::string& name)
{
    const std::string command = "\"\"" + self + "\" --case " + name + " 2>&1\"";
    Outcome outcome;
    FILE* pipe = _popen(command.c_str(), "r");
    if (!pipe) {
        return outcome;
    }
    std::array<char, 512> line{};
    while (std::fgets(line.data(), static_cast<int>(line.size()), pipe)) {
        outcome.reached = outcome.reached || std::strncmp(line.data(), "REACHED", 7) == 0;
        outcome.returned = outcome.returned || std::strncmp(line.data(), "RETURNED", 8) == 0;
    }
    outcome.exit_code = _pclose(pipe);
    return outcome;
}

void expect_child(const std::string& self, const std::string& name, bool returns, const char* finding)
{
    const Outcome outcome = run_child(self, name);
    check(outcome.reached, name + ": the case reached its call");
    if (returns) {
        check(outcome.returned && outcome.exit_code == 0, name + ": returns (control)");
        std::printf("%-18s returns (control)\n", name.c_str());
    } else {
        check(!outcome.returned && outcome.exit_code != 0,
              name + ": ends the game (" + finding + ", open) - if this fails the finding may be fixed: flip it");
        std::printf("%-18s ends the process, exit 0x%08X - %s (open)\n", name.c_str(),
                    static_cast<unsigned>(outcome.exit_code), finding);
    }
}

// The type confusion itself, in-process: GoalList=[0x41414141] passes the network decoder, and the reader's
// struct_at(0) is that integer as a Struct*.
void check_goal_list_confusion()
{
    const std::vector<uint8_t> bytes = int_goal_list_bytes();
    gsl::owner<script::Struct*> params = script::new_struct();
    script::decode_from_bytes(params, bytes.data(), bytes.size());
    script::Array* goals = nullptr;
    const bool found = params->fetch_list(kGoalList, &goals, 0);
    check(found && goals && goals->extent() == 1, "0x87: an integer GoalList passes the network decoder");
    if (found && goals) {
        const auto pointer = reinterpret_cast<uintptr_t>(goals->struct_at(0));
        check(pointer == 0U, "0x87: struct_at(0) of the integer array is null, not the peer's integer as a Struct* "
                             "(RT-A-01, fixed: Array's accessors are kind-checked)");
        std::printf("goal_list_confusion struct_at(0) = 0x%llX (null: kind-checked) (fixed)\n",
                    static_cast<unsigned long long>(pointer));
    }
    script::free_struct(params);
}

// --- round FIX-TEXT's rules, in-process ----------------------------------------------------------------------------

void define_symbol(uint32_t name, script::QbValueKind kind, script::Cell value)
{
    script::SymbolTableEntry* symbol = script::create_symbol(name);
    symbol->set_type(kind);
    symbol->value() = value;
}

// RT-D D-2: a level from the network is a level the level select lists (or the created park) - not any script.
void check_network_levels()
{
    const uint32_t listed = checksums::hash_from_text("Load_Listed");
    const uint32_t evil = checksums::hash_from_text("select_skater_menu_back");
    define_symbol(listed, script::QbValueKind::kScriptBody, script::Cell{});
    define_symbol(evil, script::QbValueKind::kScriptBody, script::Cell{});
    gsl::owner<script::Array*> levels = script::new_array();
    levels->configure_size_kind(1, script::QbValueKind::kStruct);
    gsl::owner<script::Struct*> entry = script::new_struct();
    entry->put_name_key(checksums::Name{kLevel}, listed);
    levels->set_struct(0, entry);
    define_symbol(checksums::hash_from_text("level_select_menu_level_info"), script::QbValueKind::kArray,
                  script::Cell::of(levels));
    check(online::Hub::is_network_level(listed), "D-2: a listed level is a network level");
    check(!online::Hub::is_network_level(evil), "D-2: any other script is not a network level");
    check(online::Hub::is_network_level(checksums::hash_from_text("load_sk5ed_gameplay")),
          "D-2: the created park is a network level");
    // The client's rule (0x46 / 0x33): the same, through the inbound check every message passes, whoever sends it.
    const online::guards::Lookups& game = online::guards::game_lookups();
    check(game.level_exists_(listed) && !game.level_exists_(evil), "D-2: the inbound level lookup asks the same");
    for (const char* sender : {"a THUG2 host", "a THUGPRO host", "a host of ours"}) {
        std::array<uint8_t, 8> body{};
        std::memcpy(body.data(), &evil, sizeof(evil));
        online::inbound::Lookups lookups{.level_exists = [](void*, uint32_t name) {
            return online::guards::game_lookups().level_exists_(name);
        }};
        const online::inbound::Verdict verdict = online::inbound::check_message(
            online::inbound::find_rule(online::MessageId::kLevelSwitch, false), body, lookups);
        check(verdict.action == online::inbound::Action::kLeaveServer,
              std::string("D-2: a level switch naming a script, from ") + sender + ", is refused (the server left)");
    }
    // C4QUIT: our own server (in this process) names the main menu on every quit - its own level choice, any level
    // script; another game's server still only a network level.
    const uint32_t main_menu = checksums::hash_from_text("Load_MainMenu");
    define_symbol(main_menu, script::QbValueKind::kScriptBody, script::Cell{});
    check(online::guards::level_allowed(main_menu, true), "C4QUIT: our own server's Load_MainMenu is loaded");
    check(online::guards::level_allowed(listed, true), "C4QUIT: our own server's listed level is loaded");
    check(!online::guards::level_allowed(main_menu, false), "C4QUIT: another server's Load_MainMenu leaves it");
    check(!online::guards::level_allowed(checksums::hash_from_text("Load_NoSuchLevel"), true),
          "C4QUIT: a level with no load script is refused, whoever sends it");
}

// QUITNET: a message for the host with no guest (the server left, a level still running) is dropped - nothing is called
// through the gone guest - and a guest's clock read for a callee that ignores it is 0.
void check_gone_guest()
{
    net::NetMessageInfo desc;
    desc.set_ident(online::MessageId::kTerrainSound);
    net::send_to_host(nullptr, &desc);
    net::send_to_host(nullptr, &desc); // (logged once)
    net::send_bulk_to_host(nullptr, {.msg_id = online::MessageId::kTrickObjects,
                                     .size = 0,
                                     .data = nullptr,
                                     .desc = "test",
                                     .group_id = online::MessageGroup::kGame,
                                     .queue_all_pieces = true,
                                     .borrow_caller_buffer = false});
    check(net::guest_clock(nullptr) == 0U, "QUITNET: a gone guest's clock reads 0");
}

// RT-A-06: 0x77's structure must be a special item's details.
void check_special_item_details()
{
    const uint32_t details = checksums::hash_from_text("Probe_details");
    const uint32_t other = checksums::hash_from_text("SomeParticleParams");
    gsl::owner<script::Struct*> item = script::new_struct();
    item->put_name_key(checksums::Name{0x12B4E660}, 0xEF59C100); // Class = GameObject
    item->put_name_key(checksums::Name{0x7321A8D6}, 0xF27A294D); // Type = SpecialItem
    define_symbol(details, script::QbValueKind::kStruct, script::Cell::of(item));
    gsl::owner<script::Struct*> particles = script::new_struct();
    particles->put_int(checksums::Name{checksums::hash_from_text("count")}, 3);
    define_symbol(other, script::QbValueKind::kStruct, script::Cell::of(particles));
    const online::guards::Lookups& game = online::guards::game_lookups();
    check(game.structure_exists_(details), "RT-A-06: a special item's details are admitted");
    check(!game.structure_exists_(other), "RT-A-06: any other global structure is refused");
}

// RT-A-08: a sender's 0x49s within its budget.
void check_spawn_budget()
{
    namespace rs = online::remote_scripts;
    rs::forget_spawn_budgets();
    int admitted = 0;
    for (int i = 0; i < 100; ++i) {
        admitted += rs::within_spawn_budget(1, 1000, rs::kClientSpawns) ? 1 : 0;
    }
    check(admitted == 16, "RT-A-08: a burst of 100 triggers in one moment: 16 admitted");
    check(rs::within_spawn_budget(1, 1500, rs::kClientSpawns) && rs::within_spawn_budget(2, 1000, rs::kClientSpawns),
          "RT-A-08: the budget refills with time, and each sender has its own");
    rs::forget_spawn_budgets();
}

// RT-A-09 / -02: create_console_message's parameters from a THUGPRO host.
void check_console_params()
{
    namespace rs = online::remote_scripts;
    const uint32_t console = 0xCCB19938;
    define_symbol(console, script::QbValueKind::kScriptBody, script::Cell{});
    online::thugpro::set_peer_mode_override(1);
    const online::RunScript message{.name = console, .object_id = 0xFFFFFFFFU};
    const auto params_with = [](auto&& fill) {
        gsl::owner<script::Struct*> params = script::new_struct();
        fill(params);
        return params;
    };
    gsl::owner<script::Struct*> good = params_with([](script::Struct* p) {
        p->append_word(0xC4745838, "gg Bob\\m");
        p->push_float(checksums::Name{0x906B67BA}, 3.0F);
        p->put_name_key(checksums::Name{0}, 0x6FC385DD); // wait_and_die
    });
    const bool admitted = rs::admit_run(message, good, true);
    const char* text = nullptr;
    good->fetch_text(0xC4745838, &text, 0);
    check(admitted && text && std::strcmp(text, "gg Bob/m") == 0,
          "RT-A-09: a console message admitted, its text made safe (a trailing \\m drawn)");
    script::free_struct(good);
    gsl::owner<script::Struct*> forever = params_with([](script::Struct* p) {
        p->put_name_key(checksums::Name{0}, checksums::hash_from_text("dont_die"));
    });
    check(!rs::admit_run(message, forever, true), "RT-A-09: dont_die refused");
    script::free_struct(forever);
    gsl::owner<script::Struct*> nan_time = params_with([](script::Struct* p) {
        p->push_float(checksums::Name{0x906B67BA}, std::numeric_limits<float>::quiet_NaN());
    });
    check(!rs::admit_run(message, nan_time, true), "RT-A-09: a NaN time refused");
    script::free_struct(nan_time);
    gsl::owner<script::Struct*> colour = params_with([](script::Struct* p) {
        gsl::owner<script::Array*> rgba = script::new_array();
        rgba->configure_size_kind(4, script::QbValueKind::kInteger);
        rgba->set_element(0, 300);
        p->append_array_ref(0x3F6BCDBA, rgba);
    });
    check(!rs::admit_run(message, colour, true), "RT-A-09: a colour channel past 255 refused");
    script::free_struct(colour);
    online::thugpro::set_peer_mode_override(-1);
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    if (argc == 3 && std::strcmp(argv[1], "--case") == 0) {
        return run_case(argv[2]);
    }
    const std::string self = argv[0];
    set_up();
    check_goal_list_confusion();
    check_network_levels();
    check_gone_guest();
    check_special_item_details();
    check_spawn_budget();
    check_console_params();
    // (round FIX-TEXT: the five findings below fixed - each case flipped to "returns")
    expect_child(self, "chat_long_word", true, "RT-A-03 a 100+ character word in a chat / console line");
    expect_child(self, "label_trailing_m", true, "RT-A-02 a text element's text ending \\m");
    expect_child(self, "label_m_control", true, "");
    expect_child(self, "goal_list_int", true, "RT-A-01 0x87 GoalList of integers read as structure pointers");
    expect_child(self, "goal_nodes_14", true, "RT-A-01 0x87 a goal with 14 node_positions");
    expect_child(self, "goal_text_long", true, "RT-A-01 0x87 a goal text of 300 characters");
    expect_child(self, "goal_control", true, "");
    expect_child(self, "goal_round_trip", true, "");
    expect_child(self, "reader_list_int", true, "");
    expect_child(self, "reader_nodes_14", true, "");
    expect_child(self, "reader_text_long", true, "");
    std::printf("rt-a check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
