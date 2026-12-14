// The player profile manager, 0x0057B620-0x0057C165. See profile_manager.h.

#include "game/skate/profile_manager.h"

#include <cstdint>
#include "base/core/dbg.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/util/text_store.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/gfx/face_texture.h"
#include "engine/gfx/model_appearance.h"
#include <gsl/pointers>
#include <array>
#include <utility>
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"

namespace objects {

namespace {
constexpr int kStatCount = 10; // the stat points a rider has

memory::HeapUnique<objects::ProfileRoster>& stored_profile_roster()
{
    static core::NoDestroy<memory::HeapUnique<objects::ProfileRoster>> profile_roster;
    return profile_roster.get();
}

} // namespace

objects::ProfileRoster* profile_roster() { return stored_profile_roster().get(); }

namespace {

// Names.
constexpr uint32_t kInitProSkaters = 0x28FD0F0A; // init_pro_skaters (a script)
constexpr uint32_t kName = 0xA1DC81F9;           // name
constexpr uint32_t kCurrentSkater = 0x75AC23EF;  // CurrentSkater
constexpr uint32_t kDisplayName = 0x38E23359;    // DisplayName
constexpr uint32_t kCustom = 0x0A7BE964;         // custom
constexpr uint32_t kVersionNumber = 0x1902C8F0;  // version_number
constexpr uint32_t kAppearance = 0x554C7D6F;     // appearance
constexpr uint32_t kFaceTexture = 0xF0D3BC94;    // FaceTexture
constexpr uint32_t kInfo = 0x3476CEA8;           // info
constexpr uint32_t kDeckFlags = 0x95388A60;      // DeckFlags
constexpr uint32_t kMaxSpecials = 0xAC9B9EDA;    // max_specials
// The stats a custom skater keeps over a load (unless the save's are kept), in the order the original reads them.
constexpr auto kStats = std::to_array<uint32_t>({
    0x439F4704, // Air
    0xAF895B3F, // Run
    0x9B65D7B8, // Ollie
    0xF0D90109, // speed
    0xEDF5DB70, // spin
    0x6DCB497C, // flip_speed
    0x9016B4E7, // switch
    0xF73A13E3, // rail_balance
    0xAE798769, // lip_balance
    0xB1FC0722, // manual_balance
});

memory::Arena* profile_heap() { return memory::Hub::get_pull()->skater_info_heap(); }

uint32_t& ref_tally()
{
    static uint32_t profile_manager_references{};
    return profile_manager_references;
}

// A new profile (constructed: its defaults).
gsl::owner<RiderIdentity*> new_profile()
{
    void* memory = memory::alloc_zeroed(sizeof(RiderIdentity));
    return memory ? memory::construct_in<RiderIdentity>(memory) : nullptr;
}

// The face texture object of a model appearance (its +0x54; 0x00576E60, folded with modules::Viewer's getter), told a
// face texture (0x004875F0) and whether there is one (0x00487520).
void* face_of(RiderIdentity* profile) { return profile->appearance()->face_skin(); }

} // namespace

void RiderIdentity::set_appearance(script::Struct* appearance, bool update)
{
    look_.read_in(appearance, update);
}
// 0x00543010
RiderIdentity::~RiderIdentity() { details_.get_clear(); } // (then the appearance's destructor)
void RiderIdentity::erase_one()
{
    this->~RiderIdentity();
    memory::Hub::dealloc(this);
}

// 0x0057BC00
ProfileRoster::ProfileRoster()
{
    templates_.set_num(0);
    templates_.set_first(nullptr);
    templates_.set_cursor(nullptr);
    core::at(profiles_, 0) = nullptr;
    core::at(profiles_, 1) = nullptr;
}

// 0x0057BC20
ProfileRoster::~ProfileRoster()
{
    // Every template (the first each time: dropped from the table as it goes; a null one dropped too).
    for (uint32_t left = templates_.num(); left != 0; --left) {
        uint32_t key = 0;
        if (RiderIdentity* profile = templates_.get_by_index(0, &key)) {
            profile->erase_one();
        }
        templates_.drop_out(key);
    }
    // The second player's copy (the first player's is a template), and the extras.
    if (RiderIdentity* copy = core::at(profiles_, 1)) {
        copy->erase_one();
    }
    core::at(profiles_, 1) = nullptr;
    for (int i = 0; i < extra_count_; ++i) {
        if (RiderIdentity* extra = core::at(extra_profiles_, i)) {
            extra->erase_one();
        }
        core::at(extra_profiles_, i) = nullptr;
    }
    templates_.free_nodes();
}

// 0x0057B620 / 0x0057B630 / 0x0057B640
void ProfileRoster::set_current_index(int index) { cursor_pos_ = index; }
RiderIdentity* ProfileRoster::fetch_active_account() { return core::at(profiles_, cursor_pos_); }
RiderIdentity* ProfileRoster::fetch_account(int index) { return core::at(profiles_, index); }

// 0x0057B650
RiderIdentity* ProfileRoster::get_extra_profile(uint32_t name)
{
    for (int i = 0; i < extra_count_; ++i) {
        if (core::at(extra_names_, i) == name) {
            return core::at(extra_profiles_, i);
        }
    }
    return nullptr;
}

// 0x0057B680
void ProfileRoster::set_locked(bool locked) { locked_ = locked; }

// 0x0057B690
void ProfileRoster::prepare_all()
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    script::launch_script(kInitProSkaters, nullptr, nullptr, false, nullptr);
    uint32_t key = 0;
    core::at(profiles_, 0) = templates_.get_by_index(0, &key);
    for (int i = 1; i < 2; ++i) {
        gsl::owner<RiderIdentity*> made = new_profile(); // (the roster's)
        core::at(profiles_, i) = made;
        core::at(profiles_, i)->copy_from(templates_.get_by_index(i, &key));
    }
    memory::Hub::get_pull()->leave_heap_scope();
}

