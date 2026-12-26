// NOT ORIGINAL - the level editor's library of new things (round EDCONTENT, G6). See level_editor_library.h.

#include "editor/level_editor_library.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_content.h"
#include "editor/level_editor_content_rules.h"
#include "editor/level_editor_fields.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_internal.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_objects.h"
#include "editor/level_editor_props.h"
#include "editor/level_editor_scenery.h"
#include "engine/file/disk_files.h"
#include "engine/objects/entity.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/sound/sfx.h"
#include "imgui.h"
#include "platform/run_log.h"
#include <gsl/pointers>

namespace frontend::level_editor::library {
namespace {

namespace cr = content_rules;

uint32_t hash(const char* text) { return checksums::hash_from_text(text); }

struct State {
    bool read = false;
    std::vector<Definition> definitions;
    bool sounds_read = false;
    std::vector<GameSound> sounds;
    std::set<uint32_t> tried; // (sounds asked for since the level came: loaded or not, once)
    std::vector<cr::Made> made;
    int counter = 0;
    int kind_filter = 0; // (0: all; else a Kind)
    std::array<char, 64> search{};
    std::vector<std::function<void()>> queue;
};
State& state()
{
    static core::NoDestroy<State> value;
    return value.get();
}

std::string hex8(uint32_t value)
{
    std::array<char, 16> text{};
    text::format_to(text, "%08X", value);
    return text.data();
}

// A file of the game's data, whole (empty: not there): the data overlay's first (the ported levels, as the game's
// file layer reads it - loose_override), then the game's Data folder (the game unpacked).
std::vector<uint8_t> read_whole(const char* name)
{
    std::string text;
    for (const char* folder : {"thug2-decomp-data\\", "Data\\"}) {
        if (fs::read_text(game_folder_path((std::string(folder) + name).c_str()), &text) && !text.empty()) {
            return {text.begin(), text.end()};
        }
    }
    return {};
}

// The level structures (Level_<x>: level= its scene, and the file its `key` names - qb= its node array's,
// level_qb= its scripts', level_sfx_qb= its sounds' - levels.qb's and the ports'), by scene.
std::map<std::string, std::string> level_files(const char* key = "qb")
{
    static const uint32_t kLevel = hash("level");
    const uint32_t wanted = hash(key);
    std::map<std::string, std::string> out;
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry; entry = script::get_next_symbol(entry)) {
        if (entry->type() != script::QbValueKind::kStruct || !entry->value().structure()) {
            continue;
        }
        const char* level = nullptr;
        const char* file = nullptr;
        if (entry->value().structure()->fetch_text(kLevel, &level, 0) && entry->value().structure()->fetch_text(wanted, &file, 0) &&
            level && file && *level != '\0' && *file != '\0') {
            out.emplace(level, file);
        }
    }
    return out;
}

const char* name_in(const cr::SourceFile& file, uint32_t checksum)
{
    auto it = file.names.find(checksum);
    return it != file.names.end() ? it->second.c_str() : nullptr;
}

void read_definitions()
{
    State& s = state();
    s.read = true;
    s.definitions.clear();
    static const uint32_t kPos = hash("Pos");
    static const uint32_t kAngles = hash("Angles");
    std::set<std::string> seen;
    int files = 0;
    const auto place_of = [](const cr::SourceNode& node, uint32_t key) {
        const fields::Edit* field = cr::field_of(node, key);
        return field && field->value.kind == fields::Kind::kVec4
                   ? V3{.x = field->value.numbers[0], .y = field->value.numbers[1], .z = field->value.numbers[2]}
                   : V3{};
    };
    for (const auto& [level, qb] : level_files()) {
        const std::vector<uint8_t> bytes = read_whole(qb.c_str());
        cr::SourceFile file;
        std::string error;
        if (bytes.empty() || !cr::read_level_file(bytes, &file, &error)) {
            if (!bytes.empty()) {
                get_log("level editor: the library skipped %s (%s)", qb.c_str(), error.c_str());
            }
            continue;
        }
        ++files;
        // (the level's sets: its bouncy things by stem, in the file's order)
        std::map<std::string, Definition> sets;
        for (const cr::SourceNode& node : file.nodes) {
            const cr::NodeFacts facts = cr::facts_of(node);
            const cr::Kind kind = cr::kind_of(facts);
            if (kind == cr::Kind::kNone) {
                continue;
            }
            std::vector<fields::Edit> portable = cr::portable_fields(node, file);
            const char* node_name = name_in(file, node.name);
            const std::string spelled = node_name ? std::string(node_name) : "0x" + hex8(node.name);
            // (drawn by its own sector: alike only with itself - its level and node)
            const std::string own = facts.drawn_by_sector ? "|" + level + "/" + hex8(node.name) : std::string();
            if (kind == cr::Kind::kBouncy) {
                const std::string stem = cr::set_stem(node_name ? std::string(node_name) : "#" + hex8(node.name));
                Definition& set = sets[stem];
                set.kind = kind;
                set.level = level;
                set.source = set.members.empty() ? node.name : set.source;
                set.drawn_by_sector = set.drawn_by_sector || facts.drawn_by_sector;
                set.name = stem;
                set.members.push_back({.source = node.name, .pos = place_of(node, kPos), .yaw = place_of(node, kAngles).y, .fields = portable, .name = spelled});
                set.label = std::string(cr::kind_label(kind)) + ": " + stem;
                continue;
            }
            if (!seen.insert(std::to_string(static_cast<int>(kind)) + "|" + cr::definition_key(portable) + own).second) {
                continue;
            }
            // (the names its fields carry kept for the records and the Inspector - its texture's, its profile's...)
            for (const fields::Edit& edit : portable) {
                for (const uint32_t name : edit.value.kind == fields::Kind::kName ? std::vector<uint32_t>{edit.value.checksum} : edit.value.list) {
                    if (const char* text = name_in(file, name)) {
                        fields::remember(text);
                    }
                }
            }
            Definition definition;
            definition.kind = kind;
            definition.level = level;
            definition.source = node.name;
            definition.drawn_by_sector = facts.drawn_by_sector;
            definition.name = spelled;
            definition.label = std::string(cr::kind_label(kind)) + ": " + (node_name ? node_name : "#" + hex8(node.name));
            if (const fields::Edit* pos = cr::field_of(node, kPos); pos && pos->value.kind == fields::Kind::kVec4) {
                definition.source_pos = {.x = pos->value.numbers[0], .y = pos->value.numbers[1], .z = pos->value.numbers[2]};
            }
            definition.fields = std::move(portable);
            s.definitions.push_back(std::move(definition));
        }
        for (auto& [stem, set] : sets) {
            // (one of each set: alike when its members are, one for one)
            std::string key = std::to_string(static_cast<int>(set.kind));
            for (const Definition::Member& member : set.members) {
                key += "|" + cr::definition_key(member.fields) + (set.drawn_by_sector ? "|" + level + "/" + hex8(member.source) : "");
                for (const fields::Edit& edit : member.fields) {
                    for (const uint32_t name : edit.value.kind == fields::Kind::kName ? std::vector<uint32_t>{edit.value.checksum} : edit.value.list) {
                        if (const char* text = name_in(file, name)) {
                            fields::remember(text);
                        }
                    }
                }
            }
            if (!seen.insert(key).second) {
                continue;
            }
            if (set.members.size() > 1) {
                set.label += " (" + std::to_string(set.members.size()) + ")";
            }
            std::vector<V3> places;
            for (const Definition::Member& member : set.members) {
                places.push_back(member.pos);
            }
            set.source_pos = cr::pin_anchor_point(places);
            s.definitions.push_back(std::move(set));
        }
    }
    std::ranges::stable_sort(s.definitions, [](const Definition& a, const Definition& b) {
        return a.kind != b.kind ? a.kind < b.kind : a.label < b.label;
    });
    get_log("level editor: the library read %d levels' files - %u things", files, static_cast<unsigned>(s.definitions.size()));
}

// What a thing needs loaded, loaded (the engine's own loaders: the allanims scripts, LoadParticleTexture).
void load_assets(const std::vector<fields::Edit>& fields_of)
{
    const cr::Assets assets = cr::assets_of(fields_of);
    for (const uint32_t script_name : assets.anim_scripts) {
        if (script::script_exists(script_name)) {
            script::launch_script(script_name, nullptr, nullptr, false, nullptr);
        }
    }
    for (const uint32_t texture : assets.particle_textures) {
        const char* name = fields::get_name_of(texture);
        if (!name) {
            get_log("level editor: a new particle system's texture #%08X has no name here - not loaded", texture);
            continue;
        }
        gsl::owner<script::Struct*> params = script::new_struct();
        params->append_word(0U, ("particles\\" + std::string(name)).c_str());
        script::launch_script("LoadParticleTexture", params, nullptr, false);
        script::delete_struct(params);
    }
}

float heading_of_object(const objects::GameEntity* object)
{
    const maths::Vec4& forward = core::at(object->basis_frame().row, 2);
    return std::atan2(forward.x, forward.z);
}

// The sector a thing drawn by its sector is a copy of: its object pack's (loaded first) for its source, else its
// level's own of its source's name (0: no pack, or not that one's).
uint32_t sector_of_made(const cr::Made& made)
{
    if (made.pack.empty()) {
        return made.source;
    }
    std::string message;
    props::Manifest manifest;
    if (!props::load(made.pack, &message) || !props::find_manifest(made.pack, &manifest)) {
        get_log("level editor: the object pack %s isn't there: %s", made.pack.c_str(), message.c_str());
        return 0;
    }
    return cr::sector_from(manifest.sectors, manifest.sector_names, made.source);
}

// A new thing made as `made` says (its assets loaded, its node added, its object created). Null: not made.
objects::GameEntity* make_live(const cr::Made& made)
{
    static const uint32_t kName = hash("Name");
    static const uint32_t kPos = hash("Pos");
    static const uint32_t kAngles = hash("Angles");
    static const uint32_t kCreatedAtStart = hash("CreatedAtStart");
    load_assets(made.fields);
    gsl::owner<script::Struct*> node = script::new_struct();
    for (const fields::Edit& edit : made.fields) {
        fields::put_in(node, edit.key, edit.value.kind == fields::Kind::kBitMark,
                       {.present = true, .value = edit.value, .index = -1});
    }
    node->erase_module(kName);
    node->put_name_key(checksums::Name{kName}, made.name);
    node->erase_module(kPos);
    node->put_vec3(checksums::Name{kPos}, {.x = made.pos.x, .y = made.pos.y, .z = made.pos.z});
    node->erase_module(kAngles); // (turned below, as the Place palette turns its copies)
    fields::Own on;
    on.present = true;
    on.value.kind = fields::Kind::kBitMark;
    on.value.on = true;
    fields::put_in(node, kCreatedAtStart, true, on);
    objects::GameEntity* object = object_edit::make_from_node(node, made.name, sector_of_made(made));
    if (object) {
        object_edit::turn_about(object, made.pos, made.yaw - heading_of_object(object));
    }
    return object;
}

void kill(uint32_t name)
{
    auto* object = core::down_cast<objects::GameEntity>(objects::find_object(name));
    if (object && (object->object_flags() & objects::kObjectFlagDead) == 0U) {
        object->flag_as_dead();
    }
}

// Each made thing's place and turn as it is now (moved in the editor since).
void refresh_places()
{
    for (cr::Made& made : state().made) {
        auto* object = core::down_cast<objects::GameEntity>(objects::find_object(made.name));
        if (!object || (object->object_flags() & objects::kObjectFlagDead) != 0U) {
            continue;
        }
        const maths::Vec4 at = object->at_point();
        made.pos = {.x = at.x, .y = at.y, .z = at.z};
        made.yaw = heading_of_object(object);
    }
}

// The library's things as `wanted` has them: the others taken away, the missing made.
void sync_to(const std::vector<cr::Made>& wanted)
{
    for (const cr::Made& made : state().made) {
        if (std::ranges::none_of(wanted, [&](const cr::Made& w) { return w.name == made.name; })) {
            kill(made.name);
        }
    }
    std::vector<cr::Made> kept;
    for (const cr::Made& made : wanted) {
        const bool live = std::ranges::any_of(state().made, [&](const cr::Made& m) { return m.name == made.name; }) &&
                          objects::find_object(made.name) != nullptr;
        if (live || make_live(made)) {
            kept.push_back(made);
        } else {
            get_log("level editor: a new thing (%s from %s) wasn't made", hex8(made.name).c_str(), made.level.c_str());
        }
    }
    state().made = std::move(kept);
}

struct Step : ModuleStep {
    std::vector<cr::Made> made;
    void get_restore() override { sync_to(made); }
    [[nodiscard]] std::shared_ptr<ModuleStep> get_now() const override
    {
        refresh_places();
        auto now = std::make_shared<Step>();
        now->made = state().made;
        return now;
    }
};

void push_undo(const char* label)
{
    refresh_places();
    auto before = std::make_shared<Step>();
    before->made = state().made;
    push_module_undo_labelled(before, label);
}

std::string record_of(const cr::Made& made)
{
    std::string line = cr::write_made_head(made);
    for (const fields::Edit& edit : made.fields) {
        line += " " + fields::get_token(edit, [](uint32_t checksum) { return fields::get_name_of(checksum); });
    }
    return line;
}

bool read_record(const std::string& line, cr::Made* made)
{
    std::istringstream in(line);
    std::string word;
    in >> word;
    std::vector<std::string> rest;
    if (!cr::read_made_head(in, made, &rest)) {
        return false;
    }
    for (const std::string& token : rest) {
        const size_t equals = token.find('=');
        if (equals == std::string::npos) {
            return false;
        }
        const std::string value = token.substr(equals + 1);
        if (value.starts_with("n:") && value.size() > 2 && value[2] != '#' && !value.starts_with("n:0x")) {
            fields::remember(value.substr(2)); // (a name the record spells: known again for the texture's load)
        }
        fields::Edit edit;
        if (!fields::read_token({.key = std::string_view(token).substr(0, equals), .value = std::string_view(token).substr(equals + 1)}, &edit)) {
            return false;
        }
        made->fields.push_back(edit);
    }
    return true;
}

// The way the editor's camera looks (new things face it, as the Place palette's).
float view_yaw()
{
    ViewNow view{};
    return current_view(&view) ? view.yaw : 0.0F;
}

// A new thing's record for `member` of `definition`, at `at`: its fields - a particle system's emitter places moved
// with it, as a copy's are -, its turn, and a fresh name, noted.
cr::Made new_made(const Definition& definition, const Definition::Member& member, V3 at, const std::string& pack)
{
    cr::Made made;
    made.pack = pack;
    made.pos = at;
    made.level = definition.level;
    made.source = member.source;
    made.yaw = member.yaw;
    made.fields = member.fields;
    static const uint32_t kMid = hash("MidPosition");
    static const uint32_t kEnd = hash("EndPosition");
    for (fields::Edit& edit : made.fields) {
        if ((edit.key == kMid || edit.key == kEnd) && edit.value.kind == fields::Kind::kVec4) {
            edit.value.numbers[0] += at.x - member.pos.x;
            edit.value.numbers[1] += at.y - member.pos.y;
            edit.value.numbers[2] += at.z - member.pos.z;
        }
    }
    std::array<char, 96> text{};
    for (bool again = true; again; again = objects::find_object(made.name) != nullptr || is_made(made.name)) {
        ++state().counter;
        text::format_to(text, "level_editor_new_%08X_%d", member.source, state().counter);
        made.name = hash(text.data());
    }
    fields::remember(text.data());
    script::note_qb_name(made.name, (definition.label.substr(definition.label.find(": ") + 2) + " new " + std::to_string(state().counter)).c_str());
    return made;
}

// The game's sounds: every LoadSound of each level structure's sound and script files (the first level by name that
// loads one keeps it; FLAG_PERM ones left out - the game has them loaded always).
void read_sounds()
{
    State& s = state();
    s.sounds_read = true;
    s.sounds.clear();
    std::map<std::string, std::vector<std::string>> files; // (by level)
    for (const char* key : {"level_sfx_qb", "level_qb"}) {
        for (const auto& [level, file] : level_files(key)) {
            files[level].push_back(file);
        }
    }
    int read = 0;
    for (const auto& [level, list] : files) {
        for (const std::string& file : list) {
            const std::vector<uint8_t> bytes = read_whole(file.c_str());
            if (bytes.empty()) {
                continue;
            }
            ++read;
            for (cr::SoundLoad& load : cr::read_sound_loads(bytes)) {
                if (load.permanent || std::ranges::any_of(s.sounds, [&](const GameSound& seen) { return seen.load.name == load.name; })) {
                    continue;
                }
                s.sounds.push_back({.load = std::move(load), .level = level});
            }
        }
    }
    std::ranges::stable_sort(s.sounds, [](const GameSound& a, const GameSound& b) { return a.load.file < b.load.file; });
    get_log("level editor: the library read %d levels' sound files - %u sounds", read, static_cast<unsigned>(s.sounds.size()));
}

// A LoadSound statement's argument put in the command's parameters (bank= left out: the sound is the level's).
void put_arg(script::Struct* params, const cr::CallArg& arg)
{
    static const uint32_t kBank = hash("bank");
    if (arg.key == kBank) {
        return;
    }
    switch (arg.value.kind) {
    case fields::Kind::kName:
        params->put_name_key(checksums::Name{arg.key}, arg.value.checksum);
        break;
    case fields::Kind::kFloat:
        params->push_float(checksums::Name{arg.key}, arg.value.numbers[0]);
        break;
    case fields::Kind::kInteger:
        params->put_int(checksums::Name{arg.key}, arg.value.integer);
        break;
    case fields::Kind::kChars:
        params->append_word(arg.key, arg.value.text.c_str());
        break;
    default:
        break;
    }
}

} // namespace

