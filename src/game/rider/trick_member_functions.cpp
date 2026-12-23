// The Trick component's script member functions (GameObjects::MoveExecutor::invoke_method_by_name, 0x00523560, vtable
// +0x30): see trick_component.h.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <gsl/assert>

#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "game/world/trick_objects.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/pad_input/input_hub.h"
#include "game/rider/rider.h"
#include "game/rider/thaw_bmx.h"
#include "game/rider/trick_component.h"
#include "engine/sys/stopwatch.h"
#include "game/goals/goal_manager.h"
#include "game/skate/point_tally.h"
#include "game/rider/balance_trick.h"
#include "game/rider/core_physics.h"
#include "game/rider/gap_entry.h"
#include "game/rider/stats_manager.h"
#include "game/rider/skater_state.h"
#include "base/core/checked_index.h"

namespace objects {

namespace {
constexpr unsigned kByteMask = 0xFF;
constexpr int kDefaultRestoreDuration = 200;     // milliseconds
constexpr uint32_t kUsedByOtherMask = 8;
constexpr int kEventRing = 100;
constexpr float kTrickMapKind = 13.0F;
constexpr int kTrickListSlots = 8;
constexpr uint32_t kTrickNoDegrade = 0x40;       // the score's flag: the trick does not wear off


// Member function names.
constexpr uint32_t kReleased = 0x04BA9EE9, kGetSpazzFactor = 0x00271B04, kUseEventsX = 0x070E934D,
                   kClearPanelLanded = 0x11CA5C42, kClearQuickGetup = 0x190B85BC, kGetActualSpin = 0x1CA450FB,
                   kSetManualTricks = 0x1FCF080A, kBashOff = 0x290F6010, kPassToTrickObjects = 0x36B2BE57,
                   kNoQuickGetup = 0x444C0E5A, kSetTrickName = 0x4B2EE2BC, kGetSpin = 0x4BA7719F,
                   kClearTrickQueue = 0x54C33B20, kRestoreEvents = 0x54D43789, kSetExtraGrindTricks = 0x6BA35AB4,
                   kFunction72c926cA = 0x72C926CA, kSetExtraTricks = 0x7627DC71, kDoNextManualTrick = 0x788F9A4E,
                   kClearEventBuffer = 0x86928082, kClearManualTrick = 0x8E3D3BEC, kClearExtraGrindTrick = 0xAB6B8DD9,
                   kReplaceBindings = 0xABFF7889, kSetTrickSlot = 0xB42A1230, kClearPanelBailed = 0xB8045433,
                   kClearTricksFrom = 0xCB30572D, kSetTrickScore = 0xCB3A8FD2, kUseGrindEvents = 0xD4099D35,
                   kKillExtraTricks = 0xD5813251, kBashOn = 0xD872002D, kSetQueueTricks = 0xD8C79BB0,
                   kFunctionDe98dE7a = 0xDE98DE7A, kResetSpin = 0xE50D471E, kHeld = 0xEDA2772E, kDisplay = 0xF32E8D5C;
// Parameter and other names.
constexpr uint32_t kSpazzFactor = 0x679B2500, kX = 0x7323E97C, kSpinCountSlop = 0x50C5CC2F, kSkaterId = 0x5B24FAAA,
                   kSkaterExitCombo = 0x4B3CE1FE, kSkaterGap = 0x11B4C67F, kSkaterLanded = 0xC98BA111,
                   kSkaterBailed = 0x6045A960, kSkaterTrickDisplayed = 0x11D8BC9E, kSpin = 0xEDF5DB70,
                   kSpecial = 0xB394C01C, kDuration = 0x79A07F3F, kUsedBy = 0x9694FC41, kRegular = 0xB58EFC2B,
                   kExtra = 0xB2C0F29A, kManual = 0xEF24413B, kUsedByEc066b6a = 0xEC066B6A, kButtonsName = 0xBCA37A49,
                   kOlderThan = 0xCDCFEE8A, kSlot = 0x53F1DF98, kTrick = 0x270F56E1, kNoQueue = 0x9E22D268,
                   kDeferred = 0x5C9B1765, kAddSpin = 0x83CB0082, kBlockspin = 0xC2150BB0, kNoDegrade = 0x3C24AC46,
                   kNoSpecial = 0x559BE3ED, kCat = 0x61A1BC57, kNatas = 0x7A57EB44, kNoMult = 0x62F7C401,
                   kNoSwitch = 0xFC6944A8;
// NOT ORIGINAL (round T3TUT3) - a ported level's member (PortedSetSlotTrick below).
constexpr uint32_t kPortedSetSlotTrick = 0xC63993B8; // "PortedSetSlotTrick"

constexpr float kFullTurn = 360.0F; // 0x00645EA8
constexpr float kHalfTurn = 180.0F; // 0x0064B278
constexpr float kSpinMargin = 0.1F; // 0x00645D74 (0.100000001f)

// The fields (see trick_queue.cpp).
constexpr uint32_t kScore = 0x1C, kBalanceTrick = 0x24, kCorePhysics = 0x28, kComponent34 = 0x34;
constexpr uint32_t kIsSpecial = 0xA24, kTrickBindingsSlot = 0xA28, kQueueHead = 0xA2C, kQueueTail = 0xA30;
constexpr uint32_t kQueueCount = 0x1204, kQueueArrays = 0x1208, kQueueSpecial = 0x1230, kEventsUse = 0x1234;
constexpr uint32_t kManualCount = 0x1238, kManualArrays = 0x123C, kManualSpecial = 0x1264;
constexpr uint32_t kGrindCount = 0x1280, kGrindArrays = 0x1284, kGrindSpecial = 0x12AC;
constexpr uint32_t kExtraOn = 0x12C8, kBashing = 0x1330;
constexpr uint32_t kDeferredScore = 0x139C, kDeferredFlags = 0x13A0;
constexpr uint32_t kBailed = 0x13A8, kBailedPanel = 0x13A9, kTrickCount = 0x13AC, kTrickObjectsOn = 0x13B0,
                   kTrickObjects = 0x13B4, kQuickGetupDone = 0x1BB8;

// strcpy (inline in the original: no length limit).
void copy_text(std::span<char> to, const char* from)
{
    size_t at = 0;
    for (const char character : std::string_view(from)) {
        core::at(to, at++) = character;
    }
    core::at(to, at) = '\0';
}
// The original's _ftol (0x006236FC): truncated toward zero.
int truncate(double value) { return static_cast<int>(static_cast<int64_t>(value)); }

// The rest of the component (0x0051EA90-0x00521B8F) and its neighbours, not rewritten here.
bool is_pad_held(MoveExecutor* self, uint32_t button) { return self->is_key_held(button); }
bool is_switch(MoveExecutor* self) { return (self->core_physics()->is_sides_swapped() & kByteMask) != 0; }
// The score component (+0x1C): the trick's points (0x00563990), the spin's (0x00563F30).
void score_trick(MoveExecutor* self, const char* name, int score, uint32_t flags)
{
    self->get_score()->fire_off(name, {.score = score, .flags = flags});
}
void score_spin(MoveExecutor* self, int degrees) { self->get_score()->change_spin_degrees(degrees); }

// The trick names of unnamed name components (SetQueueTricks and the others): into `arrays`, counted at `count`.
void collect_names(script::Struct* params, int& count, std::span<uint32_t> arrays)
{
    count = 0;
    for (script::Component* component = params->step_to_entry(nullptr); component;
         component = params->step_to_entry(component)) {
        if (component->name == 0 && value_kind(*component) == script::QbValueKind::kName) {
            core::at(arrays, count++) = component->value.word();
        }
    }
}

// The combo the score holds (its +0x14 times its +0x60) handed to SkaterExitCombo listeners with the object's id.
void exit_combo(MoveExecutor* self)
{
    const modules::PointTally* score = self->get_score();
    if (truncate(static_cast<double>(score->pot()) * score->multiplier()) == 0) {
        return;
    }
    gsl::owner<script::Struct*> params = script::spawn_param_bag();
    if (params) {
        params = new (params) script::Struct;
    }
    Expects(params != nullptr);
    params->put_name_key(checksums::Name{kSkaterId}, self->entity()->ident());
    self->entity()->announce(kSkaterExitCombo, params, 0.0F);
    if (params) {
        params->get_clear();
        script::delete_struct(params);
    }
}

// Whether the spin (in degrees, unsigned) is a whole turn - 360 on a rail or in the score's special case, else 180 -
// less the skater's spin_count_slop, with 0.1 to spare.
bool spin_counts(MoveExecutor* self, bool full_turn)
{
    const float spin = std::fabs(self->spin_total());
    const double slop = read_tuning_float(checksums::Name{kSpinCountSlop}, 1, static_cast<GameEntity*>(self->entity()));
    const double threshold = (static_cast<double>(full_turn ? kFullTurn : kHalfTurn) - slop) + kSpinMargin;
    return threshold <= spin;
}

// Whether the score shows the trick named (its 0x00561640 against the name's checksum, taken first).
bool same_trick_shown(MoveExecutor* self, void* score)
{
    const uint32_t name = checksums::hash_from_text(&core::at(self->trick_name(), 0));
    return static_cast<modules::PointTally*>(score)->fetch_newest_trick_key() == name;
}

} // namespace

// 0x00523560
int MoveExecutor::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script)
{
    switch (name) {
    case kReleased: {
        uint32_t button = 0;
        params->read_hash_value(0U, &button, 0);
        if (button == 0U) {
            return 0;
        }
        return is_pad_held(this, button) ? 0 : 1;
    }
    case kGetSpazzFactor:
        script->args()->put_int(checksums::Name{kSpazzFactor}, truncate(count_triangle_bashes()));
        return 1;
    case kUseEventsX:
        // Every event of the button x marked used (+0x14), in the buffer's order.
        for (int i = 0; std::cmp_less(i, event_count_); ++i) {
            TrickEvent* event = &core::at(events_, i);
            if (event->button == kX) {
                event->flags = 1;
            }
        }
        return 1;
    case kClearPanelLanded:
        return clear_panel_landed();
    case kClearQuickGetup:
        quick_getup_done_ = false;
        return 1;
    case kGetActualSpin:
        script->args()->push_float(checksums::Name{kSpin}, static_cast<float>(truncate(std::fabs(spin_total_))));
        return 1;
    case kSetManualTricks:
        collect_names(params, manual_.count_, manual_.arrays_);
        manual_.special_ = 0;
        params->read_hash_value(kSpecial, &manual_.special_, 0);
        return 1;
    case kBashOff:
        bashing_ = false;
        return 1;
    case kPassToTrickObjects: {
        uint32_t value = 0;
        params->read_hash_value(0U, &value, 1);
        if (trick_objects_on_) {
            trick_objects_.append_one(value);
        }
        return 1;
    }
    case kNoQuickGetup:
        quick_getup_done_ = true;
        return 1;
    case kSetTrickName: {
        const char* text = nullptr;
        params->fetch_text(0U, &text, 0);
        if (text) {
            copy_text(trick_name_, text);
        } else {
            core::at(trick_name_, 0) = 0;
        }
        return 1;
    }
    case kGetSpin: {
        const float spin = spin_total_;
        const double slop = read_tuning_float(checksums::Name{kSpinCountSlop}, 1, static_cast<GameEntity*>(entity()));
        const int turns = truncate(slop + std::fabs(spin)) / 180;
        script->args()->push_float(checksums::Name{kSpin}, static_cast<float>(turns * static_cast<double>(kHalfTurn)));
        return 1;
    }
    case kClearTrickQueue:
        queue_last_ = -1;
        queue_first_ = -1;
        return 1;
    case kRestoreEvents:
        return restore_events(params);
    case kSetExtraGrindTricks:
        collect_names(params, grind_.count_, grind_.arrays_);
        grind_.special_ = 0;
        params->read_hash_value(kSpecial, &grind_.special_, 0);
        return 1;
    case kFunction72c926cA:
        dump_event_buffer();
        return 1;
    case kSetExtraTricks:
        set_extra_tricks(params, script);
        return 1;
    case kDoNextManualTrick:
        do_next_manual_trick(params);
        return 1;
    case kClearEventBuffer:
        return clear_events_of(params);
    case kClearManualTrick:
        clear_block1238();
        return 1;
    case kClearExtraGrindTrick:
        clear_block1280();
        return 1;
    case kReplaceBindings:
        return replace_bindings(params);
    case kSetTrickSlot: {
        // slot= mapped to the created trick trick= (a pair: 13, the trick's index).
        uint32_t slot = 0;
        params->read_hash_value(kSlot, &slot, 0);
        uint32_t trick = 0;
        params->read_hash_value(kTrick, &trick, 0);
        trick_lists_->insert_pair(checksums::Name{slot}, {.x = kTrickMapKind, .y = static_cast<float>(static_cast<double>(trick))});
        return 1;
    }
    case kClearPanelBailed:
        return clear_panel_bailed();
    case kClearTricksFrom:
        for (script::Component* component = params->step_to_entry(nullptr); component;
             component = params->step_to_entry(component)) {
            if (component->name == 0 && value_kind(*component) == script::QbValueKind::kName) {
                remove_trick_list(component->value.word());
            }
        }
        return 1;
    case kSetTrickScore:
        params->fetch_int_value(0U, &trick_score_, 0);
        return 1;
    case kUseGrindEvents:
        list_used_ = kTrickListSlots;
        return 1;
    case kKillExtraTricks:
        extra_.on_ = false;
        return 1;
    case kBashOn:
        turn_bash_on();
        return 1;
    case kSetQueueTricks:
        collect_names(params, extra_list_count_, extra_lists_);
        if (extra_list_count_ == 1 && !script::fetch_list(core::at(extra_lists_, 0))) {
            core::at(extra_lists_, 0) = kNoQueue;
        }
        manual_list_ = 0;
        params->read_hash_value(kSpecial, &manual_list_, 0);
        return 1;
    case kFunctionDe98dE7a:
        queue_all_done_tricks();
        return 1;
    case kResetSpin:
        spin_total_ = 0.0F;
        return 1;
    case kHeld:
        return held(params);
    case kDisplay:
        return display_trick(params);
    default:
        if (name == kPortedSetSlotTrick) {
            // NOT ORIGINAL (round T3TUT3) - PortedSetSlotTrick Slot=<slot> Trick=<trick>: THPS3's SetSlotTrick (its
            // skater member 0x004AEAE0, the case at 0x004B0D19): the slot's trick in the skater's trick mappings is the
            // trick structure named - a global's name, as the mappings hold every trick (mapped_slot) - until they are
            // rebuilt (UpdateTrickMappings, from the profile). THUG2's SetSlotTrick maps a slot to a created trick's
            // index instead (kSetTrickSlot above); the THPS3 converter writes this member for THPS3's statement
            // (protricks.qb Remap_Trickslot - the tutorials' special trick).
            uint32_t slot = 0;
            params->read_hash_value(kSlot, &slot, 0);
            uint32_t trick = 0;
            params->read_hash_value(kTrick, &trick, 0);
            if (slot != 0U && trick != 0U) {
                trick_lists_->put_name_key(checksums::Name{slot}, trick);
            }
            return 1;
        }
        return 2;
    }
}

