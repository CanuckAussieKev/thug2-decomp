// The twin's THPS4 and THPS3 sides (round TWINTH4): their Profiles for the shared layer (twin_side.h). The addresses
// are THPS4.exe's / THPS3.exe's (the builds physrec_hook.cpp knows - its install() tells them apart by the skater
// update's call site; PartyMod's patched exes, as the user's installs have them). The pad goes in through physrec's
// own hook at the device update's handler dispatch (physrec_hook.cpp t3_dispatch / t4_dispatch), the skater's update
// is gated there too; what is here is what the shared layer reads.

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "twin_profiles.h"
#include "twin_side.h"

namespace twin_profiles {
namespace {

using twin_side::bits_text;
using twin_side::read;

twin_side::Vec3 vec_at(uintptr_t at) { return {read<float>(at), read<float>(at + 4), read<float>(at + 8)}; }

// --- THPS4.exe ---
// The random streams: Rnd 0x00402BF0 (add 0x005C6918, mul 0x005C691C, value 0x005C6920), Rnd2 0x00402C40
// (0x005C690C / 0x005C6910 / 0x005C6914), seeded by 0x00402BB0 with THUG1's / THUG2's seed words; the spread 0x00402C90
// steps the first stream inline: FILD the sample (0 .. 9999), FSUB 5000.0f (0x00589294), FMUL the range, FMUL 2e-4f
// (0x00589290), left in ST0.
constexpr twin_side::Stream kT4Stream1{0x005C6918, 0x005C691C, 0x005C6920};
constexpr twin_side::Stream kT4Stream2{0x005C690C, 0x005C6910, 0x005C6914};
constexpr uintptr_t kT4Rnd1 = 0x00402BF0;
constexpr uintptr_t kT4Rnd2 = 0x00402C40;
constexpr uintptr_t kT4Spread = 0x00402C90;
constexpr uintptr_t kT4Checksum = 0x00413EB0;
// The skate module (0x00AB5B48): the level asked for at +0x85C (RequestLevel 0x004FB5A0 - Skate::ChangeLevel's)
constexpr uintptr_t kT4SkateModule = 0x00AB5B48;
constexpr uint32_t kT4Level = 0x85C;
// The script: the update 0x00412B90 (fastcall (script)) puts the running script at 0x005C701C while it runs and clears
// it after; its name +0x3E8 (GetScriptInfo 0x00411630 prints it; SetScript writes it at 0x00410E56), its object +0x3DC
// (0x00410E70, the update's +0x3DC lock). SetScript 0x00410BF0: thiscall (script, name, code, params, object) - its
// seven callers push four arguments (0x0041109A...).
constexpr uintptr_t kT4RunningScript = 0x005C701C;
constexpr uint32_t kT4ScriptName = 0x3E8;
constexpr uint32_t kT4ScriptObject = 0x3DC;
constexpr uintptr_t kT4SetScript = 0x00410BF0;
// The ms clock 0x00543E40 (cdecl, no arguments): the vblank count 0x00B1F368 (a u64) x 1000 / 60, _ftol'd.
constexpr uintptr_t kT4ClockMs = 0x00543E40;
constexpr uintptr_t kT4VblankCount = 0x00B1F368;
// The skater (ECX of the update 0x004C8ED0): its physics record at +0x634 (position +0x00, velocity +0x30, the matrix's
// rows right +0x40, up +0x50, at +0x60 - thps4.fields), its physics state +0x3520.
constexpr uint32_t kT4Physics = 0x634;
constexpr uint32_t kT4State = 0x3520;

const uint32_t kT4Five000 = 0x459C4000; // 5000.0f - the exe's 0x00589294
const uint32_t kT4Scale = 0x3951B717;   // 2.0e-4f - the exe's 0x00589290
// THPS4's 0x00402C90 (float (float range)) after the keyed draw: the original's x87 steps.
__declspec(naked) void t4_spread()
{
    __asm {
        call twin_side_spread_sample
        push eax
        fild dword ptr [esp]
        fsub dword ptr [kT4Five000]
        fmul dword ptr [esp + 8]
        fmul dword ptr [kT4Scale]
        pop ecx
        ret
    }
}
uint32_t t4_level()
{
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    return skate != 0 ? read<uint32_t>(skate + kT4Level) : 0U;
}
void t4_skater_view(uintptr_t skater, twin_side::SkaterView* out)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    if (phys == 0) {
        return;
    }
    out->pos = vec_at(phys);
    out->vel = vec_at(phys + 0x30);
    out->fwd = vec_at(phys + 0x60);
}
bool t4_vblanks(uint64_t* out)
{
    *out = read<uint64_t>(kT4VblankCount);
    return true;
}
int t4_clock_ms() { return reinterpret_cast<int(__cdecl*)()>(kT4ClockMs)(); }
// The K line: the physics state and the position, up and facing rows as float bits (ours' pb= / ub= / fb=; the step
// notes wa= gc= fe= vb= gg= are THUG1's side's alone so far).
std::string t4_physics_line(uintptr_t skater)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    if (phys == 0) {
        return {};
    }
    char text[64];
    std::snprintf(text, sizeof(text), " state=%d", read<int32_t>(skater + kT4State));
    return std::string(text) + " pb=" + bits_text(phys, 3) + " ub=" + bits_text(phys + 0x50, 3) +
           " fb=" + bits_text(phys + 0x60, 3);
}

