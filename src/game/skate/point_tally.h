#pragma once

// modules::PointTally (0x1550 bytes, 0x00561240-0x00564BFF): a skater's score - its total, the combo being built (the trick
// log: each trick's points, its repeats, its spin, its name and the text shown), the multiplier, the special meter,
// the balance / manual meter's on-screen positions and the "robot" detection (the same lines skated over and over
// earn less). The SkaterScore component holds one (+0x18); Rider::get_points_total returns it.
//
// A trick's points: its base times a reduction for how often it was done already (100, 75, 50, 25 then 10 percent:
// 0x0064E280), times half its spin multiplier (2 for no spin, 3 for a 180, ... 7 past 900: 0x0064E268; a no-spin
// trick - flag 0x02 - resets it; the tricks after one share the spin of the first), 1.2 times when the trick was done
// as a switch / special one (its kind, from flags 0x04 / 0x08). The combo's points are the sum times the multiplier
// (one more for each trick, a little less for tricks done too often: trick_mult_degrade_start).

#include <cstddef>
#include <cstdint>
#include <array>
#include "base/core/checked_index.h"
#include <span>
#include <string>
#include <vector>

#include "base/lists/dynamic_table.h"
#include "engine/lists/lookup_table.h"
#include "engine/script/param_struct.h"
#include "base/core/checksums.h"

namespace script {
class Struct;
}

namespace net {
struct InboundMsgCtx;
}