// ClearPanel_Landed: the deferred trick scored (its spin when a whole turn), the goals checked, the combo ended, the gaps paid out, the score landed; the balance trick's best times kept.
int MoveExecutor::clear_panel_landed()
{
    modules::PointTally* score = score_;
    if (entity()->is_local_skater() != 0U) {
        char* deferred = &core::at(deferred_name_, 0);
        if (*deferred != '\0') {
            const bool on_rail = core_physics_->landed_from_air_vert() != 0;
            if (spin_counts(this, on_rail)) {
                score_trick(this, deferred, deferred_score_, deferred_flags_);
                score_spin(this, truncate(spin_total_));
            }
            *deferred = 0;
        }
        goals::get_objective_board()->check_trick_goals(); // the goal manager
        exit_combo(this);
        static_cast<void>(entity()->fetch_module(kSkaterGap)); // (its only use was ECX of the call below)
        pay_out_queued_gaps();
        score->land();
        spin_total_ = 0.0F;
        skater_state_->set_in_trick_move(0U);
        stats_manager_->announce_met_goals();
    }
    entity()->announce(kSkaterLanded, nullptr, 0.0F);
    if (bailed_) {
        bailed_panel_ = true;
    }
    trick_count_ = 0;
    balance_trick_->keep_best_times();
    balance_trick_->get_reset();
    core_physics_->set_special_friction_index(0);
    return 1;
}

