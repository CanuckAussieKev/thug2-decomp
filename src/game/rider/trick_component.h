#pragma once

#include <cstddef>
#include <cstdint>

#include "base/maths/x87.h"
#include "engine/objects/entity.h"
#include "game/world/trick_objects.h"
#include "base/core/checksums.h"
#include <gsl/pointers>
#include <array>
#include <span>

namespace skater {
class SkaterPhysicsModule;
} // namespace skater
namespace modules {
class PointTally;
}
namespace script {
struct Component;
class Context;
class Script;
class Struct;
} // namespace script

namespace objects {
constexpr std::size_t kTrickArrayCount = 10;
constexpr std::size_t kTrickNameBytes = 0x33;
constexpr std::size_t kDeferredNameBytes = 0x34;
constexpr std::size_t kQueueSize = 100;

class AttributeTracker;
class PadInputModule;
class RiderPoseState;
class RiderSpinAndFlip;
class RiderTeeterMoves;

struct RiderIdentity;

// A button event (0x18 bytes, 100 of them from +0x38; the newest at event_head_).
struct TrickEvent {
    uint32_t time;   // +0x00 frame_clock::GetTime() when it happened
    int type;        // +0x04 1 pressed, 2 released
    uint32_t button; // +0x08 the button's checksum
    uint32_t unknown0c_;
    bool used; // +0x10 used by the trick being checked (cleared or turned into `flags` after)
    std::array<uint8_t, 3> pad11;
    uint32_t flags; // +0x14 used by a trick of these kinds (the checks' masks)
};

// A queued trick (0x14 bytes, 100 of them from +0xA34): which list and which of its tricks.
// SetManualTricks' / SetExtraGrindTricks' trick arrays and the trick of them waiting to start (0x48 bytes; the trick
// component's +0x1238 and +0x1280).
struct PendingTrick {
    int count_;           // +0x00 arrays in use
    std::array<uint32_t, kTrickArrayCount> arrays_; // +0x04 the trick arrays' names
    uint32_t special_;    // +0x2C the special one's
    bool pending_;        // +0x30 a trick waits to start
    std::array<uint8_t, 3> pad31_;
    uint32_t array_;  // +0x34 its array
    uint32_t index_;  // +0x38 and index
    int time_;        // +0x3C the game clock when it was found
    int duration_;    // +0x40 how long it may wait (ms)
    bool is_special_; // +0x44
    std::array<uint8_t, 3> pad45_;
};

// SetExtraTricks' arrays (0x68 bytes; the trick component's +0x12C8).
struct ExtraTricks {
    bool on_;      // +0x00
    bool forever_; // +0x01 (no duration)
    std::array<uint8_t, 2> pad2_;
    int duration_;          // +0x04 ms
    uint32_t start_;        // +0x08 the game clock when they were set
    int count_;             // +0x0C arrays in use
    std::array<uint32_t, kTrickArrayCount> arrays_;   // +0x10 the trick arrays' names
    std::array<uint32_t, kTrickArrayCount> masks_;    // +0x38 each one's tricks skipped (bits)
    uint32_t special_;      // +0x60 the special array
    uint32_t special_mask_; // +0x64
};

struct QueuedTrick {
    uint32_t list; // +0x00 the trick list's name (0: removed)
    int index;     // +0x04 its index in the list
    std::array<uint32_t, 2> unknown08;
    bool flag; // +0x10
    std::array<uint8_t, 3> pad11;
};

// The skater's Trick component (type trick 0x270F56E1, vtable 0x0064C508, 0x1BC0 bytes; made by 0x00523490): the
// buttons pressed and released, the tricks their triggers start - the queued tricks (DoNextTrick), the manual tricks,
// the extra grind tricks and the extra tricks a script asks for, each a global array of trick structures (Scr /
// Params, Trigger / Alt_Trigger, a trickSlot the profile's trick mapping can fill) - button mashing, and the trick
// display (the trick name, its score, the spin). Every frame the pad's buttons are turned into events (pressed /
// released, with the time) in a ring of 100; a trick's trigger (Press, Tap, Release, InOrder, TripleInOrder,
// AirTrickLogic...) is matched against the newest events within its time, and the events it used are marked so they
// aren't used twice.
//
// Two ranges: 0x0051EA40-0x00521B90 (trick_component.cpp: the event ring, its checks and the trick lists'
// queue) and 0x00521BA0-0x00524411 (trick_queue.cpp, trick_member_functions.cpp: the constructor, Update, the tricks,
// mashing, the member functions). Only the fields the first part uses are named below; the second reaches its fields
// by offset (named in trick_queue.cpp).
//
// Vtable: 0 the scalar deleting destructor, 1 Update, 3 Finalize (0x0051F2B0), 12 invoke_method_by_name.
class MoveExecutor final : public ObjectModule {
public:
    MoveExecutor(const MoveExecutor&) = delete;
    MoveExecutor& operator=(const MoveExecutor&) = delete;
    static constexpr uint32_t kType = 0x270F56E1;
    static constexpr int kEvents = 100;
    static constexpr int kButtons = 22;