namespace modules {
constexpr int kSpecialMeterMax = 3000;       // a full special meter
constexpr int kPointsDivisor = 200;          // points = held * reduction (percent) * spin multiplier (half units) / this
constexpr int kLandedKindBonusPercent = 120; // a trick of a kind scores 120 percent
constexpr int kPercentScale = 100;
constexpr int kHalfTurnDegrees = 180;        // spins count in half turns
constexpr int kSecondsPerMinute = 60;
constexpr std::size_t kTrickNameBytes = 0x40;
constexpr std::size_t kArrowCapacity = 20;
constexpr std::size_t kLineCountSlots = 2500;

// A trick in the log (0x9C bytes).
struct TrickLog {
    int points_held_;    // +0x00 its base points
    int repeats_;        // +0x04 how often done before (the reduction's index)
    int twist_rate_;     // +0x08 in half turns
    int rotation_deg_;   // +0x0C as spun (signed)
    uint32_t label_;     // +0x10 its name's checksum
    int kind_;           // +0x14 (the flags' 0x04 / 0x08 bits shifted; not 0: 1.2 times)
    uint32_t flag_bits_; // +0x18 (kTrick* below)
    std::array<char, kTrickNameBytes> text_;    // +0x1C its name, spaces escaped as "\_"
    std::array<char, kTrickNameBytes> shown_;   // +0x5C the text shown in the trick string
};

// How often a trick was seen (a node of the score's table, by name; 0x24 bytes): by kind, in combos landed before
// and in this one. (The kind can reach 6 - flags 0x04 and 0x08 both - and the counts are then read and written past
// the arrays, as the original.)
struct TrickSeen {
    uint32_t unused_; // +0x00 (never set)
    std::array<int, 4> landed_;   // +0x04
    std::array<int, 4> ongoing_;  // +0x14
};

// TrickLog::flag_bits_.
constexpr uint32_t kTrickNoSpin = 0x02;        // the spin multiplier back to none (and the next trick's spin is set)
constexpr uint32_t kTrickKindBits = 0x0C;      // its kind (0x0400: only the 0x08 bit counts)
constexpr uint32_t kTrickGap = 0x10;           // a gap
constexpr uint32_t kTrickSpecial = 0x20;       // shown in colour 2
constexpr uint32_t kTrickNotCounted = 0x50;    // (0x10 | 0x40) not counted as seen
constexpr uint32_t kTrickColour3 = 0x80;       // shown in colour 3
constexpr uint32_t kTrickSpinPlusOne = 0x100;  // the spin multiplier one more than the spin's
constexpr uint32_t kTrickNoMultiplier = 0x200; // the multiplier not raised
constexpr uint32_t kTrickKindHigh = 0x400;     // see kTrickKindBits

class PointTally {
public:
    // The fields other code reads and sets.
    [[nodiscard]] float focus_time_limit() const { return focus_time_limit_; }
    void set_focus_time_limit(float value) { focus_time_limit_ = value; }
    int& focus_max_times() { return focus_max_times_; }
    [[nodiscard]] int focus_max_times() const { return focus_max_times_; }
    [[nodiscard]] int pot() const { return pot_; }
    [[nodiscard]] int pot_score() const { return pot_score_; }
    [[nodiscard]] int best_tricks() const { return best_tricks_; }
    [[nodiscard]] int top_chain() const { return top_chain_; }
    void set_top_chain(int value) { top_chain_ = value; }
    [[nodiscard]] int tricks() const { return tricks_; }
    [[nodiscard]] float multiplier() const { return multiplier_; }
    [[nodiscard]] int special() const { return special_; }
    void set_special(int value) { special_ = value; }
    [[nodiscard]] bool special_active() const { return special_active_; }
    [[nodiscard]] float robot_factor() const { return robot_factor_; }

private:
    float focus_time_limit_; // +0x00 focus_time_limit
    int focus_max_times_;    // +0x04 focus_max_times_in_combo
    int16_t rider_no_{0};    // +0x08 the skater's object id
    std::array<uint8_t, 2> pad0a_{};
    int sum_{0};               // +0x0C the total score
    int pot_state_{};          // +0x10 0 none, 1 landed (the countdown to its counting), 2 counting into the total
    int pot_{0};               // +0x14 the combo's base points
    int pot_shown_{};          // +0x18 the pot being counted down
    int pot_countdown_{};      // +0x1C frames before the counting starts
    int pot_score_{0};         // +0x20 the combo's points (the pot times the multiplier; captureScore)
    int pot_special_{0};       // +0x24 the points already put into the special meter
    int bonus_{};              // +0x28
    int best_tricks_{0};       // +0x2C the most tricks in a combo
    int top_chain_{0};         // +0x30 the best combo's points
    int best_combo_sent_{0};   // +0x34 the best combo the server was told about
    lists::ResolveMap seen_{}; // +0x38 TrickSeen by trick name
    lists::GrowableMap log_;   // +0x4C TrickLog*
    int tricks_{0};            // +0x5C the tricks in the combo (the log's used entries)
    float multiplier_{0.0F};   // +0x60
    int combo_tricks_{};       // +0x64 the tricks in this combo (for best_tricks_)
    int last_no_spin_{-1};     // +0x68 the last no-spin trick's index (-1)
    int spin_trick_{-1};       // +0x6C the trick the spin goes on (-1)
    int special_{0};           // +0x70 the special meter (0-3000)
    bool special_active_{};    // +0x74
    std::array<std::array<uint8_t, 4>, 3> bar_colors_{}; // +0x75 special_bar_colors (empty, full, flashing)
    std::array<uint8_t, 3> pad81{};
    float special_phase_{0.0F}; // +0x84 the flashing's phase
    float special_rate_{}; // +0x88 special_bar_interpolator_rate
    bool verbose_print_;  // +0x8C (0x1EDC33F1: the points printed)
    std::array<uint8_t, 3> pad8d_{};
    int arrow_count_{};               // +0x90 balance_meter_info's arrow_positions
    std::array<script::Pair, kArrowCapacity> arrows_;         // +0x94 (one more: the last repeated)
    float arrow_step_{};              // +0x184 1 / the arrow count
    script::Pair meter_offset_;       // +0x188 the arrow's offset from the meter
    float meter_rotation_{};          // +0x194
    std::array<script::Pair, 2> bars_;            // +0x198 bar_positions (balance, manual)
    std::array<uint8_t, kLineCountSlots> line_counts_{};     // +0x1B0 robot detection: how often each line was skated since the robot reset
    std::array<uint8_t, kLineCountSlots> combo_line_counts_{}; // +0xB74 ... in this combo
    int robot_lines_{};                 // +0x1538
    int robot_combo_lines_{};           // +0x153C
    int robot_new_lines_{};             // +0x1540
    int robot_combo_new_lines_{};       // +0x1544
    int robot_combo_first_lines_{};     // +0x1548
    float robot_factor_{};              // +0x154C (1: none)

public:

