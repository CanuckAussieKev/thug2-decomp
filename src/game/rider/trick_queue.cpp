// The Trick component's tricks, button buffer and trick object list (GameObjects::MoveExecutor): see trick_component.h. From
// the disassembly of 0x00521BA0-0x00524411 (0x005222F0 and 0x005232E0 aren't Ghidra functions).

#include "game/rider/career_physics.h"
#include "game/rider/trick_component.h"

#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <gsl/pointers>
#include <array>
#include <gsl/assert>

#include "base/core/checksums.h"
#include "base/maths/x87.h"
#include "base/core/dbg.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/control_pad.h"
#include "game/world/trick_objects.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "game/skate/profile_manager.h"
#include "game/rider/controls.h"
#include "game/rider/flip_and_rotate.h"
#include "game/rider/stats_manager.h"
#include "game/rider/thaw_bmx.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/stopwatch.h"
#include "game/goals/goal_manager.h"
#include "game/rider/balance_trick.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/entity.h"
#include "engine/objects/camera_lookaround.h"
#include "platform/crt.h"
#include "game/rider/skater_state.h"
#include "engine/objects/input_component.h"
#include "game/rider/core_physics.h"
#include "game/rider/physics_observer.h"
#include "game/skate/career_moves.h"
#include "game/skate/point_tally.h"
#include "engine/objects/rail_manager.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace objects {

using maths::X87;