    // 0x0051EA90 (not a Ghidra function; registered with the composite object manager): its script member
    // functions (the table at 0x00683148: Pressed, get_current_bail_endpose, SetCurrentBailEndpose).
    static void publish_method_table();

    // 0x0051F2B0 (vtable Finalize): the skater's input, balance trick, core physics, flip and rotate, state and stats
    // manager components.
    void seal() override;
    // 0x0051F320: everything cleared (the events, the queue, the lists, the buttons' state).
    void get_reset();
    // 0x0051EAB0 / 0x0051EB30 / 0x0051EF00: the extra trick lists / the +0x1238 block / the +0x1280 block cleared.
    void clear_extra_tricks();
    void clear_block1238();
    void clear_block1280();
    // 0x0051EB00: every event emptied (type, used, flags; the times and buttons stay), none counted.
    void clear_event_buffer();
    // 0x0051EB80: the used marks of the counted events cleared.
    void clear_used();
    // 0x0051EBD0: the counted events marked used get `flags` and lose the mark.
    void flag_spent(uint32_t flags);
    // 0x0051F570: a new event of `type` at the head (the oldest dropped when there are 100): now, unused, no flags.
    TrickEvent* append_incident(int type);
    // 0x0051F610: the events of `button` older than `ms` get every flag (no trick uses them any more).
    void expire_button(checksums::Name button_name, uint32_t ms);
    // Presses looked for: within the last ms milliseconds, of the pads in the mask.
    struct PressWindow {
        uint32_t ms{};
        uint32_t mask{};
    };

    // 0x0051F6B0: a press of `button` within `ms` not used by `mask`: marked used, true.
    bool find_press(checksums::Name button_name, PressWindow press_window);
    // 0x0051F7A0: presses of both buttons within `ms` (no other press between them): marked used, true.
    bool find_press_both(uint32_t first, uint32_t second, MoveExecutor::PressWindow press_window);
    // 0x0051F8F0: button `index` pressed or not this frame: a held-off button (+0x9A8, until a time) stays off; a
    // change becomes an event (unless the button is ignored, +0xA1C).
    void update_button(int index, bool pressed);
    // 0x0051F290: button `index` off until `until` (ms), and up.
    void hold_off_button(int index, float until);
    // 0x0051F9B0: the spin sequence of `buttons` (the second pressed, then within two events the first, then the
    // third - or with `any` anything): within a second; marks the events (0x100), sets the button map.
    bool check_spin_sequence(const std::array<uint32_t, 3>& buttons, bool any);
    // 0x0051FB90: `button` released then pressed (with `twice`: Triangle, Circle or Square released, pressed, then
    // `button` pressed) within a second; with `set_map`, all events marked and the button map set from the
    // arguments themselves (as the original does).
    bool check_release_press(uint32_t button, bool twice, bool set_map);
    // 0x0051EC40: `count` buttons of a trigger (its components from `node`) into `out` (the three generic names
    // mapped through the button map), then the trigger's time: its number, or the global integer it names.
    uint32_t read_trigger(const script::Component* node, int count, std::array<uint32_t, 3>& out);
    // 0x0051ECC0: the button map (+0x99C) set.
    void set_button_map(const std::array<uint32_t, 3>& buttons);
    // 0x0051ECF0: whether `button` is down.
    bool is_key_held(uint32_t button);
    // 0x0051ED10: the trick queue emptied. 0x0051ED20: a trick queued (dropped when the queue is full).
    void clear_queue();
    void queue_trick(checksums::Name list_name, int index, bool flag);
    // 0x0051ED90 (not a Ghidra function): the trick list `list` taken out of the extra lists (the one after a removed
    // one is skipped, as in the original) and out of the queue.
    void remove_trick_list(uint32_t list);
    // 0x0051EE10: whether `trick` is one to check: a direct trigger, or a name of the trick lists naming a structure
    // or an integer.
    bool is_trick_entry(script::Struct* trick);
    // 0x0051EF50: whether `trick`'s params name `name` (case-insensitively).
    bool trick_named(script::Struct* trick, const char* name);
    // 0x0051F010: the newest 10 events printed (compiled-out debug output).
    void dump_event_buffer();
    // A trigger's mark flags and the pads' mask.
    struct TriggerMasks {
        uint32_t mark_flags_{};
        uint32_t mask{};
    };