// 0x0057B770
uint32_t ProfileRoster::get_template_name(int index)
{
    uint32_t key = 0;
    templates_.get_by_index(index, &key);
    return key;
}

// 0x0057B790
void ProfileRoster::reset_second_profile()
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    RiderIdentity* copy = core::at(profiles_, 1);
    copy->copy_from(templates_.get_pull(copy->fetch_title()));
    memory::Hub::get_pull()->leave_heap_scope();
}

// 0x0057B7E0
RiderIdentity* ProfileRoster::get_template(uint32_t name) { return templates_.get_pull(name); }

// 0x0057B800
void ProfileRoster::reset_templates()
{
    const uint32_t count = templates_.num();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        templates_.get_by_index(static_cast<int>(i), &key)->get_reset(nullptr);
    }
}

// 0x0057B840
void ProfileRoster::write_pros(script::Struct* save)
{
    const uint32_t count = templates_.num();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        RiderIdentity* profile = templates_.get_by_index(static_cast<int>(i), &key);
        if (profile->is_pro()) {
            profile->write_to_save(save);
        }
    }
    save->add_component_of_type(kCurrentSkater, script::QbValueKind::kName, core::at(profiles_, cursor_pos_)->fetch_title());
    const text::Chars display_name(core::at(profiles_, cursor_pos_)->fetch_shown_name());
    save->append_word(kDisplayName, script::QbValueKind::kString, display_name.c_str());
}

// 0x0057B920
void ProfileRoster::write_custom_skaters(script::Struct* save)
{
    const uint32_t count = templates_.num();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        RiderIdentity* profile = templates_.get_by_index(static_cast<int>(i), &key);
        if (!profile->is_pro()) {
            profile->write_to_save(save);
        }
    }
}

// 0x0057B970
bool ProfileRoster::add_extra_profile(uint32_t name)
{
    gsl::owner<RiderIdentity*> made = new_profile(); // (the roster's)
    core::at(extra_profiles_, extra_count_) = made;
    core::at(extra_names_, extra_count_) = name;
    ++extra_count_;
    return true;
}