// RestoreEvents.
int MoveExecutor::restore_events(script::Struct* params)
{
    // The events used by UsedBy= (regular / extra / manual / 0xEC066B6A) within duration= (200) ms made
    // usable again.
    int duration = kDefaultRestoreDuration;
    params->fetch_int_value(kDuration, &duration, 0);
    uint32_t used_by = 0;
    params->read_hash_value(kUsedBy, &used_by, 0);
    uint32_t mask = 0;
    switch (used_by) {
    case kRegular:
        mask = 1;
        break;
    case kExtra:
        mask = 2;
        break;
    case kManual:
        mask = 4;
        break;
    case kUsedByEc066b6a:
        mask = kUsedByOtherMask;
        break;
    default:
        break;
    }
    int index = event_head_;
    for (int i = 0; std::cmp_less(i, event_count_); ++i) {
        TrickEvent* event = &core::at(events_, index);
        if (frame_clock::get_time() - event->time >= static_cast<uint32_t>(duration)) {
            break;
        }
        if ((event->flags & mask) != 0U) {
            event->flags &= ~mask;
        }
        if (--index < 0) {
            index += kEventRing;
        }
    }
    return 1;
}

// ClearEventBuffer.
int MoveExecutor::clear_events_of(script::Struct* params)
{
    // buttons= with OlderThan=: each button's events (0x0051F610); else the whole buffer (0x0051EB00).
    script::Array* buttons = nullptr;
    if (params->fetch_list(kButtonsName, &buttons, 0)) {
        int older_than = 0;
        params->fetch_int_value(kOlderThan, &older_than, 0);
        const int count = static_cast<int>(buttons->extent());
        for (int i = 0; i < count; ++i) {
            expire_button(checksums::Name{buttons->fetch_part(i)}, static_cast<uint32_t>(older_than));
        }
        return 1;
    }
    clear_event_buffer();
    return 1;
}