const std::vector<Definition>& definitions()
{
    if (!state().read) {
        read_definitions();
    }
    return state().definitions;
}

namespace {

// Whether the level up is the definition's (its things' sectors are the level's own).
bool level_is(const std::string& level)
{
    return scenery::world_scene_key(scenery::main_scene()) == hash(level.c_str());
}

// The definition's things made at `at` (`pack`: their sectors' object pack - empty: the level's own sectors).
objects::GameEntity* place_from(const Definition& definition, V3 at, float yaw, const std::string& pack, std::string* message)
{
    // (one thing, or each of a set's members where its level had it about the set's anchor, turned as there)
    std::vector<Definition::Member> members = definition.members;
    if (members.empty()) {
        members.push_back({.source = definition.source, .pos = definition.source_pos, .yaw = yaw, .fields = definition.fields});
    }
    push_undo("Add from the library");
    objects::GameEntity* first = nullptr;
    SelectionIds selection;
    for (const Definition::Member& member : members) {
        const cr::Made made = new_made(definition, member,
                                       {.x = at.x + member.pos.x - definition.source_pos.x,
                                        .y = at.y + member.pos.y - definition.source_pos.y,
                                        .z = at.z + member.pos.z - definition.source_pos.z},
                                       pack);
        objects::GameEntity* object = make_live(made);
        if (!object) {
            get_log("level editor: new %s (from %s): a member wasn't made", definition.label.c_str(), definition.level.c_str());
            continue;
        }
        first = first ? first : object;
        state().made.push_back(made);
        selection.objects.push_back(made.name);
    }
    if (!first) {
        *message = "Couldn't make it here";
        return nullptr;
    }
    set_selection(selection);
    get_log("level editor: new %s (from %s, %u made%s%s) at (%.0f, %.0f, %.0f)", definition.label.c_str(), definition.level.c_str(),
            static_cast<unsigned>(selection.objects.size()), pack.empty() ? "" : ", drawn from ", pack.c_str(), at.x, at.y, at.z);
    return first;
}

} // namespace

