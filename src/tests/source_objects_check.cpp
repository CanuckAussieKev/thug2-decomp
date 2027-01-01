// NOT ORIGINAL - thug2_source_objects_check.exe (round THPS4DRIFT): a THPS4 level's objects stepped as THPS4's engine
// steps them, outside the game: a jump (Obj_Jump ... lands_where_started) of an object its move carries
// (engine/objects/motion_ground.cpp update_source_jump), the bouncy object's knock (game/world/bouncy_object.h), the
// animation lists of a goal's pro (game/goals/goal_ped.h) and the chase camera short of a wall (camera_util.h).
// Exit code 0 when every check passes.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

#include <gsl/pointers>

#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "engine/assets/resource_registry.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/objects/game_hooks.h"
#include "engine/objects/camera_util.h"
#include "engine/objects/motion.h"
#include "engine/objects/tracker.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/load.h"
#include "engine/sys/mlp.h"
#include "engine/sys/stopwatch.h"
#include "game/goals/goal_ped.h"
#include "game/world/bouncy_object.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAILED: %s\n", what);
    }
}

bool same(float a, float b) { return std::fabs(a - b) < 1e-4F; }

// An object of the check's (never ended: that takes the script host, which no script here needs).
objects::GameEntity& entity()
{
    static std::vector<gsl::owner<objects::GameEntity*>> made;
    made.push_back(new objects::GameEntity);
    made.back()->change_serial(objects::kNoObjectId); // (no event looks for it)
    return *made.back();
}

objects::KinematicsModule* jumping(objects::GameEntity& object, const char* landing)
{
    gsl::owner<objects::ObjectModule*> made = objects::KinematicsModule::fabricate();
    object.attach_module(made);
    auto* motion = core::down_cast<objects::KinematicsModule>(made);
    script::StructPtr params = script::make_struct();
    params->push_float("gravity", -420.0F);
    params->push_float("speed", 200.0F);
    params->put_name_key(checksums::Name{0U}, checksums::hash_from_text(landing));
    motion->obj_jump(params.get(), nullptr);
    return motion;
}

bool is_jumping(const objects::KinematicsModule* motion)
{
    return (motion->motion_flags() & objects::kMotionJumping) != 0U;
}

// An object thrown while its move takes it down 4 units and along 300, no stick-to-ground distances: it lands at the
// height the move is at, no ground asked for (there is none here).
void check_moved_jump()
{
    objects::GameEntity& object = entity();
    object.at_point() = {.x = 0.0F, .y = 100.0F, .z = 0.0F, .w = 1.0F};
    objects::KinematicsModule* motion = jumping(object, "lands_where_started");
    float moved = 100.0F;
    float top = 0.0F;
    int frames = 0;
    while (frames < 200) {
        ++frames;
        moved -= 0.05F;
        object.at_point().x += 3.0F;
        object.at_point().y = moved; // (what the frame's move leaves)
        motion->tick_frame();
        top = std::fmax(top, object.at_point().y);
        if (!is_jumping(motion)) {
            break;
        }
    }
    std::printf("a moved jump (%.5f s a frame): %d frames, top %.3f, landed at %.4f (its move at %.4f)\n",
                frame_clock::get_slomo_frame_seconds(), frames, static_cast<double>(top),
                static_cast<double>(object.at_point().y), static_cast<double>(moved));
    check(!is_jumping(motion), "a moved jump lands with no ground under it");
    // (speed^2 / (2 gravity) = 47.6 over its start; down again after 2 x 200 / 420 s = 57.1 frames)
    check(top > 145.0F && top < 149.0F, "its height is its own, over the place it began at");
    check(frames >= 57 && frames <= 60, "it lands in the frame it passes the move's height");
    check(same(object.at_point().y, moved), "it lands at the height its move is at");
}

void check_still_jump()
{
    objects::GameEntity& object = entity();
    object.at_point() = {.x = 5.0F, .y = 100.0F, .z = 7.0F, .w = 1.0F};
    objects::KinematicsModule* motion = jumping(object, "lands_where_started");
    for (int i = 0; i < 200 && is_jumping(motion); ++i) {
        object.at_point().y = 100.0F;
        motion->tick_frame();
    }
    check(!is_jumping(motion) && same(object.at_point().y, 100.0F), "a jump straight up lands where it began");
}

objects::GameEntity* g_rider = nullptr;

