// What the skater's key bindings do (see trick_bindings.h).

#include "game/goals/trick_bindings.h"

#include <cstdint>
#include <string>

#include "engine/script/param_struct.h"
#include "game/goals/create_a_trick.h"
#include "game/rider/rider.h"
#include "game/skate/profile_manager.h"
#include "game/skate/skate_module_calls.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace goals {

namespace {

constexpr uint32_t kName = 0xA1DC81F9;             // Name
constexpr uint32_t kParams = 0x7031F10C;           // params
constexpr uint32_t kExtraTricks = 0x6E855102;      // ExtraTricks
constexpr uint32_t kTrickMapping = 0xD544AA2D;     // trick_mapping
constexpr uint32_t kUnassigned = 0xF60C9090;       // Unassigned
constexpr uint32_t kTetrisTrickText = 0x8856C817;  // goal_tetris_trick_text
const char* const kUnassignedWords = "Unassigned"; // (the special list's own word: special_tricks_menu_add_special_to_mapping)

} // namespace

bool trick_names(uint32_t trick, TrickNames* out)
{
    *out = TrickNames{};
    script::Struct* structure = script::read_sub_struct(trick);
    if (!structure) {
        return false;
    }
    script::Struct* trick_params = nullptr;
    structure->read_sub_struct(kParams, &trick_params, 1);
    trick_params->fetch_text(kName, &out->name, 1);
    uint32_t extra = 0;
    if (!trick_params->read_hash_value(kExtraTricks, &extra, 0)) {
        script::Array* extras = nullptr;
        if (trick_params->fetch_list(kExtraTricks, &extras, 0)) {
            extra = extras->fetch_part(0);
        }
    }
    if (extra != 0U) {
        auto* first = script::fetch_list(extra)->struct_at(0);
        script::Struct* extra_params = nullptr;
        first->read_sub_struct(kParams, &extra_params, 1);
        extra_params->fetch_text(kName, &out->extra, 1);
        out->extra_list_ = extra;
    }
    return true;
}

KeyBinding key_binding(objects::RiderIdentity* profile, uint32_t key_combo)
{
    KeyBinding binding;
    script::Struct* mapping = profile ? profile->fetch_details_params(kTrickMapping) : nullptr;
    if (!mapping) {
        return binding;
    }
    int created = 0;
    if (mapping->fetch_int_value(key_combo, &created, 0)) {
        binding.kind = KeyBinding::Kind::kCreated;
        binding.created = created;
        return binding;
    }
    uint32_t trick = 0;
    if (!mapping->read_hash_value(key_combo, &trick, 0) || trick == kUnassigned) {
        return binding;
    }
    binding.kind = KeyBinding::Kind::kTrick;
    binding.trick = trick;
    trick_names(trick, &binding.names);
    return binding;
}

std::string created_trick_name(int index)
{
    const auto* skater = core::down_cast<objects::Rider>(skate_calls::get_home_rider());
    if (!skater || index < 0 || static_cast<size_t>(index) >= skater->created_tricks().slots().size()) {
        return {};
    }
    const CreateATrick* trick = core::at(skater->created_tricks().slots(), index).get();
    const char* name = nullptr;
    if (!trick || !trick->other_params() || !trick->other_params()->fetch_text(kName, &name, 0) || !name) {
        return {};
    }
    return name;
}

std::string key_binding_words(uint32_t key_combo, bool with_extra)
{
    const KeyBinding binding = key_binding(skate_calls::get_profile_from_params(nullptr), key_combo);
    if (binding.kind == KeyBinding::Kind::kCreated) {
        return created_trick_name(binding.created);
    }
    if (binding.kind == KeyBinding::Kind::kNone || !binding.names.name) {
        return kUnassignedWords;
    }
    std::string words = binding.names.name;
    if (with_extra && binding.names.extra) {
        words += " / ";
        words += binding.names.extra;
    }
    return words;
}

bool special_slot_words(int slot, std::string* trick, std::string* keys)
{
    objects::RiderIdentity* profile = skate_calls::get_profile_from_params(nullptr);
    if (!profile || slot < 0 || slot >= profile->get_max_specials()) {
        return false;
    }
    objects::RiderIdentity::SpecialTrick special;
    profile->get_special_trick(&special, slot);
    if (special.trick() == kUnassigned) {
        *trick = kUnassignedWords;
    } else if (special.flag()) {
        *trick = created_trick_name(static_cast<int>(special.trick()));
    } else {
        TrickNames names;
        *trick = trick_names(special.trick(), &names) && names.name ? names.name : "";
    }
    keys->clear();
    const char* combo = nullptr;
    if (special.keys() != kUnassigned) {
        if (script::Struct* texts = script::read_sub_struct(kTetrisTrickText)) {
            if (texts->fetch_text(special.keys(), &combo, 0) && combo) {
                *keys = combo;
            }
        }
    }
    return true;
}

} // namespace goals
