// NOT ORIGINAL (round T3LOAD) - a ported career's saved created skaters in its source game's file format
// (game/skate/career_cas_file.h).

#include "game/skate/career_cas_file.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gsl/pointers>

#include "base/core/checksums.h"
#include "base/maths/random.h"
#include "base/core/format.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/model_appearance.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/skate/career_import.h"
#include "game/skate/career_moves.h"
#include "game/skate/career_profile.h"
#include "game/skate/ported_career.h"
#include "game/skate/profile_manager.h"
#include "game/skate/skater_profile_cfuncs.h"
#include "platform/run_log.h"

namespace career_cas_file {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const char* const kFolder = "Save\\thug2-decomp-careers";
constexpr uint32_t kMaxFileBytes = 64U * 1024U; // (a saved skater is ~3 KB; THPS3's main.opt with 28 skaters 41 KB)
constexpr size_t kNameChars = 16;              // (THPS3's mem_card_keyboard_control max_chars)

// the career entry's cas_files and save_import (the converter's)
const uint32_t kCasFiles = name_hash("cas_files");
const uint32_t kSaveImport = name_hash("save_import");
const uint32_t kPath = name_hash("path");
const uint32_t kPattern = name_hash("pattern");
const uint32_t kSkaterKey = name_hash("skater");
const uint32_t kVersionKey = name_hash("version");
const uint32_t kGoalWords = name_hash("goal_words");
const uint32_t kLevelFlagWords = name_hash("level_flag_words");
const uint32_t kGlobalWords = name_hash("global_words");
const uint32_t kCareerId = name_hash("career");
const uint32_t kCasSet = name_hash("cas_set");
// the Create-a-Skater set's source_looks (the content pipeline's)
const uint32_t kSourceLooks = name_hash("source_looks");
const uint32_t kBodyPart = name_hash("body_part");
const uint32_t kBoardPart = name_hash("board_part");
const uint32_t kShapePart = name_hash("shape_part");
const uint32_t kShapeScript = name_hash("shape_script");
const uint32_t kBodies = name_hash("bodies");
const uint32_t kType = name_hash("type");
const uint32_t kParts = name_hash("parts");
const uint32_t kKept = name_hash("kept");
const uint32_t kInfoFields = name_hash("info_fields");
const uint32_t kSpecialSlots = name_hash("special_slots");
const uint32_t kSourceDesc = name_hash("source_desc");
// THPS3's saved skater (THPS3.exe 0x004BC950 / 0x004BE840)
const uint32_t kVersionNumber = name_hash("version_number");
const uint32_t kAppearance = name_hash("Appearance");
const uint32_t kInfo = name_hash("info");
const uint32_t kCareer = name_hash("Career");
const uint32_t kDeckFlags = name_hash("DeckFlags");
const uint32_t kBodyType = name_hash("body_type");
const uint32_t kValue = name_hash("value");
const uint32_t kDesc = name_hash("desc");
const uint32_t kDescId = name_hash("desc_id");
const uint32_t kTrickMapping = name_hash("trick_mapping");
const uint32_t kSpecials = name_hash("specials");
const uint32_t kName = name_hash("name");
const uint32_t kDisplayName = name_hash("display_name");
const uint32_t kFirstName = name_hash("first_name");
const uint32_t kIsMale = name_hash("is_male");
const uint32_t kMale = name_hash("male");
const uint32_t kProfileField = name_hash("profile");
const uint32_t kDefaultAppearance = name_hash("default_appearance");
// (round T3LOAD2) DeckFlags (cas_files.deck_flags), the skater select's load (cas_files.select_load)
const uint32_t kDeckFlagsSpec = name_hash("deck_flags");
const uint32_t kStart = name_hash("start");
const uint32_t kLevelFlag = name_hash("level_flag");
const uint32_t kLevelFlagBits = name_hash("level_flag_bits");
const uint32_t kLevel = name_hash("level");
const uint32_t kBit = name_hash("bit");
const uint32_t kFlag = name_hash("flag");
// (round T3LOAD2) Reset Appearance / Randomize appearance (source_looks' categories, reset, randomize; a body's
// default_profile and exceptions)
const uint32_t kCategories = name_hash("categories");
const uint32_t kRandomProbability = name_hash("random_probability");
const uint32_t kReset = name_hash("reset");
const uint32_t kFields = name_hash("fields");
const uint32_t kBase = name_hash("base");
const uint32_t kRandomize = name_hash("randomize");
const uint32_t kFixed = name_hash("fixed");
const uint32_t kLocked = name_hash("locked");
const uint32_t kWeight = name_hash("weight");
const uint32_t kHeight = name_hash("height");
const uint32_t kMin = name_hash("min");
const uint32_t kMax = name_hash("max");
const uint32_t kPer = name_hash("per");
const uint32_t kDefaultProfile = name_hash("default_profile");
const uint32_t kExceptions = name_hash("exceptions");
const uint32_t kCondition = name_hash("condition");
const uint32_t kDisqualify = name_hash("disqualify");
const uint32_t kPart = name_hash("part");
const uint32_t kFlagIsNot = name_hash("flag_is_not");
const uint32_t kWeightScale = name_hash("weight_scale");
const uint32_t kHeightScale = name_hash("height_scale");
const uint32_t kScale = name_hash("scale");
const uint32_t kIsPro = name_hash("is_pro");
const uint32_t kIsHeadLocked = name_hash("is_head_locked");
const uint32_t kNoEdit = name_hash("no_edit");
const uint32_t kSponsors = name_hash("sponsors");
const uint32_t kSponsor = name_hash("sponsor");
const uint32_t kOnlyWith = name_hash("only_with");
const uint32_t kUnlockFlag = name_hash("unlock_flag");
const uint32_t kHidden = name_hash("hidden");
const uint32_t kVariant = name_hash("variant");
const uint32_t kShowHidden = name_hash("show_hidden");
const uint32_t kPlayer = name_hash("player");
const uint32_t kAppearanceParam = name_hash("appearance");

script::Struct* struct_in(script::Struct* in, uint32_t name)
{
    script::Struct* inner = nullptr;
    return in != nullptr && in->read_sub_struct(name, &inner, 0) ? inner : nullptr;
}
script::Array* list_in(script::Struct* in, uint32_t name)
{
    script::Array* list = nullptr;
    return in != nullptr && in->fetch_list(name, &list, 0) ? list : nullptr;
}
bool in_list(script::Array* list, uint32_t name)
{
    for (uint32_t i = 0; list != nullptr && i < list->extent(); ++i) {
        if (list->fetch_part(i) == name) {
            return true;
        }
    }
    return false;
}

// One component of `from` (by its name) added to `to` under `as`, whatever its kind.
void copy_field(script::Struct* from, const script::Component& field, uint32_t as, script::Struct* to)
{
    int number = 0;
    float real = 0.0F;
    const char* text = nullptr;
    uint32_t name = 0;
    script::Struct* inner = nullptr;
    script::Array* list = nullptr;
    switch (script::value_kind(field)) {
    case script::QbValueKind::kInteger:
        from->fetch_int_value(field.name, &number, 0);
        to->put_int(checksums::Name{as}, number);
        break;
    case script::QbValueKind::kFloat:
        from->fetch_float(field.name, &real, 0);
        to->push_float(checksums::Name{as}, real);
        break;
    case script::QbValueKind::kString:
    case script::QbValueKind::kInlineText:
        if (from->fetch_text(field.name, &text, 0) && text != nullptr) {
            to->append_word(as, text);
        }
        break;
    case script::QbValueKind::kName:
        from->read_hash_value(field.name, &name, 0);
        to->put_name_key(checksums::Name{as}, name);
        break;
    case script::QbValueKind::kStruct:
        if (from->read_sub_struct(field.name, &inner, 0) && inner != nullptr) {
            to->put_sub_struct(as, inner);
        }
        break;
    case script::QbValueKind::kArray:
        if (from->fetch_list(field.name, &list, 0) && list != nullptr) {
            to->append_array_value(as, list);
        }
        break;
    default:
        break;
    }
}

script::Struct* spec_of(script::Struct* entry) { return struct_in(entry, kCasFiles); }
script::Struct* names_spec(script::Struct* entry) { return struct_in(entry, kSaveImport); }
// (the set's fields are globals of their names while the career runs - career_moves.h install_set; source_looks too)
script::Struct* looks_of(script::Struct* entry)
{
    uint32_t set = 0;
    if (entry == nullptr || !entry->read_hash_value(kCasSet, &set, 0) || set == 0U || !ported_career::cas_set_in_use()) {
        return nullptr;
    }
    return script::read_sub_struct(kSourceLooks);
}

// The port's own folder for the career's files.
std::string own_folder(script::Struct* entry)
{
    uint32_t career = 0;
    entry->read_hash_value(kCareerId, &career, 0);
    return text::format("%s\\%08x-cas", kFolder, career);
}

// A typed name as a file name: THPS3 used it as it was (%s.cas); characters a Windows file name can't hold become '_'.
std::string file_name_of(const std::string& name)
{
    std::string out = name.substr(0, kNameChars);
    for (char& c : out) {
        if (std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos || static_cast<unsigned char>(c) < ' ') {
            c = '_';
        }
    }
    return out;
}

// The roster's template named `name` (its info's name).
objects::RiderIdentity* template_named(uint32_t name)
{
    objects::ProfileRoster* roster = objects::profile_roster();
    for (int i = 0; i < roster->templates().num(); ++i) {
        objects::RiderIdentity* profile = roster->get_template_at(i);
        uint32_t its = 0;
        if (profile != nullptr && profile->details_params()->read_hash_value(kName, &its, 0) && its == name) {
            return profile;
        }
    }
    return nullptr;
}

// The body of `looks` whose type is `type` (null: none).
script::Struct* body_of(script::Struct* looks, uint32_t type)
{
    script::Array* bodies = list_in(looks, kBodies);
    for (uint32_t i = 0; bodies != nullptr && i < bodies->extent(); ++i) {
        uint32_t its = 0;
        script::Struct* body = bodies->struct_at(i);
        if (body != nullptr && body->read_hash_value(kType, &its, 0) && its == type) {
            return body;
        }
    }
    return nullptr;
}
uint32_t body_type_of(script::Struct* appearance)
{
    uint32_t type = 0;
    script::Struct* body = struct_in(appearance, kBodyType);
    if (body != nullptr) {
        body->read_hash_value(kValue, &type, 0);
    }
    return type;
}

// The source game's looks (a saved skater's Appearance) as the set's: as the converter makes the roster's
// (career_cas_thps3.ts appearanceText) - the body type's body and board parts, each category with a desc its body's
// part (desc -> desc_id, the rest kept), the kept fields as they are; other fields (version_number, a colour without a
// part - skin) have no part; version_number is the Appearance's format. Returns the fields left out, for the log.
int looks_from_source(script::Struct* looks, script::Struct* source, script::Struct* out)
{
    const uint32_t type = body_type_of(source);
    script::Struct* body = body_of(looks, type);
    script::Struct* parts = struct_in(body, kParts);
    if (parts == nullptr) {
        return -1;
    }
    uint32_t body_part = 0;
    uint32_t board_part = 0;
    looks->read_hash_value(kBodyPart, &body_part, 0);
    looks->read_hash_value(kBoardPart, &board_part, 0);
    const script::StructPtr typed = script::make_struct();
    typed->put_name_key(checksums::Name{kDescId}, type);
    out->put_sub_struct(body_part, typed.get());
    out->put_sub_struct(board_part, typed.get());
    script::Array* kept = list_in(looks, kKept);
    int left_out = 0;
    for (script::Component* field = source->step_to_entry(nullptr); field; field = source->step_to_entry(field)) {
        // (round T3LOAD2: version_number is the Appearance's format - 0x004B58E0 puts it on every appearance - not a look)
        if (field->name == 0U || field->name == kVersionNumber) {
            continue;
        }
        if (in_list(kept, field->name)) {
            copy_field(source, *field, field->name, out);
            continue;
        }
        script::Struct* value = struct_in(source, field->name);
        const char* desc = nullptr;
        uint32_t part = 0;
        if (value == nullptr || !value->fetch_text(kDesc, &desc, 0) || desc == nullptr ||
            !parts->read_hash_value(field->name, &part, 0)) {
            ++left_out;
            continue;
        }
        const script::StructPtr made = script::make_struct();
        made->put_name_key(checksums::Name{kDescId}, checksums::hash_from_text(desc));
        for (script::Component* f = value->step_to_entry(nullptr); f; f = value->step_to_entry(f)) {
            if (f->name != kDesc && f->name != 0U) {
                copy_field(value, *f, f->name, made.get());
            }
        }
        out->put_sub_struct(part, made.get());
    }
    return left_out;
}

// The part option of `part` whose desc_id is `desc_id` (the part's option list, a global while the set is installed).
script::Struct* option_of(uint32_t part, uint32_t desc_id)
{
    script::Array* options = script::fetch_list(part);
    for (uint32_t i = 0; options != nullptr && i < options->extent(); ++i) {
        script::Struct* option = options->struct_at(i);
        uint32_t its = 0;
        if (option != nullptr && option->read_hash_value(kDescId, &its, 0) && its == desc_id) {
            return option;
        }
    }
    return nullptr;
}

// The other way: the set's looks as the source game's Appearance - version_number=1, each part of the body its
// category (desc_id -> the option's source_desc: its desc in the source game), the kept fields. The body, board and
// body shape parts are the set's own. Returns the parts left out (an option without a source_desc); `foreign`: the
// appearance's fields no part of the set (none since round T3LOAD2: the set has its own appearance_init_structure -
// THUG2.exe 0x00488F40 put THUG2's five parts on every appearance read).
int looks_to_source(script::Struct* looks, script::Struct* appearance, script::Struct* out, std::string* foreign)
{
    out->put_int(checksums::Name{kVersionNumber}, 1);
    script::Struct* parts = struct_in(body_of(looks, body_type_of(appearance)), kParts);
    script::Array* kept = list_in(looks, kKept);
    uint32_t body_part = 0;
    uint32_t board_part = 0;
    uint32_t shape_part = 0;
    looks->read_hash_value(kBodyPart, &body_part, 0);
    looks->read_hash_value(kBoardPart, &board_part, 0);
    looks->read_hash_value(kShapePart, &shape_part, 0);
    std::map<uint32_t, uint32_t> category_of; // (part -> category)
    for (script::Component* c = parts != nullptr ? parts->step_to_entry(nullptr) : nullptr; c;
         c = parts->step_to_entry(c)) {
        uint32_t part = 0;
        parts->read_hash_value(c->name, &part, 0);
        category_of[part] = c->name;
    }
    int left_out = 0;
    for (script::Component* field = appearance->step_to_entry(nullptr); field;
         field = appearance->step_to_entry(field)) {
        if (field->name == 0U || field->name == body_part || field->name == board_part || field->name == shape_part) {
            continue;
        }
        if (in_list(kept, field->name)) {
            copy_field(appearance, *field, field->name, out);
            continue;
        }
        script::Struct* value = struct_in(appearance, field->name);
        const auto category = category_of.find(field->name);
        uint32_t desc_id = 0;
        const char* desc = nullptr;
        script::Struct* option = value != nullptr && value->read_hash_value(kDescId, &desc_id, 0)
            ? option_of(field->name, desc_id)
            : nullptr;
        if (category == category_of.end()) {
            *foreign += text::format(" %s", script::find_checksum_name_or_unknown(field->name));
            continue;
        }
        if (option == nullptr || !option->fetch_text(kSourceDesc, &desc, 0) || desc == nullptr) {
            ++left_out;
            continue;
        }
        const script::StructPtr made = script::make_struct();
        for (script::Component* f = value->step_to_entry(nullptr); f; f = value->step_to_entry(f)) {
            if (f->name != kDescId && f->name != 0U) {
                copy_field(value, *f, f->name, made.get());
            }
        }
        made->append_word(kDesc, desc);
        out->put_sub_struct(category->second, made.get());
    }
    return left_out;
}

// The source skater's info fields (info_fields) onto the template's: its own key bindings and specials and its names
// (name, the appearance's - the profile field: the set's default_appearance) are the template's; is_male follows the
// body type, first_name the display name's first word (as the converter makes the roster - career_cas_thps3.ts
// rosterText).
void info_from_source(script::Struct* looks, script::Struct* info, uint32_t body_type, script::Struct* out)
{
    script::Array* fields = list_in(looks, kInfoFields);
    for (script::Component* field = info->step_to_entry(nullptr); field; field = info->step_to_entry(field)) {
        if (field->name == 0U || !in_list(fields, field->name) || field->name == kName || field->name == kProfileField ||
            field->name == kTrickMapping || field->name == kSpecials) {
            continue;
        }
        copy_field(info, *field, field->name, out);
    }
    out->put_int(checksums::Name{kIsMale}, body_type == kMale ? 1 : 0);
    const char* display = nullptr;
    if (info->fetch_text(kDisplayName, &display, 0) && display != nullptr) {
        const std::string first(display, std::find(display, display + std::strlen(display), ' '));
        out->append_word(kFirstName, first.c_str());
    }
}

// The template's info as the source game's: its info_fields (the set's default_appearance as `profile`), the specials'
// first special_slots slots, the career's stats over the profile's.
void info_to_source(script::Struct* looks, script::Struct* details, script::Struct* stats, script::Struct* out)
{
    script::Array* fields = list_in(looks, kInfoFields);
    for (script::Component* field = details->step_to_entry(nullptr); field; field = details->step_to_entry(field)) {
        if (field->name == kDefaultAppearance) {
            copy_field(details, *field, kProfileField, out);
            continue;
        }
        if (field->name == 0U || !in_list(fields, field->name) || field->name == kSpecials) {
            continue;
        }
        copy_field(details, *field, field->name, out);
    }
    int slots = 0;
    looks->fetch_int_value(kSpecialSlots, &slots, 0);
    script::Array* specials = list_in(struct_in(details, kSpecials), 0U);
    if (specials != nullptr && specials->kind_tag() == script::QbValueKind::kStruct && slots > 0) {
        const script::ArrayPtr kept = script::make_array();
        const uint32_t count = std::min(specials->extent(), static_cast<uint32_t>(slots));
        kept->configure_size_kind(count, script::QbValueKind::kStruct);
        for (uint32_t i = 0; i < count; ++i) {
            const gsl::owner<script::Struct*> slot = script::new_struct();
            slot->append_structure_if_any(specials->struct_at(i));
            kept->set_struct(i, slot);
        }
        const script::StructPtr wrapped = script::make_struct();
        wrapped->append_array_value(0U, kept.get());
        out->put_sub_struct(kSpecials, wrapped.get());
    }
    for (script::Component* stat = stats->step_to_entry(nullptr); stat; stat = stats->step_to_entry(stat)) {
        copy_field(stats, *stat, stat->name, out);
    }
}

// --- (round T3LOAD2) THPS3's appearance commands on the set's parts --------------------------------------------------

// The set's part of `category` for `body` (0: none).
uint32_t part_of(script::Struct* body, uint32_t category)
{
    uint32_t part = 0;
    script::Struct* parts = struct_in(body, kParts);
    return parts != nullptr && parts->read_hash_value(category, &part, 0) ? part : 0U;
}
// The category of the set's part `part` in `body` (0: none).
uint32_t category_of(script::Struct* body, uint32_t part)
{
    script::Struct* parts = struct_in(body, kParts);
    for (script::Component* c = parts != nullptr ? parts->step_to_entry(nullptr) : nullptr; c;
         c = parts->step_to_entry(c)) {
        uint32_t its = 0;
        if (c->name != 0U && parts->read_hash_value(c->name, &its, 0) && its == part) {
            return c->name;
        }
    }
    return 0U;
}
// The part's options as the source game's list: the set's option list without the port's own variants (the face
// variants the converter adds after their option - career_cas_thps3.ts, flagged `variant`).
std::vector<script::Struct*> source_options(uint32_t part)
{
    std::vector<script::Struct*> out;
    script::Array* options = script::fetch_list(part);
    for (uint32_t i = 0; options != nullptr && i < options->extent(); ++i) {
        script::Struct* option = options->struct_at(i);
        if (option != nullptr && !option->has_bare_flag(kVariant)) {
            out.push_back(option);
        }
    }
    return out;
}
// `part` of `appearance` given `option` (its desc_id; the part's other fields - its colour - kept: THPS3.exe
// 0x004B5D20).
void give_option(script::Struct* appearance, uint32_t part, script::Struct* option)
{
    uint32_t desc_id = 0;
    option->read_hash_value(kDescId, &desc_id, 0);
    const script::StructPtr made = script::make_struct();
    if (script::Struct* now = struct_in(appearance, part)) {
        made->append_structure_if_any(now);
    }
    made->put_name_key(checksums::Name{kDescId}, desc_id);
    appearance->put_sub_struct(part, made.get());
}
// The option `part` of `appearance` has (null: none).
script::Struct* chosen_option(script::Struct* appearance, uint32_t part)
{
    uint32_t desc_id = 0;
    script::Struct* value = struct_in(appearance, part);
    return value != nullptr && value->read_hash_value(kDescId, &desc_id, 0) ? option_of(part, desc_id) : nullptr;
}
uint32_t source_desc_of(script::Struct* option)
{
    const char* desc = nullptr;
    return option != nullptr && option->fetch_text(kSourceDesc, &desc, 0) && desc != nullptr
        ? checksums::hash_from_text(desc)
        : 0U;
}
void put_body_type(script::Struct* looks, script::Struct* appearance, uint32_t type)
{
    uint32_t body_part = 0;
    uint32_t board_part = 0;
    looks->read_hash_value(kBodyPart, &body_part, 0);
    looks->read_hash_value(kBoardPart, &board_part, 0);
    const script::StructPtr typed = script::make_struct();
    typed->put_name_key(checksums::Name{kDescId}, type);
    appearance->put_sub_struct(body_part, typed.get());
    appearance->put_sub_struct(board_part, typed.get());
    const script::StructPtr value = script::make_struct();
    value->put_name_key(checksums::Name{kValue}, type);
    appearance->put_sub_struct(kBodyType, value.get());
}

// THPS3.exe 0x004B59A0 (randomize off): the body type set and every category's part given its first option.
void first_options(script::Struct* looks, script::Struct* appearance, uint32_t type)
{
    put_body_type(looks, appearance, type);
    // (the other bodies' parts taken off - THPS3's categories are every body's)
    script::Array* bodies = list_in(looks, kBodies);
    for (uint32_t i = 0; bodies != nullptr && i < bodies->extent(); ++i) {
        uint32_t its = 0;
        script::Struct* other = bodies->struct_at(i);
        script::Struct* parts = struct_in(other, kParts);
        if (parts == nullptr || (other->read_hash_value(kType, &its, 0) && its == type)) {
            continue;
        }
        for (script::Component* c = parts->step_to_entry(nullptr); c; c = parts->step_to_entry(c)) {
            uint32_t part = 0;
            if (c->name != 0U && parts->read_hash_value(c->name, &part, 0) && part_of(body_of(looks, type), c->name) != part) {
                appearance->erase_module(part);
            }
        }
    }
    script::Struct* body = body_of(looks, type);
    script::Array* categories = list_in(looks, kCategories);
    for (uint32_t i = 0; categories != nullptr && i < categories->extent(); ++i) {
        uint32_t category = 0;
        script::Struct* row = categories->struct_at(i);
        const uint32_t part = row != nullptr && row->read_hash_value(kName, &category, 0) ? part_of(body, category) : 0U;
        const std::vector<script::Struct*> options = part != 0U ? source_options(part) : std::vector<script::Struct*>{};
        if (!options.empty()) {
            give_option(appearance, part, options.front());
        }
    }
}

// THPS3.exe 0x004B6090: an appearance put on - its body type's parts their first options, then the appearance over
// them. THPS3's categories are one set for every body; the set's are per body, so a part of the appearance's own body
// goes to the same category's part of `type` (the same when `type` is its own).
void put_appearance_on(script::Struct* looks, script::Struct* appearance, script::Struct* put, uint32_t type)
{
    first_options(looks, appearance, type);
    script::Struct* from = body_of(looks, body_type_of(put));
    script::Struct* to = body_of(looks, type);
    uint32_t body_part = 0;
    uint32_t board_part = 0;
    looks->read_hash_value(kBodyPart, &body_part, 0);
    looks->read_hash_value(kBoardPart, &board_part, 0);
    for (script::Component* field = put->step_to_entry(nullptr); field; field = put->step_to_entry(field)) {
        if (field->name == 0U || field->name == body_part || field->name == board_part || field->name == kBodyType) {
            continue;
        }
        const uint32_t category = category_of(from, field->name);
        if (category == 0U) {
            copy_field(put, *field, field->name, appearance);
            continue;
        }
        const uint32_t part = part_of(to, category);
        if (part != 0U) {
            copy_field(put, *field, part, appearance);
        }
    }
}

// An appearance made the profile's and its body shape made again (the set's shape script, as its General page runs it).
void use_appearance(script::Struct* looks, objects::RiderIdentity* profile, script::Struct* appearance)
{
    profile->set_appearance(appearance, true);
    uint32_t shape_script = 0;
    if (looks->read_hash_value(kShapeScript, &shape_script, 0) && shape_script != 0U) {
        script::launch_script(shape_script, nullptr, nullptr, false, nullptr);
    }
}

// (round T3CHEATS3) THPS3.exe 0x004B58E0 then 0x004B6090: `appearance` cleared to the reset structure (its scaling
// fields, each category's colour on the parts of `put`'s body), the reset's base appearance put on, then `put` - as
// Reset Appearance and SetNeversoftSkater make a skater's look.
void reset_then_put(script::Struct* looks, script::Struct* put, script::Struct* appearance)
{
    const uint32_t type = body_type_of(put);
    script::Struct* reset = struct_in(looks, kReset);
    if (script::Struct* fields = struct_in(reset, kFields)) {
        appearance->append_structure_if_any(fields);
    }
    script::Struct* body = body_of(looks, type);
    script::Struct* colours = struct_in(reset, kParts);
    for (script::Component* c = colours != nullptr ? colours->step_to_entry(nullptr) : nullptr; c;
         c = colours->step_to_entry(c)) {
        const uint32_t part = part_of(body, c->name);
        if (part != 0U) {
            copy_field(colours, *c, part, appearance);
        }
    }
    uint32_t base = 0;
    script::Struct* base_look =
        reset != nullptr && reset->read_hash_value(kBase, &base, 0) ? script::read_sub_struct(base) : nullptr;
    if (base_look != nullptr) {
        put_appearance_on(looks, appearance, base_look, type);
    }
    put_appearance_on(looks, appearance, put, type);
}

// THPS3.exe 0x004B6630: an exception's condition on the skater as it stands.
bool condition_holds(script::Struct* looks, script::Struct* body, script::Struct* appearance, script::Struct* condition)
{
    uint32_t flag = 0;
    uint32_t part = 0;
    if (condition->read_hash_value(kFlag, &flag, 0)) {
        // (0x004B65B0: any part's option has the flag)
        script::Array* categories = list_in(looks, kCategories);
        for (uint32_t i = 0; categories != nullptr && i < categories->extent(); ++i) {
            uint32_t category = 0;
            script::Struct* row = categories->struct_at(i);
            script::Struct* chosen = row != nullptr && row->read_hash_value(kName, &category, 0)
                ? chosen_option(appearance, part_of(body, category))
                : nullptr;
            if (chosen != nullptr && chosen->has_bare_flag(flag)) {
                return true;
            }
        }
        return false;
    }
    if (!condition->read_hash_value(kPart, &part, 0)) {
        return false;
    }
    script::Struct* chosen = chosen_option(appearance, part);
    if (condition->read_hash_value(kFlagIsNot, &flag, 0)) {
        return chosen == nullptr || !chosen->has_bare_flag(flag);
    }
    const char* desc = nullptr;
    return condition->fetch_text(kDesc, &desc, 0) && desc != nullptr && chosen != nullptr &&
           source_desc_of(chosen) == checksums::hash_from_text(desc);
}

// (round T3LOAD3) THPS3's AllSkatersUnlocked global (THPS3.exe 0x0041FE30 - the skater select's next skater -,
// 0x004B6720 - a Create-a-Skater option's unlockflag): set, no unlock flag is asked. Read as THPS3 reads it, an integer
// global, 0 when not defined - no THPS3 script or code sets it (its cheats lift the flags themselves: cheats.qb
// cheat_give_skaters). (round T3CHEATS) Only in a career whose game read such a global: the entry's unlock_globals
// {skaters=<global> decks=<global>} names it (the content pipeline's, THPS3's only - THPS4 read none).
uint32_t unlock_global(uint32_t which)
{
    static const uint32_t kUnlockGlobals = name_hash("unlock_globals");
    script::Struct* entry = ported_career::active_entry();
    script::Struct* globals = nullptr;
    uint32_t name = 0;
    return entry != nullptr && entry->read_sub_struct(kUnlockGlobals, &globals, 0) &&
                   globals->read_hash_value(which, &name, 0)
               ? name
               : 0U;
}
bool all_skaters_unlocked()
{
    static const uint32_t kSkaters = name_hash("skaters");
    const uint32_t global = unlock_global(kSkaters);
    return global != 0U && script::fetch_int_value(global) != 0;
}
bool all_decks_unlocked()
{
    static const uint32_t kDecks = name_hash("decks");
    const uint32_t global = unlock_global(kDecks);
    return global != 0U && script::fetch_int_value(global) != 0;
}

// THPS3.exe 0x004BC280: whether `option` of `part` may not be given to the skater.
bool option_refused(script::Struct* looks, script::Struct* body, script::Struct* appearance,
                    script::Struct* details, uint32_t part, script::Struct* option)
{
    if (details->has_bare_flag(kNoEdit)) {
        return true;
    }
    // (0x004B6720: the body's exception table - a disqualify naming the option with its condition holding)
    script::Array* exceptions = list_in(body, kExceptions);
    for (uint32_t i = 0; exceptions != nullptr && i < exceptions->extent(); ++i) {
        script::Struct* exception = exceptions->struct_at(i);
        script::Struct* condition = struct_in(exception, kCondition);
        script::Array* disqualify = list_in(exception, kDisqualify);
        bool named = false;
        for (uint32_t k = 0; disqualify != nullptr && k < disqualify->extent() && !named; ++k) {
            script::Struct* d = disqualify->struct_at(k);
            uint32_t flag = 0;
            uint32_t its = 0;
            const char* desc = nullptr;
            if (d == nullptr) {
                continue;
            }
            if (d->read_hash_value(kFlag, &flag, 0)) {
                named = option->has_bare_flag(flag);
            } else if (d->read_hash_value(kPart, &its, 0) && its == part) {
                named = !d->fetch_text(kDesc, &desc, 0) || desc == nullptr ||
                        source_desc_of(option) == checksums::hash_from_text(desc);
            }
        }
        if (named && condition != nullptr && condition_holds(looks, body, appearance, condition)) {
            return true;
        }
    }
    // (0x004BE3C0: its unlock flag got - the career's flag; none asked while the AllSkatersUnlocked global is set)
    uint32_t unlock = 0;
    if (option->read_hash_value(kUnlockFlag, &unlock, 0) && unlock != 0U && !all_skaters_unlocked()) {
        const script::StructPtr flag = script::make_struct();
        flag->put_name_key(checksums::Name{kFlag}, unlock);
        if (!ported_career::cfunc_get_flag(flag.get(), script::Context())) {
            return true;
        }
    }
    // (onlywith / notwith: the skaters it's for)
    uint32_t name = 0;
    details->read_hash_value(kName, &name, 0);
    script::Array* only = list_in(option, kOnlyWith);
    if (only != nullptr && !in_list(only, name)) {
        return true;
    }
    // (0x004B6390: an option with a sponsor only for a skater with that sponsor; none listed - anyone)
    uint32_t sponsor = 0;
    script::Array* sponsors = list_in(details, kSponsors);
    return sponsors != nullptr && sponsors->extent() > 0 && option->read_hash_value(kSponsor, &sponsor, 0) &&
           !in_list(sponsors, sponsor);
}

// THPS3.exe 0x004BDBC0's weight / height: a value between min and max, nearer the middle more often.
void random_size(script::Struct* range, script::Struct* appearance, uint32_t field)
{
    int low = 0;
    int high = 0;
    float per = 0.0F;
    if (range == nullptr || !range->fetch_int_value(kMin, &low, 0) || !range->fetch_int_value(kMax, &high, 0) ||
        !range->fetch_float(kPer, &per, 0)) {
        return;
    }
    const float half = static_cast<float>(high - low) * 0.5F;
    const float middle = half + static_cast<float>(low);
    const int roll = maths::rnd(static_cast<int>(half * half));
    double off = static_cast<double>(half) - std::sqrt(static_cast<double>(roll));
    if (maths::rnd(2) != 0) {
        off = -off;
    }
    const int value = static_cast<int>(off + static_cast<double>(middle));
    const script::StructPtr made = script::make_struct();
    if (script::Struct* now = struct_in(appearance, field)) {
        made->append_structure_if_any(now);
    }
    made->push_float(checksums::Name{kScale}, static_cast<float>(value) * per);
    appearance->put_sub_struct(field, made.get());
}

objects::RiderIdentity* player_profile(script::Struct* params)
{
    int player = 0;
    params->fetch_int_value(kPlayer, &player, 0);
    return objects::profile_roster()->fetch_account(player);
}

std::string text_param(script::Struct* params, uint32_t name)
{
    const char* text = nullptr;
    return params != nullptr && params->fetch_text(name, &text, 0) && text != nullptr ? std::string(text) : std::string();
}


// (round T3LOAD2) THPS3's DeckFlags of the skater (0x004460C0 / 0x00446190): `start`, then the bit of each level whose
// deck it got - its LevelFlags bit deck_flags.level_flag, the flag save_import's level_flag_bits maps it from.
int deck_flags_of(script::Struct* spec, script::Struct* names, script::Struct* flags)
{
    script::Struct* deck = struct_in(spec, kDeckFlagsSpec);
    int start = 1;
    int level_flag = -1;
    if (deck == nullptr || !deck->fetch_int_value(kStart, &start, 0) || !deck->fetch_int_value(kLevelFlag, &level_flag, 0)) {
        return 1; // (THPS3's when none is known: 0x004BE840's default)
    }
    uint32_t bits = static_cast<uint32_t>(start);
    script::Array* rows = list_in(names, kLevelFlagBits);
    for (uint32_t i = 0; rows != nullptr && i < rows->extent(); ++i) {
        script::Struct* row = rows->struct_at(i);
        int level = 0;
        int bit = 0;
        uint32_t flag = 0;
        int got = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &level, 0) && row->fetch_int_value(kBit, &bit, 0) &&
            bit == level_flag && row->read_hash_value(kFlag, &flag, 0) && flags->fetch_int_value(flag, &got, 0) &&
            got != 0 && level >= 0 && level < 32) {
            bits |= 1U << static_cast<uint32_t>(level);
        }
    }
    return static_cast<int>(bits);
}