namespace {
constexpr int kEventRing = 100;                  // events kept in the queue's ring
constexpr int kLastEventIndex = 99;
constexpr int kSpecialTrickSlots = 12;
constexpr int kDirections = 8;                   // the d-pad's eight directions
constexpr uint32_t kAllEventFlags = 0xFFFFFFFF;
constexpr int kDefaultSqueezeDuration = 15;
constexpr std::size_t kNameBytes = 100;
constexpr int kTriggerLookback = 5;              // a trigger counts if it was pressed this long ago (the window is negative)
constexpr int kTriggerKindHeld = 8;
constexpr float kBlendInRate = 2.0F;

constexpr uint32_t kTrick = 0x270F56E1;
constexpr uint32_t kAnimBlender = 0x7149B753;

// Script names.
constexpr uint32_t kAltTrigger = 0x68B74085, kDuration = 0x79A07F3F, kParams = 0x7031F10C, kScr = 0xA6D2D890,
                   kGrind = 0x255ED86F, kIsExtra = 0x7A16ACA0, kTrickSlot = 0xA92A2280, kScriptToRunFirst = 0x148FEE96,
                   kTrickIndex = 0xB4A39841, kCreateATrick = 0x2D90485D, kTricksDone = 0x94182A08,
                   kScripts = 0x22E168C1, kTemplate = 0x689FE07C, kPrefix = 0x6C4E7971, kTricks = 0x1E26FD3E,
                   kSpecial = 0xB394C01C, kIgnore = 0xF277291D, kBashPeriod = 0x6C83FDBF, kTriangle = 0x20689278,
                   kBashSpeedupFactor = 0xCED14273, kBashMaxPercentSpeedup = 0xD24ABFA3, kTantrumOff = 0x1FE009C7,
                   kBailQuickGetup = 0x2D1335EE, kRunOutQuick = 0xDA3A5A4D, kRunOut = 0xA4B7A992,
                   kTrickParams = 0x31261D2F, kTrickMapping = 0xD544AA2D, kCurrentBailEndpose = 0xA3B7CFC2,
                   kNone = 0x806FFF30, kSkaterType = 0xBAF9B341;

// The fields (offsets into the component).
// The button buffer: 100 events of 0x18 bytes from +0x38 (+0 the time, +4 1 pressed / 2 released, +8 the button,
// +0x14 the masks of who used it); +0x998 their count, +0x99A the newest's index.
constexpr uint32_t kQueueHead = 0xA2C, kQueueTail = 0xA30;
constexpr uint32_t kManualArrayCount = 0x1238, kManualArrays = 0x123C, kManualSpecial = 0x1264;
constexpr uint32_t kManualArray = 0x126C, kManualIndex = 0x1270, kManualTime = 0x1274, kManualDuration = 0x1278,
                   kManualIsSpecial = 0x127C;
constexpr uint32_t kGrindArrayCount = 0x1280, kGrindArrays = 0x1284, kGrindSpecial = 0x12AC;
constexpr uint32_t kGrindPending = 0x12B0, kGrindArray = 0x12B4, kGrindIndex = 0x12B8, kGrindTime = 0x12BC,
                   kGrindDuration = 0x12C0, kGrindIsSpecial = 0x12C4;
constexpr uint32_t kExtraOn = 0x12C8, kExtraForever = 0x12C9, kExtraDuration = 0x12CC, kExtraStart = 0x12D0;
constexpr uint32_t kExtraArrayCount = 0x12D4, kExtraArrays = 0x12D8, kExtraMasks = 0x1300, kExtraSpecial = 0x1328,
                   kExtraSpecialMask = 0x132C;
constexpr uint32_t kFlag13a8 = 0x13A8, kFlag13a9 = 0x13A9;

constexpr float kFrameMs = 16.66666603088379F; // 0x006460DC
constexpr float kPercent = 0.01F;              // 0x0064544C (0.0099999998f)
constexpr double kMashedFastEnough = 1.5;      // 0x0064C578

// The rest of the component (trick_component.cpp), under the names this code uses.
bool trick_has_script(MoveExecutor* self, script::Struct* trick) { return self->is_trick_entry(trick); }
bool trigger_done(MoveExecutor* self, script::Struct* trigger, uint32_t kind, int ignore, bool option,
                  script::Struct* trick = nullptr)
{
    return self->check_trigger(trigger, {.mark_flags_ = kind, .mask = static_cast<uint32_t>(ignore)}, option, trick);
}
// (trick_named: `ignore` is the trick name to compare - the original kept the text's pointer in a word)
bool matches_ignore(MoveExecutor* self, script::Struct* trick, const char* ignore)
{
    return self->trick_named(trick, ignore);
}
void set_button(MoveExecutor* self, int button, bool pressed) { self->update_button(button, pressed); }
void check_manual_tricks(MoveExecutor* self, uint32_t array, int ignore, bool special)
{
    self->set_pending_trick({.list = array, .mask = static_cast<uint32_t>(ignore)}, special);
}
bool pressed_within(MoveExecutor* self, uint32_t button, int ms, int ignore)
{
    return self->find_press(checksums::Name{button}, {.ms = static_cast<uint32_t>(ms), .mask = static_cast<uint32_t>(ignore)});
}

// SkaterFlipAndRotate's do_after_anim (before a trick's script starts).
void prepare_flip_and_rotate(MoveExecutor* self) { self->flip_rotate()->do_after_anim(); }
// The state component told a trick started.
void trick_started(MoveExecutor* self) { self->skater_state()->set_in_trick_move(1U); }

script::Script* object_script(MoveExecutor* self) { return self->entity()->own_script(); }

// A new structure, as the original's inlined `new CStruct` (from the structure pool; null if that fails).
gsl::owner<script::Struct*> new_struct_copy(script::Struct* source)
{
    gsl::owner<script::Struct*> structure = script::spawn_param_bag();
    return structure ? structure->init_copy(source) : nullptr;
}

// The goal manager told a mapped trick is about to start (0x005591B0 / 0x0055E790).
void tell_goal_manager(script::Struct* trick) { goals::get_objective_board()->trick_landed(trick); }

// A trick's mapped structure: its trickSlot's checksum in the trick mappings, as a global structure (null if any
// step finds nothing).
script::Struct* mapped_trick(MoveExecutor* self, script::Struct* trick)
{
    uint32_t slot = 0;
    trick->read_hash_value(kTrickSlot, &slot, 0);
    if (slot == 0U) {
        return nullptr;
    }
    const uint32_t mapped = self->mapped_slot(slot);
    if (mapped == 0U) {
        return nullptr;
    }
    return script::read_sub_struct(mapped);
}

// The button buffer from the newest event back, while `period` ms hasn't passed: `visit(event)` for each.
template <typename Visit>
void for_recent_events(MoveExecutor* self, uint32_t period, Visit visit)
{
    int index = self->event_head();
    for (int i = 0; std::cmp_less(i, self->event_count()); ++i) {
        TrickEvent* event = &core::at(self->get_events(), index);
        if (frame_clock::get_time() - event->time >= period) {
            break;
        }
        visit(event);
        if (--index < 0) {
            index += kEventRing;
        }
    }
}

} // namespace

// The trick mappings' value for a trick slot.
uint32_t MoveExecutor::mapped_slot(uint32_t slot) const
{
    uint32_t mapped = 0;
    trick_lists_->read_hash_value(slot, &mapped, 0);
    return mapped;
}

// 0x00523490
gsl::owner<ObjectModule*> MoveExecutor::fabricate() { return new MoveExecutor; }

