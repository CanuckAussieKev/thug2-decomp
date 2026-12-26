// The test-automation channel's commands run (devtools/automation.h): the conditions waited for, the front end, jump
// and camera commands and the start of each order. NOT ORIGINAL.

#include "build_info.h"
#include "devtools/automation.h"
#include "devtools/clip.h"
#include "devtools/console.h"
#include "devtools/twin.h"
#include "engine/gfx/screen.h"
#include <windows.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>
#include <array>
#include <span>
#include "game/front_end/front_end.h"
#include "engine/ui/screen_element.h"
#include "engine/ext/extension.h"
#include "game/front_end/start_level.h"
#include "game/online/lan_test.h"
#include "game/rider/rider.h"
#include "game/rider/test_view.h"
#include "base/core/down_cast.h"
#include "engine/objects/entity.h"
#include "game/skate/point_tally.h"
#include "game/skate/skate_module.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "engine/render/coll_line.h"
#include "engine/render/probe_ray.h"
#include "base/maths/vec4.h"
#include "engine/lists/key_map.h"
#include "game/world/trick_objects.h"
#include "devtools/screenshot.h"
#include "platform/crash.h"
#include "platform/run_log.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "devtools/automation_internal.h"
#include "game/goals/goal_manager.h"
#include "game/goals/objective.h"
#include "game/skate/ported_career.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/names.h"

