// NOT ORIGINAL - a skater profile as one record (game/skate/career_profile.h).

#include "game/skate/career_profile.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checksums.h"
#include "engine/gfx/cas_options.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/model_appearance.h"
#include "engine/memory/manager.h"
#include "engine/objects/entity.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/struct_buffer.h"
#include "game/rider/rider.h"
#include "game/rider/skater_rig.h"
#include "game/skate/appearance_cfuncs.h"
#include "game/skate/career_moves.h"
#include "game/skate/profile_manager.h"
#include "game/skate/skate_module.h"
#include "game/skate/skater_profile_cfuncs.h"
#include "platform/run_log.h"

namespace career_profile {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kSkaters = name_hash("skaters");
const uint32_t kCurrent = name_hash("current");
const uint32_t kLayerInfos = name_hash("layer_infos");
const uint32_t kLayerInfosGlobal = name_hash("edit_graphic_layer_infos");
const uint32_t kAppearance = name_hash("appearance");
const uint32_t kFaceTexture = name_hash("FaceTexture");
const uint32_t kInfo = name_hash("info");
const uint32_t kSkater = name_hash("skater");
const uint32_t kName = name_hash("name");
const uint32_t kMasterSkaterList = name_hash("master_skater_list");
const uint32_t kTrickMapping = name_hash("trick_mapping");
const uint32_t kSpecials = name_hash("specials");
const uint32_t kTrickSlot = name_hash("trickslot"); // a special slot's key combo
const uint32_t kTrickName = name_hash("trickname"); // a special slot's trick
const uint32_t kUnassigned = name_hash("Unassigned"); // an empty special slot (RiderIdentity::SpecialTrick::is_vacant)
const uint32_t kDescId = name_hash("desc_id");
constexpr uint32_t kCreatedGraphic = 0x79DAA2F9; // a part's desc_id for the created graphic (no option of the list)

constexpr uint32_t kFingerprintBytes = 1U << 17U; // (a skater's part: its face picture ~35 KB, the rest a few KB)

objects::ProfileRoster* roster() { return objects::profile_roster(); }

// (round QUITCRASH) The local skater kept between two games while the live profile changed: it takes the profile when it
// joins the next (refresh_skater, local_skater_joined).
bool& skater_behind()
{
    static bool behind = false;
    return behind;
}

// (the profiles' own heap, as the roster reads a save into them - ProfileRoster::read_pros)
struct ProfileHeap {
    ProfileHeap() { memory::Hub::get_pull()->enter_heap_scope(memory::Hub::get_pull()->skater_info_heap()); }
    ~ProfileHeap() { memory::Hub::get_pull()->leave_heap_scope(); }
    ProfileHeap(const ProfileHeap&) = delete;
    ProfileHeap& operator=(const ProfileHeap&) = delete;
    ProfileHeap(ProfileHeap&&) = delete;
    ProfileHeap& operator=(ProfileHeap&&) = delete;
};

// One skater's part of the record.
void write_skater(objects::RiderIdentity* profile, script::Struct* out)
{
    out->put_sub_struct(kAppearance, &profile->appearance()->structure());
    if (gfx::FaceSkin* face = profile->appearance()->face_skin(); face != nullptr && face->is_sound()) {
        const script::StructPtr texture = script::make_struct();
        face->save_to_structure(texture.get());
        out->put_sub_struct(kFaceTexture, texture.get());
    }
    out->put_sub_struct(kInfo, profile->details_params());
}

// (a copy each: the lookup's text is one buffer, written again by the next call)
std::string name_of(uint32_t name) { return script::find_checksum_name_or_unknown(name); }

// (round T4FIX) The first part of an appearance the Create-a-Skater set in use can't build - a part whose desc_id isn't
// an option of the part's list (or there is no such list) - or 0 when it can build every part. A look is made with one
// set's options: a ported career's saved looks made before it had its own set (THUG2's parts: a pro's one-piece body,
// THUG2's heads...) name options its set hasn't, and the model built from them has only the parts that happen to share a
// name (a body, a board) - so such a look isn't read back. (The created graphic is no option of a list.)
uint32_t unbuildable_part(script::Struct* appearance)
{
    for (script::Component* part = appearance->step_to_entry(nullptr); part != nullptr;
         part = appearance->step_to_entry(part)) {
        script::Struct* slot = nullptr;
        uint32_t descriptor_id = 0;
        if (part->name == 0U || !appearance->read_sub_struct(part->name, &slot, 0) || slot == nullptr ||
            !slot->read_hash_value(kDescId, &descriptor_id, 0) || descriptor_id == kCreatedGraphic) {
            continue;
        }
        if (script::fetch_list(part->name) == nullptr ||
            objects::find_cas_option({.part = part->name, .descriptor_id_ = descriptor_id}, false) == nullptr) {
            return part->name;
        }
    }
    return 0;
}

// ...and read back (as ProfileRoster::read_custom_skater reads a save's custom skater, for every skater). With
// `set_in_use_only`, a saved look (and its face picture) the set in use can't build is left out: the skater keeps the
// look make_new gave it - its roster entry's default_appearance, from the same set. False then.
bool read_skater(objects::RiderIdentity* profile, uint32_t skater, script::Struct* from, bool set_in_use_only)
{
    script::Struct* part = nullptr;
    bool look_kept = true;
    if (from->read_sub_struct(kAppearance, &part, 0) && part != nullptr) {
        if (const uint32_t foreign = set_in_use_only ? unbuildable_part(part) : 0U; foreign != 0U) {
            look_kept = false;
            get_log("skater profile: %s's saved look was made with another Create-a-Skater set (its %s has no option of "
                    "its desc_id here) - its default look kept",
                    name_of(skater).c_str(), name_of(foreign).c_str());
        } else {
            // (as written: its random parts were chosen when it was made - chosen again, they would change and draw on
            // the game's random numbers)
            profile->set_appearance(part, false);
        }
    }
    if (gfx::FaceSkin* face = look_kept ? profile->appearance()->face_skin() : nullptr) {
        script::Struct* texture = nullptr;
        const bool found = from->read_sub_struct(kFaceTexture, &texture, 0) && texture != nullptr;
        if (found) {
            face->load_from_structure(texture);
        }
        face->mark_usable(found);
    }
    part = nullptr;
    // (round B17FIX) The saved details over the skater's own - those the roster gave it (make_new, a lent roster): a
    // field the roster has that a save of an older roster lacks stays the roster's. A ported career saved before its
    // roster had every pro's details (THPS4 files from before PERSKATER: Caballero's, Campbell's and Glifberg's info
    // without last_name) cleared them, and PlaySkaterStream copied the pro's missing last_name (strlen of null).
    if (from->read_sub_struct(kInfo, &part, 0) && part != nullptr) {
        profile->details_params()->append_structure_if_any(part);
    }
    return look_kept;
}

// The graphic's layers (the global array of structures) made `saved`'s, element by element: the global keeps its own
// storage (the game's scripts fill it the same way - edit_graphic_reset_layer_infos' SetArrayElement).
void put_layer_infos(script::Array* saved)
{
    script::Array* layers = script::fetch_list(kLayerInfosGlobal);
    if (layers == nullptr || saved == nullptr || layers->extent() != saved->extent() ||
        layers->kind_tag() != script::QbValueKind::kStruct || saved->kind_tag() != script::QbValueKind::kStruct) {
        return;
    }
    for (uint32_t i = 0; i < layers->extent(); ++i) {
        script::Struct* layer = layers->struct_at(i);
        layer->get_clear();
        layer->append_structure_if_any(saved->struct_at(i));
    }
}

// A skater's bindings from a career's defaults: its key map (whole) and special slots (in order; the slots past the
// list emptied).
bool put_bindings(objects::RiderIdentity* profile, script::Struct* bindings)
{
    bool any = false;
    script::Struct* mapping = nullptr;
    if (bindings->read_sub_struct(kTrickMapping, &mapping, 0) && mapping != nullptr) {
        if (script::Struct* held = profile->fetch_details_params(kTrickMapping)) {
            held->get_clear();
            held->append_structure_if_any(mapping);
        } else {
            profile->details_params()->put_sub_struct(kTrickMapping, mapping);
        }
        any = true;
    }
    script::Array* specials = nullptr;
    script::Struct* held = profile->get_specials();
    script::Array* slots = nullptr;
    if (bindings->fetch_list(kSpecials, &specials, 0) && specials != nullptr && held != nullptr &&
        held->fetch_list(0U, &slots, 0) && slots != nullptr) {
        for (uint32_t i = 0; i < slots->extent(); ++i) {
            objects::RiderIdentity::SpecialTrick special;
            special.trick() = kUnassigned;
            special.keys() = kUnassigned;
            if (i < specials->extent() && specials->kind_tag() == script::QbValueKind::kStruct) {
                script::Struct* given = specials->struct_at(i);
                given->read_hash_value(kTrickName, &special.trick(), 0);
                given->read_hash_value(kTrickSlot, &special.keys(), 0);
            }
            profile->set_special_trick(static_cast<int>(i), &special, false);
        }
        any = true;
    }
    return any;
}

// (round SPECIALS) A skater's own defaults in a career's skater_profile (its `skaters` entry), null without one.
script::Struct* own_defaults(script::Struct* defaults, uint32_t skater)
{
    script::Struct* own = nullptr;
    script::Struct* mine = nullptr;
    if (defaults != nullptr && defaults->read_sub_struct(kSkaters, &own, 0) && own != nullptr &&
        own->read_sub_struct(skater, &mine, 0)) {
        return mine;
    }
    return nullptr;
}

// The source game's trick for key combo `keys` as apply_defaults gives it: the skater's own key map's, else the
// career's (0: neither binds it).
uint32_t default_mapped(script::Struct* defaults, script::Struct* mine, uint32_t keys)
{
    for (script::Struct* from : {mine, defaults}) {
        script::Struct* mapping = nullptr;
        uint32_t trick = 0;
        if (from != nullptr && from->read_sub_struct(kTrickMapping, &mapping, 0) && mapping != nullptr &&
            mapping->read_hash_value(keys, &trick, 0)) {
            return trick;
        }
    }
    return 0U;
}

// ...and its special slot `index`: from the skater's own list when it has one, else the career's (put_bindings' order);
// past the list, or with neither, the empty slot.
objects::RiderIdentity::SpecialTrick default_special(script::Struct* defaults, script::Struct* mine, uint32_t index)
{
    objects::RiderIdentity::SpecialTrick special;
    special.trick() = kUnassigned;
    special.keys() = kUnassigned;
    for (script::Struct* from : {mine, defaults}) {
        script::Array* list = nullptr;
        if (from == nullptr || !from->fetch_list(kSpecials, &list, 0) || list == nullptr) {
            continue;
        }
        if (index < list->extent() && list->kind_tag() == script::QbValueKind::kStruct) {
            script::Struct* given = list->struct_at(index);
            given->read_hash_value(kTrickName, &special.trick(), 0);
            given->read_hash_value(kTrickSlot, &special.keys(), 0);
        }
        break;
    }
    return special;
}

// Whether a special slot other than `index` holds `trick` or its keys.
bool special_taken(objects::RiderIdentity* profile, uint32_t slots, uint32_t index,
                   const objects::RiderIdentity::SpecialTrick& trick)
{
    for (uint32_t i = 0; i < slots; ++i) {
        objects::RiderIdentity::SpecialTrick other;
        profile->get_special_trick(&other, static_cast<int>(i));
        if (i != index && !other.is_vacant() && (other.trick() == trick.trick() || other.keys() == trick.keys())) {
            return true;
        }
    }
    return false;
}

// One skater's key map kept to the career's tricks (keep_to_career_tricks).
int keep_key_map(objects::RiderIdentity* profile, uint32_t skater, script::Struct* defaults, script::Struct* mine)
{
    script::Struct* mapping = profile->fetch_details_params(kTrickMapping);
    if (mapping == nullptr) {
        return 0;
    }
    std::vector<std::pair<uint32_t, uint32_t>> foreign; // (keys, trick)
    for (script::Component* key = mapping->step_to_entry(nullptr); key != nullptr; key = mapping->step_to_entry(key)) {
        if (key->name != 0U && script::value_kind(*key) == script::QbValueKind::kName &&
            !ported_career::career_has_trick(key->value.word())) {
            foreign.emplace_back(key->name, key->value.word());
        }
    }
    for (const auto& [keys, trick] : foreign) {
        const uint32_t given = default_mapped(defaults, mine, keys);
        const bool kept = given != 0U && ported_career::career_has_trick(given);
        if (kept) {
            mapping->add_component_of_type(keys, script::QbValueKind::kName, given);
        } else {
            mapping->erase_module(keys);
        }
        get_log("skater profile: %s's %s did %s, not one of the career's game's tricks - %s%s", name_of(skater).c_str(),
                name_of(keys).c_str(), name_of(trick).c_str(),
                kept ? "its game's default: " : "unbound (its game bound nothing there)",
                kept ? name_of(given).c_str() : "");
    }
    return static_cast<int>(foreign.size());
}

// ...and its special slots.
int keep_specials(objects::RiderIdentity* profile, uint32_t skater, script::Struct* defaults, script::Struct* mine)
{
    script::Struct* held = profile->get_specials();
    script::Array* slots = nullptr;
    if (held == nullptr || !held->fetch_list(0U, &slots, 0) || slots == nullptr) {
        return 0;
    }
    const int shown = profile->get_max_specials();
    int changed = 0;
    for (uint32_t i = 0; i < slots->extent(); ++i) {
        objects::RiderIdentity::SpecialTrick special;
        profile->get_special_trick(&special, static_cast<int>(i));
        // (a created trick's slot holds its number, not a name: the career refuses created tricks - career_moves.h)
        if (special.is_vacant() || special.flag() || ported_career::career_has_trick(special.trick())) {
            continue;
        }
        objects::RiderIdentity::SpecialTrick given = default_special(defaults, mine, i);
        if (!given.is_vacant() &&
            (!ported_career::career_has_trick(given.trick()) || special_taken(profile, slots->extent(), i, given))) {
            given.trick() = kUnassigned;
            given.keys() = kUnassigned;
        }
        profile->set_special_trick(static_cast<int>(i), &given, false);
        get_log("skater profile: %s's special slot %u%s (%s) did %s, not one of the career's game's tricks - %s%s%s%s",
                name_of(skater).c_str(), i + 1, std::cmp_less_equal(shown, i) ? ", past the slots shown" : "",
                name_of(special.keys()).c_str(), name_of(special.trick()).c_str(),
                given.is_vacant() ? "emptied" : "its game's default: ", given.is_vacant() ? "" : name_of(given.trick()).c_str(),
                given.is_vacant() ? "" : " on ", given.is_vacant() ? "" : name_of(given.keys()).c_str());
        ++changed;
    }
    return changed;
}

} // namespace