    // 0x0051FDA0: whether the trigger `trigger` (its first component the kind - Press, Tap, InOrder... -, then its
    // buttons and time) was done: matched against the newest events within its time, not by events with any of
    // `mask`'s flags. When it is, its events get `mark_flags` and (mostly) the button map is set; when the events ran
    // out, the used marks are cleared. With `scaled`, a Press's time is stretched by the core physics' rate (+0x2E8)
    // below 1.
    // (NOT ORIGINAL: `trick`, the trick whose trigger it is, only names it in the short-trigger error)
    bool check_trigger(script::Struct* trigger, TriggerMasks trigger_masks, bool scaled, script::Struct* trick = nullptr);
    // 0x00521930: the tricks of the list `list` whose trigger (or alternate trigger) was done are queued.
    void queue_done_tricks(uint32_t list, bool flag, uint32_t used);
    // 0x00521A10: the manual tricks list (+0x1230, when the balance component's +0x74) and the extra lists checked.
    void queue_all_done_tricks();
    // A trick list waiting and the buttons it waits on.
    struct PendingList {
        uint32_t list{};
        uint32_t mask{};
    };

    // 0x00521A80: the first done trick of the list `list` becomes the pending one (+0x126C...).
    void set_pending_trick(PendingList pending_list, bool flag);

    // --- script member functions (the table at 0x00683148) ---
    // 0x0051F260 SetCurrentBailEndpose (not a Ghidra function): the unnamed checksum (0 without one). True.
    bool set_current_bail_endpose(script::Struct* params, script::Script* script);

    // --- 0x00521BA0-0x00524411 (trick_queue.cpp, trick_member_functions.cpp) ---
    // 0x00523490: a new one (0 if out of memory): 0x1BC0 bytes, constructed.
    static gsl::owner<ObjectModule*> fabricate();
    // 0x00522390: its type, its trick object list (+0x13B4), no trick
    // mappings, no components, reset (0x0051F320).
    MoveExecutor();
    // 0x005234F0: the destructor body: its trick mappings structure freed, then the base's. 0x005243F0 (slot 0):
    // the scalar deleting destructor.
    ~MoveExecutor() override;
    int invoke_method(const script::MemberFunctionEntry* entry, script::Struct* params, script::Script* script) override
    {
        return dispatch_script_method(entry, params, script); // (slot 11: 0x0042BB20, shared)
    }
    // 0x005231D0 (slot 1): one frame (suspended - vtable +0x1C - while its object is: the object's +0xBC clear):
    // the buttons, the balance trick's buttons, the extra tricks, 0x00521A10, the manual tricks (the pending one
    // dropped after its time), the extra grind tricks (likewise), button mashing.
    void tick_frame() override;

    // 0x00522410: the trick mapping structure (made if needed) filled from `profile`: its 12 special trick slots
    // (keys = trick, an integer when the slot's flag is set, else a name), then its trick_mapping info.
    void apply_trick_bindings(RiderIdentity* profile);
    // 0x00521E50: the 21 buttons' states from the input's mask (+0x1C): the d-pad's direction (1-8) then the
    // others (0x0051F8F0 each).
    void update_buttons();