// 0x00522390
// (the trick objects' log made first by its constructor)
MoveExecutor::MoveExecutor()
{
    set_kind_tag(kTrick);
    get_reset();
}

// 0x005234F0 (0x005243F0 the deleting one)
MoveExecutor::~MoveExecutor()
{
    if (trick_lists_) {
        free_struct(trick_lists_);
    }
}

// 0x00522410
void MoveExecutor::apply_trick_bindings(RiderIdentity* profile)
{
    gsl::owner<script::Struct*>& mappings = trick_lists_;
    if (!mappings) {
        mappings = script::new_struct();
    }
    mappings->get_clear();
    for (int i = 0; i < kSpecialTrickSlots; ++i) {
        RiderIdentity::SpecialTrick special;
        profile->get_special_trick(&special, i);
        if (!special.is_vacant()) {
            mappings->add_component_of_type(special.keys(), special.flag() ? script::QbValueKind::kInteger : script::QbValueKind::kName,
                                            special.trick());
        }
    }
    mappings->append_structure_if_any(profile->fetch_details_params(kTrickMapping));
}

// 0x00521E50
void MoveExecutor::update_buttons()
{
    const uint32_t mask = input_->events();
    auto bit = [mask](int bit_index) { return ((mask >> bit_index) & 1) != 0; };
    const int direction = d_pad_direction(static_cast<uint8_t>(bit(6)), static_cast<uint8_t>(bit(7)),
                                          static_cast<uint8_t>(bit(5)), static_cast<uint8_t>(bit(4)));
    for (int i = 1; i <= kDirections; ++i) {
        set_button(this, i, direction == i);
    }
    struct ButtonBit {
        int button;
        int bit;
    };
    static const auto kButtonBits = std::to_array<ButtonBit>({{.button = 9, .bit = 9},      {.button = 0xA, .bit = 0xB},  {.button = 0xC, .bit = 8},     {.button = 0xB, .bit = 0xA},   {.button = 0xD, .bit = 0xC},   {.button = 0xE, .bit = 0xE},  {.button = 0xF, .bit = 0x10},
                       {.button = 0x10, .bit = 0xD}, {.button = 0x11, .bit = 0xF}, {.button = 0x12, .bit = 0x11}, {.button = 0x13, .bit = 0x16}, {.button = 0x14, .bit = 0x17}, {.button = 0x15, .bit = 0x18}});
    for (const auto& button_bit : kButtonBits) {
        set_button(this, button_bit.button, bit(button_bit.bit));
    }
    // NOT ORIGINAL - THAW's BMX (the feature on): THAW's stick directions as events while the skater rides the bike
    // (THAW 0x471D20's 16 more buttons - game/rider/thaw_bmx.h). Original behaviour: none.
    if (skater::thaw_bmx::is_switched_on()) {
        skater::thaw_bmx::update_trick_sticks(this);
    }
}

// 0x00522030
X87 MoveExecutor::get_bash_speed()
{
    auto period = static_cast<uint32_t>(skater::career_physics::fetch_int(kBashPeriod));
    int mashes = 0;
    for_recent_events(this, period, [&](TrickEvent* event) {
        const int kind = event->type;
        // (NOT ORIGINAL, round PHYSDIFF: Triangle's too in a career whose game counted every press -
        // career_physics.h kBashCountsEveryPress.)
        if ((kind == 1 || kind == 2) &&
            (event->button != kTriangle || skater::career_physics::differs(skater::career_physics::EngineDifference::kBashCountsEveryPress))) {
            ++mashes;
            event->flags = kAllEventFlags;
        }
    });
    auto speed = static_cast<float>(X87(skater::career_physics::fetch_float(kBashSpeedupFactor)) * mashes);
    const X87 most = X87(skater::career_physics::fetch_float(kBashMaxPercentSpeedup)) * kPercent;
    return (speed > most ? most : speed) + 1.0F;
}

// 0x00522170
X87 MoveExecutor::count_triangle_bashes()
{
    auto period = static_cast<uint32_t>(skater::career_physics::fetch_int(kBashPeriod));
    int mashes = 0;
    for_recent_events(this, period, [&](TrickEvent* event) {
        const int kind = event->type;
        if ((kind == 1 || kind == 2) && event->button == kTriangle) {
            ++mashes;
            event->flags = kAllEventFlags;
        }
    });
    return mashes;
}

// 0x00522280
int MoveExecutor::squeezed(script::Struct* params, script::Script* /*script*/)
{
    uint32_t button = 0;
    int duration = kDefaultSqueezeDuration;
    params->read_hash_value(0U, &button, 0);
    params->fetch_int_value("dur", &duration, 0);
    if (button == 0U) {
        return 0;
    }
    return pressed_within(this, button, duration, -1) ? 1 : 0;
}

