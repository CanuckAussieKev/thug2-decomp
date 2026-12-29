// NOT ORIGINAL - part of thug2_editor_check.exe (src/editor/check): the level editor's script file rules
// (editor/level_editor_script_rules.h, round EDSCRIPT), offline:
//   - blocks: a record written and read back whole (every when, every step); a malformed one refused with its reason;
//     fresh ids; what is wrong with a block given the level;
//   - the TypeScript: a block's script runs its steps on its owner (an object's own commands as members), the setup
//     puts each object block's handler on its object, a script goal's add script adds it to the goal manager with its
//     type's parameters, its hooks spawn the goal blocks; the commands region binds every command called;
//   - the file: regions written into a new file under its header, written again as they are (no change), replaced
//     when they change, dropped when the editor has them no more; a region edited by hand kept (and reported); the
//     modder's text outside the regions kept; a file with a broken marker refused;
//   - the scripts a file defines, and a compile error's line and message;
//   - (round EDSCRIPT2) a node's one editor script (editor/level_editor_node_script_rules.h): its own script called
//     first with its arguments, then the speed-up, then the gap ends; none of its own: the parts alone; the .qb image.
// Run from editor_check.cpp's main (script_checks()). `--sample-ts` prints a sample file of every kind of
// region (the tools' test compiles it with the content pipeline's compile_qb).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checksums.h"
#include "editor/level_editor_node_script_rules.h"
#include "editor/level_editor_script_rules.h"

namespace {

namespace sr = frontend::level_editor::script_rules;
using sr::Block;
using sr::Do;
using sr::Step;
using sr::When;

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

int count_of(const std::string& text, const std::string& part)
{
    int n = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
        ++n;
    }
    return n;
}

// The seals-and-fish pair: A moves a payload when the skater comes near and tells B; B swims off and counts.
std::vector<Block> sample_blocks()
{
    Block a;
    a.id = "ed_block01";
    a.owner = "Seal01";
    a.when = When::kNear;
    a.radius = 12.0F;
    a.steps = {{.what = Do::kAnim, .name = "Seal_Wave"},
               {.what = Do::kMove, .target = "Fish01", .offset = {.x = 0.0F, .y = 50.0F, .z = 0.0F}, .amount = 20.0F},
               {.what = Do::kSend, .target = "Fish01", .name = "ED_FishGo"},
               {.what = Do::kSay, .text = "Nice one!"}};
    Block b;
    b.id = "ed_block02";
    b.owner = "Fish01";
    b.when = When::kEvent;
    b.event = "ED_FishGo";
    b.steps = {{.what = Do::kPath, .name = "FishPath01", .amount = 15.0F},
               {.what = Do::kSound, .name = "Splash"},
               {.what = Do::kWait, .amount = 0.5F},
               {.what = Do::kCount, .name = "ed_goal01"}};
    Block c;
    c.id = "ed_block03";
    c.owner = "ed_trigger01";
    c.when = When::kEntered;
    c.steps = {{.what = Do::kSetOn, .name = "Ramps"}, {.what = Do::kSetOff, .name = "Boxes"}};
    Block d;
    d.id = "ed_block04";
    d.owner = "Seal01";
    d.when = When::kGoalWon;
    d.goal = "ed_goal01";
    d.steps = {{.what = Do::kAnim, .name = "Seal_Clap", .cycle = true}};
    return {a, b, c, d};
}

sr::GoalScript sample_goal()
{
    sr::GoalScript goal;
    goal.id = "ed_goal01";
    goal.kind = "counter";
    goal.params_global = "goal_counter_genericParams";
    goal.name = "Feed the Seals";
    goal.text = "Get the fish to 3 seals";
    goal.win = "Seals fed!";
    goal.time = 120;
    goal.count = 3;
    goal.reward = 500;
    goal.pro_node = "ed_goal01_play_pro";
    goal.restart_node = "ed_goal01_play_restart";
    goal.has_start_cam = true;
    goal.start_cam = {.target = {.x = 1.0F, .y = 2.0F, .z = 3.0F}, .position = {.x = 0.0F, .y = 100.0F, .z = -200.0F}};
    goal.on_start = {{.script = "ed_block05", .object = {}}};
    goal.on_won = {{.script = "ed_block04", .object = "Seal01"}};
    goal.unlocks = {"ed_goal02"};
    goal.start_sets = {{.create = true, .set = "Ramps"}};
    goal.end_sets = {{.create = false, .set = "Ramps"}};
    goal.keep_sets = true;
    return goal;
}

