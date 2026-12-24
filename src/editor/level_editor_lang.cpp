// NOT ORIGINAL - the level editor's string table (ours). See level_editor_lang.h.

#include "editor/level_editor_lang.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/core/no_destroy.h"
#include "editor/level_editor_ui_rules.h"
#include "engine/file/disk_files.h"
#include "engine/sys/game_config.h"
#include "platform/run_log.h"

namespace frontend::level_editor::lang {

namespace {

// NOT ORIGINAL grouping - the table in use. Made on first use, never destroyed.
constexpr std::size_t kMostMade = 8192; // the run-time texts' translations kept at once

struct LangState {
    ui_rules::StringTable table;
    std::vector<std::string> patterns;
    // (labels with an ImGui id, and texts made at run time, as given -> as shown: kept, so the pointers tr gives
    // stay good)
    std::unordered_map<std::string, std::string> made;
    std::unordered_map<std::string, std::string> made_texts; // (tr(std::string)'s: forgotten past kMostMade)
    std::string code;
    std::string file; // (the table's file name read, for the log: logged once each)
    bool loaded = false;
};

LangState& state()
{
    static core::NoDestroy<LangState> value;
    return value.get();
}

// The shown part of an ImGui label and its id ("Log###editorLog": "Log", "###editorLog").
std::size_t id_start(std::string_view label) { return label.find("##"); }

} // namespace

void load()
{
    LangState& lang = state();
    const std::string code = game_config::language_code();
    if (lang.loaded && code == lang.code) {
        return;
    }
    lang.loaded = true;
    lang.code = code;
    lang.table.clear();
    lang.patterns.clear();
    lang.made.clear();
    const std::string name = ui_rules::table_file_for(code);
    if (name == ui_rules::table_file_for("en")) {
        return; // (English is the table's keys: editor_text_en.txt is the template a translation starts from)
    }
    const std::string path = game_folder_path(("plugins\\" + name).c_str());
    std::string text;
    if (!fs::read_text(path, &text)) {
        if (name != "editor_text_en.txt") {
            get_log("level editor: WARNING - no text for the language %s (%s) - English", code.c_str(), name.c_str());
        }
        return;
    }
    int bad = 0;
    lang.table = ui_rules::parse_table(text, &bad);
    lang.patterns = ui_rules::patterns_of(lang.table);
    if (lang.file != name) {
        lang.file = name;
        get_log("level editor: text %s - %zu entries%s", name.c_str(), lang.table.size(),
                bad != 0 ? (", " + std::to_string(bad) + " lines without a tab skipped").c_str() : "");
    }
}

const char* tr(const char* english)
{
    LangState& lang = state();
    if (english == nullptr || lang.table.empty()) {
        return english;
    }
    const std::string_view given(english);
    const std::size_t id = id_start(given);
    if (id == std::string_view::npos) {
        if (const auto it = lang.table.find(given); it != lang.table.end()) {
            return it->second.empty() ? english : it->second.c_str();
        }
        if (lang.patterns.empty()) {
            return english;
        }
    }
    // (an id kept as given after the translated shown part; a made text matched against the patterns - both kept)
    const auto made = lang.made.find(std::string(given));
    if (made != lang.made.end()) {
        return made->second.c_str();
    }
    const std::string_view shown = id == std::string_view::npos ? given : given.substr(0, id);
    std::string out = ui_rules::translate(lang.table, lang.patterns, shown);
    if (id != std::string_view::npos) {
        out += given.substr(id);
    }
    return lang.made.emplace(std::string(given), std::move(out)).first->second.c_str();
}

std::string tr(const std::string& english)
{
    LangState& lang = state();
    if (lang.table.empty()) {
        return english;
    }
    // (made at run time - a message, a panel's line drawn each frame: kept, up to kMostMade, then all forgotten)
    if (const auto kept = lang.made_texts.find(english); kept != lang.made_texts.end()) {
        return kept->second;
    }
    const std::size_t id = id_start(english);
    const std::string_view shown = id == std::string::npos ? std::string_view(english) : std::string_view(english).substr(0, id);
    std::string out = ui_rules::translate(lang.table, lang.patterns, shown);
    if (id != std::string::npos) {
        out += english.substr(id);
    }
    if (lang.made_texts.size() >= kMostMade) {
        lang.made_texts.clear();
    }
    lang.made_texts.emplace(english, out);
    return out;
}

const std::string& code() { return state().code; }

std::size_t entries() { return state().table.size(); }

} // namespace frontend::level_editor::lang