// 0x005222F0
int MoveExecutor::get_current_bail_endpose(script::Struct* /*params*/, script::Script* script) const
{
    const uint32_t endpose = bail_endpose_;
    script->args()->put_name_key(checksums::Name{kCurrentBailEndpose}, (endpose != 0U) ? endpose : kNone);
    return 1;
}

// 0x00522340
void MoveExecutor::count_trick()
{
    if (++trick_count_ > 3) {
        entity()->announce(kTricksDone, nullptr, 0.0F);
    }
}

// 0x00522370
void MoveExecutor::pass_to_trick_objects(uint32_t value)
{
    if (trick_objects_on_) {
        trick_objects_.append_one(value);
    }
}

// 0x005232A0
void MoveExecutor::set_trick_objects(bool on)
{
    trick_objects_on_ = on;
    HitClusterLog& list = trick_objects_;
    if (!on) {
        list.get_clear();
        return;
    }
    list.append_one(core_physics_->floor_feeler().hit().object_checksum_);
}

// 0x005232E0
void MoveExecutor::reset_trick_objects()
{
    trick_count_ = 0;
    bailed_panel_ = false;
    bailed_ = false;
    trick_objects_on_ = false;
    HitClusterLog& list = trick_objects_;
    list.get_clear();
    list.get_clear();
}

// 0x00523310
uint32_t MoveExecutor::end_trick_objects(std::span<uint32_t> out, uint32_t max_bytes)
{
    HitClusterLog& list = trick_objects_;
    const uint32_t result = list.copy_cluster_names(out, max_bytes);
    trick_objects_on_ = false;
    list.get_clear();
    return result;
}

// 0x00522520
bool MoveExecutor::try_trick(script::Struct* trick, uint32_t flag, script::Struct* extra_params)
{
    uint32_t script = 0;
    trick->read_hash_value(kScr, &script, 0);
    if (script == kGrind) {
        const GrindPoint* rail = core_physics_->rail_node();
        if (!rail || (rail->label() == 0U)) {
            return false;
        }
    }
    script::Struct* params = nullptr;
    if (trick->read_sub_struct(kParams, &params, 0) && !params->has_entry_named(kIsExtra)) {
        stats_manager_->total_of(script);
    }
    if (script == 0U) {
        return false;
    }
    ++busy_;
    manual_.pending_ = false;
    grind_.pending_ = false;
    list_used_ = 0;
    script::Struct* trick_params = nullptr;
    trick->read_sub_struct(kParams, &trick_params, 0);
    prepare_flip_and_rotate(this);
    Entity* object = entity();
    object->replace_script(script, trick_params);
    if (flag != 0U) {
        object->own_script()->args()->put_name_key(checksums::Name{0U}, flag);
    }
    object->own_script()->args()->append_structure_if_any(extra_params);
    script::host().tick_frame(object->own_script());
    trick_started(this);
    count_trick();
    --busy_;
    return true;
}

// 0x00522670
void MoveExecutor::do_next_trick(uint32_t first, TrickParams trick_params_in)
{
    auto* const params = trick_params_in.params;
    auto* const extra_params = trick_params_in.trick_params_;
    skater_state_->set_in_trick_move(0U);
    starting_special_ = false;
    int& head = queue_first_;
    int& tail = queue_last_;
    if (head == -1) {
        return;
    }
    uint32_t array = 0;
    uint32_t index = 0;
    for (;;) {
        const int entry = head;
        const QueuedTrick* queued = &core::at(queue_, entry);
        array = queued->list;
        index = static_cast<uint32_t>(queued->index);
        starting_special_ = queued->flag;
        if (entry != -1) {
            if (entry == tail) {
                tail = -1;
                head = -1;
            } else if (++head > kLastEventIndex) {
                head = 0;
            }
        }
        if (array != 0U) {
            break;
        }
        if (head == -1) {
            return;
        }
    }
    if (first != 0U) {
        entity()->create_script_if_needed();
        script::host().preempt(entity()->own_script(), first, params);
    }
    auto* trick = script::fetch_list(array)->struct_at(index);
    if (try_trick(trick, 0, extra_params)) {
        return;
    }
    uint32_t slot = 0;
    trick->read_hash_value(kTrickSlot, &slot, 0);
    if (slot == 0U) {
        return;
    }
    script::Struct* mappings = trick_lists_;
    int created = 0;
    // NOT ORIGINAL (round CAREERMOVES): no created trick in a ported career whose game had none (career_moves.h)
    if (mappings->fetch_int_value(slot, &created, 0) &&
        ported_career::move_allowed(ported_career::Move::kCreatedTrick)) {
        // A created trick: CreateATrick with its index.
        gsl::owner<script::Struct*> create_params = script::new_struct();
        create_params->put_int(checksums::Name{kTrickIndex}, created);
        create_params->append_structure_if_any(extra_params);
        Entity* object = entity();
        object->replace_script(kCreateATrick, create_params);
        if (create_params) {
            free_struct(create_params);
        }
        script::host().tick_frame(object->own_script());
        trick_started(this);
        count_trick();
        return;
    }
    uint32_t mapped = 0;
    mappings->read_hash_value(slot, &mapped, 0);
    if (mapped == 0U) {
        return;
    }
    script::Struct* mapped_trick = script::read_sub_struct(mapped);
    if (!mapped_trick) {
        return;
    }
    tell_goal_manager(mapped_trick);
    try_trick(mapped_trick, 0, extra_params);
}

