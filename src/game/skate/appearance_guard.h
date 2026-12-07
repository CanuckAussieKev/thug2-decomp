#pragma once

#include <cstdint>

// NOT ORIGINAL - received skater appearances made safe (register: thug2-thugpro-compat/thugpro/README.md "Run time", TP-R9). A skater's appearance is a structure of CAS slots - {skater_m_head =
// {desc_id = ...} board = {desc_id = ...} ...}; the model is built by looking each desc_id up in the global array named
// after its slot (0x00485CF0 / 0x00489050), and THUG2 never checks the answer. A THUGPRO player's appearance can name
// parts THUG2 hasn't (THUGPRO's extra heads, pros, boards: ~110 of them) or slots it hasn't. Every appearance read from
// the network (RiderIdentity::decode_from_bytes: the player create, join request and player info messages) goes through
// Sanitise first, so a part we can't build falls back to one we can, slot by slot:
//   - a slot whose global part list doesn't exist (a slot THUG2 hasn't): taken out;
//   - a part not in its slot's list: the slot's `None` if the list has one (an empty slot), else the THUG2 default
//     custom skater's part for the slot (appearance_custom_skater_male), else the list's first;
//   - a `body` we haven't (THUGPRO's full-body pros): the whole appearance becomes the THUG2 default custom skater's
//     (a body names the rest of the skater: the other slots don't fit another body).
// THUGPRO's own parts are kept when they were loaded from the user's THUGPRO install (thugpro_cas.h): then they are in
// the lists. Every change is logged.
namespace script {
class Array;
class Struct;
} // namespace script

namespace objects::appearance_guard {

// Fix `appearance` in place; returns how many slots were changed (0: it was fine).
int sanitise(script::Struct* appearance);

// Where the part lists and the default skater come from (the self-tests swap them): the global array named after a
// slot; appearance_custom_skater_male.
struct Catalog {
    script::Array* (*part_list_)(uint32_t slot);
    script::Struct* (*defaults)();
    // A part the receiving game hasn't although our list has it (null: none) - the outbound check's view of a THUG2
    // player's lists (game/online/net_outbound.h: THUGPRO's parts TP-R10 added, the overlay's own).
    bool (*excluded)(uint32_t desc) = nullptr;
};
// `appearance` fixed against `catalog` rather than the current one.
int sanitise(script::Struct* appearance, const Catalog& catalog);
const Catalog& game_catalog();
void set_catalog(const Catalog& catalog);

} // namespace objects::appearance_guard
