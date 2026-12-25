// NOT ORIGINAL (round T3CHEATS) - a ported career's own cheats (career_cheats.h).
#include "game/skate/career_cheats.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include "base/core/checksums.h"
#include "base/core/format.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/skate/ported_career.h"
#include "platform/run_log.h"

namespace career_cheats {
namespace {

constexpr uint32_t kCheats = 0xAEAD2576; // cheats
constexpr uint32_t kCodes = 0x1A523EB2; // codes
constexpr uint32_t kC1 = 0xA128D55E; // c1
constexpr uint32_t kC2 = 0x382184E4; // c2
constexpr uint32_t kScript = 0x20AF4CC1; // CheatScript - (Cheat_Array's own key)
constexpr uint32_t kGood = 0x937BB16D; // good
constexpr uint32_t kBad = 0x7DD4C604; // bad
constexpr uint32_t kFlags = 0xF4FABE45; // flags
constexpr uint32_t kName = 0xA1DC81F9; // name
constexpr uint32_t kFlag = 0x2E0B1465; // flag
constexpr uint32_t kPorted = 0x9EE62139; // ported
constexpr uint32_t kString = 0x61414D56; // string
constexpr uint32_t kLevel = 0x651533EC; // level
constexpr uint32_t kGoal = 0x032314D1; // goal
constexpr uint32_t kBit = 0xA8BA5C68; // bit
constexpr uint32_t kMedal = 0x23BBA846; // medal
constexpr uint32_t kSaveImport = 0x2F3EF7CF; // save_import
constexpr uint32_t kGoalBits = 0x94FD3612; // goal_bits
constexpr uint32_t kLevelFlagBits = 0xE190AE00; // level_flag_bits
constexpr uint32_t kShortestKey = 0x83D01B57; // shortest - (round T1FLAGS2) the source game's shortest code
constexpr uint32_t kShortBad = 0x0A94869B; // short_bad - a shorter code runs `bad` (THUG1.exe 0x00528B40), else nothing

constexpr size_t kShortest = 5;          // (0x004251CA: a code under 5 characters is not tried)
constexpr int kRounds = 100000;          // (0x00425259: 0x186A0)
constexpr char kAfterNumber = 'X';       // (0x00425226: 0x58 over the number's terminator)
constexpr int32_t kCharWeight = 1023;    // (0x0042523C: c << 10 - c)
constexpr size_t kBuffer = 128;          // (the stack buffer, ESP+0x2C to the frame's end)
constexpr const char* kFirstFill = "12345678901234567890"; // (0x005B73F4, written first)

script::Struct* cheats_of(script::Struct* entry)
{
    script::Struct* cheats = nullptr;
    return entry != nullptr && entry->read_sub_struct(kCheats, &cheats, 0) ? cheats : nullptr;
}
script::Array* list_in(script::Struct* in, uint32_t name)
{
    script::Array* list = nullptr;
    return in != nullptr && in->fetch_list(name, &list, 0) ? list : nullptr;
}

// The career's level the career writes act on (PortedCareer_CareerStartLevel).
int& start_level()
{
    static int level = 0;
    return level;
}

// The career flag a career-level bit is (level_flag_bits), 0: none.
uint32_t level_flag_of(int bit)
{
    script::Struct* spec = nullptr;
    script::Struct* entry = ported_career::active_entry();
    if (entry == nullptr || !entry->read_sub_struct(kSaveImport, &spec, 0)) {
        return 0;
    }
    script::Array* rows = list_in(spec, kLevelFlagBits);
    for (uint32_t i = 0; rows != nullptr && i < rows->extent(); ++i) {
        script::Struct* row = rows->struct_at(i);
        int level = 0;
        int its = 0;
        uint32_t flag = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &level, 0) && level == start_level() &&
            row->fetch_int_value(kBit, &its, 0) && its == bit && row->read_hash_value(kFlag, &flag, 0)) {
            return flag;
        }
    }
    return 0;
}

bool flag_command(bool (*command)(script::Struct*, script::Context), uint32_t flag)
{
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{kFlag}, flag);
    return command(params.get(), script::Context());
}

void run_named(script::Struct* cheats, uint32_t key)
{
    uint32_t name = 0;
    if (cheats->read_hash_value(key, &name, 0) && name != 0U && script::script_exists(name)) {
        script::launch_script(name, nullptr, nullptr, false, nullptr);
    }
}

} // namespace

