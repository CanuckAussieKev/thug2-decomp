#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "engine/gfx/paint_trails.h"

// NOT ORIGINAL - what the engine's graphics ask of the game above them, without knowing the game's classes: the skate
// module's career level and players, the game mode, the front end's pause and the park editor's shell (the screen's
// aspect and the time of day's lights). The game installs them once (render::install_game_hooks,
// game/skate/render_hooks.h), from app/main.cpp before any of the original's code runs; they are never changed after
// that. Each one is the game's own code that the original called at that place: one indirect call in place of a
// direct one, never a call added per object or per draw. Not installed, a call is a null call (as the original's
// singletons before start-up).
namespace render {

inline constexpr std::size_t kRailSegmentFloats = 6; // (GameHooks::level_rails: two ends' x, y, z)

struct GameHooks {
    // The career's level (modules::Skate's career, its low byte as the original reads it): 0 in the front end, and
    // 0 without a skate module.
    uint8_t (*career_level)();
    // Whether this is a multiplayer game (modules::Skate::is_multiplayer, bit 0: a network game or more than one
    // local player).
    bool (*multiplayer)();
    // The game mode's name (goals::game_mode() 0x007CE470: MatchRules::get_name_key).
    uint32_t (*game_mode_name)();
    // Whether the front end (0x007CE464) has the game paused (+0x30).
    bool (*game_halted)();
    // The park editor's shell: the scene of the level being played (ParkBuilderMode::get_shell_checksum).
    uint32_t (*park_shell)();
    // (added by the time of day - engine/gfx/day_clock.h) The skate module's level - its load script's checksum
    // (load_mainmenu in the front end; modules::Skate::level) -, 0 without a skate module.
    uint32_t (*level_script)();
    // (added by the decals and clutter - engine/gfx/scatter.h) The level's grind rails (the skate module's rail
    // manager, not the moving objects'; climbing nodes left out): each segment's two ends, world x y z - a node with
    // no next its own point twice. Nothing without a skate module.
    void (*level_rails)(std::vector<std::array<float, kRailSegmentFloats>>* segments);
    // (added by the paint trails - engine/gfx/paint_trails.h) Each skater this step, read only: where its board is, the
    // surface under it (ground, rail, wall - none in the air, walking, bailing, driving), its combo's running score,
    // and the points of a combo a remote player landed (its total's rise, as the game was sent it). None outside the
    // modes that paint (free skate, one or two players; the online lobby's free skate).
    void (*paint_brushes)(std::vector<paint::Brush>* brushes);
    // (added by the level collision files - engine/gfx/engine_scene_sectors.cpp) Whether the game mode is story or classic
    // (the game mode's is_career or is_classic): a level's data overlay may carry a second collision file for every other
    // mode. False without a game mode installed.
    bool (*career_mode)();
    // Whether a network game is on (InNetGame); the level's `_network` collision file is for those.
    bool (*network_game)();
    // (added by the ported careers' levels, round CAREERSOURCE) Whether the game mode is a ported career (its
    // is_ported_career): a ported level's `_career` collision file - the source game's own, none of a compatibility
    // profile's edits (port decision D-144) - is for those. False without a game mode installed. (round TWIN18: also
    // the THUG1 twin's free skate - game/skate/ported_career.h plays_source_levels.)
    bool (*ported_career)();
};

void set_game_hooks(const GameHooks& hooks);
const GameHooks& game_hooks();

} // namespace render