    // --- the tricks ---
    // 0x00522520: `trick` started if it has a script (Scr; a Grind needs a rail: the core physics' +0x22C's
    // +0x4C): the pending manual and extra grind tricks dropped, its script switched to with its Params, `flag`
    // added to the script's params (unnamed) and `extra_params` appended, updated once; the state component told,
    // the trick counted (0x00522340). A trick with Params without IsExtra is counted by the 0x4FF8DAC6 component
    // first. Whether it started.
    bool try_trick(script::Struct* trick, uint32_t flag, script::Struct* extra_params);
    // A trick's parameters: those of the call and the trick's own.
    struct TrickParams {
        script::Struct* params{};
        script::Struct* trick_params_{};
    };

    // 0x00522670: the next trick of the queue (skipping empty entries): `first` run first as an interrupt (with
    // `params`); the trick tried; failing that its trickSlot's mapping: an integer starts CreateATrick (with
    // trick_index and `trickParams`), a name the structure it names (the goal manager told first).
    void do_next_trick(uint32_t first, TrickParams trick_params_in);
    // 0x005228B0: the pending manual trick (DoNextManualTrick): ScriptToRunFirst run first as an interrupt with
    // Params (on a copy of `params`, copied back); its slot's mapping; its script switched to with `params` (its
    // Params appended) or its Params.
    void do_next_manual_trick(script::Struct* params);
    // 0x00522E80: the pending extra grind trick: its Scripts array (or Template + prefix, by name) picked by the four
    // flags (bits 1, 2, 4, 8), switched to with its Params; the core physics' +0x3A8 cleared for a skater. Whether
    // there was one.
    bool do_extra_grind_trick(bool left_side, bool sideways, bool backwards, bool flipped);
    // 0x00521A80 (not here) checks one manual trick array; 0x00521BA0: the special one (with the flag +0x1C's
    // +0x74), then - unless that set one pending - the others.
    void update_manual_tricks();
    // 0x00521C10: the tricks of `array` whose triggers (0x0051FDA0 with 8) are done: each becomes the pending
    // extra grind trick (with its duration). 0x00521D20: the special array (`special` set) then the others.
    void check_extra_grind_tricks(uint32_t array, bool special);
    void update_extra_grind_tricks();
    // The extra tricks' array and the trick skipped.
    struct ExtraTrickCall {
        uint32_t array{};
        uint32_t skip{};
    };

    // 0x00522AA0: the tricks of `array` not in `skip` (a bit per trick) whose triggers (0x0051FDA0 with 2) are done
    // tried (or their slot's mapping); stops once the extra tricks are killed. Whether one started.
    bool try_extra_tricks(ExtraTrickCall extra_call);
    // 0x00522C00: while extra tricks are on (until their duration, unless forever): the special array (the flag
    // +0x1C's +0x74; m_isSpecial while it's tried), then the others.
    void update_extra_tricks();
    // 0x00522CD0 (SetExtraTricks): on, for duration= frames (16.67 ms each; none: forever); the arrays (tricks= a
    // name, or the unnamed names), special=, the masks of the tricks to skip from ignore= (a string - its address
    // used as a name, as the original does - or an array of names).
    void set_extra_tricks(script::Struct* params, script::Script* script);
    // 0x00521D80: the bits of `array`'s tricks that 0x0051EF50 matches `ignore` with (the array must exist).
    // 0x00521DF0: those bits added to each extra trick array's mask (and the special one's).
    uint32_t fetch_skip_mask(uint32_t array, const char* ignore);
    void ignore_tricks(const char* ignore);

    // --- the button buffer ---
    // 0x00522030: button mashing's speed-up: the presses / releases (not triangle) within BashPeriod marked used,
    // x BashSpeedupFactor, at most BashMaxPercentSpeedup %, plus 1 (unrounded). 0x00522170: the triangle ones
    // counted (and marked).
    maths::X87 get_bash_speed();
    maths::X87 count_triangle_bashes();
    // 0x005230E0: while mashing (BashOn): in the bail's RunOutQuick (or 0xA4B7A992) animation, its speed; else,
    // mashed fast enough, 2 in the state's +0x1C case, or TantrumOff and (once, with a bail end pose)
    // bail_quick_getup.
    void update_bash();
    // BashOn (0x00523560's case; in a career whose game did so, the skater's reset too): mashing counted from now on,
    // the button buffer cleared.
    void turn_bash_on();

