#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>

#include "engine/objects/smtptr.h"

// Events and the scripts' event handlers (0x0045F7F0-0x00460792).
//
// An event (Signal) is a type checksum plus who sent it, who it's for and an optional structure of data. The
// tracker (0x006F0FC0, EventWaitBoard) hands it to every script listening for its type (Scripts::CScript::receive_event),
// and each script's SignalRouteTable runs the handlers of that type: as an interrupt of the receiving script,
// as a new spawned script on its object, or - an exception handler - by replacing what the script runs.
// The rules (order, removal while running, the in-use / alive protocol) are in docs/script-runtime.md
// section 11.
//
// Every method is __thiscall, callee-pops; list_wait_table is __cdecl. No register arguments.

namespace script {
class Array;
class Script;
class Struct;
} // namespace script

namespace objects {

class Entity;

// The checksums of `null_script` (the script of a removed handler entry), `all_groups` and `default`.
constexpr uint32_t kNullScript = 0xC377C572;
constexpr uint32_t kAllGroups = 0x8B713E0E;
constexpr uint32_t kDefaultGroup = 0x1CA1FF20;

// An event (made on the stack by the tracker's launch function 0x00462F00).
struct Signal {
    static constexpr uint32_t kFlagRead = 0x01;     // a script read it
    static constexpr uint32_t kFlagHandled = 0x02;  // a handler ran for it
    static constexpr uint32_t kFlagOwnsData = 0x04; // payload_ is deleted with the event

    // 0x0045F7F0: the constructor (flags 0;).
    Signal(uint32_t type, uint32_t source, uint32_t target, script::Struct* data);
    // 0x0045F980: `script` read it: the tracker's event log is told how, then kFlagRead.
    void set_event_consumed(uint32_t how, uint32_t script);
    // 0x0045F9B0: `script` dealt with it: the tracker's event log is told how (0: an event handler ran, 2: a
    // script blocked on it was released), then kFlagHandled.
    void set_event_handled(uint32_t how, uint32_t script);
    // 0x00460150: the destructor: the data goes if the event owns it.
    void teardown();

    // The fields other code reads and sets.
    [[nodiscard]] uint32_t kind_tag() const { return kind_tag_; }
    [[nodiscard]] uint32_t from_where() const { return from_where_; }
    [[nodiscard]] uint32_t aim_point() const { return aim_point_; }
    [[nodiscard]] uint32_t flag_bits() const { return flag_bits_; }
    [[nodiscard]] script::Struct* payload() const { return payload_; }

private:
    uint32_t kind_tag_;       // +0x00
    uint32_t from_where_;     // +0x04 the id of the sender
    uint32_t aim_point_;      // +0x08 the id of the object (or spawned script) it is for
    uint32_t flag_bits_{0};   // +0x0C
    script::Struct* payload_; // +0x10 added to each handler's parameters
};

// 0x0045F9E0: the controller an event came from (its data's `controller`; 0 without one).
int event_controller(Signal* event);

// Something the tracker tells about events (an abstract class: the original's vtable 0x006477D8 - its destructor and
// the subclasses' event filter). The tracker keeps them in a singly linked list.
class SignalReceiver {
public:
    // 0x0045FAA0
    SignalReceiver() = default;
    // 0x0045FAC0 (0x00460170 the deleting one): off the tracker's list; the object is let go.
    virtual ~SignalReceiver();
    SignalReceiver(const SignalReceiver&) = delete;
    SignalReceiver& operator=(const SignalReceiver&) = delete;

    // An event the tracker hands on (0x004A1090 calls it): the subclass's filter.
    virtual void receive(Signal* event) = 0;

    // 0x0045FB30: listen on behalf of `object`: point at it, onto the tracker's list.
    void enter_wait_board(Entity* object);

