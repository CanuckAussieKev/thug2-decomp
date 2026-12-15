#pragma once

#include <string>
#include <vector>

#include "engine/script/context.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round T3LOAD) - a ported career's saved created skaters, as its source game kept them: THPS3's Load
// Skater (the career menu's _CareerMenuLoadCAS, memcard.qb CareerMenuLoadCAS -> LoadCAS) and Create-a-Skater's Save
// changes (casmenu.qb cas_done_children -> _EditCurrentSaveCAS -> DoSaveCAS).
//
// THPS3's file (THPS3.exe): Data\Settings\Cas\<name>.cas (the path builder 0x004147E0, type checksum 0xFFC529F4; the
// listing's pattern /Cas/*.cas, 0x0044D930), written by 0x00414D50 as its main.opt is - the name typed as a C string,
// then one structure in the struct-buffer format with THPS3's short names (game/skate/career_import.h) - holding every
// skater that isn't a pro (0x004BE7B0 - the custom skater) under its name: {version_number=1 Appearance={...} info={...}
// Career={GoalFlags LevelFlags GlobalFlags} DeckFlags=<n>} (0x004BC950). Loading one (0x004BE840): the custom skater is
// made the current skater (0x004BE360), the file's version_number must be 1 (else "Bad version number of %d in saved
// custom skater"), then its Appearance, its Career, its info and its DeckFlags replace the custom skater's.
//
// The port (the career entry's `cas_files`, the converter's facts: path pattern skater version goal_words
// level_flag_words global_words; the career's Create-a-Skater set's `source_looks`, the content pipeline's: how the
// game's looks map onto the set's parts - body_part board_part bodies=[{type parts={<category>=<part>}}] kept=[...]
// variants={<variant>=<desc>} info_fields=[...]):
//   - the files listed are the source game's own (its install's folder, read only) and the port's (written by Save
//     changes into Save\thug2-decomp-careers\<career>-cas\<name>.cas, the same format - THPS3 reads them);
//   - loading one makes the career's custom skater the skater chosen and gives it the file's looks (each category's part
//     of its body type, desc -> desc_id, as the converter makes the roster's looks), its info (info_fields; its key
//     bindings and specials as a save import gives them), and its Career's bits as its own part of the career (per
//     skater progress: its goals won, its own flags, its stats - game/skate/ported_career.h);
//   - saving writes the custom skater the other way: its looks with THPS3's category names and desc texts, its info's
//     info_fields (stats the career's), its own part's bits (THPS3's 32 / 32 / 8 words).
namespace career_cas_file {

// A saved skater file of the active career: its title (the name typed), its path, whether the port wrote it.
struct File {
    std::string title;
    std::string path;
    bool own = false;
};
// The active career's saved skater files, the source game's then the port's, each by title.
[[nodiscard]] std::vector<File> list();

// Script commands (registered by ported_career::register_script_functions):
// PortedCareer_CasFiles [own] [icon_kb=<n>] - files=[{title file own} ...] (own: the port's only), free_kb, needed_kb
// (THPS3's files menu's lines); false with none.
bool cfunc_cas_files(script::Struct* params, script::Context context);
// (round T3LOAD3) PortedCareer_DeckUnlocked bit=<n> - the deck of that bit of the skater's set is unlocked (THPS3's
// DeckFlags, 0x004474F0); true outside a career whose decks lock.
bool cfunc_deck_unlocked(script::Struct* params, script::Context context);
// (round T3LOAD3) PortedCareer_AllSkatersUnlocked - THPS3's AllSkatersUnlocked global is set (0x0041FE30 / 0x004B6720:
// no skater's or option's unlock flag asked then).
bool cfunc_all_skaters_unlocked(script::Struct* params, script::Context context);
// PortedCareer_CasFileExists name="<name>" - the port's file of that name is there.
bool cfunc_cas_file_exists(script::Struct* params, script::Context context);
// PortedCareer_SaveCas name="<name>" [replace="<path>"] - the current skater (not a pro) written as the port's file of
// that name (DeckFlags from its decks got - cas_files.deck_flags); `replace`: a file of the port's deleted after.
bool cfunc_save_cas(script::Struct* params, script::Context context);
// PortedCareer_LoadCas file="<path>" - a file of list() loaded onto the custom skater (the skater chosen after).
bool cfunc_load_cas(script::Struct* params, script::Context context);
// (round T3LOAD2) THPS3's appearance commands on the set's parts (source_looks: categories, reset, randomize, a body's
// default_profile and exceptions):
// PortedCareer_ResetAppearance player=<n> - ResetDefaultAppearance (THPS3.exe 0x004BDA50).
bool cfunc_reset_appearance(script::Struct* params, script::Context context);
// PortedCareer_RandomizeAppearance player=<n> - RandomizeAppearance (0x004BDBC0).
bool cfunc_randomize_appearance(script::Struct* params, script::Context context);
// PortedCareer_ApplyAppearance player=<n> appearance=<name> - an appearance put on as THPS3 does (0x004B6090).
bool cfunc_apply_appearance(script::Struct* params, script::Context context);
// (round T3CHEATS3, D-92) PortedCareer_SetNeversoftSkater player=<n> appearance={...} info={...} - SetNeversoftSkater
// (THPS3.exe 0x0041B5F0): that look and info, the head locked, the skater's own career started again.
bool cfunc_set_neversoft_skater(script::Struct* params, script::Context context);

} // namespace career_cas_file