// The current skater as the source game's file (empty: it can't be - `why`).
struct Encoded {
    std::string bytes;
    size_t won = 0;
    int parts_left = 0;
    std::string foreign;
    int deck_flags = 1;
};
Encoded encode_current(script::Struct* entry, const std::string& title, const char** why)
{
    script::Struct* spec = spec_of(entry);
    script::Struct* names = names_spec(entry);
    script::Struct* looks = looks_of(entry);
    objects::RiderIdentity* profile = objects::profile_roster()->fetch_account(0);
    Encoded out;
    *why = spec == nullptr          ? "the career has no saved skaters (cas_files)"
           : names == nullptr       ? "the career has no save_import (its names)"
           : looks == nullptr       ? "its Create-a-Skater set has no source_looks"
           : profile == nullptr     ? "no current skater"
           : profile->is_pro()      ? "a pro - saved with the career"
                                    : nullptr;
    if (*why != nullptr) {
        return out;
    }
    uint32_t skater = 0;
    int version = 1;
    int goal_words = 0;
    int level_words = 0;
    int global_words = 0;
    spec->read_hash_value(kSkaterKey, &skater, 0);
    spec->fetch_int_value(kVersionKey, &version, 0);
    spec->fetch_int_value(kGoalWords, &goal_words, 0);
    spec->fetch_int_value(kLevelFlagWords, &level_words, 0);
    spec->fetch_int_value(kGlobalWords, &global_words, 0);
    std::map<uint32_t, int> won;
    const script::StructPtr flags = script::make_struct();
    const script::StructPtr stats = script::make_struct();
    ported_career::live_skater_part(&won, flags.get(), stats.get());
    const script::StructPtr one = script::make_struct();
    one->put_int(checksums::Name{kVersionNumber}, version);
    const script::StructPtr appearance = script::make_struct();
    out.parts_left = looks_to_source(looks, &profile->appearance()->structure(), appearance.get(), &out.foreign);
    one->put_sub_struct(kAppearance, appearance.get());
    const script::StructPtr info = script::make_struct();
    info_to_source(looks, profile->details_params(), stats.get(), info.get());
    one->put_sub_struct(kInfo, info.get());
    const script::StructPtr career = script::make_struct();
    career_import::write_one_career(names, entry, won, flags.get(), goal_words, level_words, global_words, career.get());
    one->put_sub_struct(kCareer, career.get());
    // (round T3LOAD2: THPS3's own DeckFlags - the decks of its levels got - not a constant)
    out.deck_flags = deck_flags_of(spec, names, flags.get());
    one->put_int(checksums::Name{kDeckFlags}, out.deck_flags);
    const script::StructPtr top = script::make_struct();
    top->put_sub_struct(skater, one.get());
    out.bytes = career_import::encode_file(names, title.c_str(), top.get(), kMaxFileBytes);
    out.won = won.size();
    if (out.bytes.empty()) {
        *why = "too big to encode";
    }
    return out;
}

} // namespace