    // The fields other code reads and sets.
    [[nodiscard]] SignalReceiver* next_subscriber() const { return next_subscriber_; }
    void set_next_subscriber(SignalReceiver* value) { next_subscriber_ = value; }
    void set_on_board(bool value) { on_board_ = value; }
    int& busy() { return busy_; }
    [[nodiscard]] int busy() const { return busy_; }

private:
    SharedRef<Entity> owner_object_;            // +0x04
    SignalReceiver* next_subscriber_ = nullptr; // +0x10 the tracker's list (set by the tracker)
    bool on_board_ = false;                     // +0x14 on the tracker's list
    int busy_ = 0;                              // +0x18 raised by the tracker while it asks this listener (0x00462F00)
};

// NOT ORIGINAL (round CAREERSKATER2): a hook the game sets (game/rider/career_physics.h - a ported career's engine
// differences): told of each exception about to replace a script (its event type), before the script's OnExceptionRun
// script runs. Null (the default): nothing - the original's behaviour.
using ExceptionHook = void (*)(script::Script* script, uint32_t exception);
void set_exception_hook(ExceptionHook hook);

// NOT ORIGINAL (round PHYS17): a rule the game sets (game/rider/career_physics.h kExceptionsAtObjectStep): whether an
// exception reaching `script` waits for its object's exception step (SignalRouteTable::run_triggered) instead of
// replacing the script at once. Null (the default): never - the original's behaviour.
using ExceptionWaitRule = bool (*)(script::Script* script);
void set_exception_wait_rule(ExceptionWaitRule rule);

// A script's event handlers (Scripts::CScript::signal_routes_, 0x10 bytes, on the front-end heap).
// Entries are never taken out while the table might be running them: removing one sets its script to
// kNullScript (and frees its parameters); Compact drops those later.
class SignalRouteTable {
public:
    struct TableRow {
        static constexpr uint8_t kFlagReplacesRunning = 0x01; // replaces the running script instead of interrupting it
        static constexpr uint8_t kFlagMarked = 0x02;          // marked for removal (mark_group / remove_marked)
        // NOT ORIGINAL (round PHYS17): reached by its event, waiting for the object's exception step (set_exception_wait_rule)
        static constexpr uint8_t kFlagTriggered = 0x04;
        uint32_t type;                                        // +0x00 the event type (0 after remove_type)
        uint32_t script;                                      // +0x04 the handler script; kNullScript = removed
        uint32_t group;                                       // +0x08
        script::Struct* params;                               // +0x0C a copy, owned
        uint8_t flags; // +0x10 (bits 2-7 are left as they were - uninitialised in new entries)
        std::array<uint8_t, 3> pad;
    };

    // 0x0045F820
    SignalRouteTable();
    // 0x0045FB70: the destructor: every entry's parameters, then the array (the fields aren't cleared).
    ~SignalRouteTable();
    SignalRouteTable(const SignalRouteTable&) = delete;
    SignalRouteTable& operator=(const SignalRouteTable&) = delete;

    // What a listener answers: the signal's type, the script run and the group.
    struct ListenerKey {
        uint32_t type{};
        uint32_t script_name_{};
        uint32_t group{};
    };

    // 0x0045FBC0: a handler for `type`: replaces the entry of that type, else reuses a removed entry, else a new
    // one at the end. The tracker is told `script` listens for `type` unless the entry of that type was live.
    void append_listener(script::Script* script, ListenerKey listener_key, bool exception,
                         script::Struct* params);
    // 0x004601A0: the handler structures of `handlers` ({type, script, [params = {...}], [group = g], [exception]})
    // go in front of the existing entries; with `replace`, existing entries of each type are removed first, and
    // an empty array removes (and drops) them all. The tracker isn't told.
    void add_handlers(script::Array* handlers, bool replace);

    // 0x0045FDF0: remove the entries of `type` (the tracker isn't told).
    void remove_type(uint32_t type) const;
    // 0x0045FE60: remove the entries of `group` (kAllGroups: all; the tracker isn't told).
    void remove_group(uint32_t group) const;
    // 0x004600E0: the same, and the tracker forgets `script` listens for their types.
    void remove_group(script::Script* script, uint32_t group) const;
    // 0x0045F840: mark the live entries of `group` (not kAllGroups) for remove_marked.
    void mark_group(uint32_t group) const;
    // 0x0045FED0: remove the marked entries; the tracker forgets `script` listens for their types.
    void remove_marked(script::Script* script) const;
    // 0x0045FF50: drop the removed entries (a new array on the front-end heap).
    void compact();

    // 0x0045FA10 / 0x0045FA60: tell the tracker `script` listens for the live entries' types / no longer
    // listens for any entry's type.
    void enter_wait_board(script::Script* script) const;
    void unregister_with_tracker(script::Script* script) const;

    // 0x00460470: run the handlers of `event` for `script` (the table's owner), in table order.
    void forward_trigger(Signal* event, script::Script* script);
    // NOT ORIGINAL (round PHYS17): the object's exception step - each exception its event reached since the last step
    // (kFlagTriggered) replaces the script as forward_trigger would have at once: the types of `order` (the object's
    // exception list; null: none) first, in its order, then the others in table order. Exceptions removed or cleared
    // since are gone with their entry.
    void run_triggered(script::Script* script, script::Array* order);

    // 0x0045F880 (cdecl): print the table (null: "Emtpy" [sic]); returns debug::Printf's result.
    static int list_wait_table(SignalRouteTable* table);

    // NOT ORIGINAL - the entries as a run (the array always holds exactly num_ of them: every change makes a new one
    // of the new count).
    [[nodiscard]] std::span<TableRow> entries() const { return {entries_, entries_ ? static_cast<std::size_t>(num_) : 0}; }

    // The fields other code reads and sets.
    void set_alive(bool value) { alive_ = value; }
    [[nodiscard]] int in_use() const { return in_use_; }

private:
    TableRow* entries_{nullptr}; // +0x00
    int num_{0};                 // +0x04
    bool alive_{
        true}; // +0x08 cleared when the script dies while forward_trigger runs (forward_trigger then frees the table)
    bool altered_{false}; // +0x09 entries were added or moved (forward_trigger stops: its entry pointer may be stale)
    std::array<uint8_t, 2> pad0a_{};
    int in_use_{0}; // +0x0C forward_trigger nesting depth
};

} // namespace objects