// --- THPS3.exe ---
// The random streams: Rnd 0x0040E470 (add 0x008510CC, mul 0x008510C8, value 0x008590EC), Rnd2 0x0040E4C0 (0x008510D4 /
// 0x008510D0 / 0x008510C4), seeded by 0x0040E430; its spread 0x0040E510 calls Rnd(10000) (nothing to replace).
constexpr twin_side::Stream kT3Stream1{0x008510CC, 0x008510C8, 0x008590EC};
constexpr twin_side::Stream kT3Stream2{0x008510D4, 0x008510D0, 0x008510C4};
constexpr uintptr_t kT3Rnd1 = 0x0040E470;
constexpr uintptr_t kT3Rnd2 = 0x0040E4C0;
constexpr uintptr_t kT3Checksum = 0x004110E0;
constexpr uintptr_t kT3SkateModule = 0x008E1E90;
constexpr uint32_t kT3Level = 0x48C; // (RequestLevel 0x0043A530: the level asked for)
// The script (0x398 bytes, made by 0x00427440): SetScript 0x004274A0, thiscall (script, name, params, object) - its name
// +0x390, its object +0x38C; the update 0x00427940 (fastcall (script)) - THPS3 keeps no running-script global, so the
// side tracks it (physrec_hook.cpp wraps the update's calls: twin_side::script_running).
constexpr uint32_t kT3ScriptName = 0x390;
constexpr uint32_t kT3ScriptObject = 0x38C;
constexpr uintptr_t kT3SetScript = 0x004274A0;
// The skater (ECX of the update 0x004A8620): position +0x18, velocity +0x334, the matrix's rows +0x354 / +0x364 / +0x374
// (right, up, at - thps3.fields), the physics state +0x8498.
uint32_t t3_level()
{
    const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
    return skate != 0 ? read<uint32_t>(skate + kT3Level) : 0U;
}
void t3_skater_view(uintptr_t skater, twin_side::SkaterView* out)
{
    out->pos = vec_at(skater + 0x18);
    out->vel = vec_at(skater + 0x334);
    out->fwd = vec_at(skater + 0x374);
}
std::string t3_physics_line(uintptr_t skater)
{
    char text[64];
    std::snprintf(text, sizeof(text), " state=%d", read<int32_t>(skater + 0x8498));
    return std::string(text) + " pb=" + bits_text(skater + 0x18, 3) + " ub=" + bits_text(skater + 0x364, 3) +
           " fb=" + bits_text(skater + 0x374, 3);
}

} // namespace

twin_side::Profile thps4()
{
    twin_side::Profile p;
    p.game = "THPS4";
    p.streams = {kT4Stream1, kT4Stream2};
    p.rnd = {kT4Rnd1, kT4Rnd2};
    p.rnd_head = {{{0x8B, 0x0D, 0x1C, 0x69, 0x5C}, {0x8B, 0x0D, 0x10, 0x69, 0x5C}}};
    p.spread = kT4Spread;
    p.spread_head = {0x51, 0x8B, 0x0D, 0x1C, 0x69};
    p.spread_impl = reinterpret_cast<const void*>(&t4_spread);
    p.checksum = kT4Checksum;
    p.level = &t4_level;
    p.running_script = kT4RunningScript;
    p.script_name = kT4ScriptName;
    p.script_object = kT4ScriptObject;
    p.object_id = 0x14; // (as THUG1's object; not yet confirmed in THPS4 - the install logs the skater's word there)
    p.set_script = kT4SetScript;
    p.set_script_args = 4;
    p.params_readable = false; // (THPS4's structure is {first, last}: its components' layout not yet read)
    p.skater_view = &t4_skater_view;
    p.vblanks = &t4_vblanks;
    p.clock_ms = &t4_clock_ms;
    p.physics_line = &t4_physics_line;
    return p;
}

twin_side::Profile thps3()
{
    twin_side::Profile p;
    p.game = "THPS3";
    p.streams = {kT3Stream1, kT3Stream2};
    p.rnd = {kT3Rnd1, kT3Rnd2};
    p.rnd_head = {{{0x8B, 0x0D, 0xC8, 0x10, 0x85}, {0x8B, 0x0D, 0xD0, 0x10, 0x85}}};
    p.checksum = kT3Checksum;
    p.level = &t3_level;
    p.running_script = 0; // (tracked: physrec_hook.cpp wraps the script update)
    p.script_name = kT3ScriptName;
    p.script_object = kT3ScriptObject;
    p.object_id = 0x14; // (not yet confirmed in THPS3)
    p.set_script = kT3SetScript;
    p.set_script_args = 3;
    p.params_readable = false;
    p.skater_view = &t3_skater_view;
    p.physics_line = &t3_physics_line;
    return p;
}

} // namespace twin_profiles