objects::GameEntity* place(int index, V3 at, float yaw, std::string* message, bool* pending)
{
    const std::vector<Definition>& all = definitions();
    if (index < 0 || std::cmp_greater_equal(index, all.size())) {
        *message = "No such thing";
        return nullptr;
    }
    const Definition& definition = core::at(all, index);
    if (!definition.drawn_by_sector || level_is(definition.level)) {
        return place_from(definition, at, yaw, {}, message);
    }
    // Another level's things drawn by their sectors: their object pack first (cut out once), then placed - if the level
    // that asked is still up.
    std::vector<std::string> objects;
    if (definition.members.empty()) {
        objects.push_back(definition.name);
    }
    for (const Definition::Member& member : definition.members) {
        objects.push_back(member.name);
    }
    const std::string pack = content::object_pack_id(definition.level, definition.name);
    const int loads = layout::level_loads();
    // (answered at once when the pack is cut already - then placed here -, else later from the content tools' run)
    struct Answer {
        bool returned = false;
        bool answered = false;
        bool worked = false;
    };
    auto answer = std::make_shared<Answer>();
    content::ask_object_pack(definition.level, definition.name, objects, [answer, index, at, yaw, pack, loads](bool worked) {
        if (!answer->returned) {
            answer->answered = true;
            answer->worked = worked;
            return;
        }
        std::string later;
        if (!worked) {
            hud::get_message("Couldn't cut it out of its level");
        } else if (layout::level_loads() != loads) {
            get_log("level editor: %s not placed - another level is up", pack.c_str());
        } else if (!place_from(core::at(definitions(), index), at, yaw, pack, &later)) {
            hud::get_message(later);
        }
    });
    answer->returned = true;
    if (answer->answered) {
        if (!answer->worked) {
            *message = "Couldn't cut it out of its level";
            return nullptr;
        }
        return place_from(definition, at, yaw, pack, message);
    }
    *message = "Cutting out " + definition.name + " from " + definition.level + "\xE2\x80\xA6";
    if (pending) {
        *pending = true;
    }
    get_log("level editor: %s waits for its object pack %s", definition.label.c_str(), pack.c_str());
    return nullptr;
}