    // --- the trick object list (+0x13B4) ---
    // 0x00522340: a trick done: past 3, the object's 0x94182A08 event. 0x005232E0: the count, the two flags and the
    // list cleared. 0x005232A0: the list on (passed the core physics' +0x1B0 - 0x00588A20) or off (cleared).
    // 0x00522370: `value` passed to the list (0x00588A20) while on. 0x00523310: 0x00588AA0's result, the list off
    // and cleared.
    void count_trick();
    void reset_trick_objects();
    void set_trick_objects(bool on);
    void pass_to_trick_objects(uint32_t value);
    uint32_t end_trick_objects(std::span<uint32_t> out, uint32_t max_bytes);

    // 0x00523560 (slot 12; trick_member_functions.cpp): its script member functions - Released / Held (a button,
    // or buttons=), GetSpazzFactor, GetSpin / GetActualSpin / ResetSpin, the trick arrays (SetQueueTricks,
    // SetManualTricks, SetExtraGrindTricks, SetExtraTricks, KillExtraTricks, ClearTricksFrom), the queue
    // (ClearTrickQueue, DoNextManualTrick, ClearManualTrick, ClearExtraGrindTrick), the trick mappings, the event
    // buffer (ClearEventBuffer, RestoreEvents, UseGrindEvents, 0x070E934D), mashing (BashOn / BashOff, the quick
    // getup), the trick display (SetTrickName, SetTrickScore, display), ClearPanel_Landed / ClearPanel_Bailed.
    // 1 / 0 for true / false, 2 for a name it doesn't know.
    int invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script) override;

    // --- member functions reached through their records (the table at 0x00683148) ---
    // 0x00522280 (Pressed): whether the unnamed button was pressed within dur= (15) ms (0x0051F6B0).
    int squeezed(script::Struct* params, script::Script* script);
    // 0x005222F0 (get_current_bail_endpose): current_bail_endpose (the end pose, or none) added to the script's
    // params. True.
    int get_current_bail_endpose(script::Struct* params, script::Script* script) const;

    // The fields other code reads and sets.
    [[nodiscard]] modules::PointTally* get_score() const { return score_; }
    void set_score(modules::PointTally* value) { score_ = value; }
    PadInputModule*& input() { return input_; }
    [[nodiscard]] PadInputModule* input() const { return input_; }
    [[nodiscard]] skater::SkaterPhysicsModule* core_physics() const { return core_physics_; }
    [[nodiscard]] RiderSpinAndFlip* flip_rotate() const { return flip_rotate_; }
    [[nodiscard]] RiderPoseState* skater_state() const { return skater_state_; }
    [[nodiscard]] const std::array<TrickEvent, kEvents>& get_events() const { return events_; }
    std::array<TrickEvent, kEvents>& get_events() { return events_; }
    [[nodiscard]] uint16_t event_count() const { return event_count_; }
    [[nodiscard]] uint16_t event_head() const { return event_head_; }
    [[nodiscard]] int ignored_count() const { return ignored_count_; }
    [[nodiscard]] const std::array<uint32_t, 2>& ignored() const { return ignored_; }
    void set_starting_special(bool value) { starting_special_ = value; }
    // The trick mappings' value for a trick slot (0: none).
    [[nodiscard]] uint32_t mapped_slot(uint32_t slot) const;
    [[nodiscard]] const std::array<char, kTrickNameBytes>& trick_name() const { return trick_name_; }
    float& spin_total() { return spin_total_; }
    [[nodiscard]] float spin_total() const { return spin_total_; }
    [[nodiscard]] bool bailed() const { return bailed_; }
    void set_bailed(bool value) { bailed_ = value; }
    [[nodiscard]] bool bailed_panel() const { return bailed_panel_; }
    [[nodiscard]] bool trick_objects_on() const { return trick_objects_on_; }
    [[nodiscard]] const HitClusterLog& trick_objects() const { return trick_objects_; }

private:
    // invoke_method_by_name's longer member functions (trick_member_functions.cpp): what it returns for them.
    int clear_panel_landed();
    int restore_events(script::Struct* params);
    int clear_events_of(script::Struct* params);
    int replace_bindings(script::Struct* params);
    int clear_panel_bailed();
    int held(script::Struct* params);
    int display_trick(script::Struct* params);
    uint32_t display_flags(script::Struct* params);
    void score_displayed_trick(modules::PointTally* score, uint32_t flags);