    // --- queries (point_tally.cpp) ---
    // 0x00561240 (cdecl): the step the counting pot goes down by: 1, 10, 100, 10000, 100000 or 1000000 (none of
    // 1000).
    static int point_gain(int value);
    // 0x00561290
    void set_rider_number(int16_t id);
    // 0x005612A0: `text` into `out` with each space as "\_" (`this` unused).
    static void escape_spaces(std::span<char> out, const char* text);
    // 0x005612D0: special_bar_colors and special_bar_interpolator_rate.
    void set_special_bar_colors();
    // 0x00561360 (cdecl): the trick `trick`'s name checksum after `taps` - 1 of its ExtraTricks.
    static uint32_t trick_name_after_taps(checksums::Name trick_checksum, int taps);
    // 0x00561400 / 0x00561410 / 0x00561420
    void reset_bests();
    // NOT ORIGINAL (round T3CEND2) - the run's best combo's tricks as its trick string showed them (each trick's shown
    // text, its colour codes and the " + " joining it to the next kept): THPS3's score kept them (0x00456300: a combo
    // landed with more points than the best so far - its points, its trick count and a copy of each trick's text, read by
    // GetRecordText 0x0043AAA0 for the statistics' best combo); THUG2 kept the points only. Kept beside the score (its
    // size is the original's), forgotten with the bests (reset_bests) and the score.
    [[nodiscard]] const std::vector<std::string>& best_combo_tricks() const;
    void add_bonus(int points);
    [[nodiscard]] int get_bonus() const;
    // 0x00561550: the points of the log's tricks [first, last) (as captureScore, without kTrickSpinPlusOne).
    int get_score_of_range(int first, int last);
    // 0x00561640 / 0x00561660: the last trick's / trick `index`'s name (0: none).
    uint32_t fetch_newest_trick_key();
    uint32_t get_trick_name(int index);
    // 0x00561670: the trick string (the_trick_text + the skater's number) set to the log's texts, or emptied; then
    // UpdateTrickText.
    void dispatch_trick_sequence(bool clear);
    // 0x00561730: balance_meter_info's arrows and bar positions (the multiplayer ones in a split screen game other than
    // HORSE).
    void setup_balance_meter();
    // 0x00561890: the score pot text (the_score_pot_text + the skater's number): blank, the points, or the points
    // "X" the multiplier; then UpdateScorepot.
    void dispatch_score_pot(int points, float multiplier) const;
    // 0x005619E0: in a career game, the skate module's score goals (+0x60, 64 of {score, script, goal}) the total
    // went past from `before` to `after` - each done once, its script run on the skater.
    void test_record_score(int before, int after) const;
    // 0x00561A80: the total; shown (as minutes:seconds in king of the hill) for a local skater.
    void set_grand_total(int total);
    // 0x00561B40: the total - on the server in a game scored by clusters, the clusters the skater holds.
    [[nodiscard]] int get_total_score() const;
    // 0x00562080 (cdecl): the trick mapped to key combo `keyCombo` (the profile's trick_mapping, else a special in
    // that slot) after `taps`; 0 if none.
    static uint32_t trick_from_key_combo(checksums::Name combo, int taps);
    // 0x00562150 (cdecl): the created trick mapped to `keyCombo` (its index in the skater's), else a created trick
    // special's name in that slot (as the index, as the original), else -1.
    static int created_trick_from_key_combo(uint32_t key_combo);
    // 0x00562250: whether trick `index` is `name` (with `spin`, perfect if `perfect`: landed within
    // perfect_landing_slop degrees of it).
    bool is_trick_at(int index, checksums::Name trick_checksum, int spin, bool perfect);
    // 0x005622C0: how often the combo has `name` (with the spin it shares, `spin`; perfect).
    int count_trick(checksums::Name trick_checksum, int spin, bool perfect);
    // 0x00562370: how many of the combo's tricks have `text` in their name (ignoring case).
    int count_tricks_named(const char* text);
    // 0x005623B0 / 0x00562410: whether the last named trick is `name` after `taps` / the trick mapped to `keyCombo`.
    bool last_trick_is(checksums::Name trick_checksum, int spin, bool perfect, int taps);
    bool last_trick_is_key_combo(checksums::Name combo, int spin, bool perfect, int taps);
    // 0x005624C0 / 0x00562510: count_trick of `name` after `taps` / of the trick mapped to `keyCombo`.
    int count_trick_after_taps(uint32_t name, int spin, bool perfect, int taps);
    int count_key_combo(checksums::Name combo, int spin, bool perfect, int taps);
    // A trick's spin and its taps.
    struct SpinTaps {
        int spin{};
        int taps{};
    };

    // 0x005625A0 / 0x00562620: how often the combo has the trick done again apart (`name` after `taps` / mapped to
    // `keyCombo`; with `spin`): its times, one less when the last one is still the latest (gaps between don't count).
    int count_trick_repeats(checksums::Name trick_checksum, SpinTaps spin_taps);
    int count_key_combo_repeats(checksums::Name combo, PointTally::SpinTaps spin_taps);
    // 0x005626E0: setup_balance_meter (a jump to it).
    void refresh_balance_meter();
    // 0x00562740: whether trick `index` is a gap.
    bool is_gap(int index);
    // 0x00562760: the special on / off (SkaterEnterSpecial / SkaterExitSpecial to the skater on a change).
    void set_special_active(bool active);
    // 0x005627B0: line `line` skated: its counts up (to 255), and the factor the points are cut by once it was
    // skated more than robot_kick_in_count times in the combo (1 for lines past the 2500).
    void refresh_bot_check(int line);
    // 0x005629D0: the log's oldest landed tricks (those up to the first unnamed one, at most to the spin trick and
    // the last no-spin one) merged into its first entry (their points, no spin).
    void trim_log();
    // 0x00562B20 / 0x00562C10 / 0x00562D00 / 0x005638A0: trick_text_countdown / _landed / _bail / _pulse with the
    // skater number's container, trick text and score pot ids.
    static void move_caption_timer(int skater);
    static void move_caption_landed(int skater);
    static void move_caption_wipeout(int skater);
    static void move_caption_pulse(int skater);
    // 0x00562DF0: the special on, its meter full.
    void fill_special();
    // 0x005633B0: the combo's tricks that aren't gaps.
    int count_non_gap_tricks();