sr::Writer sample_writer(sr::Lang lang = sr::Lang::kTs)
{
    sr::Writer writer;
    writer.lang = lang;
    writer.path_nodes = [](const std::string& first) {
        return first == "FishPath01" ? std::vector<std::string>{"FishPath01", "FishPath02", "FishPath03"}
                                     : std::vector<std::string>{first};
    };
    writer.is_object = [](const std::string& name) { return name != "ed_trigger01"; };
    return writer;
}

} // namespace

// (round QEDIT: in either language - q_checks.cpp writes the Q sample)
std::vector<sr::Region> sample_regions(sr::Lang lang = sr::Lang::kTs)
{
    std::vector<sr::Region> regions;
    const sr::Writer writer = sample_writer(lang);
    const std::vector<Block> blocks = sample_blocks();
    for (const Block& block : blocks) {
        regions.push_back(sr::block_region(block, writer));
    }
    regions.push_back(sr::setup_region(blocks, lang));
    regions.push_back(sr::goal_region(sample_goal(), lang));
    sr::GoalScript gaps;
    gaps.id = "ed_goal02";
    gaps.kind = "gaps";
    gaps.params_global = "Goal_Gaps_genericParams";
    gaps.name = "Gap Hunt";
    gaps.pro_node = "ed_goal02_play_pro";
    gaps.restart_node = "ed_goal02_play_restart";
    gaps.gaps = {"ed_gap01", "BO_Gap_Rail"};
    gaps.locked = true;
    regions.push_back(sr::goal_region(gaps, lang));
    sr::GoalScript race;
    race.id = "ed_goal03";
    race.kind = "race";
    race.params_global = "Goal_Race_GenericParams";
    race.name = "Race";
    race.pro_node = "ed_goal03_play_pro";
    race.restart_node = "ed_goal03_play_restart";
    race.checkpoints = {"ed_goal03_play_cp1", "ed_goal03_play_cp2"};
    race.laps = 2;
    regions.push_back(sr::goal_region(race, lang));
    if (lang == sr::Lang::kTs) {
        regions.insert(regions.begin(), sr::commands_region(regions));
    }
    return regions;
}

