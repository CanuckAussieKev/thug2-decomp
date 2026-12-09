// NOT ORIGINAL - thug2_rigidbody_sounds_check.exe (round THAWSFX): a rigid body's sound type looked up
// (objects::find_sound_type, engine/objects/rigidbody_component.h) - the level's table first, then the game's, null for
// a type neither has (the original's set_sounds read that entry through null) - over script structures made as the
// game makes them. Exit code 0 when every check passes.

#include <cstdint>
#include <cstdio>

#include "tests/no_error_dialogs.h"
#include "base/core/checksums.h"
#include "engine/memory/manager.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/objects/rigidbody_component.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"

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

// A sound type's structure as the tables hold it: {CollideSound={<sound> ...} BounceVelocityCallbackThreshold=<n>}.
script::StructPtr sound_type(const char* collide, int threshold)
{
    script::StructPtr sound = script::make_struct();
    sound->put_name_key(checksums::Name{0U}, checksums::hash_from_text(collide));
    script::StructPtr type = script::make_struct();
    type->put_sub_struct("CollideSound", sound.get());
    type->put_int("BounceVelocityCallbackThreshold", threshold);
    return type;
}

uint32_t collide_of(script::Struct* type)
{
    script::Struct* sound = nullptr;
    uint32_t name = 0;
    if (type && type->read_sub_struct(checksums::hash_from_text("CollideSound"), &sound, 0) && sound) {
        sound->read_hash_value(0U, &name, 0);
    }
    return name;
}

void check_lookup()
{
    // the game's table: MetalChair, Can (THUG2's own names, with THUG2's sounds)
    script::StructPtr game = script::make_struct();
    game->put_sub_struct("MetalChair", sound_type("Bouncy_MetalChairHit01", 40).get());
    game->put_sub_struct("Can", sound_type("Game_CanSound", 40).get());
    // a ported level's table: its own Laptop, and a Can of its own
    script::StructPtr level = script::make_struct();
    level->put_sub_struct("Laptop", sound_type("Bouncy_Laptop_Hit_02", 40).get());
    level->put_sub_struct("Can", sound_type("Bouncy_Can_Hit_02", 40).get());

    const uint32_t chair = checksums::hash_from_text("metalchair"); // (a checksum ignores case: MetalChair's)
    const uint32_t laptop = checksums::hash_from_text("Laptop");
    const uint32_t can = checksums::hash_from_text("Can");
    const uint32_t tv = checksums::hash_from_text("TV");

    // a game level (no level table): the game's types as the original found them, nothing for any other
    check(collide_of(objects::find_sound_type(nullptr, game.get(), chair)) ==
              checksums::hash_from_text("Bouncy_MetalChairHit01"),
          "a game type without a level table: the game table's");
    check(objects::find_sound_type(nullptr, game.get(), laptop) == nullptr, "a type no table has: null, not a crash");
    // a ported level: its own types, the game's for the rest, the level's first where both have one
    check(collide_of(objects::find_sound_type(level.get(), game.get(), laptop)) ==
              checksums::hash_from_text("Bouncy_Laptop_Hit_02"),
          "a ported level's own type: the level table's");
    check(collide_of(objects::find_sound_type(level.get(), game.get(), chair)) ==
              checksums::hash_from_text("Bouncy_MetalChairHit01"),
          "a ported level, a type only the game has: the game table's");
    check(collide_of(objects::find_sound_type(level.get(), game.get(), can)) ==
              checksums::hash_from_text("Bouncy_Can_Hit_02"),
          "a type both tables have: the level table's");
    check(objects::find_sound_type(level.get(), game.get(), tv) == nullptr, "a type neither table has: null");
    // no tables at all (the globals undefined - this program defines none)
    check(objects::find_sound_type(nullptr, nullptr, chair) == nullptr, "no tables: null");
    check(objects::find_sound_type(chair) == nullptr, "the globals undefined: null, not a crash");
    // a type whose entry isn't a structure is not a sound type
    script::StructPtr odd = script::make_struct();
    odd->put_int("Laptop", 3);
    check(collide_of(objects::find_sound_type(odd.get(), game.get(), laptop)) == 0U &&
              objects::find_sound_type(odd.get(), nullptr, laptop) == nullptr,
          "an entry that isn't a structure: not found");
}

void set_up()
{
    // (as the game's start-up does: the memory manager and its heaps, the symbol table, the script pools)
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    set_up();
    check_lookup();
    std::printf("rigidbody sounds check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