// ReplaceBindings (0xABFF7889).
int MoveExecutor::replace_bindings(script::Struct* params)
{
    // The trick mappings replaced by the global structure the first (unnamed name) component names.
    const script::Component* component = params->step_to_entry(nullptr);
    if (!component || component->name != 0 || value_kind(*component) != script::QbValueKind::kName) {
        return 1;
    }
    script::Struct* mappings = script::read_sub_struct(component->value.word());
    if (!mappings) {
        return 1;
    }
    trick_lists_->get_clear();
    trick_lists_->append_structure_if_any(mappings);
    return 1;
}

// ClearPanel_Bailed: the combo ended, the bail scored, the trick objects, balance trick, gaps and stats reset.
int MoveExecutor::clear_panel_bailed()
{
    if (entity()->is_local_skater() != 0U) {
        exit_combo(this);
        score_->get_bail(false);
    }
    entity()->announce(kSkaterBailed, nullptr, 0.0F);
    bailed_ = true;
    bailed_panel_ = true;
    trick_objects_on_ = false;
    HitClusterLog& list = trick_objects_;
    list.get_clear();
    trick_count_ = 0;
    balance_trick_->get_reset();
    core_physics_->end_skitch();
    spin_total_ = 0.0F;
    core_physics_->set_special_friction_index(0);
    list.get_clear();
    static_cast<void>(entity()->fetch_module(kSkaterGap)); // (its only use was ECX of the call below)
    discard_queued_gaps();
    stats_manager_->get_reset();
    return 1;
}