std::vector<File> list()
{
    std::vector<File> out;
    script::Struct* entry = ported_career::active_entry();
    script::Struct* spec = spec_of(entry);
    script::Struct* names = names_spec(entry);
    if (spec == nullptr || names == nullptr) {
        return out;
    }
    const char* pattern = "*.cas";
    spec->fetch_text(kPattern, &pattern, 0);
    const std::string source = text_param(spec, kPath);
    const std::string own = own_folder(entry);
    for (const std::string& folder : {source, own}) {
        if (folder.empty()) {
            continue;
        }
        std::vector<File> found;
        fs::list((folder + "\\" + pattern).c_str(), [&](const fs::Found& file) {
            if (!file.folder) {
                found.push_back({.title = "", .path = folder + "\\" + file.name, .own = folder == own});
            }
            return true;
        });
        for (File& file : found) {
            // (the title: the file's header - the name typed when it was saved, THPS3's files menu's line)
            std::string bytes;
            const auto end = fs::read_text(file.path, &bytes) ? bytes.find('\0') : std::string::npos;
            if (end == std::string::npos) {
                get_log("saved skaters: %s isn't a saved skater - not listed", file.path.c_str());
                continue;
            }
            file.title = bytes.substr(0, end);
            out.push_back(file);
        }
    }
    std::ranges::stable_sort(out, [](const File& a, const File& b) { return a.own < b.own; });
    return out;
}

