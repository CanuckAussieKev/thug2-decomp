#pragma once

// NOT ORIGINAL - TypeScript scripts in the game (docs/qb-ts.md "In the game"). The game unpacked
// (tools/qbjs/unpack_game.ts): each .qb file with its .ts beside it, and a file the game loads is defined by its module
// in place of the .qb - its globals and its scripts: each script gets a symbol whose body is one kTsBody token, and
// when the interpreter reaches it on a call-stack level it runs that level in QuickJS (cscript_ts.cpp). Everything
// else - the record, its Update, waits, events, spawning, objects, the call stack - stays the interpreter's: a level's
// command calls are carried out by it. No .qb is run (its bytes are read only to check the .ts was made from it): a
// file with no .ts, or one that fails, is an error. QB mode (ts_scripts=0) runs the same folder's .qb files.
//
// [features] ts_scripts=1 (default 0) turns it on; the modules' compiled bytecode is cached in thug2-decomp-ts\cache. [debug]
// ts_types=1 records the types each site sees into thug2-decomp-ts\types-recorded.json (added to over sessions; read
// by tools/qbjs/types.ts); ts_profile=1 logs where the time goes.

#include <cstdint>
#include <optional>
#include <string>

namespace script {
class Struct;
} // namespace script

namespace script::qb::ts {

// Read the setting and, when on, start QuickJS and hook the .qb loader (app/ calls it at start-up, before any .qb).
void install();
[[nodiscard]] bool enabled();
// QuickJS's interrupt budget for each run of it (0: the game's own) - the script check lowers it.
void set_interrupt_budget(uint32_t budget);
// The functions the TypeScript module of .qb file `file_checksum` defined let go of (as when the file is unloaded);
// `temporary_only`: only those its temporary loads defined - a temporary load undone (the script check), the file's
// own load's kept: the symbols it put back still name them.
void forget_file(uint32_t file_checksum, bool temporary_only = false);
// What was let go of since the last call collected (the garbage collector run once, if anything was): called as a
// frame's scripts begin.
void collect_forgotten();
// The script check: the next load of `filename` defined by the .ts at `ts_path` (a disk path) - in
// place of the one the game would read: each version of a file checked (an archive's, the loose one).
void read_version_next(const std::string& filename, const std::string& ts_path);
// The script check: the next load of `filename` is its own data in .qb form (the plan, a module's part - no game
// file), read as .qb. Every other file has only its .ts: none, or one that fails, is an error and the file isn't loaded.
void read_check_data_next(const std::string& filename);
// The .qb file `file_checksum` (its name's checksum) as last loaded: its bytes' hash (FNV-1a, as tools/qbjs/game_scripts.ts
// fileHash) and whether its TypeScript module ran - none if it hasn't been loaded. (The script check reports which
// version of a file the game ran, and fails a TypeScript pass whose file had no module.)
struct LoadedFile {
    uint32_t hash = 0;
    bool module = false;
};
[[nodiscard]] std::optional<LoadedFile> loaded_file(uint32_t file_checksum);

// What a level asks for when it stops running.
struct Answer {
    bool done = false;          // it ended: its return values are in the statement arguments given
    uint32_t call = 0;          // else the command to run (its arguments in the statement arguments given)
    std::optional<uint32_t> on; // object:Command - the object's name
    std::string error;          // a JavaScript fault (the level is to end)
};

// A level of the script defined as `definition` (the number its kTsBody names; `title`: its name, for the profile)
// begun with the record's parameters `args` (owner: the record's unique id - Random's no-repeat state is kept per
// script, as the original's). 0 on failure (`error` says why).
uint32_t begin(uint32_t definition, uint32_t title, Struct* args, uint32_t owner, std::string& error);
// The level runs on: `args` is the record's parameter list (the level's view is refreshed from it, and its own changes
// written back into it), `result` the last command's result; `stmt` gets the next command's arguments or the return
// values.
Answer resume(uint32_t level, Struct* args, bool result, Struct* stmt);
// A level gone (its record reset or torn down).
void drop(uint32_t level);

// The game's frames, counted where the spawned scripts are updated (cscript_manager.cpp tick_child_scripts): a level
// recording types tells a call that waited from one that didn't.
inline uint32_t& frame_clock()
{
    static uint32_t frames = 0;
    return frames;
}

} // namespace script::qb::ts