// 0x0057BA20
void ProfileRoster::set_current_skater(uint32_t name)
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    if (cursor_pos_ == 0) {
        core::at(profiles_, cursor_pos_) = templates_.get_pull(name);
    } else {
        core::at(profiles_, cursor_pos_)->copy_from(templates_.get_pull(name));
    }
    memory::Hub::get_pull()->leave_heap_scope();
}

// 0x0057BAA0
void ProfileRoster::read_pros(script::Struct* save)
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    const uint32_t count = templates_.num();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        RiderIdentity* profile = templates_.get_by_index(static_cast<int>(i), &key);
        if (profile->is_pro()) {
            profile->read_from_save(profile->fetch_title(), save);
        }
    }
    uint32_t current = 0;
    save->read_hash_value(kCurrentSkater, &current, 0);
    set_current_skater(current);
    memory::Hub::get_pull()->leave_heap_scope();
}

// 0x0057BB40
bool ProfileRoster::add_template(script::Struct* params)
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 1);
    gsl::owner<RiderIdentity*> profile = new_profile();
    profile->get_reset(params);
    templates_.place_in(name, profile);
    memory::Hub::get_pull()->leave_heap_scope();
    return true;
}

// 0x0057BD70
bool ProfileRoster::read_custom_skater(script::Struct* save, bool keep_saved_stats)
{
    set_current_skater(kCustom);
    RiderIdentity* profile = core::at(profiles_, cursor_pos_);
    script::Struct* custom = nullptr;
    save->read_sub_struct(kCustom, &custom, 0);
    int version = 0;
    if (!custom->fetch_int_value(kVersionNumber, &version, 0)) {
        return false;
    }
    if (version != 2) {
        return true;
    }
    // The appearance, and the face texture if the save has one.
    script::Struct* appearance = nullptr;
    custom->read_sub_struct(kAppearance, &appearance, 0);
    profile->set_appearance(appearance, true);
    if (void* face = face_of(profile)) {
        script::Struct* texture = nullptr;
        const bool found = custom->read_sub_struct(kFaceTexture, &texture, 0);
        if (found) {
            static_cast<gfx::FaceSkin*>(face)->load_from_structure(texture);
            debug::printf("Face texture found\n");
        } else {
            debug::printf("Face texture not found\n");
        }
        static_cast<gfx::FaceSkin*>(face)->mark_usable(found);
    }
    // The stats and specials as they are, the save's info read over them, then (unless the save's stats are kept)
    // put back.
    std::array<int, kStatCount> stats{};
    for (int i = 0; i < kStatCount; ++i) {
        core::at(stats, i) = profile->fetch_tally(core::at(kStats, i));
    }
    const int max_specials = profile->get_max_specials();
    gsl::owner<script::Struct*> memory = script::spawn_param_bag();
    script::Struct* specials = memory ? memory::construct_in<script::Struct>(memory) : nullptr;
    specials->append_structure_if_any(profile->get_specials());
    script::Struct* info = nullptr;
    custom->read_sub_struct(kInfo, &info, 0);
    profile->details_params()->get_clear();
    profile->details_params()->append_structure_if_any(info);
    if (!keep_saved_stats) {
        for (int i = 0; i < kStatCount; ++i) {
            profile->set_ability_level(core::at(kStats, i), core::at(stats, i));
        }
        profile->set_ability_level(kMaxSpecials, max_specials);
        profile->get_specials()->get_clear();
        profile->get_specials()->append_structure_if_any(specials);
    }
    if (specials) {
        specials->get_clear();
        script::delete_struct(specials);
    }
    int deck_flags = 1; // (read, never used)
    return custom->fetch_int_value(kDeckFlags, &deck_flags, 0);
}