    // --- the combo (score_combo.cpp) ---
    // 0x00562E40 (captureScore): the combo's points (each trick's, the debug print), the special meter filled by the
    // new points (NewSpecial), pot_score_ / pot_special_.
    void bank_combo_score();
    // 0x00563020: the pot and the log emptied; no multiplier, no spin trick, no robot counts for the combo.
    void reset_score_pot();
    // 0x00563080: the balance meter (on / off - show_balance_meter / hide_balance_meter - its mode, the arrow's place
    // and angle for `lean`).
    void place_balance_gauge(bool on, float lean, bool manual);
    // 0x00563370 / 0x00563390
    void set_teeter_gauge(bool on, float lean);
    void set_wheelie_gauge(bool on, float lean);
    // 0x00563440: the constructor.
    PointTally();
    // 0x00564B80: the destructor body.
    ~PointTally();
    PointTally(const PointTally&) = delete;
    PointTally& operator=(const PointTally&) = delete;
    // 0x00563580: one frame: the special meter running down, the pot's countdown and counting, the special bar's
    // size and colour.
    void tick_frame();
    // A score shown and its flags.
    struct ScoreFlash {
        int score{};
        uint32_t flags{};
    };

    // 0x00563990: a trick done (`text`, `score` base points, `flags`): logged (the log trimmed when full - at 250 the
    // last one's points just grow), how often it was seen, the multiplier, the trick string and pot shown.
    void fire_off(const char* text, ScoreFlash score_flash);
    // 0x00563F30: the spin trick's spin (the "FS" / "BS" and Cab names; ollies' sides swapped on odd half turns).
    void change_spin_degrees(int degrees);
    // 0x00564270: points added to the last trick while it is being held (no more than 10 tricks since the last
    // no-spin one; a no-spin trick only up to 20000).
    void tweak_trick(int points);
    // 0x00564330: the combo landed: its points to the total (as the game mode counts them), the best combo, the
    // seen counts, the server told.
    void land();
    // 0x00564860: the combo bailed (`clear`: the trick string emptied at once).
    void get_bail(bool clear);
    // 0x00564A10: everything back to the start of a run.
    void get_reset();
    // 0x00564BE0: change_spin_degrees while the spin trick isn't a no-spin one.
    void advance_turn(int degrees);

    // --- the network (score_net.cpp) ---
    // 0x00561BA0: the server asked to log the trick objects the skater just scored on (message 0x3B).
    void note_tagged_prop_ask(int score) const;
    // 0x00561CB0: `count` trick objects scored on by skater `skaterId` (`score` points; on the server, `send`):
    // logged, the players whose clusters were taken told, the objects sent to every player and observer; each
    // object's cluster coloured for the skater (or the skater's team).
    void note_tagged_prop(int skater_id, int score, std::span<uint32_t> objects, bool send) const;
    // 0x005626F0 (cdecl, the net handler): a trick objects message for this game logged by the skater's score.
    static int on_score_msg(net::InboundMsgCtx* context);

    // (the trick log's entry `index`; the last one)
    TrickLog* get_trick(int index) { return static_cast<TrickLog*>(core::at(log_.item_run(), index)); }
    TrickLog* newest_logged_trick() { return get_trick(log_.num() - 1); }

private:
    // (Parts of 0x00563990, fire_off: a named trick's text shown, coloured, and joined to the trick before it; the
    // multiplier raised for a trick - less for one repeated past the degrade start.)
    void show_trick_text(TrickLog* trick, const char* text, uint32_t flags);
    void raise_multiplier(const TrickSeen* seen, int kind, bool not_counted, uint32_t flags);

    // (score_combo.cpp)
    int tricks_since_no_spin();
    void reset_robot(bool run);
    void clear_combo();
    // (point_tally.cpp)
    int count_repeats(checksums::Name trick_checksum, int spin);
};

} // namespace modules