// THPS4's bouncy object is knocked by a skater nearer than half its collision box's diagonal, no further.
void check_knock()
{
    objects::GameEntity& rider = entity();
    g_rider = &rider;
    objects::GameHooks hooks = objects::game_hooks();
    hooks.rider_count = [] { return 1; };
    hooks.rider_at = [](int) { return g_rider; };
    objects::set_game_hooks(hooks);

    objects::GameEntity& can = entity();
    gsl::owner<objects::ObjectModule*> made = objects::BouncyObjectModule::fabricate();
    can.attach_module(made);
    auto* bouncy = core::down_cast<objects::BouncyObjectModule>(made);
    script::StructPtr source = script::make_struct();
    source->push_float("KnockRadius", 43.2524F);
    source->push_float("ContactRadius", 43.2524F);
    script::StructPtr node = script::make_struct();
    node->put_sub_struct("SourceBouncy", source.get());
    bouncy->configure_from_data(node.get());

    rider.vel() = {.x = 0.0F, .y = 0.0F, .z = 400.0F, .w = 0.0F};
    rider.at_point() = {.x = 54.8F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    bouncy->tick_frame();
    bouncy->tick_frame();
    check(bouncy->state() == 1, "a skater 54.8 away leaves it at rest");
    rider.at_point().x = 43.3F;
    bouncy->knock_test();
    check(bouncy->state() == 1, "one just outside its radius too");
    rider.at_point().x = 43.2F;
    bouncy->knock_test(); // (no flight: there is no world here to meet)
    check(bouncy->state() == 2, "one inside its radius knocks it");
    check(can.vel().y > 0.0F && can.vel().z > 0.0F, "up, and the way he goes");
    g_rider = nullptr;
}

// `<name> = ["Bounce"]` for each of `names`, read as the game reads a script file.
void read_lists(const char* file, std::initializer_list<uint32_t> names)
{
    constexpr std::string_view kBounce{"Bounce\0", 7};
    std::vector<uint8_t> qb;
    const auto token = [&qb](script::QbToken value) { qb.push_back(static_cast<uint8_t>(value)); };
    const auto word = [&qb](uint32_t value) {
        for (const int shift : {0, 8, 16, 24}) {
            qb.push_back(static_cast<uint8_t>(value >> shift));
        }
    };
    for (const uint32_t name : names) {
        token(script::QbToken::kName);
        word(name);
        token(script::QbToken::kEquals);
        token(script::QbToken::kArrayStart);
        token(script::QbToken::kString);
        word(static_cast<uint32_t>(kBounce.size()));
        qb.insert(qb.end(), kBounce.begin(), kBounce.end());
        token(script::QbToken::kArrayEnd);
        token(script::QbToken::kEndOfLine);
    }
    token(script::QbToken::kEndOfFile);
    script::read_qb_file(file, qb, 0, false, false);
}

// A THPS4 career's people wait with THPS4's lists: the giving pro's, else the generic one - also with no pro to name
// (the skater is that pro) - and never THUG2's list of the same name.
void check_pro_animations()
{
    const auto hash = [](const char* name) { return checksums::hash_from_text(name); };
    read_lists("thug2_lists.qb", {hash("Tony_goal_wait"), hash("Jamie_goal_wait"), hash("generic_pro_anims_wait")});
    check(goals::source_pro_animations("src_", "Tony", "wait") == 0, "a career without lists leaves THUG2's look-up");
    read_lists("source_lists.qb", {hash("src_tony_goal_wait"), hash("src_generic_pro_anims_wait")});
    check(goals::source_pro_animations("src_", "Tony", "wait") == hash("src_tony_goal_wait"), "the pro's own list");
    check(goals::source_pro_animations("src_", nullptr, "wait") == hash("src_generic_pro_anims_wait"),
          "the generic list when the skater is the goal's pro");
    check(goals::source_pro_animations("src_", "Jamie", "wait") == hash("src_generic_pro_anims_wait"),
          "the generic list for a pro with none of its own, whatever THUG2 has");
    check(goals::source_pro_animations("", "Tony", "wait") == 0, "no career: THUG2's look-up");
}

// THPS4's chase camera: 0.9 of the way to what is behind the skater, no nearer than 11.9.
void check_camera_pull()
{
    const maths::Vec4 focus{.x = 10.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    const maths::Vec4 camera{.x = 110.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    const auto out = [&](float fraction) { return objects::pulled_short_of_hit(camera, focus, 100.0F, fraction).x - focus.x; };
    check(std::fabs(out(0.5F) - 45.0F) < 0.001F, "the camera 0.9 of the way to the wall");
    check(std::fabs(out(0.05F) - 11.9F) < 0.001F, "never nearer than 11.9");
}

void set_up()
{
    // (as the game's start-up does: the memory manager and its heaps, the symbol table, the script pools)
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    frame_clock::prepare_all();
    frame_clock::set_slomo(1.0F);
    frame_clock::update_frame_length();
    assets::main_loop_manager_owner() = memory::make_zeroed<frame_loop::Hub>();
    read_lists("events.qb", {0x08114F90}); // (the engine's list of event names: its first event reads it)
    static_cast<void>(objects::create_tracker(true));
    objects::object_hub_slot() = std::make_unique<objects::EntityHub>();
    objects::object_hub_slot()->enrol_module(
        objects::KinematicsModule::kType,
        []() -> objects::ObjectModule* { return objects::KinematicsModule::fabricate(); }, nullptr);
    objects::object_hub_slot()->enrol_module(
        objects::BouncyObjectModule::kType,
        []() -> objects::ObjectModule* { return objects::BouncyObjectModule::fabricate(); }, nullptr);
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    set_up();
    check_moved_jump();
    check_still_jump();
    check_knock();
    check_pro_animations();
    check_camera_pull();
    std::printf("source objects check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