bool cfunc_cas_files(script::Struct* params, script::Context context)
{
    static const uint32_t kFiles = name_hash("files");
    static const uint32_t kTitle = name_hash("title");
    static const uint32_t kFile = name_hash("file");
    static const uint32_t kOwn = name_hash("own");
    static const uint32_t kFreeKb = name_hash("free_kb");
    static const uint32_t kNeededKb = name_hash("needed_kb");
    static const uint32_t kIconKb = name_hash("icon_kb");
    std::vector<File> files = list();
    // (round T3LOAD2) `own`: only the port's files - Save changes' files menu (the files it may write over)
    if (params != nullptr && params->has_bare_flag(kOwn)) {
        std::erase_if(files, [](const File& f) { return !f.own; });
    }
    // (THPS3.exe 0x0044E290: "Free space: %d KB" - the drive's free bytes >> 10, as 32 bits, less 2 (none below 0);
    // "Space needed: %d KB" - the file's bytes in KB rounded up, + 4, + the icon's (icon_kb: CASIconSpaceRequired))
    uint64_t available = 0;
    const int free_kb = fs::disk().free_space(&available) ? static_cast<int>(static_cast<uint32_t>(available >> 10U)) : 0;
    context.args()->put_int(checksums::Name{kFreeKb}, free_kb > 2 ? free_kb - 2 : 0);
    int icon_kb = 0;
    if (params != nullptr) {
        params->fetch_int_value(kIconKb, &icon_kb, 0);
    }
    const char* why = nullptr;
    const Encoded encoded = encode_current(ported_career::active_entry(), "", &why);
    context.args()->put_int(checksums::Name{kNeededKb},
                            static_cast<int>((encoded.bytes.size() + 0x3FFU) >> 10U) + 4 + icon_kb);
    if (files.empty()) {
        return false;
    }
    const script::ArrayPtr array = script::make_array();
    array->configure_size_kind(static_cast<uint32_t>(files.size()), script::QbValueKind::kStruct);
    for (size_t i = 0; i < files.size(); ++i) {
        const gsl::owner<script::Struct*> row = script::new_struct();
        row->append_word(kTitle, files[i].title.c_str());
        row->append_word(kFile, files[i].path.c_str());
        row->put_int(checksums::Name{kOwn}, files[i].own ? 1 : 0);
        array->set_struct(static_cast<uint32_t>(i), row);
    }
    context.args()->append_array_value(kFiles, array.get());
    return true;
}

