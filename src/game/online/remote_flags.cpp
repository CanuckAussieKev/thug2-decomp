// NOT ORIGINAL - which global flags a host may change on our machine. See remote_flags.h.

#include "game/online/remote_flags.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_set>

#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "platform/run_log.h"

namespace online::remote_flags {

namespace {

using enum Kind;

// THUGPRO's host flags (TP-R17): what its hosts send with BroadcastOmnigon - its client_toggle_cheat's two lists
// (SERVER_LEVEL_FLAGS, SERVER_FLAGS_GLOBAL_FLAGS), the auto-server's FLAG_AUTO_GAME_MODE and the tag scoring's flag.
constexpr auto kThugproFlags = std::to_array<HostFlag>({
    {.name = 0xEAD40689, .kind = kLevelOption, .index = 1, .label = "SERVER_LEVEL_CHANGE_01_ON"},
    {.name = 0xF861A967, .kind = kLevelOption, .index = 2, .label = "SERVER_LEVEL_CHANGE_02_ON"},
    {.name = 0x40DDCE02, .kind = kLevelOption, .index = 3, .label = "SERVER_LEVEL_CHANGE_03_ON"},
    {.name = 0xDD0AF6BB, .kind = kLevelOption, .index = 4, .label = "SERVER_LEVEL_CHANGE_04_ON"},
    {.name = 0x65B691DE, .kind = kLevelOption, .index = 5, .label = "SERVER_LEVEL_CHANGE_05_ON"},
    {.name = 0x77033E30, .kind = kLevelOption, .index = 6, .label = "SERVER_LEVEL_CHANGE_06_ON"},
    {.name = 0xCFBF5955, .kind = kLevelOption, .index = 7, .label = "SERVER_LEVEL_CHANGE_07_ON"},
    {.name = 0x97DC4903, .kind = kLevelOption, .index = 8, .label = "SERVER_LEVEL_CHANGE_08_ON"},
    {.name = 0x24073F6C, .kind = kProSet, .index = 0, .label = "SERVER_PROSET1_GEO_ON"},
    {.name = 0xAA88388F, .kind = kProSet, .index = 1, .label = "SERVER_PROSET2_GEO_ON"},
    {.name = 0x66223811, .kind = kProSet, .index = 2, .label = "SERVER_PROSET3_GEO_ON"},
    {.name = 0x6CE73108, .kind = kProSet, .index = 3, .label = "SERVER_PROSET4_GEO_ON"},
    {.name = 0xA04D3196, .kind = kProSet, .index = 4, .label = "SERVER_PROSET5_GEO_ON"},
    {.name = 0x2EC23675, .kind = kProSet, .index = 5, .label = "SERVER_PROSET6_GEO_ON"},
    {.name = 0xE26836EB, .kind = kProSet, .index = 6, .label = "SERVER_PROSET7_GEO_ON"},
    {.name = 0x5E9B0DC3, .kind = kProSet, .index = 7, .label = "SERVER_G_COMP_GEO_ON"},
    {.name = 0xCB057400, .kind = kHostRule, .index = 0, .label = "SERVER_NO_WHORE"},
    {.name = 0x274D3D89, .kind = kHostRule, .index = 0, .label = "SERVER_CHEAT_DISABLE_AIRSHUFFLE"},
    {.name = 0xD65E22FB, .kind = kHostRule, .index = 0, .label = "SERVER_CHEAT_DISABLE_BOOSTPLANT"},
    {.name = 0xC623E36C, .kind = kHostRule, .index = 0, .label = "SERVER_CHEAT_DISABLE_BUTTSLAP"},
    {.name = 0xD72D6375, .kind = kHostRule, .index = 0, .label = "SERVER_CHEAT_OLDSCHOOL_SPECIAL"},
    {.name = 0x08D2E0D9, .kind = kHostRule, .index = 0, .label = "SERVER_CHEAT_NO_REVERT_SPEED_LOSS"},
    {.name = 0xA05384BF, .kind = kAutoServer, .index = 0, .label = "FLAG_AUTO_SERVER_MODE"},
    {.name = 0x8EB4222D, .kind = kAutoServer, .index = 0, .label = "FLAG_AUTO_LEVEL_MODE"},
    {.name = 0x42DF43A4, .kind = kAutoServer, .index = 0, .label = "FLAG_AUTO_GAME_MODE"},
    {.name = 0xAEBBAE47, .kind = kTagScoring, .index = 0, .label = "FLAG_TOGGLE_GRAFF_MODE"},
});

constexpr int kCheatFlags = 23; // CHEAT_ON_1 .. CHEAT_ON_23 (THUG2's global_flags.qb)

// The number a global integer `name` is (following names that name another), or false.
bool flag_number(uint32_t name, int* out)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    if (!symbol || symbol->type() != script::QbValueKind::kInteger) {
        return false;
    }
    *out = symbol->value().integer();
    return true;
}

bool is_cheat_number(int number)
{
    for (int i = 1; i <= kCheatFlags; ++i) {
        std::array<char, 16> cheat{};
        text::format_to(cheat, "CHEAT_ON_%d", i);
        int value = 0;
        if (flag_number(checksums::hash_from_text(cheat.data()), &value) && value == number) {
            return true;
        }
    }
    return false;
}

struct State {
    std::unordered_set<uint32_t> logged;
    uint32_t refusals = 0;
};
State& state()
{
    static core::NoDestroy<State> s;
    return s.get();
}

} // namespace

std::span<const HostFlag> thugpro_flags() { return kThugproFlags; }

const HostFlag* thugpro_flag(uint32_t name)
{
    const auto found = std::ranges::find(kThugproFlags, name, &HostFlag::name);
    return found == kThugproFlags.end() ? nullptr : &*found;
}

bool admit(uint32_t name)
{
    if (thugpro_flag(name)) {
        return true;
    }
    int number = 0;
    if (flag_number(name, &number) && is_cheat_number(number)) {
        return true;
    }
    State& s = state();
    ++s.refusals;
    constexpr size_t kMostLogged = 256;
    if (s.logged.size() < kMostLogged && s.logged.insert(name).second) {
        get_log("net: a cheat message (0x7F / 0x82) naming %s dropped - not a cheat or a host flag",
                script::find_checksum_name_or_unknown(name));
    }
    return false;
}

uint32_t refusal_count() { return state().refusals; }

} // namespace online::remote_flags
