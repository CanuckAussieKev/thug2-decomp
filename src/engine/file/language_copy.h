#pragma once
// NOT ORIGINAL - a data file's copy in the game's language, beside it: <name>.fr / <name>.de
// (Data\levels\bo\bo_scripts.qb.fr) - what the French / German archive (.prf / .prd, or the patch .ppf / .ppd for the
// English one) held where it isn't English's: a script with its text in that language. tools/qbjs/unpack_game.ts puts
// them there when it puts the archives' files loose (thug2-level-converter-core qbts/game_files.ts languageCopy, the
// same rule) and soft-deletes the archives. The game then reads a file's copy in its place in French / German, as it
// read the localised archive's copy before (archive.cpp / packs.cpp load_pre: the language's archive loaded in place
// of the English one) - in QB mode; TypeScript mode reads the text from Data\lang\<language>.json and never a copy
// (ts_bridge.cpp install). The file system's source for them (file_sources.h language_copy_source) comes after the
// loaded archives - a loaded archive's copy is still read first, as before - and before the Data folder.
#include <cstddef>
#include <span>
#include <string_view>

namespace file::language_copy {

// The suffix of `language`'s copies (core::kLanguageFrench ".fr", core::kLanguageGerman ".de"); empty for a language
// with no archives of its own.
std::string_view suffix(int language);

// `disk_path` ("data\levels\bo\bo_scripts.qb") with `language`'s suffix, in `path`; false when the language has no
// copies or the path doesn't fit.
bool path_of(std::span<char> path, std::string_view disk_path, int language);

// Whether the copies are read (QB mode; on until the script engine is chosen).
void set_enabled(bool on);
bool enabled();

} // namespace file::language_copy