int keep_to_career_tricks(script::Struct* defaults)
{
    objects::ProfileRoster* profiles = roster();
    if (profiles == nullptr) {
        return 0;
    }
    int changed = 0;
    const int count = profiles->templates().num();
    for (int i = 0; i < count; ++i) {
        uint32_t key = 0;
        objects::RiderIdentity* profile = profiles->templates().get_by_index(i, &key);
        if (profile == nullptr) {
            continue;
        }
        script::Struct* mine = own_defaults(defaults, key);
        changed += keep_key_map(profile, key, defaults, mine);
        changed += keep_specials(profile, key, defaults, mine);
    }
    return changed;
}

void write_record(script::Struct* out)
{
    out->get_clear();
    objects::ProfileRoster* profiles = roster();
    if (profiles == nullptr) {
        return;
    }
    const script::StructPtr skaters = script::make_struct();
    const int count = profiles->templates().num();
    for (int i = 0; i < count; ++i) {
        uint32_t key = 0;
        objects::RiderIdentity* profile = profiles->templates().get_by_index(i, &key);
        if (profile == nullptr) {
            continue;
        }
        const script::StructPtr skater = script::make_struct();
        write_skater(profile, skater.get());
        skaters->put_sub_struct(key, skater.get());
    }
    out->put_sub_struct(kSkaters, skaters.get());
    out->put_name_key(checksums::Name{kCurrent}, current_skater());
    if (script::Array* layers = script::fetch_list(kLayerInfosGlobal)) {
        out->append_array_value(kLayerInfos, layers);
    }
}

