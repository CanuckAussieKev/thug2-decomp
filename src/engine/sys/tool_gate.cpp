// NOT ORIGINAL (round CAREERMENU) - the one gate for our tools in a career mode (tool_gate.h).

#include "engine/sys/tool_gate.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "base/core/no_destroy.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "engine/sys/game_hooks.h"
#include "platform/run_log.h"

namespace sys::tool_gate {

namespace {

// The tools whose key was refused and logged since the tools were last allowed.
std::vector<std::string>& refused_logged()
{
    static core::NoDestroy<std::vector<std::string>> names;
    return names.get();
}

} // namespace

bool tools_allowed()
{
    const GameHooks& hooks = game_hooks();
    return hooks.in_career_mode == nullptr || !hooks.in_career_mode();
}

bool key_allowed(const char* tool)
{
    std::vector<std::string>& logged = refused_logged();
    if (tools_allowed()) {
        logged.clear();
        return true;
    }
    const std::string name = tool != nullptr ? tool : "a tool";
    if (std::ranges::find(logged, name) == logged.end()) {
        logged.push_back(name);
        get_log("tools: %s's key refused - a career mode (our tools are for free skate, single session and network "
                "games)",
                name.c_str());
    }
    return false;
}

bool cfunc_tools_allowed(script::Struct* /*params*/, script::Context /*context*/) { return tools_allowed(); }

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "Tools_Allowed", .function = &cfunc_tools_allowed},
    });
    script::install_script_functions(kFunctions);
}

} // namespace sys::tool_gate