const std::vector<GameSound>& sounds()
{
    if (!state().sounds_read) {
        read_sounds();
    }
    return state().sounds;
}

bool load_sound(uint32_t name)
{
    if (name == 0U || sound::no_sound()) {
        return false;
    }
    if (sound::AudioMixer::fetch_wave_slot(name) != nullptr) {
        return true;
    }
    if (!state().tried.insert(name).second) {
        return false;
    }
    const std::vector<GameSound>& all = sounds();
    const auto found = std::ranges::find_if(all, [&](const GameSound& sound) { return sound.load.name == name; });
    if (found == all.end()) {
        get_log("level editor: the sound %s isn't one the game's levels load - not loaded", fields::get_name_of(name) ? fields::get_name_of(name) : hex8(name).c_str());
        return false;
    }
    // (the game's own command, as the level that loads it calls it)
    static const uint32_t kLoadSound = hash("LoadSound");
    const script::SymbolTableEntry* command = script::resolve_symbol(kLoadSound);
    if (!command || command->type() != script::QbValueKind::kNativeFunc) {
        return false;
    }
    gsl::owner<script::Struct*> params = script::new_struct();
    params->append_word(0U, found->load.file.c_str());
    for (const cr::CallArg& arg : found->load.args) {
        put_arg(params, arg);
    }
    command->value().function()(params, script::Context{});
    script::delete_struct(params);
    const bool loaded = sound::AudioMixer::fetch_wave_slot(name) != nullptr;
    get_log("level editor: the sound %s (%s's) %s", found->load.file.c_str(), found->level.c_str(), loaded ? "loaded" : "didn't load");
    return loaded;
}