// Held.
int MoveExecutor::held(script::Struct* params)
{
    // buttons=: whether any is held; else the unnamed button's state (0x0051ECF0).
    script::Array* buttons = nullptr;
    if (params->fetch_list(kButtonsName, &buttons, 0)) {
        const int count = static_cast<int>(buttons->extent());
        for (int i = 0; i < count; ++i) {
            // NOT ORIGINAL - THAW's BMX (the feature on, on the bike): THAW's stick directions too (its trick
            // lists' buttons=[rightright, RightUpRight, RightDownRight]). Original behaviour: THUG2's only.
            if (skater::thaw_bmx::is_switched_on()) {
                const int held = skater::thaw_bmx::trick_stick_held(this, buttons->fetch_part(i));
                if (held >= 0) {
                    if (held != 0) {
                        return 1;
                    }
                    continue;
                }
            }
            if (core::at(btn_down_, pad_input::glyph_for_button_tag(buttons->fetch_part(i)))) {
                return 1;
            }
        }
        return 0;
    }
    uint32_t button = 0;
    params->read_hash_value(0U, &button, 0);
    if (button == 0U) {
        return 0;
    }
    return is_pad_held(this, button) ? 1 : 0;
}

// display.
int MoveExecutor::display_trick(script::Struct* params)
{
    // The trick displayed (SetTrickName's): deferred (until ClearPanel_Landed) with Deferred; AddSpin=: spin
    // added while the same trick shows; else scored (on a rail its score times the score's rail multiplier),
    // SkaterTrickDisplayed, its spin scored when it's a whole turn (always off a rail).
    modules::PointTally* score = score_;
    int add_spin = 0;
    if (params->has_bare_flag(kDeferred)) {
        copy_text(deferred_name_, trick_name_.data());
        deferred_score_ = trick_score_;
        if (is_switch(this)) {
            deferred_flags_ |= 4;
        }
    } else if (params->fetch_int_value(kAddSpin, &add_spin, 0) && same_trick_shown(this, score)) {
        const double spin = static_cast<double>(add_spin) + spin_total_;
        spin_total_ = static_cast<float>(spin);
        if (entity()->is_local_skater() != 0U) {
            score->advance_turn(truncate(spin));
        }
    } else {
        const uint32_t flags = display_flags(params);
        if (entity()->is_local_skater() != 0U) {
            score_displayed_trick(score, flags);
        }
        if (params->has_bare_flag(kBlockspin)) {
            spin_total_ = 0.0F;
        }
        core::at(deferred_name_, 0) = 0;
    }
    if (core::at(trick_name_, 0) != '\0') {
        starting_special_ = false;
    }
    return 1;
}

