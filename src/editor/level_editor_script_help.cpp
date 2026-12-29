// NOT ORIGINAL - (round EDHINTS) the Script panel's help's game side (level_editor_script_help.h).

#include "editor/level_editor_script_help.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/core/no_destroy.h"
#include "editor/level_editor_import.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_script_assist.h"
#include "editor/level_editor_script_rules.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "platform/child_process.h"
#include "platform/run_log.h"

namespace frontend::level_editor::script_help {

namespace {

constexpr const char* kFactsTool = "pipeline\\script_facts\\script_facts.ts";
constexpr const char* kCompileTool = "pipeline\\node_modules\\thug2-level-converter-core\\level_port\\qbts\\compile_qb.js";
constexpr const char* kFactsFile = "thug2-decomp-ts\\editor\\facts.txt";
constexpr const char* kDraftFolder = "thug2-decomp-ts\\editor\\draft";

struct HelpState {
    bool facts_asked = false; // (once a session)
    int facts_child = 0;
    std::string facts_output;
    bool facts_read_after_run = false;
    std::future<std::unique_ptr<script_assist::Facts>> reading;
    std::unique_ptr<script_assist::Facts> facts;
    int draft_child = 0;
    std::string draft_output;
    bool draft_done = false;
    int draft_code = 0;
};

HelpState& state()
{
    static core::NoDestroy<HelpState> help;
    return help.get();
}

std::string in_tools(const char* file) { return import::tools_folder() + "\\" + file; }
bool is_file(const std::string& path) { return fs::disk().kind(path.c_str()) == fs::PathKind::kFile; }

// facts.txt read on a thread of its own (null: none, or not a facts file).
void read_facts()
{
    HelpState& s = state();
    if (s.reading.valid()) {
        return;
    }
    const std::string path = game_folder_path(kFactsFile);
    s.reading = std::async(std::launch::async, [path]() -> std::unique_ptr<script_assist::Facts> {
        std::string text;
        if (!fs::read_text(path, &text)) {
            return nullptr;
        }
        auto facts = std::make_unique<script_assist::Facts>();
        return script_assist::parse_facts(text, facts.get()) ? std::move(facts) : nullptr;
    });
}

sys::child_process::Command node_command(const std::string& script, std::vector<std::string> arguments, const std::string& folder)
{
    sys::child_process::Command command;
    command.program = in_tools("node.exe");
    command.arguments = {script};
    command.arguments.insert(command.arguments.end(), arguments.begin(), arguments.end());
    command.folder = folder;
    command.environment = {{"NO_COLOR", "1"}, {"NODE_NO_WARNINGS", "1"}};
    return command;
}

} // namespace

void make_facts()
{
    HelpState& s = state();
    if (s.facts_asked) {
        return;
    }
    s.facts_asked = true;
    read_facts(); // (last session's, while the tool looks at the game's files)
    if (!is_file(in_tools("node.exe")) || !is_file(in_tools(kFactsTool))) {
        get_log("level editor: script facts not made - the editor's tools have no %s", kFactsTool);
        return;
    }
    std::string why;
    std::string game = game_folder_path("");
    if (!game.empty() && game.back() == '\\') {
        game.pop_back();
    }
    s.facts_child = sys::child_process::start(node_command(in_tools(kFactsTool), {"--game", game}, std::string()), &why);
    if (s.facts_child == 0) {
        get_log("level editor: ERROR - the script facts tool didn't start: %s", why.c_str());
    }
}

void tick()
{
    HelpState& s = state();
    if (s.facts_child != 0) {
        s.facts_output += sys::child_process::take_output(s.facts_child);
        int code = 0;
        if (sys::child_process::finished(s.facts_child, &code)) {
            sys::child_process::release(s.facts_child);
            s.facts_child = 0;
            get_log("level editor: %s", code == 0 ? "script facts made" : "ERROR - the script facts tool failed");
            if (!s.facts_output.empty()) {
                get_log("level editor: %s", s.facts_output.c_str());
            }
            s.facts_read_after_run = true;
        }
    }
    if (s.reading.valid() && s.reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (std::unique_ptr<script_assist::Facts> read = s.reading.get()) {
            s.facts = std::move(read);
            get_log("level editor: script facts read (%u commands)", static_cast<unsigned>(s.facts->commands.size()));
        }
    }
    if (s.facts_read_after_run && !s.reading.valid()) {
        s.facts_read_after_run = false;
        read_facts(); // (the run's, when it made them again)
    }
    if (s.draft_child != 0) {
        s.draft_output += sys::child_process::take_output(s.draft_child);
        if (sys::child_process::finished(s.draft_child, &s.draft_code)) {
            sys::child_process::release(s.draft_child);
            s.draft_child = 0;
            s.draft_done = true;
        }
    }
}

const script_assist::Facts* facts() { return state().facts.get(); }

bool start_draft_check(const std::string& text, script_rules::Lang language)
{
    HelpState& s = state();
    const uint32_t key = layout::copy_key();
    const bool q = language == script_rules::Lang::kQ;
    if (s.draft_child != 0 || key == 0U || (q ? !is_file(in_tools("ns.exe")) : !is_file(in_tools("node.exe")) || !is_file(in_tools(kCompileTool)))) {
        return false;
    }
    const std::string folder = game_folder_path(kDraftFolder);
    fs::disk().make_folders(folder.c_str());
    const std::string base = make_rules::key_text(key) + ".editor";
    std::string why;
    if (!fs::write_whole(folder + "\\" + base + (q ? ".ns" : ".ts"), text, {}, &why)) {
        get_log("level editor: ERROR - the draft check couldn't write its copy: %s", why.c_str());
        return false;
    }
    s.draft_output.clear();
    s.draft_done = false;
    if (q) {
        // (round QEDIT) Q: NeverScript's compiler alone, as the save's (tools/qbjs/q_text.ts runs it so); its fault
        // "ERROR <file>(line <n>) - <message>" (script_rules::parse_fault)
        sys::child_process::Command command;
        command.program = in_tools("ns.exe");
        command.arguments = {"-c", base + ".ns", "-o", base + ".qb", "-targetGame", "thug2"};
        command.folder = folder;
        s.draft_child = sys::child_process::start(command, &why);
        return s.draft_child != 0;
    }
    std::vector<std::string> arguments = {base + ".ts", base + ".qb"};
    const std::string lang = game_folder_path("Data\\lang\\en.json");
    if (is_file(lang)) {
        arguments.insert(arguments.end(), {"--lang", lang});
    }
    s.draft_output.clear();
    s.draft_done = false;
    s.draft_child = sys::child_process::start(node_command(in_tools(kCompileTool), arguments, folder), &why);
    return s.draft_child != 0;
}

bool draft_check_done(bool* failed, int* line, std::string* error)
{
    HelpState& s = state();
    if (!s.draft_done) {
        return false;
    }
    s.draft_done = false;
    *failed = s.draft_code != 0 || s.draft_output.find("ERROR") != std::string::npos; // (ns says ERROR, at times exiting 0)
    *line = 0;
    error->clear();
    if (*failed && !script_rules::parse_fault(s.draft_output, line, error)) {
        std::string last = s.draft_output;
        while (!last.empty() && (last.back() == '\n' || last.back() == '\r')) {
            last.pop_back();
        }
        const std::size_t cut = last.find_last_of('\n');
        *error = cut == std::string::npos ? last : last.substr(cut + 1);
    }
    return true;
}

} // namespace frontend::level_editor::script_help
