// NOT ORIGINAL (round T3LOAD) - a ported career's saved created skaters in its source game's file format
// (game/skate/career_cas_file.h).

#include "game/skate/career_cas_file.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gsl/pointers>

#include "base/core/checksums.h"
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
// part - skin) have no part. Returns the fields left out, for the log.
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
        if (field->name == 0U) {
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
// body shape parts are the set's own. Returns the parts left out (an option without a source_desc).
int looks_to_source(script::Struct* looks, script::Struct* appearance, script::Struct* out)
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
    std::map<uint32_t, uint32_t> category_of;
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
        if (category == category_of.end() || option == nullptr || !option->fetch_text(kSourceDesc, &desc, 0) ||
            desc == nullptr) {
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

std::string text_param(script::Struct* params, uint32_t name)
{
    const char* text = nullptr;
    return params != nullptr && params->fetch_text(name, &text, 0) && text != nullptr ? std::string(text) : std::string();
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

bool cfunc_cas_files(script::Struct* /*params*/, script::Context context)
{
    static const uint32_t kFiles = name_hash("files");
    static const uint32_t kTitle = name_hash("title");
    static const uint32_t kFile = name_hash("file");
    static const uint32_t kOwn = name_hash("own");
    const std::vector<File> files = list();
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
    script::Struct* spec = spec_of(entry);
    script::Struct* names = names_spec(entry);
    script::Struct* looks = looks_of(entry);
    const std::string title = text_param(params, kName).substr(0, kNameChars);
    const std::string name = file_name_of(title);
    objects::RiderIdentity* profile = objects::profile_roster()->fetch_account(0);
    if (spec == nullptr || names == nullptr || looks == nullptr || name.empty() || profile == nullptr ||
        profile->is_pro()) {
        const char* why = spec == nullptr    ? "the career has no saved skaters (cas_files)"
                          : names == nullptr ? "the career has no save_import (its names)"
                          : looks == nullptr ? "its Create-a-Skater set has no source_looks"
                          : name.empty()     ? "no name"
                          : profile == nullptr ? "no current skater"
                                               : "a pro - saved with the career";
        get_log("saved skaters: not saved (%s)", why);
        return false;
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
    const int parts_left = looks_to_source(looks, &profile->appearance()->structure(), appearance.get());
    one->put_sub_struct(kAppearance, appearance.get());
    const script::StructPtr info = script::make_struct();
    info_to_source(looks, profile->details_params(), stats.get(), info.get());
    one->put_sub_struct(kInfo, info.get());
    const script::StructPtr career = script::make_struct();
    career_import::write_one_career(names, won, flags.get(), goal_words, level_words, global_words, career.get());
    one->put_sub_struct(kCareer, career.get());
    int deck_flags = 1; // (THPS3's when none is known: 0x004BE840's default)
    profile->details_params()->fetch_int_value(kDeckFlags, &deck_flags, 0);
    one->put_int(checksums::Name{kDeckFlags}, deck_flags);
    const script::StructPtr top = script::make_struct();
    top->put_sub_struct(skater, one.get());
    const std::string bytes = career_import::encode_file(names, title.c_str(), top.get(), kMaxFileBytes);
    const std::string folder = own_folder(entry);
    fs::disk().make_folders(folder.c_str());
    const std::string path = folder + "\\" + name + ".cas";
    const fs::Written written = bytes.empty() ? fs::Written{} : fs::write_text(path, bytes);
    if (!written.written || !written.closed) {
        get_log("saved skaters: ERROR - %s not written", path.c_str());
        return false;
    }
    get_log("saved skaters: %s written (%zu bytes; %zu goals won, %d parts without a source desc)", path.c_str(),
            bytes.size(), won.size(), parts_left);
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

} // namespace career_cas_file