    int busy_{};                                // +0x18 (counted up and down round a trick's script)
    modules::PointTally* score_{nullptr};       // +0x1C the skater's score (set by the skater)
    PadInputModule* input_{nullptr};            // +0x20 (its disabled_ / net_disabled_: no tricks)
    RiderTeeterMoves* balance_trick_{nullptr};  // +0x24
    skater::SkaterPhysicsModule* core_physics_{nullptr}; // +0x28 (+0x2E8: a rate, the trick windows' stretch below 1)
    RiderSpinAndFlip* flip_rotate_{nullptr};             // +0x2C
    RiderPoseState* skater_state_{nullptr};              // +0x30
    AttributeTracker* stats_manager_{nullptr};           // +0x34
    std::array<TrickEvent, kEvents> events_{};              // +0x38
    uint16_t event_count_{};                    // +0x998
    uint16_t event_head_{};                     // +0x99A
    std::array<uint32_t, 3> button_map_{};                  // +0x99C what the generic button names stand for
    std::array<float, kButtons> held_off_until_{};          // +0x9A8
    std::array<bool, kButtons> btn_down_{};                 // +0xA00
    std::array<uint8_t, 2> pada16_{};
    int ignored_count_{};     // +0xA18
    std::array<uint32_t, 2> ignored_{};   // +0xA1C
    bool starting_special_{}; // +0xA24 the trick being started is special
    std::array<uint8_t, 3> pada25_{};
    gsl::owner<script::Struct*> trick_lists_{nullptr}; // +0xA28
    int queue_first_{};           // +0xA2C
    int queue_last_{};            // +0xA30
    std::array<QueuedTrick, kQueueSize> queue_{};    // +0xA34
    int extra_list_count_{};      // +0x1204
    std::array<uint32_t, kTrickArrayCount> extra_lists_{};  // +0x1208
    uint32_t manual_list_{};      // +0x1230
    uint32_t list_used_{};        // +0x1234
    PendingTrick manual_{};       // +0x1238 SetManualTricks' arrays and the manual waiting to start
    PendingTrick grind_{};        // +0x1280 SetExtraGrindTricks' arrays and the grind waiting to start
    ExtraTricks extra_{};         // +0x12C8 SetExtraTricks
    bool bashing_{};              // +0x1330 BashOn
    std::array<char, kTrickNameBytes> trick_name_{};     // +0x1331 the trick displayed (SetTrickName)
    int trick_score_{};           // +0x1364 SetTrickScore
    std::array<char, kDeferredNameBytes> deferred_name_{};  // +0x1368 a deferred trick's name
    int deferred_score_{};        // +0x139C
    uint32_t deferred_flags_{};   // +0x13A0
    float spin_total_{};          // +0x13A4 the trick's rotation (degrees)
    bool bailed_{};               // +0x13A8 the skater bailed (the run ends: horse)
    bool bailed_panel_{};         // +0x13A9
    std::array<uint8_t, 2> pad13aa_{};
    int trick_count_{};       // +0x13AC tricks in the combo
    bool trick_objects_on_{}; // +0x13B0
    std::array<uint8_t, 3> pad13b1_{};
    HitClusterLog trick_objects_; // +0x13B4 the trick objects hit
    bool quick_getup_done_{};     // +0x1BB8
    std::array<uint8_t, 3> pad1bb9_{};
    uint32_t bail_endpose_{}; // +0x1BBC current_bail_endpose
};

// 0x0051EA40: whether `button` is one of the d-pad's eight directions (Up, Down,
// Left, Right and the diagonals).
bool is_direction(uint32_t button);

// 0x00523350 (the C function DoNextTrick): the trick component's DoNextTrick with ScriptToRunFirst, Params and a
// copy of TrickParams. True.
bool cfunc_do_next_trick(script::Struct* params, script::Context context);

} // namespace objects

namespace objects {
// The script member table's records (their code is filled in by game/commands/member_function_code.cpp).
std::array<script::MemberFunctionEntry, 4>& trick_component_member_functions();
} // namespace objects