int read_record(script::Struct* record, bool set_in_use_only)
{
    objects::ProfileRoster* profiles = roster();
    script::Struct* skaters = nullptr;
    if (profiles == nullptr || !record->read_sub_struct(kSkaters, &skaters, 0) || skaters == nullptr) {
        return 0;
    }
    int read = 0;
    int looks_left_out = 0;
    {
        const ProfileHeap heap;
        for (script::Component* skater = skaters->step_to_entry(nullptr); skater != nullptr;
             skater = skaters->step_to_entry(skater)) {
            objects::RiderIdentity* profile = profiles->get_template(skater->name);
            script::Struct* saved = nullptr;
            if (profile == nullptr || !skaters->read_sub_struct(skater->name, &saved, 0) || saved == nullptr) {
                get_log("skater profile: ERROR - a saved skater %s the game hasn't - left out",
                        script::find_checksum_name_or_unknown(skater->name));
                continue;
            }
            looks_left_out += read_skater(profile, skater->name, saved, set_in_use_only) ? 0 : 1;
            ++read;
        }
    }
    if (looks_left_out != 0) {
        get_log("skater profile: %d of %d saved looks made with another Create-a-Skater set - their default looks kept",
                looks_left_out, read);
    }
    uint32_t current = 0;
    if (record->read_hash_value(kCurrent, &current, 0) && profiles->get_template(current) != nullptr) {
        profiles->set_current_skater(current);
    }
    script::Array* layers = nullptr;
    if (record->fetch_list(kLayerInfos, &layers, 0)) {
        put_layer_infos(layers);
    }
    return read;
}