bool place_sound(int index, V3 at, float yaw, std::string* message)
{
    const std::vector<GameSound>& all = sounds();
    if (index < 0 || std::cmp_greater_equal(index, all.size())) {
        *message = "No such sound";
        return false;
    }
    const uint32_t name = core::at(all, index).load.name;
    if (!load_sound(name)) {
        *message = "Couldn't load that sound";
        return false;
    }
    return internal::add_sound_emitter(at, yaw, name, message);
}

void load_sounds_played(std::span<const uint8_t> qb)
{
    for (const uint32_t name : cr::read_sounds_played(qb)) {
        load_sound(name);
    }
}

const std::vector<cr::Made>& made() { return state().made; }

bool is_made(uint32_t name)
{
    return std::ranges::any_of(state().made, [&](const cr::Made& m) { return m.name == name; });
}

int remove(const std::vector<uint32_t>& names)
{
    const auto count = std::ranges::count_if(names, [](uint32_t name) { return is_made(name); });
    if (count == 0) {
        return 0;
    }
    push_undo("Delete");
    std::vector<cr::Made> wanted = state().made;
    std::erase_if(wanted, [&](const cr::Made& m) { return std::ranges::find(names, m.name) != names.end(); });
    sync_to(wanted);
    return static_cast<int>(count);
}