namespace {

// (round EDHINTS) the commands region leaves out what the file's own lines bind (TypeScript refuses a name bound twice)
void check_commands_region()
{
    const std::vector<sr::Region> regions = sample_regions();
    const sr::Region all = sr::commands_region({regions.begin() + 1, regions.end()});
    const sr::Region without = sr::commands_region({regions.begin() + 1, regions.end()}, {"Wait"});
    const auto binds_wait = [](const std::string& body) { return body.find(" Wait,") != std::string::npos || body.find(" Wait }") != std::string::npos; };
    expect(binds_wait(all.body) && !binds_wait(without.body) &&
               without.body.starts_with("const { ") && without.body.size() < all.body.size(),
           "the commands region binds what the file's own lines don't: " + without.body);
}

void check_records()
{
    for (const Block& block : sample_blocks()) {
        Block back;
        std::string why;
        const std::string record = sr::block_record(block);
        expect(sr::read_block_record(record, &back, &why) && sr::same_block(block, back),
               "a block's record reads back as it was: " + record);
    }
    for (int k = 0; k < sr::kWhens; ++k) {
        When back = When::kNear;
        const auto when = static_cast<When>(k);
        expect(sr::when_from_word(sr::when_word(when), &back) && back == when, std::string("when word ") + sr::when_word(when));
    }
    for (int k = 0; k < sr::kDos; ++k) {
        Do back = Do::kWait;
        const auto what = static_cast<Do>(k);
        expect(sr::do_from_word(sr::do_word(what), &back) && back == what, std::string("step word ") + sr::do_word(what));
    }
    const std::vector<std::pair<std::string, std::string>> bad = {
        {"block", "no id"},
        {"block ed_block01 when=near do=\"\"", "no owner"},
        {"block ed_block01 owner=Seal01 do=\"\"", "no when"},
        {"block ed_block01 owner=Seal01 when=sometimes do=\"\"", "an unknown when"},
        {"block ed_block01 owner=Seal01 when=event do=\"\"", "an event block with no event"},
        {"block ed_block01 owner=Seal01 when=won do=\"\"", "a goal block with no goal"},
        {"block ed_block01 owner=Seal01 when=near radius=-3 do=\"\"", "a radius below 0"},
        {"block ed_block01 owner=Seal01 owner=Fish01 when=near do=\"\"", "a key twice"},
        {"block ed_block01 owner=Seal01 when=near do=\"fly away\"", "an unknown step"},
        {"block ed_block01 owner=Seal01 when=near do=\"move 1,2 10\"", "a move with two coordinates"},
        {"block 9lives owner=Seal01 when=near do=\"\"", "an id that isn't a name"},
    };
    for (const auto& [text, what] : bad) {
        Block back;
        std::string why;
        expect(!sr::read_block_record(text, &back, &why) && !why.empty(), "refused: " + what + " (" + why + ")");
    }
    Block later;
    std::string why;
    expect(sr::read_block_record("block ed_block01 owner=Seal01 when=near colour=red do=\"wait 1\"", &later, &why) &&
               later.steps.size() == 1,
           "a later build's key is skipped");
    expect(sr::fresh_block_id({}) == "ed_block01", "the first block id");
    std::vector<Block> taken = sample_blocks();
    expect(sr::fresh_block_id(taken) == "ed_block05", "a fresh id past the taken ones");
    expect(sr::clean_say("say \"hi\"; #now\\") == "say hi now", "a say line loses what a record can't keep");
    expect(sr::clean_say(std::string(200, 'a')).size() == sr::kMaxSayText, "a say line is cut to its length");
    expect(sr::valid_name("Seal_01") && !sr::valid_name("1seal") && !sr::valid_name("se al") && !sr::valid_name(""),
           "names: a letter first, letters, digits and _");
}

void check_problems()
{
    sr::Facts facts;
    facts.is_object = [](const std::string& name) { return name == "Seal01" || name == "Fish01"; };
    facts.is_trigger = [](const std::string& name) { return name == "ed_trigger01"; };
    facts.is_goal = [](const std::string& id) { return id == "ed_goal01"; };
    facts.is_counter_goal = [](const std::string& id) { return id == "ed_goal01"; };
    for (const Block& block : sample_blocks()) {
        expect(sr::block_problem(block, facts).empty(), "a sound block has no problem: " + block.id);
    }
    Block block = sample_blocks().front();
    block.owner = "Nobody";
    expect(has(sr::block_problem(block, facts), "no object"), "a block on nothing");
    block = sample_blocks().front();
    block.owner = "ed_trigger01";
    expect(has(sr::block_problem(block, facts), "needs an object"), "a near block on a trigger");
    block = sample_blocks().at(2);
    block.owner = "Seal01";
    expect(has(sr::block_problem(block, facts), "trigger"), "an entered block on an object");
    block = sample_blocks().front();
    block.steps.clear();
    expect(has(sr::block_problem(block, facts), "nothing"), "a block with no steps");
    block = sample_blocks().at(1);
    block.steps.back().name = "ed_goal09";
    expect(has(sr::block_problem(block, facts), "counter goal"), "a count of no counter goal");
    block = sample_blocks().front();
    block.steps.at(2).target = "Nobody";
    expect(has(sr::block_problem(block, facts), "isn't an object"), "an event sent to nothing");
    block = sample_blocks().back();
    block.goal = "ed_goal09";
    expect(has(sr::block_problem(block, facts), "no script goal"), "a goal block of no goal");
    // An object without a motion / animation component: the move or animation would be skipped in the game.
    facts.has = [](const std::string& name, sr::Needs needs) { return name != "Seal01" || needs == sr::Needs::kNothing; };
    expect(sr::do_needs(sr::Do::kMove) == sr::Needs::kMotion && sr::do_needs(sr::Do::kPath) == sr::Needs::kMotion &&
               sr::do_needs(sr::Do::kAnim) == sr::Needs::kAnimation && sr::do_needs(sr::Do::kSay) == sr::Needs::kNothing,
           "which steps need a motion / animation component");
    block = {};
    block.id = "ed_block09";
    block.owner = "Fish01";
    block.when = sr::When::kNear;
    sr::Step move;
    move.what = sr::Do::kMove;
    move.target = "Seal01";
    block.steps.push_back(move);
    expect(has(sr::block_problem(block, facts), "needs an object that moves (Seal01"), "a move of an object without motion");
    block.steps.front().target = "Fish01";
    expect(sr::block_problem(block, facts).empty(), "a move of an object with motion");
}

void check_typescript()
{
    const std::vector<sr::Region> regions = sample_regions();
    auto body_of = [&](const std::string& kind, const std::string& key) {
        for (const sr::Region& region : regions) {
            if (region.kind == kind && region.key == key) {
                return region.body;
            }
        }
        return std::string();
    };
    const std::string a = body_of("block", "ed_block01");
    expect(has(a, "script(\"ed_block01\"") && has(a, "Obj_PlayAnim") && has(a, "Obj_WaitAnimFinished") &&
               has(a, "Obj_MoveToRelPos") && has(a, "SendException") && has(a, "create_panel_message"),
           "a block's script runs its steps");
    expect(!has(a.substr(a.find("Obj_MoveToRelPos")), "Obj_WaitMove"), "a target's move isn't waited for");
    const std::string b = body_of("block", "ed_block02");
    expect(count_of(b, "Obj_MoveToNode") == 3 && count_of(b, "Obj_WaitMove") == 3, "a path goes through each of its nodes");
    expect(has(b, "Obj_PlaySound") && has(b, "GoalManager_GotCounterObject") && has(b, "Wait("),
           "a sound on its object, a count, a wait");
    const std::string c = body_of("block", "ed_block03");
    expect(has(c, "create(") && has(c, "kill("), "a trigger block makes and takes away sets");
    const std::string d = body_of("block", "ed_block04");
    expect(has(d, "Obj_PlayAnim") && !has(d, "Obj_WaitAnimFinished"), "a looped animation isn't waited for");
    const std::string setup = body_of("setup", "blocks");
    expect(has(setup, "Obj_SetInnerRadius(12)") && has(setup, "ObjectInRadius") && has(setup, "ED_FishGo") &&
               count_of(setup, "Obj_SetObjectException") == 2,
           "the setup puts the near and event handlers on their objects (and no trigger's or goal's)");
    const std::string goal = body_of("goal", "ed_goal01");
    expect(has(goal, "script(\"ed_goal01_add\"") && has(goal, "GoalManager_AddGoal") && has(goal, "GoalManager_InitializeGoal") &&
               has(goal, "N.goal_counter_genericParams") && has(goal, "number: 3") && has(goal, "N.edited_goal") &&
               has(goal, "N.use_hud_counter") && has(goal, "reward_points: 500") && has(goal, "start_cam_anims"),
           "a counter goal's add script");
    expect(has(goal, "GoalManager_UnlockGoal({ name: N.ed_goal02 })") && has(goal, "Obj_SpawnScript(N.ed_block04)") &&
               has(goal, "SpawnScript(N.ed_block05)"),
           "its win unlocks the next and spawns the won block on its object; the start spawns its block");
    expect(has(goal, "ed_goal01_end_won") && has(goal, "GoalManager_HasWonGoal") && has(goal, "create({ prefix: \"Ramps\" })"),
           "its sets made at the start and kept after a win");
    const std::string gaps = body_of("goal", "ed_goal02");
    expect(has(gaps, "N.unlocked_by_another") && has(gaps, "ed_gap01_Success") && has(gaps, "BO_Gap_Rail_Success") &&
               has(gaps, "N.got_2") && has(gaps, "KillSpawnedScript"),
           "a gaps goal: locked, each gap's success sets its flag, the watcher goes at the end");
    const std::string race = body_of("goal", "ed_goal03");
    expect(has(race, "race_waypoints") && has(race, "ed_goal03_play_cp2") && has(race, "race_total_laps: 2"), "a race goal");
    const std::string commands = body_of("commands", "editor");
    expect(has(commands, "GoalManager_AddGoal") && has(commands, "SendException") && has(commands, "create_panel_message") &&
               has(commands, "Obj_PlayAnim") && !has(commands, "{ on,") && !has(commands, ", on,") && !has(commands, ", on }"),
           "the commands region binds the commands called bare (the owner's members too), not on()");
    expect(!has(a, "Ped_StopMoving") && !has(b, "Ped_StopMoving"), "objects that don't walk a path: no walk stopped");

    // (EDSCRIPT2) a ped's own move and a move of another ped: the walk stopped first (its ped logic overrides a move)
    sr::Writer peds = sample_writer();
    peds.walks_path = [](const std::string& name) { return name == "Ped01" || name == "Ped02"; };
    Block walker;
    walker.id = "ed_block09";
    walker.owner = "Ped01";
    walker.when = When::kEvent;
    walker.event = "ED_Word";
    walker.steps = {{.what = Do::kMove, .offset = {.x = 0.0F, .y = 40.0F, .z = 0.0F}, .amount = 20.0F},
                    {.what = Do::kPath, .target = "Ped02", .name = "FishPath01", .amount = 10.0F},
                    {.what = Do::kMove, .target = "Fish01", .offset = {.x = 1.0F, .y = 0.0F, .z = 0.0F}, .amount = 5.0F}};
    const std::string w = sr::block_region(walker, peds).body;
    expect(w.find("Ped_StopMoving()") < w.find("Obj_MoveToRelPos(vec(0, 40, 0)"),
           "a ped's own move: its walk stopped before");
    expect(w.find("on(N.Ped02).Ped_StopMoving()") < w.find("on(N.Ped02).Obj_MoveToNode"),
           "another ped's path: its walk stopped before");
    expect(count_of(w, "Ped_StopMoving") == 2, "an object that doesn't walk: its move alone");
    expect(!has(w, "Ped_StartMoving"), "a stopped ped stays put unless it walks on");

    // (EDSCRIPT2) "then walk on": after its own (waited) move, the ped carries on along its path
    Block on_again = walker;
    on_again.steps = {{.what = Do::kMove, .offset = {.x = 0.0F, .y = 40.0F, .z = 0.0F}, .amount = 20.0F, .walk_on = true}};
    const std::string again = sr::block_region(on_again, peds).body;
    expect(again.find("Ped_StopMoving()") < again.find("Obj_WaitMove()") &&
               again.find("Obj_WaitMove()") < again.find("Ped_StartMoving()"),
           "walk on: stopped, moved, waited, then walking again");
    on_again.owner = "Fish01";
    expect(!has(sr::block_region(on_again, peds).body, "Ped_StartMoving"), "walk on: nothing for an object that doesn't walk");
    sr::Step read;
    std::string why;
    expect(sr::read_step("move 0,40,0 20 walk", &read, &why) && read.walk_on && sr::step_text(read) == "move 0,40,0 20 walk",
           "walk on: written and read back");
    expect(sr::read_step("path FishPath01 10 walk", &read, &why) && read.walk_on, "walk on: on a path too");
    expect(!sr::read_step("move@Ped02 0,40,0 20 walk", &read, &why), "walk on: refused on another object's move");
    expect(sr::read_step("move 0,40,0 20", &read, &why) && !read.walk_on, "no walk on by default");

    // (EDSCRIPT3) a block on a radius fires once each time the skater comes in: its exception taken off first, the way
    // out set last (twice the radius), and the way out puts it back - the proximity event is posted every frame inside
    Block near = walker;
    near.when = When::kNear;
    near.radius = 10.0F;
    near.steps = {{.what = Do::kSend, .target = "Ped02", .name = "ED_Word"}};
    const std::string n = sr::block_region(near, peds).body;
    const std::size_t body_end = n.find("\n});");
    expect(n.find("Obj_ClearObjectException(N.ObjectInRadius)") < n.find("SendException"),
           "near: its exception taken off before its steps");
    expect(n.find("SendException") < n.find("Obj_SetOuterRadius(20)") &&
               n.find("Obj_SetObjectException({ Ex: N.ObjectOutofRadius, Scr: N.ed_block09_rearm })") < body_end,
           "near: the way out (twice the radius) set after its steps");
    const std::string rearm = n.substr(n.find("script(\"ed_block09_rearm\""));
    expect(has(rearm, "Obj_ClearObjectException(N.ObjectOutofRadius)") && has(rearm, "Obj_SetOuterRadius(0)") &&
               has(rearm, "Obj_SetObjectException({ Ex: N.ObjectInRadius, Scr: N.ed_block09 })"),
           "near: out of the radius, the block's exception put back");
    near.when = When::kTouched;
    const std::string t = sr::block_region(near, peds).body;
    expect(has(t, "Obj_ClearObjectException(N.ObjectInAvoidRadius)") && has(t, "Obj_SetOuterAvoidRadius(20)") &&
               has(t, "Ex: N.ObjectOutofAvoidRadius"),
           "touched: the same with the avoid radius");
    // Every When, by how its event comes: posted every frame while it holds (the proximity component's radius events:
    // object_proximity.cpp tick_frame) or once (a trigger box on the way in - level_editor_triggers.h; a projectile
    // hit - projectiles.qb projectile_hit_ped's BroadcastEvent; a sent event; a goal's hooks). A new When fails here
    // until it is put on one side.
    for (int k = 0; k < sr::kWhens; ++k) {
        const auto when = static_cast<When>(k);
        const bool polled = when == When::kNear || when == When::kTouched;
        near.when = when;
        near.event = "ED_Word";
        near.goal = "ed_goal01";
        const std::string body = sr::block_region(near, peds).body;
        const bool once_a_visit = has(body, "Obj_ClearObjectException") && has(body, "_rearm");
        expect(once_a_visit == (polled && sr::when_needs_object(when)),
               std::string("when ") + sr::when_word(when) + (polled ? ": fires once a visit" : ": its event comes once - nothing taken off"));
    }
}

// (EDSCRIPT2) a hand-written loop that can never wait: found, with its script and line; one that waits, ends or calls a
// script not
void check_endless_loops()
{
    auto is_command = [](const std::string& name) { return name == "SetFlag" || name == "printf"; };
    const std::string text = "import x;\n"
                             "script(\"spins\", function* (p) {\n"
                             "    while (true) {\n"
                             "        yield* SetFlag({ flag: N.a });\n"
                             "        yield* on(N.Ped01).printf(\"}\");\n"
                             "    }\n"
                             "});\n"
                             "script(\"waits\", function* (p) {\n"
                             "    while (true) {\n"
                             "        yield* SetFlag();\n"
                             "        yield* WaitOneGameFrame();\n"
                             "    }\n"
                             "});\n"
                             "script(\"ends\", function* (p) {\n"
                             "    while (true) {\n"
                             "        if (p.x) {\n"
                             "            break;\n"
                             "        }\n"
                             "    }\n"
                             "});\n"
                             "script(\"calls\", function* (p) {\n"
                             "    while (true) {\n"
                             "        yield* my_own_script();\n"
                             "    }\n"
                             "    // while (true) { }\n"
                             "});\n";
    const std::vector<std::string> found = sr::endless_loops(text, is_command);
    expect(found.size() == 1 && found.front() == "spins, line 3",
           "an endless loop without a wait found (its script and line); a wait, a break or a script call keep it off");
    expect(sr::endless_loops("script(\"x\", function* (p) {\n    while (true) {\n    }\n});\n", is_command).size() == 1,
           "an empty endless loop found");
}

void check_merge()
{
    const std::vector<sr::Region> regions = sample_regions();
    const std::string header = sr::file_header("Test Level");
    const sr::Merged first = sr::merge_file("", regions, header);
    expect(first.ok && first.text.starts_with(header) && first.by_hand.empty(), "a new file: the header, then the regions");
    expect(sr::merge_file(header, {}, header).ok, "the header itself has no line a marker could be read from");
    expect(count_of(first.text, "// editor:begin ") == static_cast<int>(regions.size()) &&
               count_of(first.text, "// editor:end ") == static_cast<int>(regions.size()),
           "every region marked");
    const sr::Merged again = sr::merge_file(first.text, regions, header);
    expect(again.ok && again.text == first.text, "written again as it is: no change");
    std::string crlf;
    for (char ch : first.text) {
        if (ch == '\n') {
            crlf += '\r';
        }
        crlf += ch;
    }
    const sr::Merged from_crlf = sr::merge_file(crlf, regions, header);
    expect(from_crlf.ok && from_crlf.by_hand.empty() && from_crlf.text == first.text, "a file saved with CRLF reads the same");
    // the modder's own script and a hand edit
    std::string edited = first.text + "\nscript(\"my_own\", function* (p) {\n    yield* Wait(1, N.seconds);\n});\n";
    const std::size_t say = edited.find("Nice one!");
    edited.replace(say, 9, "Great!");
    std::vector<sr::Region> changed = regions;
    for (sr::Region& region : changed) {
        if (region.key == "ed_block02") {
            region.body += "// changed\n";
        }
    }
    const sr::Merged merged = sr::merge_file(edited, changed, header);
    expect(merged.ok && merged.by_hand.size() == 1 && merged.by_hand.front() == "block ed_block01",
           "a region edited by hand is reported");
    expect(has(merged.text, "Great!") && !has(merged.text, "Nice one!"), "and kept as the modder made it");
    expect(has(merged.text, "script(\"my_own\"") && has(merged.text, "// changed"),
           "the modder's own script kept; a changed region written again");
    const sr::Merged kept_again = sr::merge_file(merged.text, changed, header);
    expect(kept_again.ok && kept_again.text == merged.text && kept_again.by_hand.size() == 1,
           "the hand-edited region stays hand-edited");
    std::vector<sr::Region> fewer;
    for (const sr::Region& region : changed) {
        if (region.key != "ed_block03") {
            fewer.push_back(region);
        }
    }
    const sr::Merged dropped = sr::merge_file(merged.text, fewer, header);
    expect(dropped.ok && !has(dropped.text, "script(\"ed_block03\"") && has(dropped.text, "Great!"),
           "a region the editor has no more is dropped (an edited one isn't)");
    std::vector<sr::Region> none;
    const sr::Merged emptied = sr::merge_file(merged.text, none, header);
    expect(emptied.ok && has(emptied.text, "script(\"my_own\"") && has(emptied.text, "Great!") &&
               !has(emptied.text, "script(\"ed_block02\""),
           "no regions: only the modder's text and the hand edit stay");
    const std::string broken = first.text.substr(0, first.text.rfind("// editor:end "));
    const sr::Merged refused = sr::merge_file(broken, regions, header);
    expect(!refused.ok && !refused.why.empty(), "a region with no end line: refused (" + refused.why + ")");
    const std::string twice = first.text + first.text.substr(first.text.find("// editor:begin block"));
    expect(!sr::merge_file(twice, regions, header).ok, "a region twice: refused");
    const std::vector<std::string> names = sr::script_names(merged.text);
    expect(std::ranges::find(names, "ed_block01") != names.end() && std::ranges::find(names, "my_own") != names.end() &&
               std::ranges::find(names, "ed_goal01_add") != names.end(),
           "the scripts a file defines");
    expect(sr::script_names("// script(\"not_this\"\nconst a = 'script(\"nor_this\"';\n").empty(),
           "a script name in a comment or a string isn't one");
}

void check_faults()
{
    int line = 0;
    std::string message;
    const std::string output = "node:internal/x:1\nTsFault [Error]: 0123ABCD.editor.ts:14: Wiat isn't a command this file "
                               "binds (const { Wiat } = cmd;)\n    at compile (compile_qb.js:10:5)\r\n";
    expect(sr::parse_fault(output, &line, &message) && line == 14 &&
               message == "Wiat isn't a command this file binds (const { Wiat } = cmd;)",
           "a compile error's line and message");
    expect(!sr::parse_fault("Error: Cannot find module 'x.ts'\n", &line, &message), "no line: none");
    // (EDSCRIPT2) the file waits for the layout: the scene up, its blocks and goals not in place yet - not written
    expect(!sr::may_use_file(0x34E098ECU, false, false), "the layout not in place yet: the file not written");
    expect(!sr::may_use_file(0U, false, true), "no level: not written");
    expect(!sr::may_use_file(0x34E098ECU, true, true), "layouts refused: not written");
    expect(sr::may_use_file(0x34E098ECU, false, true), "the edited copy up: written");
}

// A node's editor script (a rail point with a speed-up and a gap end: one script, its own called first).
void check_node_scripts()
{
    namespace ns = frontend::level_editor::node_scripts;
    expect(ns::script_name(0x00ABCDEFU) == "ed_node_00ABCDEF", "a node's script: ed_node_ and 8 digits");
    ns::Parts parts;
    parts.at(static_cast<std::size_t>(ns::Part::kTrigger)) = {0x16, 0x01, 0x02, 0x03, 0x04, 0x01}; // (a gap end)
    parts.at(static_cast<std::size_t>(ns::Part::kSpeed)) = {0x16, 0x0A, 0x0B, 0x0C, 0x0D, 0x01};   // (a speed-up)
    const std::vector<uint8_t> with_own = ns::body(0x11223344U, parts);
    const std::vector<uint8_t> expected = {0x16, 0x44, 0x33, 0x22, 0x11, 0x2C, 0x01, 0x16, 0x0A, 0x0B, 0x0C, 0x0D,
                                           0x01, 0x16, 0x01, 0x02, 0x03, 0x04, 0x01};
    expect(with_own == expected, "its own script first (<...> passed on), then the speed-up, then the gap end");
    const std::vector<uint8_t> alone = ns::body(0, parts);
    expect(alone.size() == 12 && alone.front() == 0x16 && alone.at(1) == 0x0A, "no own script: the parts alone");
    expect(!ns::any_part(ns::Parts{}) && ns::any_part(parts), "a node with nothing on it has no part");
    const std::vector<uint8_t> file = ns::qb_file({{.node = 0x00ABCDEFU, .original = 0, .parts = parts}});
    const uint32_t name = checksums::hash_from_text("ed_node_00ABCDEF");
    uint32_t first = 0;
    for (std::size_t i = 0; i < 4 && i + 2 < file.size(); ++i) {
        first |= static_cast<uint32_t>(file.at(i + 2)) << (8U * i);
    }
    const bool framed = file.size() > 8 && file.at(0) == 0x23 && file.at(1) == 0x16 && first == name &&
                        file.back() == 0x00;
    expect(framed, "the .qb image: script <name> ... endscript, its name, the end");
}

} // namespace

// Prints the sample file (every kind of region) for the tools' compile test.
bool print_sample(sr::Lang lang)
{
    const sr::Merged merged = sr::merge_file("", sample_regions(lang), sr::file_header("Sample", lang));
    if (!merged.ok) {
        return false;
    }
    std::printf("%s", merged.text.c_str()); // (stdout in text mode: CRLF on Windows - the test reads either)
    return true;
}

// Every check above; the number that failed.
int script_checks()
{
    check_records();
    check_commands_region();
    check_problems();
    check_typescript();
    check_endless_loops();
    check_merge();
    check_faults();
    check_node_scripts();
    std::printf("script rules: %d checks, %d failed\n", g_checked, g_failed);
    return g_failed;
}