// 0x005228B0
void MoveExecutor::do_next_manual_trick(script::Struct* params)
{
    uint32_t first = 0;
    script::Struct* first_params = nullptr;
    params->read_hash_value(kScriptToRunFirst, &first, 0);
    params->read_sub_struct(kParams, &first_params, 0);
    starting_special_ = false;
    if (!manual_.pending_) {
        return;
    }
    manual_.pending_ = false;
    if (first != 0U) {
        script::Struct copy;
        copy.init_copy(params);
        entity()->create_script_if_needed();
        script::host().preempt(entity()->own_script(), first, first_params);
        params->get_assign(&copy);
        copy.get_clear();
    }
    script::Array* array = script::fetch_list(manual_.array_);
    if (!array) {
        return;
    }
    auto* trick = array->struct_at(manual_.index_);
    if (script::Struct* mapped = mapped_trick(this, trick)) {
        trick = mapped;
    }
    uint32_t script = 0;
    trick->read_hash_value(kScr, &script, 0);
    if (script == 0U) {
        return;
    }
    prepare_flip_and_rotate(this);
    starting_special_ = manual_.is_special_;
    script::Struct* trick_params = nullptr;
    trick->read_sub_struct(kParams, &trick_params, 0);
    Entity* object = entity();
    if (params) {
        params->append_structure_if_any(trick_params);
        object->replace_script(script, params);
    } else {
        object->replace_script(script, trick_params);
    }
    script::host().tick_frame(object->own_script());
    trick_started(this);
    if (++trick_count_ > 3) {
        entity()->announce(kTricksDone, nullptr, 0.0F);
    }
}

// 0x00522E80
bool MoveExecutor::do_extra_grind_trick(bool left_side, bool sideways, bool backwards, bool flipped)
{
    if (!grind_.pending_) {
        return false;
    }
    grind_.pending_ = false;
    script::Array* array = script::fetch_list(grind_.array_);
    if (!array) {
        return false;
    }
    auto* trick = array->struct_at(grind_.index_);
    script::Array* scripts = nullptr;
    script::Array* templates = nullptr;
    const char* prefix = nullptr;
    trick->fetch_list(kScripts, &scripts, 0);
    trick->fetch_list(kTemplate, &templates, 0);
    trick->fetch_text(kPrefix, &prefix, 0);
    if (!scripts && !templates) {
        if (script::Struct* mapped = mapped_trick(this, trick)) {
            mapped->fetch_list(kScripts, &scripts, 0);
            mapped->fetch_list(kTemplate, &templates, 0);
            mapped->fetch_text(kPrefix, &prefix, 0);
        }
    }
    const uint32_t which = (left_side ? 1 : 0) | (sideways ? 2 : 0) | (backwards ? 4 : 0) | (flipped ? 8 : 0);
    uint32_t script = 0;
    if (scripts) {
        script = scripts->fetch_part(which);
    } else {
        std::array<char, kNameBytes> name{};
        Expects(templates != nullptr);
        crt::get_sprintf(name.data(), "%s%s", prefix, templates->find_inline_text(which));
        script = checksums::hash_from_text(name.data());
    }
    script::Struct* trick_params = nullptr;
    trick->read_sub_struct(kParams, &trick_params, 0);
    Entity* object = entity();
    if (object->kind_tag() == kSkaterType) {
        core_physics_->set_rail_adjust(0);
    }
    starting_special_ = grind_.is_special_;
    prepare_flip_and_rotate(this);
    object->replace_script(script, trick_params);
    script::host().tick_frame(object->own_script());
    trick_started(this);
    if (++trick_count_ > 3) {
        entity()->announce(kTricksDone, nullptr, 0.0F);
    }
    return true;
}