// display's flags for the trick scored: Blockspin, NoDegrade, switch, special (NoSpecial ends the special start),
// Cat, Natas, NoMult, NoSwitch.
uint32_t MoveExecutor::display_flags(script::Struct* params)
{
    uint32_t flags = 0;
    if (params->has_bare_flag(kBlockspin)) {
        flags = 2;
    }
    if (params->has_bare_flag(kNoDegrade)) {
        flags |= kTrickNoDegrade;
    }
    if (is_switch(this)) {
        flags |= 4;
    }
    if (starting_special_) {
        if (params->has_bare_flag(kNoSpecial)) {
            starting_special_ = false;
        } else {
            flags |= modules::kTrickSpecial;
        }
    }
    if (params->has_bare_flag(kCat)) {
        flags |= modules::kTrickColour3;
    }
    if (params->has_bare_flag(kNatas)) {
        flags |= modules::kTrickSpinPlusOne;
    }
    if (params->has_bare_flag(kNoMult)) {
        flags |= modules::kTrickNoMultiplier;
    }
    if (params->has_bare_flag(kNoSwitch)) {
        flags |= modules::kTrickKindHigh;
    }
    return flags;
}

// display's trick scored by the local skater (on a rail its score times the score's rail multiplier):
// SkaterTrickDisplayed, its spin scored when it's a whole turn (always off a rail).
void MoveExecutor::score_displayed_trick(modules::PointTally* score, uint32_t flags)
{
    auto* core = core_physics_;
    if (core->state()->cur_phase() == 4) {
        const int trick_score = trick_score_;
        if (trick_score != 0) {
            const float multiplier = score->robot_factor();
            debug::printf("RAIL score %d * %2.3f = %d\n", trick_score, static_cast<double>(multiplier),
                          truncate(static_cast<double>(trick_score) * multiplier)); // "RAIL score %d * %2.3f = %d\n"
            trick_score_ = truncate(static_cast<double>(trick_score_) * multiplier);
        }
    }
    const char* trick_name = &core::at(trick_name_, 0);
    score_trick(this, trick_name, trick_score_, flags);
    if (*trick_name != '\0') {
        entity()->announce(kSkaterTrickDisplayed, nullptr, 0.0F);
        const bool special = core->state()->flag(PoseFlag::kVertAir).on != 0U;
        if ((!special && !static_cast<bool>(core->landed_from_air_vert())) || spin_counts(this, true)) {
            score_spin(this, truncate(spin_total_));
        }
    }
}

} // namespace objects