// (round T3LOAD3) THPS3's deck menu's lock (0x004474F0): the deck of bit `bit` of a set is the skater's while the
// AllDecksUnlocked global is set (no THPS3 script or code sets it - all_decks_unlocked: the entry's unlock_globals) or the skater's DeckFlags (deck_flags_of, its decks got)
// holds the bit; true outside a career whose decks lock (no cas_files.deck_flags).
bool cfunc_deck_unlocked(script::Struct* params, script::Context /*context*/)
{
    script::Struct* entry = ported_career::active_entry();
    script::Struct* spec = spec_of(entry);
    script::Struct* names = names_spec(entry);
    int bit = -1;
    params->fetch_int_value(kBit, &bit, 0);
    if (struct_in(spec, kDeckFlagsSpec) == nullptr || names == nullptr || bit < 0 || bit >= 32 ||
        all_decks_unlocked()) {
        return true;
    }
    std::map<uint32_t, int> won;
    const script::StructPtr flags = script::make_struct();
    const script::StructPtr stats = script::make_struct();
    ported_career::live_skater_part(&won, flags.get(), stats.get());
    const auto deck_flags = static_cast<uint32_t>(deck_flags_of(spec, names, flags.get()));
    return ((deck_flags >> static_cast<uint32_t>(bit)) & 1U) != 0;
}