// 0x004251A0: the numbers of `code`. The buffer is THPS3's: "12345678901234567890" written, then the code over it; each
// round the number (the checksum so far plus the round) printed into it with %d and its terminator made 'X' - the string
// then runs on into what the earlier writes left, up to the first terminator still there -, its characters summed x 1023,
// and its checksum the next round's. c1: the checksum of the code from its third on, c2: the buffer's last checksum, each
// xor the sum.
CodeNumbers thps3_code_numbers(std::string_view code)
{
    std::array<char, kBuffer> buffer{};
    std::memcpy(buffer.data(), kFirstFill, std::strlen(kFirstFill) + 1);
    const size_t length = code.size() < kBuffer - 1 ? code.size() : kBuffer - 1;
    std::memcpy(buffer.data(), code.data(), length);
    buffer.at(length) = '\0';
    const std::string text(code.substr(0, length));
    uint32_t checksum = checksums::hash_from_text(text.c_str());
    int32_t sum = 0;
    for (int round = 0; round < kRounds; ++round) {
        const std::string number = text::format("%d", static_cast<int32_t>(checksum + static_cast<uint32_t>(round)));
        std::memcpy(buffer.data(), number.c_str(), number.size() + 1);
        buffer.at(number.size()) = kAfterNumber;
        for (size_t i = 0; i < kBuffer && buffer.at(i) != '\0'; ++i) {
            sum = static_cast<int32_t>(static_cast<uint32_t>(sum) +
                                       static_cast<uint32_t>(static_cast<int32_t>(static_cast<signed char>(buffer.at(i))) * kCharWeight));
        }
        checksum = checksums::hash_from_text(buffer.data());
    }
    CodeNumbers out;
    out.c1 = static_cast<int32_t>(checksums::hash_from_text(text.substr(length / 3).c_str()) ^ static_cast<uint32_t>(sum));
    out.c2 = static_cast<int32_t>(checksum ^ static_cast<uint32_t>(sum));
    return out;
}

bool career_decides(uint32_t cheat, bool* on)
{
    script::Struct* cheats = cheats_of(ported_career::active_entry());
    script::Array* flags = list_in(cheats, kFlags);
    if (flags == nullptr) {
        return false;
    }
    *on = false;
    for (uint32_t i = 0; i < flags->extent(); ++i) {
        script::Struct* row = flags->struct_at(i);
        uint32_t name = 0;
        uint32_t flag = 0;
        // (the cheat by its name - or by its flag's number, as THUG2's stat read asks it: rider.cpp's CHEAT_STATS_13)
        if (row != nullptr && row->read_hash_value(kName, &name, 0) &&
            (name == cheat || std::cmp_equal(script::fetch_int_value(name), cheat))) {
            *on = row->has_bare_flag(kPorted) && row->read_hash_value(kFlag, &flag, 0) &&
                  flag_command(&ported_career::cfunc_get_flag, flag);
            return true;
        }
    }
    return true;
}

bool cheat_on(uint32_t cheat)
{
    bool on = false;
    return career_decides(cheat, &on) && on;
}

bool career_decides_flag(int flag, bool* on)
{
    script::Struct* cheats = cheats_of(ported_career::active_entry());
    script::Array* flags = list_in(cheats, kFlags);
    for (uint32_t i = 0; flags != nullptr && i < flags->extent(); ++i) {
        script::Struct* row = flags->struct_at(i);
        uint32_t name = 0;
        if (row != nullptr && row->read_hash_value(kName, &name, 0) && script::fetch_int_value(name) == flag &&
            flag > 0) {
            return career_decides(name, on);
        }
    }
    return false;
}

bool cfunc_try_cheat_string(script::Struct* params, script::Context /*context*/)
{
    const char* code = nullptr;
    params->fetch_text(kString, &code, 1);
    script::Struct* cheats = cheats_of(ported_career::active_entry());
    if (code == nullptr || cheats == nullptr) {
        return false;
    }
    // (round T1FLAGS2: the career's game's shortest code - THPS3's 5, THUG1's 6 (THUG1.exe 0x00528B40: a shorter one
    // plays cheat_playsound_bad, THPS3's is not tried))
    int shortest = static_cast<int>(kShortest);
    cheats->fetch_int_value(kShortestKey, &shortest, 0);
    if (std::cmp_less(std::strlen(code), shortest)) {
        if (cheats->has_bare_flag(kShortBad)) {
            run_named(cheats, kBad);
        }
        return false;
    }
    const CodeNumbers numbers = thps3_code_numbers(code);
    get_log("ported career: cheat code tried - {c1=%d c2=%d}", numbers.c1, numbers.c2);
    script::Array* codes = list_in(cheats, kCodes);
    bool found = false;
    for (uint32_t i = 0; codes != nullptr && i < codes->extent(); ++i) {
        script::Struct* row = codes->struct_at(i);
        int c1 = 0;
        int c2 = 0;
        uint32_t script_name = 0;
        if (row == nullptr || !row->fetch_int_value(kC1, &c1, 0) || !row->fetch_int_value(kC2, &c2, 0) || c1 != numbers.c1 ||
            c2 != numbers.c2) {
            continue;
        }
        run_named(cheats, kGood);
        if (row->read_hash_value(kScript, &script_name, 0) && script::script_exists(script_name)) {
            get_log("ported career: cheat code found - %s run", script::find_checksum_name_or_unknown(script_name));
            script::launch_script(script_name, nullptr, nullptr, false, nullptr);
        }
        found = true;
    }
    if (!found) {
        run_named(cheats, kBad);
    }
    return false;
}

