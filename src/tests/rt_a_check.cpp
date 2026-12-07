// NOT ORIGINAL - thug2_rt_a_check.exe (red-team round RT-A): what network data can make the script engine and the
// code it drives do, after round NETSEC - offline, no socket opened, no game data read. Each case runs the game's own
// function on what a peer can send. Cases that end the process (a checked index, a contract, a wild pointer) run in a
// child process (`--case <name>`): the parent checks that the child reached the call and how it ended.
//
// These cases document OPEN findings (out/pending/round-rt-a.md): each expects the CURRENT behaviour (the victim's
// game ends) and is marked "open". When a finding is fixed, flip its expectation to "returns".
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
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/struct_buffer.h"
#include "engine/ui/text_element.h"
#include "game/park_editing/goal_editor.h"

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
        check(pointer == 0x41414141U, "0x87: struct_at(0) of the integer array is the peer's integer as a Struct* "
                                      "(RT-A-01, open)");
        std::printf("goal_list_confusion struct_at(0) = 0x%llX (the peer's integer as a pointer) (open)\n",
                    static_cast<unsigned long long>(pointer));
    }
    script::free_struct(params);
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
    expect_child(self, "chat_long_word", false, "RT-A-03 a 100+ character word in a chat / console line");
    expect_child(self, "label_trailing_m", false, "RT-A-02 a text element's text ending \\m");
    expect_child(self, "label_m_control", true, "");
    expect_child(self, "goal_list_int", false, "RT-A-01 0x87 GoalList of integers read as structure pointers");
    expect_child(self, "goal_nodes_14", false, "RT-A-01 0x87 a goal with 14 node_positions");
    expect_child(self, "goal_text_long", false, "RT-A-01 0x87 a goal text of 300 characters");
    expect_child(self, "goal_control", true, "");
    std::printf("rt-a check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