// 0x00521BA0
void MoveExecutor::update_manual_tricks()
{
    const uint32_t special = manual_.special_;
    if ((special != 0U) && score_->special_active()) {
        check_manual_tricks(this, special, -kTriggerLookback, true);
        if (manual_.pending_) {
            return;
        }
    }
    for (int i = 0; i < manual_.count_; ++i) {
        check_manual_tricks(this, core::at(manual_.arrays_, i), -1, false);
    }
}

// 0x00521C10
void MoveExecutor::check_extra_grind_tricks(uint32_t array, bool special)
{
    script::Array* tricks = script::fetch_list(array);
    if (!tricks) {
        return;
    }
    const int count = static_cast<int>(tricks->extent());
    for (int i = 0; i < count; ++i) {
        auto* trick = tricks->struct_at(i);
        if (!trick_has_script(this, trick)) {
            continue;
        }
        script::Struct* trigger = skater::platform_structure(trick);
        script::Struct* alt_trigger = nullptr;
        trick->read_sub_struct(kAltTrigger, &alt_trigger, 0);
        if (!trigger_done(this, trigger, kTriggerKindHeld, -kTriggerLookback, false, trick) &&
            !trigger_done(this, alt_trigger, kTriggerKindHeld, -kTriggerLookback, false, trick)) {
            continue;
        }
        grind_.array_ = array;
        grind_.index_ = i;
        grind_.time_ = static_cast<int>(frame_clock::get_time());
        grind_.is_special_ = special;
        grind_.duration_ = -1;
        trick->fetch_int_value(kDuration, &grind_.duration_, 0);
        grind_.pending_ = true;
    }
}

// 0x00521D20
void MoveExecutor::update_extra_grind_tricks()
{
    const uint32_t special = grind_.special_;
    if ((special != 0U) && score_->special_active()) {
        check_extra_grind_tricks(special, true);
    }
    for (int i = 0; i < grind_.count_; ++i) {
        check_extra_grind_tricks(core::at(grind_.arrays_, i), false);
    }
}

// 0x00521D80
uint32_t MoveExecutor::fetch_skip_mask(uint32_t array, const char* ignore)
{
    script::Array* tricks = script::fetch_list(array);
    // NOT ORIGINAL - the original doesn't check the array exists and reads through null; a list no script defines
    // (a ported career's skater layer naming one) skips nothing, as try_extra_tricks already does for it
    if (!tricks) {
        debug::printf("ERROR - extra tricks: no list %s to skip ignored tricks in\n",
                      script::find_checksum_name_or_unknown(array));
        return 0;
    }
    const int count = static_cast<int>(tricks->extent());
    uint32_t mask = 0;
    for (int i = 0; i < count; ++i) {
        if (matches_ignore(this, tricks->struct_at(i), ignore)) {
            mask |= 1U << i;
        }
    }
    return mask;
}

// 0x00521DF0
void MoveExecutor::ignore_tricks(const char* ignore)
{
    for (int i = 0; i < extra_.count_; ++i) {
        core::at(extra_.masks_, i) |= fetch_skip_mask(core::at(extra_.arrays_, i), ignore);
    }
    if (const uint32_t special = extra_.special_) {
        extra_.special_mask_ |= fetch_skip_mask(special, ignore);
    }
}

// 0x00522AA0
bool MoveExecutor::try_extra_tricks(ExtraTrickCall extra_call)
{
    const auto array = extra_call.array;
    const auto skip = extra_call.skip;
    bool started = false;
    script::Array* tricks = script::fetch_list(array);
    if (!tricks) {
        return false;
    }
    const int count = static_cast<int>(tricks->extent());
    for (int i = 0; i < count; ++i) {
        if ((skip & (1U << i)) != 0U) {
            continue;
        }
        auto* trick = tricks->struct_at(i);
        if (!trick_has_script(this, trick)) {
            continue;
        }
        script::Struct* trigger = skater::platform_structure(trick);
        script::Struct* alt_trigger = nullptr;
        trick->read_sub_struct(kAltTrigger, &alt_trigger, 0);
        if (trigger_done(this, trigger, 2, -kTriggerLookback, false, trick) ||
            trigger_done(this, alt_trigger, 2, -kTriggerLookback, false, trick)) {
            if (try_trick(trick, kIsExtra, nullptr)) {
                started = true;
            } else {
                uint32_t slot = 0;
                trick->read_hash_value(kTrickSlot, &slot, 0);
                if (slot != 0U) {
                    uint32_t mapped = 0;
                    trick_lists_->read_hash_value(slot, &mapped, 0);
                    if (mapped != 0U) {
                        script::Struct* structure = script::read_sub_struct(mapped);
                        if (structure && try_trick(structure, kIsExtra, nullptr)) {
                            started = true;
                        }
                    }
                }
            }
        }
        if (!extra_.on_) {
            return started;
        }
    }
    return started;
}