void prepare_all()
{
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    layout::Extension extension;
    extension.keywords = {"make"};
    extension.makes_objects = true; // (a copy of a new thing - Ctrl+D - names it: made before the layout's copies)
    extension.capture = [] {
        refresh_places();
        std::vector<std::string> lines;
        for (const cr::Made& made : state().made) {
            if (objects::find_object(made.name)) {
                lines.push_back(record_of(made));
            }
        }
        return lines;
    };
    extension.apply = [](const std::vector<std::string>& lines) {
        std::vector<cr::Made> wanted;
        for (const std::string& line : lines) {
            cr::Made made;
            if (read_record(line, &made)) {
                wanted.push_back(std::move(made));
            } else {
                get_log("level editor: a layout's new thing isn't readable - skipped: %s", line.c_str());
            }
        }
        sync_to(wanted);
        if (!state().made.empty()) {
            get_log("level editor: the layout's %u new things in place", static_cast<unsigned>(state().made.size()));
        }
    };
    extension.reset = [] {
        // ("reset level": taken away; a new level: gone with the old one - only the list forgotten)
        for (const cr::Made& made : state().made) {
            kill(made.name);
        }
        state().made.clear();
        state().tried.clear(); // (the level's sounds go with it: asked for again)
    };
    layout::add_extension(extension);
}

void tick_frame()
{
    std::vector<std::function<void()>> queue;
    queue.swap(state().queue);
    for (const auto& job : queue) {
        job();
    }
}