namespace frontend::automation {
// What the source file's anonymous namespace held that its pieces share (automation_internal.h): visible as it was. (In
// each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::automation

namespace frontend::automation {
namespace {

constexpr std::size_t kDriftXIndex = 6;
constexpr std::size_t kDriftYIndex = 7;
constexpr std::size_t kDriftZIndex = 8;
constexpr std::size_t kTurnIndex = 9;    // (round MV) camera: the turn about the world's up a frame, degrees
constexpr std::size_t kMoveFramesIndex = 10; // ... and the frames it moves for (then held at its last pose)

constexpr std::uint32_t kGuardWord = 0xEEEEEEEEU; // put past the trick object list to see that it's left alone
constexpr std::size_t kStolenSize = 0x100;
constexpr std::size_t kTrickResultSize = 160;
constexpr std::size_t kStatusResultSize = 96;

constexpr int kReleaseFrames = 3;

bool condition_holds(const OrderCode& command)
{
    switch (command.condition) {
    case Condition::kReady:
        return get_state().menu_settled_;
    case Condition::kFrontEnd:
        return in_front_end();
    case Condition::kNewFrontend:
        return ext::screen_up(command.target);
    case Condition::kInGame: {
        auto* front_end = modules::front_end_instance().get();
        return (current_load_state() != 0U) && !in_front_end() && skater_present() &&
               !((front_end != nullptr) && front_end->is_paused());
    }
    case Condition::kLan:
        return online::lan_test::game_up();
    case Condition::kLanPlayers:
        return online::lan_test::game_up() && online::lan_test::player_count() >= std::atoi(command.target.c_str());
    case Condition::kPathReference: {
        // (round MV) the reference `pt ref` asked for is saved
        const render::rt::path::PathReferenceRequest asked = render::rt::path::path_reference_request();
        const render::rt::path::PathReferenceStatus status = render::rt::path::path_reference_status();
        return asked.samples > 0 && status.serial == asked.serial && !status.saved.empty();
    }
    case Condition::kStageMap: {
        std::string name = command.target;
        if (_strnicmp(name.c_str(), "load_", begin_level::kLoadPrefixLength) != 0) {
            name = "Load_" + name;
        }
        return current_load_state() == name_hash(name) && skater_present();
    }
    case Condition::kMenu: {
        ElementPtr holder;
        return find_element(id_checksum(command.target), &holder) != nullptr;
    }
    case Condition::kFocus: {
        const uint32_t id = id_checksum(command.target);
        std::vector<UiWidget*> focused;
        std::vector<UiWidget*> selected;
        focused_elements(&focused, &selected);
        for (const UiWidget* element : focused) {
            if (ident_no(element) == id) {
                return true;
            }
        }
        return std::ranges::any_of(selected, [&](const UiWidget* element) { return ident_no(element) == id; });
    }
    default:
        return false;
    }
}

// The condition has held long enough: a level / in game for a second in a row (the level's first frames - its intro
// camera, the skater set down - pass first), the others at once.
bool condition_met(Runner& runner)
{
    // (round HAZE) a level is there once its load is over: the loading screen down and its first frames shown (the cover
    // - render_pc/load_cover.h - lifted; the simulation held under it), and, after a `level`, a load begun since - the
    // level asked for again was "there" before its own load had begun (a measuring plan seeded the old level), and a
    // level's load-script state and skater are up while its first frames are still covered (Training: 341 frames)
    const bool level_shown =
        runner.command.condition != Condition::kStageMap ||
        (!loading_screen_up() && !render::level_cover::covered() &&
         (!runner.level_asked_ || render::level_cover::loading_screens() > runner.level_screens_));
    if (!level_shown || !condition_holds(runner.command)) {
        runner.counter = 0;
        return false;
    }
    const Condition condition = runner.command.condition;
    const int frames = condition == Condition::kStageMap || condition == Condition::kInGame ? kSettleFrames : 1;
    return ++runner.counter >= frames;
}

// `logtricks [count]` (a test of the graffiti change mask, TP-R7): one trick by
// skater 0 over the level's trick objects (every one, or the first `count` in the table's order), through the trick
// object manager's log_trick_objects as a skater's trick goes - more than THUG2's own mask held crashed there.
std::string log_tricks(int count, std::string* failed)
{
    auto* manager = objects::trick_spot_hub();
    if (!manager) {
        *failed = "no trick object manager";
        return "";
    }
    std::vector<uint32_t> objects;
    std::vector<void*> clusters;
    const lists::KeyMap& table = manager->object_clusters();
    for (int bucket = 0; bucket < (1 << table.bits()); ++bucket) {
        for (const lists::KeyMap::Item* item = &::core::at(table.bucket_run(), bucket); item; item = item->next) {
            if (!item->value) {
                continue;
            }
            objects.push_back(item->key);
            if (std::ranges::find(clusters, item->value) == clusters.end()) {
                clusters.push_back(item->value);
            }
        }
    }
    if (count > 0 && objects.size() > static_cast<size_t>(count)) {
        objects.resize(static_cast<size_t>(count));
    }
    const size_t asked = objects.size();
    objects.push_back(kGuardWord); // (past the list: must be left alone)
    std::array<uint8_t, kStolenSize> stolen = {};
    const uint32_t changed = manager->log_trick_objects(std::span<uint32_t>(objects).first(asked), stolen, 0, 1000000);
    if (::core::at(objects, asked) != kGuardWord) {
        *failed = "the word past the list was changed";
        return "";
    }
    std::array<char, kTrickResultSize> result{};
    text::format_to(result, "ok (%u trick objects of %u clusters in the level logged, %u changed hands)",
                    static_cast<unsigned>(asked), static_cast<unsigned>(clusters.size()), changed);
    return result.data();
}

// frontend: the new front end's command - refused, an error, or its result (false: not done yet).
bool run_frontend_command(Runner& runner, const OrderCode& command)
{
    bool done = true;
    const std::string result = ext::screen_command(command.target, &done);
    if (!done) {
        return false; // (Continue: once its screen is up)
    }
    if (result.starts_with("refused")) {
        get_fail(runner, result, true);
    } else if (result.starts_with("error")) {
        get_fail(runner, result, false);
    } else {
        get_finish(runner, result);
    }
    return true;
}

// hold: the button held for `frames` more (with any other held buttons; held already: its frames set again).
void start_hold(Runner& runner, const Button* button, int frames)
{
    auto same = std::ranges::find_if(runner.holds_, [button](const Runner::Hold& hold) { return hold.button == button; });
    if (same != runner.holds_.end()) {
        same->frames = frames;
    } else {
        runner.holds_.push_back({.button = button, .frames = frames});
    }
}

// jumpto: the skater put standing there (in a level with the skater), marked in a trace.
bool run_jump_to(Runner& runner, const OrderCode& command)
{
    if ((current_load_state() == 0U) || in_front_end() || !skater_present()) {
        get_fail(runner, "not in a level with the skater", false);
        return true;
    }
    const std::vector<float>& numbers = command.numbers;
    maths::Vec4 base{};
    if (!command.relative_to.empty()) { // (on <object>: relative to its position now)
        const auto* object = ::core::down_cast<objects::GameEntity>(objects::find_object(id_checksum(command.relative_to)));
        if (!object) {
            get_fail(runner, "no object " + command.relative_to, false);
            return true;
        }
        base = object->at_point();
    }
    frontend::test_view::Vec3 at = {};
    const frontend::test_view::Vec3 point = {
        .x = ::core::at(numbers, 0) + base.x, .y = ::core::at(numbers, 1) + base.y, .z = ::core::at(numbers, 2) + base.z};
    const bool air = command.target == "air"; // (heading and speed given: parse_teleport)
    const std::string failed =
        air ? frontend::test_view::drop_to(point, ::core::at(numbers, 3), ::core::at(numbers, 4), &at)
            : frontend::test_view::jump_to(point, numbers.size() > 3, numbers.size() > 3 ? ::core::at(numbers, 3) : 0.0F,
                                           &at, command.target == "board");
    if (!failed.empty()) {
        get_fail(runner, failed, false);
        return true;
    }
    std::array<char, kStatusResultSize> result{};
    if (air) {
        text::format_to(result, "ok (in the air at %.1f %.1f %.1f)", at.x, at.y, at.z);
    } else {
        text::format_to(result, "ok (standing at %.1f %.1f %.1f)", at.x, at.y, at.z);
    }
    if (fs::DiskStream* trace_file = trace_state().file.get()) { // (a trace marks each teleport: the rides it holds)
        fs::print_to(trace_file, "# %s -> %s\n", runner.text.c_str(), result.data());
        fs::disk().stream_flush(trace_file);
    }
    get_finish(runner, result.data());
    return true;
}

// NOT ORIGINAL (round C3COMP) - score <points>: the points added to the local skater's score (its run's total, what a
// competition's heat is judged on - EndCompetitionRun), as if skated; the result the new total.
bool run_score(Runner& runner, const OrderCode& command)
{
    if ((current_load_state() == 0U) || in_front_end() || !skater_present()) {
        get_fail(runner, "not in a level with the skater", false);
        return true;
    }
    objects::Rider* skater = modules::Skate::sole()->get_home_rider();
    modules::PointTally* score = skater ? skater->get_points_total() : nullptr;
    if (!score) {
        get_fail(runner, "the skater has no score", false);
        return true;
    }
    score->set_grand_total(score->get_total_score() + command.frames);
    std::array<char, kStatusResultSize> result{};
    text::format_to(result, "ok (score %d)", score->get_total_score());
    get_finish(runner, result.data());
    return true;
}

// NOT ORIGINAL (round T4GOALS3) - goal <name>: the level's goal started as its giver starts it when the skater takes
// the offer - the giver's accept script (THUG2's goal_accept_trigger, or the active career's own by its script_prefix:
// THPS4's thps4_goal_accept_trigger) with the goal's params, goal_id and force_start, which both games' accept scripts
// take to start a goal without the talk prompt's checks (score pot, on the ground). A locked goal is unlocked first, so
// any goal of the level can be run in a test (the channel is on in the workspaces only).
bool run_goal(Runner& runner, const OrderCode& command)
{
    if ((current_load_state() == 0U) || in_front_end() || !skater_present()) {
        get_fail(runner, "not in a level with the skater", false);
        return true;
    }
    static const uint32_t kAcceptTrigger = name_hash("goal_accept_trigger");
    static const uint32_t kGoalId = name_hash("goal_id");
    static const uint32_t kForceStart = name_hash("force_start");
    const uint32_t name = name_hash(command.target);
    goals::GoalManager* manager = goals::get_objective_board();
    goals::Objective* goal = manager ? manager->goals().get_pull(name) : nullptr;
    if (!goal) {
        get_fail(runner, "no goal " + command.target + " in this level", false);
        return true;
    }
    const uint32_t accept = ported_career::hook_script("goal_accept_trigger", kAcceptTrigger);
    if (!script::script_exists(accept)) {
        get_fail(runner, "no goal_accept_trigger script", false);
        return true;
    }
    const bool locked = goal->is_latched();
    if (locked) {
        goal->get_unlock();
    }
    script::StructPtr params = script::make_struct();
    params->append_structure_if_any(goal->fetch_args());
    params->put_name_key(checksums::Name{kGoalId}, name);
    params->put_name_key(checksums::Name{0U}, kForceStart);
    script::spawn_script(accept, params.get());
    std::string result = std::string("ok (") + script::find_checksum_name_or_unknown(accept) + (locked ? ", unlocked first)" : ")");
    get_finish(runner, result);
    return true;
}

// NOT ORIGINAL (round T4GOALS4) - bail [script]: the local skater's script goes to a bail script (default
// DoingTrickBail; a career with a script_prefix runs its own - ported_career::hook_script), as MakeSkaterGoto does: what
// a goal that a bail ends (a combo's letters, a gap) does after a real bail can be checked without skating one.
bool run_bail(Runner& runner, const OrderCode& command)
{
    if ((current_load_state() == 0U) || in_front_end() || !skater_present()) {
        get_fail(runner, "not in a level with the skater", false);
        return true;
    }
    objects::Rider* skater = modules::Skate::sole()->get_home_rider();
    const uint32_t bail = ported_career::hook_script(command.target.c_str(), name_hash(command.target));
    if (!skater || !script::script_exists(bail)) {
        get_fail(runner, "no skater or no script " + command.target, false);
        return true;
    }
    skater->switch_to_script(bail, nullptr);
    get_finish(runner, std::string("ok (") + script::find_checksum_name_or_unknown(bail) + ")");
    return true;
}

// NOT ORIGINAL - rtprobe / colprobe (ray tracing, R2): one ray through the ray-traced scene, or through the game's
// collision - the same arguments, so the two can be compared. (x, y, z) along (dx, dy, dz) up to `max`.
struct ProbeLine {
    std::array<float, 3> origin{};
    std::array<float, 3> unit{}; // (normalised)
    float reach = 0.0F;
};
constexpr float kDefaultProbeReach = 100000.0F;
constexpr std::size_t kProbeReachIndex = 6;
constexpr std::size_t kProbeResultSize = 192;

ProbeLine probe_line(const OrderCode& command)
{
    const std::vector<float>& numbers = command.numbers;
    const std::array<float, 3> way{::core::at(numbers, 3), ::core::at(numbers, 4), ::core::at(numbers, kDirectionZIndex)};
    const float length = std::sqrt((std::get<0>(way) * std::get<0>(way)) + (std::get<1>(way) * std::get<1>(way)) +
                                   (std::get<2>(way) * std::get<2>(way)));
    return {.origin = {::core::at(numbers, 0), ::core::at(numbers, 1), ::core::at(numbers, 2)},
            .unit = {std::get<0>(way) / length, std::get<1>(way) / length, std::get<2>(way) / length},
            .reach = numbers.size() > kProbeReachIndex ? ::core::at(numbers, kProbeReachIndex) : kDefaultProbeReach};
}

// A point along the line.
std::array<float, 3> along(const ProbeLine& line, float distance)
{
    return {std::get<0>(line.origin) + (std::get<0>(line.unit) * distance),
            std::get<1>(line.origin) + (std::get<1>(line.unit) * distance),
            std::get<2>(line.origin) + (std::get<2>(line.unit) * distance)};
}

bool run_ray_probe(Runner& runner, const OrderCode& command)
{
    render::rt::RayTracing* const backend = render::rt::ray_tracing();
    const ProbeLine line = probe_line(command);
    const render::rt::ProbeResult found =
        backend == nullptr ? render::rt::ProbeResult{}
                           : backend->probe({.origin = line.origin, .direction = line.unit, .max_distance = line.reach});
    if (!found.traced) {
        get_finish(runner, "no scene");
        return true;
    }
    if (!found.hit) {
        get_finish(runner, "miss");
        return true;
    }
    const std::array<float, 3> point = along(line, found.distance);
    std::array<char, kProbeResultSize> result{};
    text::format_to(result, "hit %.3f instance %u mesh %u material %u primitive %u point %.3f %.3f %.3f",
                    static_cast<double>(found.distance), found.instance, found.mesh, found.material, found.primitive,
                    static_cast<double>(std::get<0>(point)), static_cast<double>(std::get<1>(point)),
                    static_cast<double>(std::get<2>(point)));
    get_finish(runner, result.data());
    return true;
}

bool run_collision_probe(Runner& runner, const OrderCode& command)
{
    if ((current_load_state() == 0U) || in_front_end()) {
        get_fail(runner, "not in a level", false);
        return true;
    }
    const ProbeLine line = probe_line(command);
    const std::array<float, 3> to = along(line, line.reach);
    const maths::Vec4 start = {
        .x = std::get<0>(line.origin), .y = std::get<1>(line.origin), .z = std::get<2>(line.origin), .w = 1.0F};
    const maths::Vec4 end = {.x = std::get<0>(to), .y = std::get<1>(to), .z = std::get<2>(to), .w = 1.0F};
    render::ProbeRay feeler;
    if (feeler.get_collision_along(&start, &end, true) == 0) {
        get_finish(runner, "miss");
        return true;
    }
    const render::CollisionHit& hit = feeler.hit();
    std::array<char, kProbeResultSize> result{};
    // (terrain: the hit face's, as the skater's feelers read it for its sounds and terrain physics - round EDCONTENT2)
    text::format_to(result, "hit %.3f point %.3f %.3f %.3f normal %.3f %.3f %.3f face %u object 0x%08X terrain %u",
                    static_cast<double>(hit.distance * line.reach), static_cast<double>(hit.point.x),
                    static_cast<double>(hit.point.y), static_cast<double>(hit.point.z),
                    static_cast<double>(hit.normal.x), static_cast<double>(hit.normal.y),
                    static_cast<double>(hit.normal.z), hit.face, hit.object_checksum_, unsigned{hit.terrain});
    get_finish(runner, result.data());
    return true;
}

// viewcam: the camera locked (its position, direction and drift) or let go.
// (round TWINSPOT) camera ... fov / up: the n-th parameter of that name (0 without one - parse_camera's)
float camera_option(const OrderCode& command, const char* name, int n)
{
    for (const Param& param : command.params) {
        if (param.name == name && n-- == 0) {
            return param.real;
        }
    }
    return 0.0F;
}

bool run_view_cam(Runner& runner, const OrderCode& command)
{
    if (command.target == "off") {
        frontend::test_view::unlock_camera();
    } else if (!command.target.empty()) {
        std::string text;
        fs::read_text(command.target, &text); // (no such file: no path in it)
        std::vector<frontend::test_view::CameraPose> path = frontend::test_view::read_camera_path(text);
        if (path.empty()) {
            get_fail(runner, "no [camera path] in " + command.target, false);
            return true;
        }
        const frontend::test_view::CameraPose first = path.front();
        const std::size_t frames = path.size();
        if (!frontend::test_view::lock_camera(
                {.position = first.position, .direction = first.direction, .path = std::move(path)})) {
            get_fail(runner, "the path's first direction has no horizon", false);
            return true;
        }
        get_finish(runner, "ok: a path of " + std::to_string(frames) + " frames");
        return true;
    } else if (!frontend::test_view::lock_camera(
                   {.position = {.x = ::core::at(command.numbers, 0),
                                 .y = ::core::at(command.numbers, 1),
                                 .z = ::core::at(command.numbers, 2)},
                    .direction = {.x = ::core::at(command.numbers, 3),
                                  .y = ::core::at(command.numbers, 4),
                                  .z = ::core::at(command.numbers, kDirectionZIndex)},
                    .drift = command.numbers.size() > kDriftXIndex
                                 ? frontend::test_view::Vec3{.x = ::core::at(command.numbers, kDriftXIndex),
                                                             .y = ::core::at(command.numbers, kDriftYIndex),
                                                             .z = ::core::at(command.numbers, kDriftZIndex)}
                                 : frontend::test_view::Vec3{.x = 0.0F, .y = 0.0F, .z = 0.0F},
                    .turn_degrees = command.numbers.size() > kTurnIndex ? ::core::at(command.numbers, kTurnIndex) : 0.0F,
                    .move_frames = command.numbers.size() > kMoveFramesIndex
                                       ? static_cast<uint32_t>(std::max(0.0F, ::core::at(command.numbers, kMoveFramesIndex)))
                                       : 0U,
                    .path = {},
                    .fov = camera_option(command, "fov", 0),
                    .up = {.x = camera_option(command, "up", 0),
                           .y = camera_option(command, "up", 1),
                           .z = camera_option(command, "up", 2)}})) {
        get_fail(runner, "the direction has no horizon (straight up / down)", false);
        return true;
    }
    get_finish(runner, "ok");
    return true;
}

// (round WORLDPAINT3) The longest a `level` waits for the front end to be up (Runner::ready).
constexpr int kFrontEndWaitSeconds = 300;

// level: the level asked for started (as -level), once the front end is up.
void start_asked_level(Runner& runner)
{
    std::string failed;
    runner.level_asked_ = true;
    runner.level_screens_ = render::level_cover::loading_screens();
    if (begin_level::read_in(runner.command.target.c_str(), &failed)) {
        get_finish(runner, "ok");
    } else {
        get_fail(runner, failed, false);
    }
}

} // namespace
namespace internal {

bool kickoff(Runner& runner, modules::FrontEnd* front_end)
{
    const Seg line = runner.queue.front();
    runner.queue.pop_front();
    std::string error;
    OrderCode command;
    runner.text = line.text;
    runner.started = GetTickCount();
    runner.counter = 0;
    runner.phase = 0;
    runner.target_set_ = false;
    switch (parse_command(line.text, &command, &error)) {
    case CommandLineOutcome::kVacant:
        ++runner.lines_done_;
        return true;
    case CommandLineOutcome::kError:
        get_log("automation: line %d: %s", line.number, line.text.c_str());
        get_fail(runner, "line " + std::to_string(line.number) + ": " + error, false);
        return true;
    case CommandLineOutcome::kOrderCode:
        break;
    }
    runner.active = true;
    runner.command = command;
    runner.text = describe(command);
    remember(command.target);
    if (command.op == Op::kStageMap || command.condition == Condition::kStageMap) {
        remember(_strnicmp(command.target.c_str(), "load_", begin_level::kLoadPrefixLength) == 0
                     ? command.target
                     : "Load_" + command.target);
    }
    get_log("automation: %s", runner.text.c_str());
    std::string why = refusal_by_name(command);
    // (the LAN commands check for themselves: online / a non-LAN network game refuses them - game/online/lan_test.h)
    if (why.empty() && command.op != Op::kStall && command.op != Op::kEcho && command.op != Op::kQuit &&
        command.op != Op::kWaitFor && command.op != Op::kLan) {
        why = net_refusal();
    }
    if (!why.empty()) {
        get_fail(runner, why, true);
        return true;
    }
    switch (command.op) {
    case Op::kRun: {
        const std::string failed = spawn_named(command.target, command.params);
        if (failed.empty()) {
            get_finish(runner, "ok");
        } else {
            get_fail(runner, failed, false);
        }
        return true;
    }
    case Op::kStageMap:
        // (round WORLDPAINT3) not before the front end is up: a level asked for while the start-up screens are still
        // being built made its screen elements with their textures not loaded yet (ImageWidget::set_texture read through
        // null - a crash). The command waits (continue_command) until the main menu has settled, as -level does.
        if (runner.ready) {
            start_asked_level(runner);
        } else {
            get_log("automation: level %s waits for the front end", command.target.c_str());
        }
        return true;
    case Op::kEcho:
        get_finish(runner, command.target);
        return true;
    case Op::kLan: {
        std::string failed;
        const auto arg = [&](std::size_t i) { return i < command.params.size() ? command.params[i].text : std::string(); };
        bool done = false;
        if (command.target == "host_lan") {
            done = online::lan_test::host_game(arg(0), arg(1), &failed);
        } else if (command.target == "join_lan") {
            done = online::lan_test::join_game(arg(0), &failed);
        } else if (command.target == "lan_chat") {
            done = online::lan_test::chat(arg(0), &failed);
        } else {
            done = online::lan_test::change_level(arg(0), arg(1), &failed);
        }
        if (done) {
            get_finish(runner, "ok");
        } else {
            get_fail(runner, failed, true);
        }
        return true;
    }
    case Op::kConsole: {
        const std::string output = devtools::console::submit(command.target);
        // (a line of the log each: a long answer - `rt census`'s - isn't cut at the log's line width)
        get_log("automation: console %s:", command.target.c_str());
        for (std::size_t from = 0; from < output.size();) {
            const std::size_t end = std::min(output.find('\n', from), output.size());
            get_log("%s", output.substr(from, end - from).c_str());
            from = end + 1;
        }
        get_finish(runner, output);
        return true;
    }
    case Op::kFrontend: {
        return run_frontend_command(runner, command);
    }
    case Op::kJumpTo: {
        return run_jump_to(runner, command);
    }
    case Op::kScore:
        return run_score(runner, command);
    case Op::kGoal:
        return run_goal(runner, command);
    case Op::kBail:
        return run_bail(runner, command);
    case Op::kViewCam:
        return run_view_cam(runner, command);
    case Op::kRayProbe:
        return run_ray_probe(runner, command);
    case Op::kCollisionProbe:
        return run_collision_probe(runner, command);
    case Op::kCapture: {
        const std::string failed =
            sys::screenshot::start_series(command.frames, command.target, {.after_load = command.after_load});
        if (!failed.empty()) {
            get_fail(runner, failed, false);
            return true;
        }
        if (command.after_load) {
            get_finish(runner, "armed: from the first frame after the next loading screen");
            return true;
        }
        return false; // (Continue: done once written)
    }
    case Op::kTrace: {
        const std::string failed = start_trace(command.frames, command.target == "objects");
        if (failed.empty()) {
            get_finish(runner, "ok");
        } else {
            get_fail(runner, failed, false);
        }
        return true;
    }
    case Op::kLogTricks: {
        if ((current_load_state() == 0U) || in_front_end() || !skater_present()) {
            get_fail(runner, "not in a level with the skater", false);
            return true;
        }
        std::string failed;
        const std::string result = log_tricks(command.frames, &failed);
        if (failed.empty()) {
            get_finish(runner, result);
        } else {
            get_fail(runner, failed, false);
        }
        return true;
    }
    case Op::kCrash: {
        TestFault fault = TestFault::kAccess;
        parse_test_fault(command.target, &fault);
        write_status(runner); // (its "current" says what ended the game)
        if (!cause_test_fault(fault)) {
            get_fail(runner, "crash " + command.target + ": not in this build (a Debug build's check)", false);
        } else {
            get_fail(runner, "crash " + command.target + ": the game still runs after it", false);
        }
        return true;
    }
    case Op::kScreenshot:
        // (round TWINSPOT: `screenshot <path>` - the PNG there, no sidecar; refused, not dropped, while one is written)
        if (!sys::screenshot::request_event_shot("automation", command.target)) {
            get_log("automation: screenshot - one is still being written, dropped");
            if (!command.target.empty()) {
                get_fail(runner, "a screenshot is still being written - " + command.target + " not taken", false);
                return true;
            }
        }
        get_finish(runner, command.target.empty() ? std::string("ok") : "ok: " + command.target);
        return true;
    case Op::kStill:
        if (frontend::test_view::hold_skater(command.frames)) {
            get_finish(runner, "ok");
        } else {
            get_fail(runner, "not in a level with the skater", false);
        }
        return true;
    case Op::kStillObject: {
        const auto id = static_cast<uint32_t>(std::strtoul(command.target.c_str(), nullptr, 10));
        if (frontend::test_view::hold_object(id, {.x = ::core::at(command.numbers, 0), .y = ::core::at(command.numbers, 1),
                                                  .z = ::core::at(command.numbers, 2)})) {
            get_finish(runner, "ok");
        } else {
            get_fail(runner, "no moving object " + command.target, false);
        }
        return true;
    }
    case Op::kObjects:
        get_finish(runner, frontend::test_view::objects_text());
        return true;
    case Op::kSkater: {
        // (in the front end: the skater layer and the roster's skater are what the next level starts with)
        if (!runner.ready || render::current_level() != 0) {
            get_fail(runner, "skater: only in the front end, before `level` (waitfor ready first)", false);
            return true;
        }
        const size_t space = command.target.find(' ');
        std::string failed;
        if (::devtools::twin::choose_career_skater(command.target.substr(0, space), command.target.substr(space + 1),
                                                    false, &failed)) {
            get_finish(runner, "ok: " + command.target);
        } else {
            get_fail(runner, failed, false);
        }
        return true;
    }
    case Op::kWhere:
        get_finish(runner, frontend::test_view::where_text() + "; build " + THUG2_BUILD_COMMIT);
        return true;
    case Op::kClip:
        sys::clip::request(command.target == "start" ? sys::clip::Request::kStart : sys::clip::Request::kStop);
        get_finish(runner, "ok");
        return true;
    case Op::kQuit: {
        get_finish(runner, "ok");
        SDL_Event event = {};
        event.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&event);
        return false;
    }
    case Op::kPress: {
        const std::string refusal = press_refusal(*find_button(command.target));
        if (!refusal.empty()) {
            get_fail(runner, refusal, true);
            return true;
        }
        runner.phase = 0; // (Continue: held once the menus take it - looked at again then)
        return false;
    }
    case Op::kHold: {
        std::string refusal = press_refusal(*find_button(command.target));
        if (refusal.empty()) {
            refusal = net_refusal();
        }
        if (!refusal.empty()) {
            get_fail(runner, refusal, true);
            return true;
        }
        start_hold(runner, find_button(command.target), command.frames);
        get_finish(runner, "ok");
        return true;
    }
    case Op::kStick: {
        const std::string refusal = net_refusal();
        if (!refusal.empty()) {
            get_fail(runner, refusal, true);
            return true;
        }
        constexpr float kStickReach = 127.0F;
        constexpr float kStickMiddle = 128.0F;
        runner.stick_x_ = static_cast<uint8_t>(std::lround(kStickMiddle + (::core::at(command.numbers, 0) * kStickReach)));
        runner.stick_y_ = static_cast<uint8_t>(std::lround(kStickMiddle - (::core::at(command.numbers, 1) * kStickReach)));
        runner.stick_frames_ = command.frames;
        get_finish(runner, "ok");
        return true;
    }
    case Op::kChoose:
    case Op::kFocus:
        step_choose(runner, front_end);
        return !runner.active;
    case Op::kStall:
        if (command.frames == 0) {
            get_finish(runner, "ok");
            return true;
        }
        return false;
    case Op::kWaitFor:
        if (condition_met(runner)) {
            get_finish(runner, "ok");
            return true;
        }
        return false;
    }
    return false;
}

// The running command's frame.
void continue_command(Runner& runner, modules::FrontEnd* front_end)
{
    switch (runner.command.op) {
    case Op::kPress:
        if (runner.phase == 0) {
            // In the menus, not while they'd drop it (at most kPressWaitSeconds).
            if ((menus_ignore_pad(front_end) || loading_screen_up()) && !get_timed_out(runner, kPressWaitSeconds)) {
                return;
            }
            std::string refusal = press_refusal(*find_button(runner.command.target));
            if (refusal.empty()) {
                refusal = net_refusal();
            }
            if (!refusal.empty()) {
                get_fail(runner, refusal, true);
                return;
            }
            runner.held = find_button(runner.command.target);
            runner.phase = 1;
            runner.counter = 0;
        }
        ++runner.counter;
        if (runner.phase == 1 && runner.counter >= runner.command.frames) {
            runner.held = nullptr;
            runner.phase = 2;
            runner.counter = 0;
        } else if (runner.phase == 2 && runner.counter >= kReleaseFrames) {
            get_finish(runner, "ok");
        }
        return;
    case Op::kStall:
        if (++runner.counter >= runner.command.frames) {
            get_finish(runner, "ok");
        }
        return;
    case Op::kFrontend: {
        const std::string result = ext::screen_result();
        if (result.empty()) {
            if (get_timed_out(runner, runner.command.seconds)) {
                ext::screen_cancel();
                get_fail(runner,
                         "fe " + runner.command.target + ": its screen wasn't up in " +
                             std::to_string(runner.command.seconds) + " s (" + ext::screen_status() + ")",
                         false);
            }
            return;
        }
        if (result.starts_with("error")) {
            get_fail(runner, result, false);
        } else {
            get_finish(runner, result);
        }
        return;
    }
    case Op::kStageMap: // (round WORLDPAINT3: waiting for the front end - kickoff)
        if (runner.ready) {
            start_asked_level(runner);
        } else if (get_timed_out(runner, kFrontEndWaitSeconds)) {
            get_fail(runner, "the front end wasn't up in " + std::to_string(kFrontEndWaitSeconds) + " s", false);
        }
        return;
    case Op::kWaitFor:
        if (condition_met(runner)) {
            get_finish(runner, "ok");
        } else if (get_timed_out(runner, runner.command.seconds)) {
            get_fail(runner, "timed out after " + std::to_string(runner.command.seconds) + " s", false);
        }
        return;
    case Op::kChoose:
    case Op::kFocus:
        if (!net_refusal().empty()) {
            get_fail(runner, net_refusal(), true);
            return;
        }
        step_choose(runner, front_end);
        return;
    case Op::kCapture:
        if (sys::screenshot::series_running()) {
            return;
        }
        if (sys::screenshot::series_result().starts_with("ok")) {
            get_finish(runner, sys::screenshot::series_result());
        } else {
            get_fail(runner, sys::screenshot::series_result(), false);
        }
        return;
    default:
        get_finish(runner, "ok");
        return;
    }
}

} // namespace internal
} // namespace frontend::automation