// 0x00522C00
void MoveExecutor::update_extra_tricks()
{
    if (!extra_.on_) {
        return;
    }
    if (!extra_.forever_ && frame_clock::get_time() - extra_.start_ > static_cast<uint32_t>(extra_.duration_)) {
        extra_.on_ = false;
        return;
    }
    if (const uint32_t special = extra_.special_) {
        if (score_->special_active()) {
            starting_special_ = true;
            if (!try_extra_tricks({.array = special, .skip = extra_.special_mask_})) {
                starting_special_ = false;
            }
            if (!extra_.on_) {
                return;
            }
        } else {
            starting_special_ = false;
        }
    }
    for (int i = 0; i < extra_.count_; ++i) {
        if (try_extra_tricks({.array = core::at(extra_.arrays_, i), .skip = core::at(extra_.masks_, i)})) {
            starting_special_ = false;
        }
        if (!extra_.on_) {
            return;
        }
    }
}

// 0x00522CD0
void MoveExecutor::set_extra_tricks(script::Struct* params, script::Script* /*script*/)
{
    extra_.on_ = true;
    extra_.forever_ = true;
    float duration = 0.0F;
    if (params->fetch_float(kDuration, &duration, 0)) {
        extra_.forever_ = false;
        extra_.start_ = frame_clock::get_time();
        extra_.duration_ = static_cast<int>(static_cast<int64_t>(X87(duration) * kFrameMs));
    }
    int& count = extra_.count_;
    count = 0;
    uint32_t tricks = 0;
    if (params->read_hash_value(kTricks, &tricks, 0)) {
        count = 1;
        core::at(extra_.arrays_, 0) = tricks;
    } else {
        for (script::Component* component = params->step_to_entry(nullptr); component;
             component = params->step_to_entry(component)) {
            if (component->name == 0 && value_kind(*component) == script::QbValueKind::kName) {
                core::at(extra_.arrays_, count++) = component->value.word();
            }
        }
    }
    uint32_t& special = extra_.special_;
    special = 0;
    params->read_hash_value(kSpecial, &special, 0);
    for (unsigned int& mask : extra_.masks_) {
        mask = 0;
    }
    extra_.special_mask_ = 0;
    const char* ignore = ""; // ("")
    if (params->fetch_text(kIgnore, &ignore, 0)) {
        ignore_tricks(ignore);
        return;
    }
    script::Array* ignored = nullptr;
    if (params->fetch_list(kIgnore, &ignored, 0)) {
        const int ignored_count = static_cast<int>(ignored->extent());
        for (int i = 0; i < ignored_count; ++i) {
            ignore_tricks(ignored->fetch_text(i));
        }
    }
}

// 0x005230E0
void MoveExecutor::update_bash()
{
    if (!bashing_) {
        return;
    }
    auto* blender = core::down_cast<AnimBlenderComponent>(entity()->fetch_module(kAnimBlender));
    // NOT ORIGINAL (round PHYS14): a career whose game set the bash speed every frame it was on - no RunOut test, no
    // 1.5 threshold, no air speed, no TantrumOff / quick get-up (career_physics.h kBashSetsSpeed)
    const bool every_frame = skater::career_physics::differs(skater::career_physics::EngineDifference::kBashSetsSpeed);
    if (!every_frame && blender->get_timeline30() != kRunOut && blender->get_timeline30() != kRunOutQuick) {
        if (!(get_bash_speed() > kMashedFastEnough)) {
            return;
        }
        if (static_cast<uint32_t>(skater_state_->physics_mode()) != 0U) {
            float one = 0.0F;
            uint32_t bits = 1;
            std::memcpy(&one, &bits, 4);
            blender->first_channel_47e_850(kBlendInRate, one, 0.0F, 0.0F);
            return;
        }
        script::launch_script(kTantrumOff, nullptr, entity(), false, nullptr);
        if ((bail_endpose_ != 0U) && !quick_getup_done_) {
            debug::printf(
                "ButtonMash - trigger quick getup..........................\n"); // "ButtonMash - trigger quick getup..."
            quick_getup_done_ = true;
            script::launch_script(kBailQuickGetup, nullptr, entity(), false, nullptr);
            return;
        }
    }
    float one = 0.0F;
    uint32_t bits = 1;
    std::memcpy(&one, &bits, 4);
    blender->first_channel_47e_850(static_cast<float>(get_bash_speed()), one, 0.0F, 0.0F);
}