bool cfunc_career_start_level(script::Struct* params, script::Context /*context*/)
{
    int level = 0;
    params->fetch_int_value(kLevel, &level, 0);
    start_level() = level;
    return true;
}

void level_structure_named(script::Struct* structure)
{
    static const uint32_t kSourceCareerLevel = checksums::hash_from_text("source_career_level");
    int level = 0;
    if (structure != nullptr && structure->fetch_int_value(kSourceCareerLevel, &level, 0)) {
        start_level() = level;
    }
}

// THPS3's CareerLevelIs <n> (0x00420720): the unnamed number (asserted there) against the career module's level.
bool cfunc_career_level_is(script::Struct* params, script::Context /*context*/)
{
    int level = 0;
    params->fetch_int_value(0U, &level, 1);
    return start_level() == level;
}

bool cfunc_set_goal_bit(script::Struct* params, script::Context /*context*/)
{
    int bit = -1;
    params->fetch_int_value(kGoal, &bit, 0);
    script::Struct* spec = nullptr;
    script::Struct* entry = ported_career::active_entry();
    if (entry == nullptr || !entry->read_sub_struct(kSaveImport, &spec, 0)) {
        return false;
    }
    script::Array* rows = list_in(spec, kGoalBits);
    for (uint32_t i = 0; rows != nullptr && i < rows->extent(); ++i) {
        script::Struct* row = rows->struct_at(i);
        int level = 0;
        int its = 0;
        int medal = 0;
        uint32_t goal = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &level, 0) && level == start_level() &&
            row->fetch_int_value(kBit, &its, 0) && its == bit && row->read_hash_value(kGoal, &goal, 0)) {
            row->fetch_int_value(kMedal, &medal, 0);
            ported_career::goal_set_won(goal, medal);
            return true;
        }
    }
    get_log("ported career: SetGoal - level %d's goal bit %d is no goal of the career's (nothing set)", start_level(), bit);
    return true;
}

bool cfunc_set_level_flag_bit(script::Struct* params, script::Context /*context*/)
{
    int bit = -1;
    params->fetch_int_value(kFlag, &bit, 0);
    const uint32_t flag = level_flag_of(bit);
    if (flag == 0U) {
        get_log("ported career: SetFlag - level %d's flag bit %d is no flag the career keeps (nothing set)", start_level(),
                bit);
        return true;
    }
    return flag_command(&ported_career::cfunc_set_flag, flag);
}

bool cfunc_get_level_flag_bit(script::Struct* params, script::Context /*context*/)
{
    int bit = -1;
    params->fetch_int_value(kFlag, &bit, 0);
    const uint32_t flag = level_flag_of(bit);
    return flag != 0U && flag_command(&ported_career::cfunc_get_flag, flag);
}

// (round T3CEND) THPS3's JustGotFlag flag=<bit> of the level (its source layer's - gameflow.qb GameFlow_End's
// `JustGotFlag flag=GOAL_STAT_POINT<n>`): the career flag of that bit got since the flags were noted (THPS3's 0x004BB330
// compares with the note CareerStartLevel and RestartLevel take: ported_career::level_restarted) - the career's
// JustGotFlag (round T3CEND2: the one note for all).
bool cfunc_just_got_level_flag_bit(script::Struct* params, script::Context /*context*/)
{
    int bit = -1;
    params->fetch_int_value(kFlag, &bit, 0);
    const uint32_t flag = level_flag_of(bit);
    return flag != 0U && flag_command(&ported_career::cfunc_just_got_flag, flag);
}

} // namespace career_cheats
