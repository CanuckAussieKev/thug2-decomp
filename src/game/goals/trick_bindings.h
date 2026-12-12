#pragma once

// What the skater's key bindings do, read from the skater's own trick mapping and special slots - the reading the
// game's commands do (GoalManager_GetTrickFromKeyCombo 0x0055A700, GetTrickDisplayText 0x005B1250,
// GetSpecialTrickInfo, GetCreateATrickOtherParams), here for the script commands and the new front end's Edit Tricks
// lists alike (round EDITTRICKS: every row shows its binding's trick, not only the rows the original's text column
// happened to line up with).

#include <cstdint>
#include <string>

namespace objects {
struct RiderIdentity;
} // namespace objects

namespace goals {

// A trick structure's names as the game shows them: its params' name and its ExtraTricks' first entry's (the extra
// tricks' list name, else the first of a list of them; 0 / null: none).
struct TrickNames {
    const char* name = nullptr;
    const char* extra = nullptr;
    uint32_t extra_list_ = 0;
};
// False when `trick` names no structure.
bool trick_names(uint32_t trick, TrickNames* out);

// What `profile`'s trick mapping binds to `key_combo`: a created trick (its index), a trick (its checksum and names),
// or nothing (no entry, or Unassigned).
struct KeyBinding {
    enum class Kind : uint8_t { kNone, kTrick, kCreated };
    Kind kind = Kind::kNone;
    int created = -1;
    uint32_t trick = 0;
    TrickNames names;
};
KeyBinding key_binding(objects::RiderIdentity* profile, uint32_t key_combo);

// A created trick's name (its other params' name; "" without a local skater or that trick).
std::string created_trick_name(int index);

// The words for a binding as the Edit Tricks lists show it, for the current profile: the trick's name, " / " and its
// extra trick's (`with_extra`: the lip tricks' list leaves the extra out - edit_tricks_menu_create_current_mapping_list),
// a created trick's name, "Unassigned" when nothing is bound.
std::string key_binding_words(uint32_t key_combo, bool with_extra);
// Special slot `slot` (0-based) of the current profile: its trick's words ("Unassigned" when empty) and, through
// `keys`, its key combo's words as goal_tetris_trick_text spells them ("" none). False for a slot out of range.
bool special_slot_words(int slot, std::string* trick, std::string* keys);

} // namespace goals
