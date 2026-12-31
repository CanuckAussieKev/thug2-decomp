// The game's hooks for the graphics (see render_hooks.h). Each is the code the engine file called before (the same
// calls in the same order).

#include "game/skate/render_hooks.h"

#include <cstdint>
#include <memory>
#include <vector>

#include "engine/gfx/game_hooks.h"
#include "game/front_end/front_end.h"
#include "game/rider/paint_brushes.h"
#include "game/park_editing/park_editor.h"
#include "game/online/net_game_state.h"
#include "game/skate/career.h"
#include "game/skate/game_mode.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"

namespace render {

namespace {

uint8_t career_level()
{
    const modules::Skate* skate = modules::Skate::sole();
    if (!skate) {
        return 0;
    }
    return static_cast<uint8_t>(skate->career()->level()); // (its low byte, as the original reads it)
}

bool multiplayer() { return (modules::Skate::is_multiplayer() & 1) != 0; }
uint32_t game_mode_name() { return goals::game_mode()->get_name_key(); }
// The game mode's is_career / is_classic (0x1DED1EA4 / 0x5A2C589A, as IsCareerMode and GameModeEquals ask)
bool career_mode()
{
    constexpr uint32_t kIsCareer = 0x1DED1EA4;
    constexpr uint32_t kIsClassic = 0x5A2C589A;
    return goals::game_mode()->is_true(kIsCareer) || goals::game_mode()->is_true(kIsClassic);
}
// (round CAREERSOURCE) Whether a ported level plays in its source form: the game mode's is_ported_career, or (round
// TWIN18) the THUG1 twin's free skate - ported_career::plays_source_levels, the one answer the level's .qb dispatch
// reads too.
bool ported_career() { return ::ported_career::plays_source_levels(); }
// InNetGame
bool network_game() { return online::online_hub()->in_net_game(); }
bool game_halted() { return modules::front_end_instance()->is_halted(); }
uint32_t park_shell() { return park_editing::ParkBuilderMode::get_shell_checksum(); }
uint32_t level_script()
{
    const modules::Skate* skate = modules::Skate::sole();
    return skate ? skate->level() : 0;
}
} // namespace

void install_game_hooks()
{
    set_game_hooks({.career_level = &career_level,
                    .multiplayer = &multiplayer,
                    .game_mode_name = &game_mode_name,
                    .game_halted = &game_halted,
                    .park_shell = &park_shell,
                    .level_script = &level_script,
                    .paint_brushes = &skater::paint_brushes::gather,
                    .career_mode = &career_mode,
                    .network_game = &network_game,
                    .ported_career = &ported_career});
}

} // namespace render