bool cfunc_all_skaters_unlocked(script::Struct* /*params*/, script::Context /*context*/)
{
    return all_skaters_unlocked();
}

bool cfunc_cas_file_exists(script::Struct* params, script::Context /*context*/)
{
    script::Struct* entry = ported_career::active_entry();
    const std::string name = file_name_of(text_param(params, kName));
    if (entry == nullptr || name.empty()) {
        return false;
    }
    std::string bytes;
    return fs::read_text(own_folder(entry) + "\\" + name + ".cas", &bytes);
}


bool cfunc_save_cas(script::Struct* params, script::Context /*context*/)
{
    script::Struct* entry = ported_career::active_entry();
    const std::string title = text_param(params, kName).substr(0, kNameChars);
    const std::string name = file_name_of(title);
    const char* why = name.empty() ? "no name" : nullptr;
    const Encoded encoded = why == nullptr ? encode_current(entry, title, &why) : Encoded{};
    if (why != nullptr) {
        get_log("saved skaters: not saved (%s)", why);
        return false;
    }
    const std::string folder = own_folder(entry);
    fs::disk().make_folders(folder.c_str());
    const std::string path = folder + "\\" + name + ".cas";
    const fs::Written written = fs::write_text(path, encoded.bytes);
    if (!written.written || !written.closed) {
        get_log("saved skaters: ERROR - %s not written", path.c_str());
        return false;
    }
    // (round T3LOAD2: a file chosen in the files menu replaced - THPS3's DoReplaceWithCAS deletes it, the skater saved
    // under the name typed; only the port's own files, never the source game's)
    const std::string replace = text_param(params, name_hash("replace"));
    if (!replace.empty() && replace != path) {
        const std::vector<File> files = list();
        if (std::ranges::any_of(files, [&replace](const File& f) { return f.own && f.path == replace; })) {
            fs::disk().remove(replace.c_str());
            get_log("saved skaters: %s replaced", replace.c_str());
        } else {
            get_log("saved skaters: %s isn't one of the port's files - not replaced", replace.c_str());
        }
    }
    get_log("saved skaters: %s written (%zu bytes; %zu goals won, DeckFlags %d, %d parts without a source desc, fields "
            "of no part of the set:%s)",
            path.c_str(), encoded.bytes.size(), encoded.won, encoded.deck_flags, encoded.parts_left,
            encoded.foreign.empty() ? " none" : encoded.foreign.c_str());
    return true;
}