void MoveExecutor::turn_bash_on()
{
    bashing_ = true;
    clear_event_buffer();
}

// 0x005231D0
void MoveExecutor::tick_frame()
{
    if (entity()->is_local_skater() == 0U) {
        hold_off(true);
        return;
    }
    constexpr uint32_t kSkaterCorePhysics = 0x5BD63B29; // SkaterCorePhysics
    // (not original: the physics validation's replayer - physics_observer.h update_begin_frame)
    skater::physics_observer::update_begin_frame(
        core::down_cast<skater::SkaterPhysicsModule>(entity()->fetch_module(kSkaterCorePhysics)));
    // NOT ORIGINAL (round PHYS10): a career whose game undid the ground turn when rolling backwards keeps the display
    // matrix the update began with (career_physics.h kGroundBackwardsUndoesTurn; kChaseCameraLastDrawnMatrix's too)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kGroundBackwardsUndoesTurn) ||
        skater::career_physics::differs(skater::career_physics::EngineDifference::kChaseCameraLastDrawnMatrix)) {
        if (const auto* core = core::down_cast<skater::SkaterPhysicsModule>(entity()->fetch_module(kSkaterCorePhysics))) {
            skater::career_physics::note_update_start_display(core->display_matrix());
        }
    }
    // NOT ORIGINAL (round T3DIFFS1): a career whose game left the balance trick's buttons out by the balance as it is
    // now, not as the last update began, takes the list first (career_physics.h kBalanceButtonsCurrent)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kBalanceButtonsCurrent)) {
        balance_trick_->get_buttons(&ignored_count_, ignored_);
        update_buttons();
    } else {
        update_buttons();
        balance_trick_->get_buttons(&ignored_count_, ignored_);
    }
    update_extra_tricks();
    queue_all_done_tricks();
    update_manual_tricks();
    if (manual_.pending_ && manual_.duration_ != -1 &&
        static_cast<uint32_t>(frame_clock::game_clock_elapsed() + (clock_offset() - manual_.time_)) >
            static_cast<uint32_t>(manual_.duration_)) {
        manual_.pending_ = false;
    }
    update_extra_grind_tricks();
    if (grind_.pending_ && grind_.duration_ != -1 &&
        frame_clock::get_time() - static_cast<uint32_t>(grind_.time_) > static_cast<uint32_t>(grind_.duration_)) {
        grind_.pending_ = false;
    }
    // NOT ORIGINAL (round PHYSFIX): a career whose game ran the skater's script here, after the trick checks
    // (career_physics.h kScriptAfterTricks); GameEntity::tick_frame left it to us.
    if (!entity()->tick_script_late()) {
        return;
    }
    update_bash();
    // NOT ORIGINAL - THAW's BMX (the feature on; THAW 0x4723D0 ends its update): the right stick centred or not, for
    // BikePress. Original behaviour: none.
    if (skater::thaw_bmx::is_switched_on()) {
        skater::thaw_bmx::end_trick_update(this);
    }
}

// 0x00523350
bool cfunc_do_next_trick(script::Struct* params, script::Context context)
{
    auto* trick =
        core::down_cast<MoveExecutor>(core::down_cast<GameEntity>(context.entity().get_pull())->fetch_module(kTrick));
    uint32_t first = 0;
    script::Struct* first_params = nullptr;
    params->read_hash_value(kScriptToRunFirst, &first, 0);
    params->read_sub_struct(kParams, &first_params, 0);
    script::Struct* trick_params = nullptr;
    params->read_sub_struct(kTrickParams, &trick_params, 0);
    if (!trick_params) {
        trick->do_next_trick(first, {.params = first_params, .trick_params_ = nullptr});
        return true;
    }
    gsl::owner<script::Struct*> copy = new_struct_copy(trick_params);
    trick->do_next_trick(first, {.params = first_params, .trick_params_ = copy});
    if (copy) {
        free_struct(copy);
    }
    return true;
}

} // namespace objects