void use_career_roster()
{
    objects::ProfileRoster* profiles = roster();
    if (profiles == nullptr || !ported_career::cas_set_in_use() || profiles->roster_lent()) {
        return;
    }
    script::Array* list = script::fetch_list(kMasterSkaterList);
    profiles->lend_roster(list);
    get_log("skater profile: the career's roster in use (%d skaters of its master_skater_list), THUG2's %s",
            profiles->templates().num(), profiles->roster_lent() ? "set aside" : "kept - ERROR, its list is short");
}

void thug2_roster_in_place(bool thug2)
{
    objects::ProfileRoster* profiles = roster();
    static bool thug2_in_place = false;
    if (profiles == nullptr || !profiles->roster_lent() || thug2_in_place == thug2) {
        return;
    }
    profiles->exchange_rosters();
    thug2_in_place = thug2;
}

void drop_career_roster()
{
    objects::ProfileRoster* profiles = roster();
    if (profiles == nullptr || !profiles->roster_lent()) {
        return;
    }
    thug2_roster_in_place(false); // (the career's in place: it is the one deleted)
    profiles->return_roster();
    get_log("skater profile: THUG2's roster back (%d skaters)", profiles->templates().num());
}

void make_new()
{
    // (the game's own: ResetAllToDefaultProfile - each master_skater_list skater's template reset from its entry)
    const script::StructPtr params = script::make_struct();
    commands::cfunc_reset_all_to_default_profile(params.get(), script::Context());
}

