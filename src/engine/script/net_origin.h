#pragma once

#include <cstdint>
#include <span>

#include "engine/script/cell.h"

// NOT ORIGINAL - scripts run on behalf of another player (round NETSEC). The original runs whatever a peer names in a
// run-script (0x48) or spawn-script (0x49) message: any script, any C function, with the peer's parameters - a peer
// could save over the player's memory card, delete his skaters, change his settings or reach any command the scripts
// have. Here a script a network message starts is marked as the network's (Script::network_origin), and so is
// everything it calls, spawns or launches while it runs (the scope below: a script made while the scope is on carries
// the mark, and the scope is on while a marked script runs). Commands of the capabilities below are refused to such a
// script - in the one place every command is dispatched (script_check.h's command hooks, which every C function and
// member function call passes, and the script manager's launch / spawn of a C function by name): it gets false, and
// the refusal is logged once per command. Which scripts a message may start at all is decided where it is received
// (game/online/remote_scripts.h). Scripts our own player starts are never affected.
namespace script::net_origin {

// What a command can do to the player's PC or his game beyond the session - each refused to network-started scripts.
enum class Capability : uint8_t {
    kFiles,      // reads / writes / deletes files, saves, memory cards, screenshots, uploads / downloads
    kProfile,    // the player's own skaters, profiles, records, unlocks and cheats (what saves keep)
    kSettings,   // preferences, configuration, volumes, screen modes, key bindings
    kProcess,    // quits, resets or leaves the game, starts other programs, debuggers and viewers
    kNetwork,    // goes online, joins / hosts / leaves, sends messages (no relaying a peer's script onwards)
    kMemory,     // heaps, pools, memory contexts, the symbol table, loading / unloading script files
    kDebug,      // debug dumps, profilers, metrics, render debug modes
    kTools,      // our own tools: the level editor, photo mode, demos, the new front end's screens
};

struct DeniedCommand {
    const char* name;
    Capability capability;
};

// The commands refused to network-started scripts (the data the gate reads; net_origin.cpp).
std::span<const DeniedCommand> denied_commands();

// Whether code now runs on behalf of a peer (a network-started script, or anything it started).
bool active();

// While alive with `on`, code runs on behalf of a peer (nested scopes count; off scopes change nothing).
class Scope {
public:
    explicit Scope(bool on);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&&) = delete;
    Scope& operator=(Scope&&) = delete;

private:
    bool on_;
};

// The gate: whether command `name` (a C function or member function's name) is refused now - on behalf of a peer
// (active()) and one of denied_commands(). Logged once per command.
bool refuses(uint32_t name);
// The same for a C function called through its pointer (a prepared statement: names.h).
bool refuses(NativeFunction function);

// The capability a command is refused for (none: false).
bool denied_capability(uint32_t name, Capability* capability);

// The commands refused so far (for checks).
uint32_t refusal_count();

} // namespace script::net_origin
