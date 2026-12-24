#pragma once

#include <cstdint>
#include <span>

#include "base/core/api.h"
#include "engine/script/param_struct.h"
#include "engine/script/tokens.h"
#include "base/core/checksums.h"

// Loading .qb files: defining their global symbols (values, structures, arrays and compressed scripts) and
// restarting the running scripts whose code changed.
namespace script {

class Script;

// Define the global symbol `name` from the value at `token` (a .qb file's "name = value").
Tokens parse_symbol_definition(Tokens token, uint32_t name, const char* filename);
// Make the script symbol `name` from its compiled code (compressed when that's smaller).
SymbolTableEntry* define_script_symbol(std::span<const uint8_t> code, checksums::Name script, uint32_t checksum,
                                       const char* filename);
// Define everything in the .qb file `data` (old format; its bytes). With `use_qb_names`, the file's checksum names go
// in the .qb name table; with `temporary`, every change is undone by process_pending_symbols.
void read_qb_file(const char* filename, std::span<const uint8_t> file, int unused, bool use_qb_names, bool temporary);
// Restart the scripts running (or calling) a script that was just (re)defined.
void restart_changed_scripts();
// NOT ORIGINAL (round TWIN11) - the scripts just (re)defined marked as settled with nothing restarted: the scripts already
// running go on with the code they began (a ported career's source layer - game/skate/career_moves.cpp).
void settle_changed_scripts();
// Whether `script` is running `name` or has it on its call stack.
bool script_refers_to(const Script* script, uint32_t name);
// Define a .qb file already in memory (old or pre-compiled format), then restart changed scripts.
THUG2_API void load_qb_data(const char* filename, std::span<uint8_t> data, int unused, int use_qb_names, int temporary);
// Load and define the .qb file `filename` (the level editor reads the level list scripts again after an import).
THUG2_API void load_qb(const char* filename, int unused, int temporary);
// NOT ORIGINAL - load_qb with the file's checksum names kept in the .qb names' table (qb.h find_script_checksum_name)
// until the next file is read, as a node array's .qb keeps them (load_qb_data's use_qb_names): for a file whose nodes
// are then added to the level's node array (game/skate/ported_career.h PortedCareer_AddNodes), so that the prefix
// tables Create / Kill prefix= look up know their names. LoadQB "<file>" KeepNames.
void load_qb_keeping_names(const char* filename, int unused, int temporary);
// Remove every symbol defined by the .qb file whose name's checksum is `file_checksum` (nothing for 0), stop the
// scripts running code that's gone, and unload the file if it's still loaded (pre-compiled ones are).
void unload_qb(uint32_t file_checksum);

// NOT ORIGINAL - for the TypeScript modules (src/script_qb/ts_bridge.h; the engine doesn't link the interpreter):
// called after each .qb file's definitions are read (before the changed scripts restart) with the file's bytes, and
// the loader's way of replacing a symbol that is being defined again (set aside for a temporary load, else removed).
using QbLoadedHook = void (*)(const char* filename, std::span<const uint8_t> file, bool temporary);
void set_qb_loaded_hook(QbLoadedHook hook);
// ... and after a file's symbols are removed (unload_qb: its checksum).
using QbUnloadedHook = void (*)(uint32_t file_checksum);
void set_qb_unloaded_hook(QbUnloadedHook hook);
// ... and before load_qb reads a file (or load_qb_data parses one read): true when the file's standalone module defined everything instead
// ([features] ts_scripts=1) - no .qb read; the changed scripts restart as after a read.
using QbStandaloneHook = bool (*)(const char* filename, bool temporary);
void set_qb_standalone_hook(QbStandaloneHook hook);
// Whether one is set (an unpacked game: a file with no .qb may still be defined - NodeTableResource::read_in).
bool has_qb_standalone_hook();
void replace_symbol_for_definition(SymbolTableEntry* existing, bool temporary);
// NOT ORIGINAL (round CAREERCAS2) - names whose global a file may not define again: a ported career's sets lend the
// game's globals of their names their own values while the career runs (game/skate/career_moves.h - the trick set, the
// skater layer's scripts (round BATCH13: one list, one hold), the Create-a-Skater set), and a file loaded meanwhile -
// THUG2's Create-a-Skater screens' mainmenu_cas.qb with its edit_skater_head_options..., a level's script of a layer
// name - keeps the career's (its definition read and dropped). The game sets the hook; none: every definition goes in, as the original.
using DefinitionHeldHook = bool (*)(uint32_t name);
void set_definition_held_hook(DefinitionHeldHook hook);
bool definition_held(uint32_t name);
// A held name's definition from `filename` dropped: said once in the log per name and file.
void note_definition_held(uint32_t name, const char* filename);

} // namespace script