int apply_defaults(script::Struct* defaults)
{
    objects::ProfileRoster* profiles = roster();
    if (profiles == nullptr || defaults == nullptr) {
        return 0;
    }
    int bound = 0;
    script::Struct* own = nullptr;
    defaults->read_sub_struct(kSkaters, &own, 0);
    const int count = profiles->templates().num();
    for (int i = 0; i < count; ++i) {
        uint32_t key = 0;
        objects::RiderIdentity* profile = profiles->templates().get_by_index(i, &key);
        if (profile == nullptr) {
            continue;
        }
        bool any = put_bindings(profile, defaults);
        script::Struct* mine = nullptr;
        if (own != nullptr && own->read_sub_struct(key, &mine, 0) && mine != nullptr) {
            any = put_bindings(profile, mine) || any;
        }
        bound += any ? 1 : 0;
    }
    uint32_t skater = 0;
    if (defaults->read_hash_value(kSkater, &skater, 0)) {
        if (profiles->get_template(skater) != nullptr) {
            profiles->set_current_skater(skater);
        } else {
            get_log("skater profile: ERROR - the career's skater %s isn't one of the game's - the skater chosen kept",
                    script::find_checksum_name_or_unknown(skater));
        }
    }
    return bound;
}

int overlay_bindings(script::Struct* imported)
{
    objects::ProfileRoster* profiles = roster();
    script::Struct* skaters = nullptr;
    if (profiles == nullptr || imported == nullptr || !imported->read_sub_struct(kSkaters, &skaters, 0) ||
        skaters == nullptr) {
        return 0;
    }
    int bound = 0;
    for (script::Component* skater = skaters->step_to_entry(nullptr); skater; skater = skaters->step_to_entry(skater)) {
        script::Struct* given = nullptr;
        objects::RiderIdentity* profile = profiles->get_template(skater->name);
        if (profile == nullptr || !skaters->read_sub_struct(skater->name, &given, 0) || given == nullptr) {
            get_log("skater profile: the imported skater %s isn't one of the game's - its bindings left out",
                    script::find_checksum_name_or_unknown(skater->name));
            continue;
        }
        // (the key map: each key combo given, over the career's default - the rest kept)
        script::Struct* mapping = nullptr;
        script::Struct* held = profile->fetch_details_params(kTrickMapping);
        if (held != nullptr && given->read_sub_struct(kTrickMapping, &mapping, 0) && mapping != nullptr) {
            for (script::Component* key = mapping->step_to_entry(nullptr); key; key = mapping->step_to_entry(key)) {
                uint32_t trick = 0;
                if (key->name != 0U && mapping->read_hash_value(key->name, &trick, 0)) {
                    held->put_name_key(checksums::Name{key->name}, trick);
                }
            }
        }
        // (the special slots, in order - put_bindings')
        script::Array* specials = nullptr;
        if (given->fetch_list(kSpecials, &specials, 0) && specials != nullptr) {
            script::StructPtr slots = script::make_struct();
            slots->append_array_value(kSpecials, specials);
            put_bindings(profile, slots.get());
        }
        ++bound;
    }
    uint32_t skater = 0;
    if (imported->read_hash_value(kSkater, &skater, 0) && profiles->get_template(skater) != nullptr) {
        profiles->set_current_skater(skater);
    }
    return bound;
}