namespace {

// The Game Library's Sounds: each placed as a sound emitter at the cursor.
constexpr int kSoundsFilter = 8; // (the kind list's last: after the kinds of thing)
void sounds_table(const std::string& search)
{
    const std::vector<GameSound>& all = sounds();
    if (!ImGui::BeginTable("##librarysounds", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    ImGui::TableSetupColumn(lang::tr("Sound"));
    ImGui::TableSetupColumn(lang::tr("Level"));
    ImGui::TableSetupColumn("##place", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
    for (int i = 0; std::cmp_less(i, all.size()); ++i) {
        const GameSound& sound = core::at(all, i);
        if (!search.empty() && sound.load.file.find(search) == std::string::npos && sound.level.find(search) == std::string::npos) {
            continue;
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(sound.load.file.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(sound.level.c_str());
        ImGui::TableNextColumn();
        ImGui::PushID(i);
        if (ImGui::SmallButton(lang::tr("Place"))) {
            state().queue.emplace_back([i] {
                std::string message;
                if (!place_sound(i, edit::cursor_point(), view_yaw(), &message)) {
                    hud::get_message(message);
                }
            });
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

} // namespace

void folder_body(float scale)
{
    State& s = state();
    if (!s.read) {
        if (ImGui::Button(lang::tr("Load the game library"))) {
            s.queue.emplace_back([] { definitions(); });
        }
        return;
    }
    ImGui::SetNextItemWidth(160.0F * scale);
    ImGui::Combo("##librarykind", &s.kind_filter, "Everything\0Peds\0Cars\0Particles\0Pickups\0Objects\0Bouncy\0Moving\0Sounds\0");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0F * scale);
    ImGui::InputTextWithHint("##librarysearch", lang::tr("Search\xE2\x80\xA6"), s.search.data(), s.search.size());
    const std::string search = s.search.data();
    if (s.kind_filter == kSoundsFilter) {
        sounds_table(search);
        return;
    }
    if (ImGui::BeginTable("##library", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(lang::tr("Name"));
        ImGui::TableSetupColumn(lang::tr("Level"));
        ImGui::TableSetupColumn("##place", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (int i = 0; std::cmp_less(i, s.definitions.size()); ++i) {
            const Definition& definition = core::at(s.definitions, i);
            if ((s.kind_filter != 0 && static_cast<int>(definition.kind) != s.kind_filter) ||
                (!search.empty() && definition.label.find(search) == std::string::npos && definition.level.find(search) == std::string::npos)) {
                continue;
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(definition.label.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(definition.level.c_str());
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            if (ImGui::SmallButton(lang::tr("Place"))) {
                s.queue.emplace_back([i] {
                    std::string message;
                    if (!place(i, edit::cursor_point(), view_yaw(), &message)) {
                        hud::get_message(message);
                    }
                });
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

namespace {

// x,y,z read (false: not three numbers).
bool read_place(const std::string& text, V3* at)
{
    const char* cursor = text.c_str();
    char* end = nullptr;
    bool ok = true;
    for (float* part : {&at->x, &at->y, &at->z}) {
        *part = std::strtof(cursor, &end);
        ok = ok && end != cursor;
        cursor = (*end == ',') ? end + 1 : end;
    }
    return ok && *end == '\0';
}

} // namespace

std::string automation(const std::vector<std::string>& words)
{
    // words: make <verb> ...
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    if (verb == "list") {
        // (make list [kind-label] [search]: index, kind, level, label - the first 40)
        std::string out = "ok " + std::to_string(definitions().size()) + " things";
        int shown = 0;
        for (int i = 0; std::cmp_less(i, definitions().size()) && shown < 40; ++i) {
            const Definition& definition = core::at(definitions(), i);
            if ((words.size() > 2 && words.at(2) != "all" && definition.label.find(words.at(2)) != 0) ||
                (words.size() > 3 && definition.label.find(words.at(3)) == std::string::npos && definition.level != words.at(3))) {
                continue;
            }
            out += "\n" + std::to_string(i) + " " + definition.level + " " + definition.label;
            ++shown;
        }
        return out;
    }
    if (verb == "place" && words.size() > 3) {
        // (make place <index> x,y,z [yaw degrees])
        const int index = std::atoi(words.at(2).c_str());
        V3 at{};
        if (!read_place(words.at(3), &at)) {
            return "error: make place <index> x,y,z [yaw]";
        }
        const float yaw = words.size() > 4 ? static_cast<float>(std::atof(words.at(4).c_str()) * 3.14159265358979 / 180.0) : 0.0F;
        std::string message;
        bool pending = false;
        objects::GameEntity* object = place(index, at, yaw, &message, &pending);
        if (pending) {
            return "ok pending " + message; // (placed once its object pack is cut out: `make made` shows it)
        }
        return object ? "ok " + hex8(object->ident()) : "error: " + message;
    }
    if (verb == "remove" && words.size() > 2) {
        uint32_t name = 0;
        if (!fields::parse_name(words.at(2), &name)) {
            name = static_cast<uint32_t>(std::strtoul(words.at(2).c_str(), nullptr, 16));
        }
        return remove({name}) != 0 ? "ok" : "error: not a new thing";
    }
    if (verb == "sounds") {
        // (make sounds [search]: index, level, file - the first 40)
        std::string out = "ok " + std::to_string(sounds().size()) + " sounds";
        int shown = 0;
        for (int i = 0; std::cmp_less(i, sounds().size()) && shown < 40; ++i) {
            const GameSound& sound = core::at(sounds(), i);
            if (words.size() > 2 && sound.load.file.find(words.at(2)) == std::string::npos && sound.level != words.at(2)) {
                continue;
            }
            const bool here = sound::AudioMixer::fetch_wave_slot(sound.load.name) != nullptr;
            out += "\n" + std::to_string(i) + " " + sound.level + " " + sound.load.file + (here ? " (loaded)" : "");
            ++shown;
        }
        return out;
    }
    if (verb == "sound" && words.size() > 3) {
        // (make sound <index> x,y,z: an emitter of that sound)
        V3 at{};
        if (!read_place(words.at(3), &at)) {
            return "error: make sound <index> x,y,z";
        }
        std::string message;
        return place_sound(std::atoi(words.at(2).c_str()), at, view_yaw(), &message) ? "ok" : "error: " + message;
    }
    if (verb == "made") {
        refresh_places();
        std::string out = "ok " + std::to_string(state().made.size());
        for (const cr::Made& made : state().made) {
            out += "\n" + record_of(made) + (objects::find_object(made.name) ? "" : " (gone)");
        }
        return out;
    }
    return "error: make list [kind] [search] | place <index> x,y,z [yaw] | remove <name> | made | sounds [search] | "
           "sound <index> x,y,z";
}

void load_assets_of_array(uint32_t array)
{
    static const uint32_t kEdMade = hash("ed_made");
    static const uint32_t kAnimName = hash("AnimName");
    static const uint32_t kExtraAnims = hash("Extra_Anims");
    static const uint32_t kTexture = hash("Texture");
    static const uint32_t kClass = hash("Class");
    const script::SymbolTableEntry* symbol = script::find_symbol(array);
    script::Array* nodes = symbol && symbol->type() == script::QbValueKind::kArray ? symbol->value().array() : nullptr;
    int count = 0;
    for (uint32_t i = 0; nodes && i < nodes->extent(); ++i) {
        script::Struct* node = nodes->struct_at(i);
        if (!node || !node->has_bare_flag(kEdMade)) {
            continue;
        }
        // (the fields load_assets reads, from the node as the bake wrote it)
        std::vector<fields::Edit> wanted;
        uint32_t value = 0;
        for (const uint32_t key : {kClass, kAnimName, kTexture}) {
            if (node->read_hash_value(key, &value, 0)) {
                fields::Edit edit;
                edit.key = key;
                edit.value.kind = fields::Kind::kName;
                edit.value.checksum = value;
                wanted.push_back(edit);
            }
        }
        script::Array* extra = nullptr;
        if (node->fetch_list(kExtraAnims, &extra, 0) && extra) {
            fields::Edit edit;
            edit.key = kExtraAnims;
            edit.value.kind = fields::Kind::kNames;
            for (uint32_t k = 0; k < extra->extent(); ++k) {
                edit.value.list.push_back(extra->fetch_part(k));
            }
            wanted.push_back(edit);
        } else if (node->read_hash_value(kExtraAnims, &value, 0)) {
            fields::Edit edit;
            edit.key = kExtraAnims;
            edit.value.kind = fields::Kind::kName;
            edit.value.checksum = value;
            wanted.push_back(edit);
        }
        load_assets(wanted);
        ++count;
    }
    if (count != 0) {
        get_log("level editor: the edited copy's %d new things' assets loaded", count);
    }
}

} // namespace frontend::level_editor::library