bool cfunc_load_cas(script::Struct* params, script::Context context)
{
    script::Struct* entry = ported_career::active_entry();
    script::Struct* spec = spec_of(entry);
    script::Struct* names = names_spec(entry);
    script::Struct* looks = looks_of(entry);
    const std::string path = text_param(params, name_hash("file"));
    const std::vector<File> files = list();
    if (spec == nullptr || names == nullptr || looks == nullptr ||
        std::ranges::none_of(files, [&path](const File& f) { return f.path == path; })) {
        get_log("saved skaters: %s isn't one of the career's files - not loaded", path.c_str());
        return false;
    }
    std::string bytes;
    std::string title;
    std::string why;
    const script::StructPtr top = script::make_struct();
    if (!fs::read_text(path, &bytes) ||
        !career_import::decode_file(names, std::span(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
                                    top.get(), &title, &why)) {
        get_log("saved skaters: ERROR - %s not loaded: %s", path.c_str(), why.empty() ? "unread" : why.c_str());
        return false;
    }
    uint32_t skater = 0;
    int version = 1;
    spec->read_hash_value(kSkaterKey, &skater, 0);
    spec->fetch_int_value(kVersionKey, &version, 0);
    script::Struct* one = struct_in(top.get(), skater);
    int saved_version = 0;
    if (one == nullptr || !one->fetch_int_value(kVersionNumber, &saved_version, 0)) {
        get_log("saved skaters: ERROR - %s: No version number in saved custom skater. Required version = %d",
                path.c_str(), version);
        return false;
    }
    if (saved_version != version) {
        get_log("saved skaters: ERROR - %s: Bad version number of %d in saved custom skater. Required version = %d",
                path.c_str(), saved_version, version);
        return false;
    }
    objects::RiderIdentity* profile = template_named(skater);
    script::Struct* source_looks = struct_in(one, kAppearance);
    script::Struct* source_info = struct_in(one, kInfo);
    const script::StructPtr made = script::make_struct();
    const int left_out = source_looks != nullptr ? looks_from_source(looks, source_looks, made.get()) : -1;
    if (profile == nullptr || left_out < 0) {
        get_log("saved skaters: ERROR - %s: %s", path.c_str(),
                profile == nullptr ? "the roster has no such skater" : "its body type isn't one of the set's");
        return false;
    }
    // (THPS3.exe 0x004BE360: the custom skater made the current one - as choosing it does, its own career in use)
    const script::StructPtr choose = script::make_struct();
    choose->put_name_key(checksums::Name{kName}, skater);
    commands::cfunc_select_current_skater(choose.get(), context);
    // (0x004BE840: its appearance, career, info and deck flags replaced by the file's)
    profile->set_appearance(made.get(), true);
    // (its body_shape made from its height, weight and scaling mode - the set's script, as its General page runs it)
    uint32_t shape_script = 0;
    if (looks->read_hash_value(kShapeScript, &shape_script, 0) && shape_script != 0U) {
        script::launch_script(shape_script, nullptr, nullptr, false, nullptr);
    }
    if (source_info != nullptr) {
        const script::StructPtr info = script::make_struct();
        info_from_source(looks, source_info, body_type_of(source_looks), info.get());
        profile->details_params()->append_structure_if_any(info.get());
        // (its key bindings and specials as a save import puts them on the skater - career_profile::overlay_bindings)
        const script::StructPtr bindings = script::make_struct();
        career_import::read_skater_bindings(top.get(), skater, bindings.get());
        career_profile::overlay_bindings(bindings.get());
    }
    int deck_flags = 1;
    one->fetch_int_value(kDeckFlags, &deck_flags, 0);
    profile->details_params()->put_int(checksums::Name{kDeckFlags}, deck_flags);
    career_import::SkaterImport part;
    part.skater = skater;
    career_import::read_one_skater(names, entry, one, &part);
    ported_career::put_loaded_skater(part);
    career_profile::refresh_skater();
    get_log("saved skaters: %s loaded onto %s (\"%s\"; %d of its looks' fields have no part of the set)", path.c_str(),
            script::find_checksum_name_or_unknown(skater), title.c_str(), left_out);
    return true;
}

// (round T3LOAD2) THPS3.exe 0x004BDA50 (ResetDefaultAppearance): the appearance cleared to the reset structure
// (0x004B58E0: its scaling fields, each category's colour), the base appearance put on, then the skater's own - a
// pro's profile (its default_appearance), another skater its body's default_profile (none: nothing put on) - and the
// head unlocked (0x004BD9B0).
bool cfunc_reset_appearance(script::Struct* params, script::Context /*context*/)
{
    script::Struct* looks = looks_of(ported_career::active_entry());
    objects::RiderIdentity* profile = player_profile(params);
    if (looks == nullptr || profile == nullptr) {
        get_log("saved skaters: Reset Appearance - no Create-a-Skater set with source_looks in use");
        return false;
    }
    script::Struct* details = profile->details_params();
    const uint32_t current = body_type_of(&profile->appearance()->structure());
    uint32_t own = 0;
    if (profile->is_pro()) {
        details->read_hash_value(kDefaultAppearance, &own, 0);
    } else {
        script::Struct* body = body_of(looks, current);
        if (body != nullptr) {
            body->read_hash_value(kDefaultProfile, &own, 0);
        }
    }
    script::Struct* put = own != 0U ? script::read_sub_struct(own) : nullptr;
    details->put_int(checksums::Name{kIsHeadLocked}, 0);
    if (put == nullptr) {
        get_log("saved skaters: Reset Appearance - %s has no profile to reset to", script::find_checksum_name_or_unknown(current));
        return true;
    }
    const script::StructPtr appearance = script::make_struct();
    reset_then_put(looks, put, appearance.get());
    use_appearance(looks, profile, appearance.get());
    get_log("saved skaters: Reset Appearance - %s", script::find_checksum_name_or_unknown(own));
    return true;
}

// (round T3CHEATS3, D-92) THPS3.exe 0x0041B5F0 (SetNeversoftSkater appearance={...} info={...} - casmenu.qb's
// set_neversoft_skater, a Neversoft name typed after the weeatdirt code): the player's skater given that look - the
// appearance reset (0x004B58E0), the entry's body type (0x004B59A0) and appearance put on (0x004B6090) -, the entry's
// info over its own (0x00429630), its head locked (0x004BD9B0), and its career started again: its goals and level
// flags cleared (0x004BAEE0 -> 0x004BAE70) and each of its global flags below FIRST_SHARED_GLOBAL_FLAG unset
// (0x004BB200) - the shared ones kept (ported_career::put_loaded_skater with nothing won: the skater's own part).
bool cfunc_set_neversoft_skater(script::Struct* params, script::Context /*context*/)
{
    script::Struct* looks = looks_of(ported_career::active_entry());
    objects::RiderIdentity* profile = player_profile(params);
    script::Struct* put = nullptr;
    script::Struct* info = nullptr;
    params->read_sub_struct(kAppearanceParam, &put, 0);
    params->read_sub_struct(kInfo, &info, 0);
    if (looks == nullptr || profile == nullptr || put == nullptr) {
        get_log("saved skaters: SetNeversoftSkater - no Create-a-Skater set with source_looks in use, or no appearance");
        return false;
    }
    const script::StructPtr appearance = script::make_struct();
    reset_then_put(looks, put, appearance.get());
    use_appearance(looks, profile, appearance.get());
    script::Struct* details = profile->details_params();
    if (info != nullptr) {
        const script::StructPtr made = script::make_struct();
        info_from_source(looks, info, body_type_of(put), made.get());
        details->append_structure_if_any(made.get());
    }
    details->put_int(checksums::Name{kIsHeadLocked}, 1);
    career_import::SkaterImport fresh;
    fresh.career = true;
    ported_career::put_loaded_skater(fresh);
    career_profile::refresh_skater();
    const char* display = "";
    if (info != nullptr) {
        info->fetch_text(kDisplayName, &display, 0);
    }
    get_log("saved skaters: SetNeversoftSkater - %s, its career started again", display);
    return true;
}

// (round T3LOAD2) THPS3.exe 0x004BDBC0 (RandomizeAppearance), the body type kept: each category in THPS3's order
// (0x004B59A0) but the fixed ones (0x004B5B80: boardup, boarddown; the head of a pro or a head-locked skater) rolled -
// random_probability per cent of the time (Rnd2(100) < p x 100; none: always - 0x004B5AC0) an option drawn (Rnd2 of
// THPS3's list, again while it's hidden and show_hidden is off) and given unless refused (0x004BC280), else its first
// option; then, not a pro nor head-locked, a weight and a height (Rnd). Colours aren't changed ("Also randomize colors
// here" - a print only).
bool cfunc_randomize_appearance(script::Struct* params, script::Context /*context*/)
{
    script::Struct* looks = looks_of(ported_career::active_entry());
    objects::RiderIdentity* profile = player_profile(params);
    if (looks == nullptr || profile == nullptr) {
        get_log("saved skaters: Randomize appearance - no Create-a-Skater set with source_looks in use");
        return false;
    }
    script::Struct* details = profile->details_params();
    int head_locked = 0;
    details->fetch_int_value(kIsHeadLocked, &head_locked, 0);
    const bool keep_head = profile->is_pro() || head_locked != 0;
    script::Struct* randomize = struct_in(looks, kRandomize);
    script::Array* fixed = list_in(randomize, kFixed);
    uint32_t locked = 0;
    if (randomize != nullptr) {
        randomize->read_hash_value(kLocked, &locked, 0);
    }
    const script::StructPtr appearance = script::make_struct();
    appearance->append_structure_if_any(&profile->appearance()->structure());
    const uint32_t type = body_type_of(appearance.get());
    script::Struct* body = body_of(looks, type);
    const bool show_hidden = script::fetch_int_value(kShowHidden) != 0;
    script::Array* categories = list_in(looks, kCategories);
    int given = 0;
    int refused = 0;
    for (uint32_t i = 0; categories != nullptr && i < categories->extent(); ++i) {
        script::Struct* row = categories->struct_at(i);
        uint32_t category = 0;
        if (row == nullptr || !row->read_hash_value(kName, &category, 0) || in_list(fixed, category) ||
            (keep_head && category == locked)) {
            continue;
        }
        const uint32_t part = part_of(body, category);
        const std::vector<script::Struct*> options = part != 0U ? source_options(part) : std::vector<script::Struct*>{};
        if (options.empty()) {
            continue;
        }
        float probability = 0.0F;
        const bool roll = !row->fetch_float(kRandomProbability, &probability, 0) ||
                          static_cast<float>(maths::roll_side_stream(100)) < probability * 100.0F;
        if (!roll) {
            give_option(appearance.get(), part, options.front());
            continue;
        }
        if (!show_hidden && std::ranges::all_of(options, [](script::Struct* o) { return o->has_bare_flag(kHidden); })) {
            continue; // (THPS3 would draw forever)
        }
        script::Struct* option = nullptr;
        do {
            option = options[static_cast<size_t>(maths::roll_side_stream(static_cast<int>(options.size())))];
        } while (option->has_bare_flag(kHidden) && !show_hidden);
        if (option_refused(looks, body, appearance.get(), details, part, option)) {
            ++refused;
            continue;
        }
        give_option(appearance.get(), part, option);
        ++given;
    }
    if (!keep_head) {
        random_size(struct_in(randomize, kWeight), appearance.get(), kWeightScale);
        random_size(struct_in(randomize, kHeight), appearance.get(), kHeightScale);
    }
    use_appearance(looks, profile, appearance.get());
    get_log("saved skaters: Randomize appearance - %d parts drawn, %d refused", given, refused);
    return true;
}

// (round T3LOAD2) THPS3.exe 0x004B6090: appearance=<name> put on the player's skater as THPS3 puts one on (its body
// type's parts their first options, the appearance over them) - the General page's Sex.
bool cfunc_apply_appearance(script::Struct* params, script::Context /*context*/)
{
    script::Struct* looks = looks_of(ported_career::active_entry());
    objects::RiderIdentity* profile = player_profile(params);
    uint32_t name = 0;
    script::Struct* put = params->read_hash_value(kAppearanceParam, &name, 0) ? script::read_sub_struct(name) : nullptr;
    if (looks == nullptr || profile == nullptr || put == nullptr) {
        get_log("saved skaters: ApplyAppearance - %s not put on", script::find_checksum_name_or_unknown(name));
        return false;
    }
    const script::StructPtr appearance = script::make_struct();
    appearance->append_structure_if_any(&profile->appearance()->structure());
    put_appearance_on(looks, appearance.get(), put, body_type_of(put));
    use_appearance(looks, profile, appearance.get());
    return true;
}

} // namespace career_cas_file