script::Struct* skater_trick_mapping(uint32_t skater)
{
    objects::ProfileRoster* profiles = roster();
    objects::RiderIdentity* profile = profiles != nullptr ? profiles->get_template(skater) : nullptr;
    return profile != nullptr ? profile->fetch_details_params(kTrickMapping) : nullptr;
}

void apply_bindings(script::Struct* bindings)
{
    objects::ProfileRoster* profiles = roster();
    objects::RiderIdentity* profile = profiles != nullptr ? profiles->fetch_account(0) : nullptr;
    if (profile == nullptr || bindings == nullptr || bindings->is_vacant()) {
        return;
    }
    for (const uint32_t part : {kTrickMapping, kSpecials}) {
        script::Struct* saved = nullptr;
        script::Struct* held = part == kSpecials ? profile->get_specials() : profile->fetch_details_params(part);
        if (held != nullptr && bindings->read_sub_struct(part, &saved, 0) && saved != nullptr) {
            held->get_clear();
            held->append_structure_if_any(saved);
        }
    }
}

uint32_t current_skater()
{
    objects::ProfileRoster* profiles = roster();
    objects::RiderIdentity* profile = profiles != nullptr ? profiles->fetch_account(0) : nullptr;
    return profile != nullptr ? profile->fetch_title() : 0U;
}

uint32_t current_fingerprint()
{
    objects::ProfileRoster* profiles = roster();
    objects::RiderIdentity* profile = profiles != nullptr ? profiles->fetch_account(0) : nullptr;
    if (profile == nullptr) {
        return 0U;
    }
    const script::StructPtr skater = script::make_struct();
    write_skater(profile, skater.get());
    std::vector<uint8_t> bytes(kFingerprintBytes);
    const uint32_t size = script::emit_into_buffer(skater.get(), bytes.data(), kFingerprintBytes, false, nullptr);
    return checksums::generate_crc_from_buffer(bytes.data(), static_cast<int>(size));
}

void refresh_skater()
{
    if (current_skater() == 0U) {
        return;
    }
    // (round QUITCRASH) only a skater in a session takes a profile (commands::skater_takes_profile); one between
    // sessions - a career ended by the quit's game mode change, after LeaveServer - takes it when it joins the next
    // (local_skater_joined); none at all: the next one is built from the live profile
    if (!commands::skater_takes_profile(0)) {
        skater_behind() = objects::find_object(kSkater) != nullptr;
        if (skater_behind()) {
            get_log("skater profile: the skater is between games - it takes %s's profile when it joins the next",
                    script::find_checksum_name_or_unknown(current_skater()));
        }
        return;
    }
    skater_behind() = false;
    // (round T4CAS3: on the skeleton the installed skater_asset_info names - a ported career's game's own, THUG2's again
    // at its end - before its model is built from the profile, so the parts are skinned to it: skater_rig.h)
    skater::skater_rig::follow(modules::Skate::sole()->get_home_rider());
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kName}, current_skater());
    script::launch_script("load_pro_skater", params.get(), nullptr, false);
}

void local_skater_joined(bool built)
{
    if (built) {
        skater_behind() = false; // (built from the live profile)
        return;
    }
    if (skater_behind()) {
        get_log("skater profile: the skater joins a game - given %s's profile", script::find_checksum_name_or_unknown(current_skater()));
        refresh_skater();
    }
}

} // namespace career_profile