// 0x0057C0D0
ProfileRoster* ProfileRoster::fabricate(bool create)
{
    if (!stored_profile_roster() && create) {
        void* memory = memory::alloc_zeroed(sizeof(ProfileRoster), nullptr, 1);
        stored_profile_roster() = memory::HeapUnique<ProfileRoster>(memory ? memory::construct_in<ProfileRoster>(memory) : nullptr);
    }
    ++ref_tally();
    return stored_profile_roster().get();
}

// 0x0057C120
void ProfileRoster::get_release()
{
    if (ref_tally() > 1) {
        --ref_tally();
        return;
    }
    memory::destroy_then_clear(stored_profile_roster()); // (its destructor, then its block given back)
    ref_tally() = 0;
}

// NOT ORIGINAL - (round CAREERCAS) a lent roster (profile_manager.h): the roster set aside - its templates' table, its
// profiles in use and which is current - while the other is in place.
namespace {
struct AsideRoster {
    bool held{};
    ProfileTable templates{};
    std::array<RiderIdentity*, 2> profiles{};
    int cursor{};
};
AsideRoster& aside_roster()
{
    static core::NoDestroy<AsideRoster> instance;
    return instance.get();
}
// Every template of `table` deleted and dropped from it (the destructor's loop), and its nodes freed.
void delete_templates(ProfileTable& table)
{
    for (uint32_t left = table.num(); left != 0; --left) {
        uint32_t key = 0;
        if (RiderIdentity* profile = table.get_by_index(0, &key)) {
            profile->erase_one();
        }
        table.drop_out(key);
    }
    table.free_nodes();
}
} // namespace

void ProfileRoster::lend_roster(script::Array* list)
{
    AsideRoster& aside = aside_roster();
    if (aside.held || list == nullptr || list->extent() < 2) {
        return;
    }
    aside.held = true;
    aside.templates = templates_;
    aside.profiles = profiles_;
    aside.cursor = cursor_pos_;
    templates_.set_num(0);
    templates_.set_first(nullptr);
    templates_.set_cursor(nullptr);
    for (uint32_t i = 0; i < list->extent(); ++i) {
        add_template(list->struct_at(i));
    }
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    uint32_t key = 0;
    core::at(profiles_, 0) = templates_.get_by_index(0, &key);
    gsl::owner<RiderIdentity*> made = new_profile(); // (the lent roster's)
    core::at(profiles_, 1) = made;
    made->copy_from(templates_.get_by_index(1, &key));
    memory::Hub::get_pull()->leave_heap_scope();
    cursor_pos_ = 0;
}

void ProfileRoster::exchange_rosters()
{
    AsideRoster& aside = aside_roster();
    if (!aside.held) {
        return;
    }
    std::swap(aside.templates, templates_);
    std::swap(aside.profiles, profiles_);
    std::swap(aside.cursor, cursor_pos_);
}

void ProfileRoster::return_roster()
{
    AsideRoster& aside = aside_roster();
    if (!aside.held) {
        return;
    }
    delete_templates(templates_);
    if (RiderIdentity* copy = core::at(profiles_, 1)) {
        copy->erase_one();
    }
    templates_ = aside.templates;
    profiles_ = aside.profiles;
    cursor_pos_ = aside.cursor;
    aside = AsideRoster{};
}

bool ProfileRoster::roster_lent() const { return aside_roster().held; }

// NOT ORIGINAL - a profile kept aside and copied back (profile_manager.h): made and copied in the profiles' heap, as
// the roster makes and copies its own.
KeptProfile keep_profile_copy(RiderIdentity* from)
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    KeptProfile kept(new_profile());
    if (kept) {
        kept->copy_from(from);
    }
    memory::Hub::get_pull()->leave_heap_scope();
    return kept;
}

void put_profile_copy_back(RiderIdentity* into, RiderIdentity* kept)
{
    memory::Hub::get_pull()->enter_heap_scope(profile_heap());
    into->copy_from(kept);
    memory::Hub::get_pull()->leave_heap_scope();
}

} // namespace objects
