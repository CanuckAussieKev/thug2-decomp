// The twin's THPS4 and THPS3 sides (round TWINTH4): their Profiles for the shared layer (twin_side.h). The addresses
// are THPS4.exe's / THPS3.exe's (the builds physrec_hook.cpp knows - its install() tells them apart by the skater
// update's call site; PartyMod's patched exes, as the user's installs have them). The pad goes in through physrec's
// own hook at the device update's handler dispatch (physrec_hook.cpp t3_dispatch / t4_dispatch), the skater's update
// is gated there too; what is here is what the shared layer reads.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "twin_channel.h"
#include "twin_profiles.h"
#include "twin_side.h"

namespace twin_profiles {
namespace {

using twin_side::bits_text;
using twin_side::read;

twin_side::Vec3 vec_at(uintptr_t at) { return {read<float>(at), read<float>(at + 4), read<float>(at + 8)}; }

// (round TWINTH12) The O lines: the object manager's list as its for-each walks it (THPS4 0x004263B0, THPS3 0x004C2D20 -
// read here, not called: the walk stamps each object and counts its passes), from the first node (a node: +0x04 the
// object, 0xFFFFFFFF the list's end; +0x0C the next node); each object's id and position as float bits, ours'
// -twin-objects format (src/devtools/twin.cpp object_line).
// (round TWINTH28) `note_at`: an int of the object written after the position as c=<value> (0: none) - THPS4's far
// test counter +0x2A4 (0x004A16E0; set to 3 by 0x0049F721 and by vtable +0x4C, 0x004A2240).
void object_list_lines(uintptr_t first_node, uint32_t id_at, uint32_t position_at, uint32_t note_at = 0)
{
    uintptr_t node = first_node;
    for (int count = 0; node != 0 && count < 4096; ++count) {
        const uintptr_t object = read<uintptr_t>(node + 4);
        if (object == 0xFFFFFFFFU || object == 0) {
            break;
        }
        char text[80];
        std::snprintf(text, sizeof(text), " 0x%08x %s", read<uint32_t>(object + id_at),
                      bits_text(object + position_at, 3).c_str());
        std::string line = twin_side::stamp('O') + text;
        for (char& c : line) {
            if (c == ',') {
                c = ' ';
            }
        }
        if (note_at != 0) {
            line += " c=" + std::to_string(read<int32_t>(object + note_at));
        }
        twin_side::trace_line(line);
        node = read<uintptr_t>(node + 0xC);
    }
}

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
constexpr uint32_t kT4AutoKick = 0x37A8;
constexpr uint32_t kT4NoKick = 0x37B0;
constexpr uint32_t kT4Rolling = 0x37B4;
constexpr uint32_t kT4ButtonBox = 0x8C4;
// The jump's charge: the ms held (+0x3268, capped at skater_max_tense_time by the jump 0x004BCAF0), the crouched flag
// +0x33DC and the ms clock when it last changed +0x33E0.
constexpr uint32_t kT4Tense = 0x3268;
constexpr uint32_t kT4Crouched = 0x33DC;
constexpr uint32_t kT4CrouchedAt = 0x33E0;
constexpr uint32_t kT4Stats = 0x34A4; // (the stat values the scaled physics 0x004BC790 reads, ten floats)
constexpr uint32_t kT4StatCount = 10;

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
int t4_stats(uintptr_t skater, std::array<float, 16>* out)
{
    for (uint32_t i = 0; i < kT4StatCount; ++i) {
        (*out)[i] = read<float>(skater + kT4Stats + 4 * i);
    }
    return static_cast<int>(kT4StatCount);
}
uint32_t t4_level()
{
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    return skate != 0 ? read<uint32_t>(skate + kT4Level) : 0U;
}
// (round TWINTH22) The career's goal progress (twin_channel.h kProgressGoals), as physrec_hook.cpp's header `career`
// reads it (round PHYS20): the goal manager (skate +0x86C) - its goal points (+0x1C), the total earned (+0x20) and its
// goals' list (+4: {goal id, goal, next}), a goal won when its vtable +0x44 (0x004EF430, GoalManager_HasWonGoal) says so.
bool t4_career_progress(twin_side::CareerProgress* out)
{
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    const uintptr_t manager = skate != 0 ? read<uintptr_t>(skate + 0x86C) : 0;
    if (manager == 0) {
        return false;
    }
    using HasWonFn = bool(__fastcall*)(uintptr_t goal, void* edx);
    out->kind = devtools::twin::kProgressGoals;
    out->goal_points = read<int32_t>(manager + 0x1C);
    out->total_goal_points = read<int32_t>(manager + 0x20);
    uintptr_t node = read<uintptr_t>(manager + 4);
    for (int i = 0; node != 0 && i < 1024; ++i) {
        const auto goal = read<uintptr_t>(node + 4);
        if (goal != 0 && reinterpret_cast<HasWonFn>(read<uintptr_t>(read<uintptr_t>(goal) + 0x44))(goal, nullptr)) {
            out->words.push_back(read<uint32_t>(node));
        }
        node = read<uintptr_t>(node + 8);
    }
    return true;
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
// (round TWINTH7) The ground check (0x004BBD40, thiscall (skater), from the ground step 0x004BFE30 at 0x004C05BB only)
// and the frame-end ground feeler (0x004C7D00, thiscall (skater, int), RET 4, from the update 0x004C8ED0 at 0x004C9B76)
// wrapped: " gc=" and " fe=" step notes with the same keys as THUG1's side and ours (core_physics.cpp check_for_ground,
// adjust_physics_component.cpp keep_above_ground), so twin_bits compares them. Both use the skater's one feeler: its
// line from +0x3540 to +0x3550 (both made by the caller, then 0x004BCFD0 runs it), its record at +0x3560 - the hit point
// +0x7C (0x00506210), the hit normal +0x8C (0x00506220) - and the skatable byte +0x36D4 (0x004BCFD0 sets it). The
// physics record (+0x634): position +0x00, up +0x50, facing +0x60. THPS4's last position and ground normal aren't
// written (ours' old= / ground_n= are then not compared).
constexpr uintptr_t kT4GroundCheck = 0x004BBD40;
constexpr uintptr_t kT4GroundCheckCall = 0x004C05BB;
constexpr uintptr_t kT4FrameEndFeeler = 0x004C7D00;
constexpr uintptr_t kT4FrameEndFeelerCall = 0x004C9B76;
constexpr uint32_t kT4FeelerStart = 0x3540;
constexpr uint32_t kT4FeelerEnd = 0x3550;
constexpr uint32_t kT4FeelerHitAt = 0x3560 + 0x7C;
constexpr uint32_t kT4FeelerHitNormal = 0x3560 + 0x8C;
constexpr uint32_t kT4Skatable = 0x36D4;
uintptr_t g_t4_noted_skater = 0; // (the skater the notes are of: the K line takes them only for it)
std::string g_t4_notes;
void t4_note(uintptr_t skater, const std::string& note)
{
    if (skater != g_t4_noted_skater) {
        g_t4_notes.clear();
        g_t4_noted_skater = skater;
    }
    g_t4_notes += note;
}
// (round TWINTH16) The ground check's turn - the facing aligned to the hit's plane and to the ground's, dotted x, z, y and
// stored at 0x004BC263 ([ESP+0x10] of 0x004BBD40's frame) - and how far the facing points into the hit (stored at
// 0x004BC217, [ESP+0x18]): read when the check calls its script value 0x004196D0 at 0x004BC275 (cdecl, two pushes, then
// the return address: the turn at [ESP+0x1C], into at [ESP+0x24]); ";turn:" / ";into:" as ours' gc= note.
constexpr uintptr_t kT4TurnValueCall = 0x004BC275;
constexpr uintptr_t kT4ScriptValue = 0x004196D0;
bool g_t4_turn_seen = false;
float g_t4_turn = 0.0F;
float g_t4_into = 0.0F;
void __stdcall t4_note_turn(const uint8_t* callee_esp)
{
    std::memcpy(&g_t4_turn, callee_esp + 0x1C, sizeof(g_t4_turn));
    std::memcpy(&g_t4_into, callee_esp + 0x24, sizeof(g_t4_into));
    g_t4_turn_seen = true;
}
__declspec(naked) void t4_turn_value()
{
    __asm {
        pushad
        lea eax, [esp + 32]
        push eax
        call t4_note_turn
        popad
        mov eax, 0x004196D0 // kT4ScriptValue
        jmp eax
    }
}
// (round TWINTH16) The reach the check allows - tan(acos(turn)) x the distance moved, stored at 0x004BC344 - read when it
// calls its script value 0x004196D0 for Physics_Ground_Snap_Down at 0x004BC348 (two pushes, the return address: the
// reach at [ESP+0x20], the tangent at [ESP+0x24], the hit's distance at [ESP+0x28]); ";reach:" / ";tan:" / ";hit_dist:".
// (round TWINTH18) ";hit_dist:" is not the hit's distance: 0x004BC323 stores that sqrt in the slot the acos (0x004BC330)
// and then the tangent (0x004BC33E) overwrite - [ESP+0x28] here is the frame's next slot. The tangent is the acos of
// [ESP+0x10] at 0x004BC327, which need not be the turn the ";turn:" note read at 0x004BC275 (acos-note: below).
constexpr uintptr_t kT4SnapDownValueCall = 0x004BC348;
bool g_t4_reach_seen = false;
float g_t4_reach = 0.0F;
float g_t4_tan = 0.0F;
float g_t4_hit_dist = 0.0F;
void __stdcall t4_note_reach(const uint8_t* callee_esp)
{
    std::memcpy(&g_t4_reach, callee_esp + 0x20, sizeof(g_t4_reach));
    std::memcpy(&g_t4_tan, callee_esp + 0x24, sizeof(g_t4_tan));
    std::memcpy(&g_t4_hit_dist, callee_esp + 0x28, sizeof(g_t4_hit_dist));
    g_t4_reach_seen = true;
}
__declspec(naked) void t4_snap_down_value()
{
    __asm {
        pushad
        lea eax, [esp + 32]
        push eax
        call t4_note_reach
        popad
        mov eax, 0x004196D0 // kT4ScriptValue
        jmp eax
    }
}
// (round TWINTH18) What THPS4's C runtime acos 0x00574AD0 gives for a cosine at or past 1 (or -1): its two physics callers
// - the ground check's reach (0x004BC32B) and the turn about an axis 0x00405730 (0x004058CF) - redirected through a stub
// that keeps the argument and the result (the x87 stack as the caller left it, the result back in ST0) and logs
// "acos-note:" lines into physrec_hook.log when |cosine| >= 1 (turn_angle_acos_unclamped / ground_snap_acos_unclamped).
constexpr uintptr_t kT4Acos = 0x00574AD0;
constexpr uintptr_t kT4GroundAcosCall = 0x004BC32B;
constexpr uintptr_t kT4TurnAcosCall = 0x004058CF;
void __stdcall t4_acos_note(const double* in, const double* out, uint32_t site)
{
    uint64_t in_bits = 0;
    uint64_t out_bits = 0;
    std::memcpy(&in_bits, in, sizeof(in_bits));
    std::memcpy(&out_bits, out, sizeof(out_bits));
    // |in| >= 1: the exponent at least 1's (0x3FF) - read from the bits, no x87 arithmetic here
    if (((in_bits >> 52U) & 0x7FFU) >= 0x3FFU) {
        twin_side::log("acos-note: site %08x cosine %016llx -> %016llx", site, static_cast<unsigned long long>(in_bits),
                       static_cast<unsigned long long>(out_bits));
    }
}
#define T4_ACOS_STUB(name, site)                                                                                          \
    __declspec(naked) void name()                                                                                          \
    {                                                                                                                      \
        __asm sub esp, 16                                                                                                  \
        __asm fst qword ptr [esp]                                                                                          \
        __asm mov eax, 0x00574AD0                                                                                          \
        __asm call eax                                                                                                     \
        __asm fstp qword ptr [esp + 8]                                                                                     \
        __asm pushad                                                                                                       \
        __asm push site                                                                                                    \
        __asm lea eax, [esp + 44]                                                                                          \
        __asm push eax                                                                                                     \
        __asm lea eax, [esp + 40]                                                                                          \
        __asm push eax                                                                                                     \
        __asm call t4_acos_note                                                                                            \
        __asm popad                                                                                                        \
        __asm fld qword ptr [esp + 8]                                                                                      \
        __asm add esp, 16                                                                                                  \
        __asm ret                                                                                                          \
    }
T4_ACOS_STUB(t4_ground_acos, 0x004BC32B)
T4_ACOS_STUB(t4_turn_acos, 0x004058CF)
#undef T4_ACOS_STUB
std::string t4_bits_of(float value)
{
    uint32_t word = 0;
    std::memcpy(&word, &value, sizeof(word));
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", word);
    return text;
}
std::string t4_turn_text()
{
    if (!g_t4_turn_seen) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof(text), "(%.9g);into:", static_cast<double>(g_t4_turn));
    std::string reach;
    if (g_t4_reach_seen) {
        reach = ";reach:" + t4_bits_of(g_t4_reach) + ";tan:" + t4_bits_of(g_t4_tan) + ";hit_dist:" + t4_bits_of(g_t4_hit_dist);
    }
    return ";turn:" + t4_bits_of(g_t4_turn) + text + t4_bits_of(g_t4_into) + reach;
}
void __fastcall t4_ground_check(uintptr_t skater)
{
    g_t4_turn_seen = false;
    g_t4_reach_seen = false;
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    std::string entry;
    if (phys != 0) {
        entry = " gc=facing:" + bits_text(phys + 0x60, 3) + ";up:" + bits_text(phys + 0x50, 3) +
                ";pos:" + bits_text(phys, 3);
    }
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT4GroundCheck)(skater);
    if (phys != 0) {
        char text[64];
        std::snprintf(text, sizeof(text), ";skatable:%u;state:%d", read<uint8_t>(skater + kT4Skatable),
                      read<int32_t>(skater + kT4State));
        t4_note(skater, entry + ";hit_n:" + bits_text(skater + kT4FeelerHitNormal, 3) +
                            ";hit_at:" + bits_text(skater + kT4FeelerHitAt, 3) + text + ";now:" + bits_text(phys, 3) +
                            ";start:" + bits_text(skater + kT4FeelerStart, 3) + ";end:" + bits_text(skater + kT4FeelerEnd, 3) +
                            ";facing_now:" + bits_text(phys + 0x60, 3) + t4_turn_text());
    }
}
void __fastcall t4_frame_end_feeler(uintptr_t skater, void* /*edx*/, int flag)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    const std::string before = phys != 0 ? bits_text(phys, 3) : std::string();
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT4FrameEndFeeler)(skater, nullptr, flag);
    if (phys != 0) {
        t4_note(skater, " fe=pos:" + before + ">" + bits_text(phys, 3) + ";start:" + bits_text(skater + kT4FeelerStart, 3) +
                            ";end:" + bits_text(skater + kT4FeelerEnd, 3) + ";hit_at:" + bits_text(skater + kT4FeelerHitAt, 3));
    }
}
// (round TWINTH8) The wall-ahead check (0x004BDA70, thiscall (skater), from the ground step 0x004BFE30 at 0x004C05A0,
// between the step's move and the ground check): " wa=" with THUG1's side's and ours' keys (core_ground.cpp
// move_on_ground) - the position before and after as float bits, the feeler's line (+0x3540 -> +0x3550: the last
// position, 0x10 of the physics record, and the new one, each lifted by Skater_First_Forward_Collision_Height along the
// up, the line's end on by Skater_First_Forward_Collision_Length along the move), its hit point and normal and the
// skatable byte. Both the climb (onto the hit plus 0.1 of its normal) and the bounce (0x004BD370) run inside it.
// (round TWINTH15) Whether the feeler hit (the feel 0x004BCFD0, thiscall (skater, flags, ignore), RET 8, at 0x004BDC67):
// " hit:0" without a hit - the hit point, normal and skatable byte are then whatever an earlier feeler left (they differed
// from ours' leftovers at THPS4 sch K 2 / 155 / 172 / 729 / 789 / 2750 / 3281 - 8.1 off the line, never this frame's).
constexpr uintptr_t kT4WallAhead = 0x004BDA70;
constexpr uintptr_t kT4WallAheadCall = 0x004C05A0;
constexpr uintptr_t kT4Feel = 0x004BCFD0;
constexpr uintptr_t kT4WallAheadFeelCall = 0x004BDC67;
bool g_t4_wall_ahead_hit = false;
// (round TWINTH15) the hit face's flags (the feeler's +0x54, 0x00506240 - read by the feel 0x004BCFD0 for its skatable
// byte), THPS4's own: a key ours doesn't write, so not compared - ours' path= note has THUG2's
std::string t4_face_flags_text(uintptr_t skater)
{
    char text[32];
    std::snprintf(text, sizeof(text), ";t4_face_flags:0x%04X", static_cast<unsigned>(read<uint16_t>(skater + 0x3560 + 0x54)));
    return text;
}
bool __fastcall t4_wall_ahead_feel(uintptr_t skater, void* /*edx*/, uint32_t flags, uint32_t ignore)
{
    g_t4_wall_ahead_hit = reinterpret_cast<bool(__fastcall*)(uintptr_t, void*, uint32_t, uint32_t)>(kT4Feel)(
        skater, nullptr, flags, ignore);
    return g_t4_wall_ahead_hit;
}
void __fastcall t4_wall_ahead(uintptr_t skater)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    const std::string before = phys != 0 ? bits_text(phys, 3) : std::string();
    g_t4_wall_ahead_hit = false;
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT4WallAhead)(skater);
    if (phys != 0) {
        const std::string hit = g_t4_wall_ahead_hit
                                    ? ";hit:1;hit_at:" + bits_text(skater + kT4FeelerHitAt, 3) +
                                          ";hit_n:" + bits_text(skater + kT4FeelerHitNormal, 3) + ";skatable:" +
                                          std::to_string(static_cast<unsigned>(read<uint8_t>(skater + kT4Skatable))) +
                                          t4_face_flags_text(skater)
                                    : std::string(";hit:0");
        t4_note(skater, " wa=pos:" + before + ">" + bits_text(phys, 3) + ";start:" + bits_text(skater + kT4FeelerStart, 3) +
                            ";end:" + bits_text(skater + kT4FeelerEnd, 3) + hit);
    }
}
// (round TWINTH13) The velocity's bits (the physics record's +0x30) at the points ours' vb= notes are taken (as THUG1's,
// twin_thug1.cpp): the speed cap 0x004BAF40 (thiscall (skater), from the update 0x004C8ED0 at 0x004C9A86) in / out; the
// ground step 0x004BFE30's align of the velocity to the floor (the skater's +0x3780: 0x004050D0, thiscall (vector,
// normal), RET 4, at 0x004BFE87) in / out and its flatten of gravity onto it (0x00405060, the same convention, at
// 0x004BFF0C: " gg="); the stance friction's entry (thiscall (skater) at 0x004C0131 - THPS4.exe's 0x004BB200, which
// PartyMod's call may have replaced: whatever the call reaches is wrapped) and the side feelers 0x004BF940's exit
// (thiscall (skater, int), RET 4, at 0x004C0140).
constexpr uintptr_t kT4SpeedCap = 0x004BAF40;
constexpr uintptr_t kT4SpeedCapCall = 0x004C9A86;
constexpr uintptr_t kT4AlignToPlane = 0x004050D0;
constexpr uintptr_t kT4AlignVelocityCall = 0x004BFE87;
constexpr uintptr_t kT4FlattenOntoPlane = 0x00405060;
constexpr uintptr_t kT4FlattenGravityCall = 0x004BFF0C;
constexpr uintptr_t kT4StanceFrictionCall = 0x004C0131;
constexpr uintptr_t kT4SideFeelers = 0x004BF940;
constexpr uintptr_t kT4SideFeelersCall = 0x004C0140;
constexpr uint32_t kT4FloorNormal = 0x3780;
uintptr_t g_t4_stance_friction = 0; // (what the call at kT4StanceFrictionCall reached when it was wrapped)
void t4_note_velocity(uintptr_t skater, const char* label)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    if (phys != 0) {
        t4_note(skater, std::string(" vb=") + label + ":" + bits_text(phys + 0x30, 3));
    }
}
void __fastcall t4_speed_cap(uintptr_t skater)
{
    t4_note_velocity(skater, "cap_in");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT4SpeedCap)(skater);
    t4_note_velocity(skater, "cap_out");
}
void __fastcall t4_align_velocity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const uintptr_t skater = reinterpret_cast<uintptr_t>(normal) - kT4FloorNormal;
    t4_note_velocity(skater, "align_in");
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT4AlignToPlane)(vector, normal);
    t4_note_velocity(skater, "aligned");
}
void __fastcall t4_flatten_gravity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT4FlattenOntoPlane)(vector, normal);
    const auto at = reinterpret_cast<uintptr_t>(normal);
    t4_note(at - kT4FloorNormal, " gg=g:" + bits_text(vector, 3) + ";n:" + bits_text(at, 3));
}
void __fastcall t4_stance_friction(uintptr_t skater)
{
    t4_note_velocity(skater, "gravity");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(g_t4_stance_friction)(skater);
}
uintptr_t g_t4_side_skater = 0; // (round TWINTH14: the skater whose side feelers run - for the sf= hooks that see only rows)
void __fastcall t4_side_feelers(uintptr_t skater, void* /*edx*/, int flag)
{
    t4_note_velocity(skater, "fric"); // (round TWINTH14: after the friction, before the side feelers)
    g_t4_side_skater = skater;
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT4SideFeelers)(skater, nullptr, flag);
    g_t4_side_skater = 0;
    t4_note_velocity(skater, "fsf");
}
// (round TWINTH14) " sf=" - the side feelers 0x004BF940's steps, as THPS3's (t3_side_probe...): after each side's probe
// 0x004BF830 (thiscall (skater, start, end, name, side), RET 0x10; at 0x004BFAEB / 0x004BFB99 / 0x004BFC47 / 0x004BFC97)
// side:<n>;sum:<+0x374C>;near:<+0x375C>; the push's set_length (0x004BB1A0 at 0x004BFCC4) push:; the velocity's align
// (0x004050D0 at 0x004BFCE8, the physics record's +0x30 onto the skater's +0x3780) pv:;al:; the turn along the wall
// (0x00405730, cdecl (facing, along, up), at 0x004BFD55) angle:; the display matrix's yaw (0x004AC7D0, thiscall
// (matrix +0x80, angle), RET 4, at 0x004BFE1D - after the rows' rotation 0x004032D0 / 0x004592D0 / 0x00403A00)
// step:;facing:<the record's +0x60 after>.
constexpr uintptr_t kT4SideProbe = 0x004BF830;
constexpr uint32_t kT4SideSum = 0x374C;
constexpr uint32_t kT4SideNearest = 0x375C;
constexpr uintptr_t kT4SetLength = 0x004BB1A0;
constexpr uintptr_t kT4SidePushLengthCall = 0x004BFCC4;
constexpr uintptr_t kT4SidePushAlignCall = 0x004BFCE8;
constexpr uintptr_t kT4TurnAngle = 0x00405730;
constexpr uintptr_t kT4SideTurnAngleCall = 0x004BFD55;
constexpr uintptr_t kT4YawDisplay = 0x004AC7D0;
constexpr uintptr_t kT4SideDisplayYawCall = 0x004BFE1D;
std::string t4_float_bits_text(float value)
{
    uint32_t word = 0;
    std::memcpy(&word, &value, sizeof(word));
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", word);
    return text;
}
void __fastcall t4_side_probe(uintptr_t skater, void* /*edx*/, const float* start, const float* end, uint32_t name,
                              uint32_t side)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*, const float*, uint32_t, uint32_t)>(kT4SideProbe)(
        skater, start, end, name, side);
    t4_note(skater, " sf=side:" + std::to_string(side) + ";sum:" + bits_text(skater + kT4SideSum, 3) +
                        ";near:" + bits_text(skater + kT4SideNearest, 1));
}
void __fastcall t4_side_push_length(uintptr_t vector, void* /*edx*/, float length)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, float)>(kT4SetLength)(vector, length);
    t4_note(vector - kT4SideSum, " sf=push:" + bits_text(vector, 3));
}
void __fastcall t4_side_push_align(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const std::string before = bits_text(vector, 3);
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT4AlignToPlane)(vector, normal);
    t4_note(reinterpret_cast<uintptr_t>(normal) - kT4FloorNormal, " sf=pv:" + before + ";al:" + bits_text(vector, 3));
}
float __cdecl t4_side_turn_angle(float* facing, float* along, float* up)
{
    const float angle = reinterpret_cast<float(__cdecl*)(float*, float*, float*)>(kT4TurnAngle)(facing, along, up);
    if (g_t4_side_skater != 0) {
        t4_note(g_t4_side_skater, " sf=angle:" + t4_float_bits_text(angle));
    }
    return angle;
}
void __fastcall t4_side_display_yaw(uintptr_t matrix, void* /*edx*/, float angle)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, float)>(kT4YawDisplay)(matrix, angle);
    if (g_t4_side_skater != 0) {
        t4_note(g_t4_side_skater,
                " sf=step:" + t4_float_bits_text(angle) + ";facing:" + bits_text(matrix - 0x80 + 0x60, 3));
    }
}
// (round TWINTH13) and after the move: the velocity along the facing (0x004BB780, thiscall (skater), at 0x004C0731)
// " vb=along", the lateral hits and the lean off a wall (0x004BEDC0, thiscall (skater), at 0x004C0749 - after
// 0x004BF170) " vb=side".
constexpr uintptr_t kT4AlongFacing = 0x004BB780;
constexpr uintptr_t kT4AlongFacingCall = 0x004C0731;
constexpr uintptr_t kT4LeanPush = 0x004BEDC0;
constexpr uintptr_t kT4LeanPushCall = 0x004C0749;
void __fastcall t4_along_facing(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT4AlongFacing)(skater);
    t4_note_velocity(skater, "along");
}
void __fastcall t4_lean_push(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT4LeanPush)(skater);
    t4_note_velocity(skater, "side");
}
bool t4_install_extras(const std::string& /*calls*/)
{
    using twin_side::redirect_call_at;
    bool ok = redirect_call_at(kT4WallAheadCall, kT4WallAhead, reinterpret_cast<const void*>(&t4_wall_ahead),
                               "the wall-ahead check");
    ok = redirect_call_at(kT4WallAheadFeelCall, kT4Feel, reinterpret_cast<const void*>(&t4_wall_ahead_feel),
                          "the wall-ahead check's feeler") &&
         ok;
    // (round TWINTH13) vb= / gg=
    ok = redirect_call_at(kT4SpeedCapCall, kT4SpeedCap, reinterpret_cast<const void*>(&t4_speed_cap), "the speed cap") && ok;
    ok = redirect_call_at(kT4AlignVelocityCall, kT4AlignToPlane, reinterpret_cast<const void*>(&t4_align_velocity),
                          "the ground step's velocity align") &&
         ok;
    ok = redirect_call_at(kT4FlattenGravityCall, kT4FlattenOntoPlane, reinterpret_cast<const void*>(&t4_flatten_gravity),
                          "the ground step's gravity flatten") &&
         ok;
    if (read<uint8_t>(kT4StanceFrictionCall) == 0xE8) {
        g_t4_stance_friction = kT4StanceFrictionCall + 5U + static_cast<uintptr_t>(read<int32_t>(kT4StanceFrictionCall + 1));
        ok = redirect_call_at(kT4StanceFrictionCall, g_t4_stance_friction, reinterpret_cast<const void*>(&t4_stance_friction),
                              "the stance friction") &&
             ok;
    }
    ok = redirect_call_at(kT4SideFeelersCall, kT4SideFeelers, reinterpret_cast<const void*>(&t4_side_feelers),
                          "the side feelers") &&
         ok;
    // (round TWINTH14) sf=
    ok = twin_side::redirect_calls(kT4SideProbe, reinterpret_cast<const void*>(&t4_side_probe), "the side feelers' probe") ==
             4 &&
         ok;
    ok = redirect_call_at(kT4SidePushLengthCall, kT4SetLength, reinterpret_cast<const void*>(&t4_side_push_length),
                          "the side push's length") &&
         ok;
    ok = redirect_call_at(kT4SidePushAlignCall, kT4AlignToPlane, reinterpret_cast<const void*>(&t4_side_push_align),
                          "the side push's align") &&
         ok;
    ok = redirect_call_at(kT4SideTurnAngleCall, kT4TurnAngle, reinterpret_cast<const void*>(&t4_side_turn_angle),
                          "the side feelers' turn angle") &&
         ok;
    ok = redirect_call_at(kT4SideDisplayYawCall, kT4YawDisplay, reinterpret_cast<const void*>(&t4_side_display_yaw),
                          "the side feelers' display yaw") &&
         ok;
    ok = redirect_call_at(kT4AlongFacingCall, kT4AlongFacing, reinterpret_cast<const void*>(&t4_along_facing),
                          "the velocity along the facing") &&
         ok;
    ok = redirect_call_at(kT4LeanPushCall, kT4LeanPush, reinterpret_cast<const void*>(&t4_lean_push), "the lean off a wall") &&
         ok;
    // (round TWINTH16) gc= turn / into
    ok = redirect_call_at(kT4TurnValueCall, kT4ScriptValue, reinterpret_cast<const void*>(&t4_turn_value),
                          "the ground check's turn") &&
         ok;
    ok = redirect_call_at(kT4SnapDownValueCall, kT4ScriptValue, reinterpret_cast<const void*>(&t4_snap_down_value),
                          "the ground check's reach") &&
         ok;
    // (round TWINTH18) acos-note: lines
    ok = redirect_call_at(kT4GroundAcosCall, kT4Acos, reinterpret_cast<const void*>(&t4_ground_acos), "the ground check's acos") &&
         ok;
    ok = redirect_call_at(kT4TurnAcosCall, kT4Acos, reinterpret_cast<const void*>(&t4_turn_acos), "the turn about an axis' acos") &&
         ok;
    ok = twin_side::redirect_call_at(kT4GroundCheckCall, kT4GroundCheck, reinterpret_cast<const void*>(&t4_ground_check),
                                     "the ground check") &&
         ok;
    ok = twin_side::redirect_call_at(kT4FrameEndFeelerCall, kT4FrameEndFeeler,
                                     reinterpret_cast<const void*>(&t4_frame_end_feeler), "the frame-end ground feeler") &&
         ok;
    return ok;
}

// (round THPS4DRIFT) " view=<bits>": where the far objects are measured from this frame - the skate module's +0x8DC, the
// skater's camera as the module's frame began (0x004F9280) -, or "none" (+0x8D8: none is far).
std::string t4_viewer_text()
{
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    if (skate == 0) {
        return {};
    }
    return read<uint8_t>(skate + 0x8D8) != 0 ? " view=none" : " view=" + bits_text(skate + 0x8DC, 3);
}

// The K line: the physics state and the position, up and facing rows as float bits (ours' pb= / ub= / fb=), then the
// frame's step notes (gc= fe=, round TWINTH7; wa=, round TWINTH8).
std::string t4_physics_line(uintptr_t skater)
{
    const uintptr_t phys = read<uintptr_t>(skater + kT4Physics);
    if (phys == 0) {
        return {};
    }
    std::string notes;
    if (skater == g_t4_noted_skater) {
        notes.swap(g_t4_notes);
    }
    g_t4_notes.clear();
    // (round TWINTH5) and what decides the ground step's push and friction, by ours' K names: the auto kick +0x37A8,
    // the no-kick flag +0x37B0 and the rolling friction +0x37B4 (the ground step 0x004BFE30 applies the friction
    // 0x004BB200 / 0x004BB730 only while the auto kick is on, bailing +0x3464 or the rolling friction isn't
    // Physics_Rolling_Friction; its push test 0x004BABF0 reads the auto kick or the button box +0x8C4 - box=)
    char text[224];
    std::snprintf(text, sizeof(text), " auto_kick=%u no_kick=%u box=%u rolling=%g crouched=%u crouched_at=%u tense=%d state=%d",
                  read<uint8_t>(skater + kT4AutoKick), read<uint8_t>(skater + kT4NoKick),
                  read<uint8_t>(skater + kT4ButtonBox), static_cast<double>(read<float>(skater + kT4Rolling)),
                  read<uint8_t>(skater + kT4Crouched), read<uint32_t>(skater + kT4CrouchedAt),
                  read<int32_t>(skater + kT4Tense), read<int32_t>(skater + kT4State));
    // (and its ten stats +0x34A4.. - thps4.fields stat.0-9: air, hangtime, ollie, speed, spin, flip speed, switch,
    // rail, lip, manual balance)
    std::string stats = " stats=";
    for (uint32_t i = 0; i < kT4StatCount; ++i) {
        char one[16];
        std::snprintf(one, sizeof(one), i == 0 ? "%g" : ",%g", static_cast<double>(read<float>(skater + kT4Stats + 4 * i)));
        stats += one;
    }
    return std::string(text) + stats + notes + " pb=" + bits_text(phys, 3) + " ub=" + bits_text(phys + 0x50, 3) +
           " fb=" + bits_text(phys + 0x60, 3) + " vl=" + bits_text(phys + 0x30, 3) + // (round TWINTH12: vl= the velocity)
           t4_viewer_text();
}

// (round TWINTH12) The object manager: the skate module's +0x3C (0x004FA400 - SendFlag 0x0050C908 walks it), its list
// at +0x04 with the first node at the list's +0x0C (0x004263E7 / 0x00426428); an object's position +0x40 (the radius
// check 0x004A4180 measures from it, 0x004A422B), its id +0x7C.
void t4_object_lines()
{
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    if (skate != 0) {
        object_list_lines(read<uintptr_t>(skate + 0x3C + 0x04 + 0x0C), 0x7C, 0x40, 0x2A4);
    }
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
// (round TWINTH22) The career's bit words (twin_channel.h kProgressWords), as physrec_hook.cpp's header `career` reads
// them (round PHYS21): the current skater's Career - the skate module's +0x134 the profiles, the current one at +0x14 +
// 4 x [+0x1C] (0x004BE3A0), its Career at +0x558 - GoalFlags +4 (32 words), LevelFlags +0x84 (32), GlobalFlags +0x114
// (8); then the first skater's GlobalFlags (the shared ones' - 0x00420FE0).
bool t3_career_progress(twin_side::CareerProgress* out)
{
    const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
    const uintptr_t profiles = skate != 0 ? read<uintptr_t>(skate + 0x134) : 0;
    if (profiles == 0) {
        return false;
    }
    const uintptr_t current = read<uintptr_t>(profiles + 0x14 + (read<uint32_t>(profiles + 0x1C) * 4));
    const uintptr_t first = read<uintptr_t>(profiles + 0x14);
    if (current == 0 || first == 0) {
        return false;
    }
    out->kind = devtools::twin::kProgressWords;
    const auto words = [out](uintptr_t at, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            out->words.push_back(read<uint32_t>(at + (i * 4)));
        }
    };
    words(current + 0x558 + 4, devtools::twin::kProgressGoalWords);
    words(current + 0x558 + 0x84, devtools::twin::kProgressLevelWords);
    words(current + 0x558 + 0x114, devtools::twin::kProgressGlobalWords);
    words(first + 0x558 + 0x114, devtools::twin::kProgressGlobalWords);
    return true;
}
// The script (0x398 bytes, made by 0x00427440): SetScript 0x004274A0, thiscall (script, name, params, object) - its name
// +0x390, its object +0x38C; the update 0x00427940 (fastcall (script)) - THPS3 keeps no running-script global, so the
// side tracks it (physrec_hook.cpp wraps the update's calls: twin_side::script_running).
constexpr uint32_t kT3ScriptName = 0x390;
constexpr uint32_t kT3ScriptObject = 0x38C;
constexpr uintptr_t kT3SetScript = 0x004274A0;
// The skater (ECX of the update 0x004A8620): position +0x18, velocity +0x334, the matrix's rows +0x354 / +0x364 / +0x374
// (right, up, at - thps3.fields), the physics state +0x8498.
// (round TWINTH12) The object manager: the skate module's +0x78 (0x004387E0 - SendFlag 0x0041D73E walks it), its first
// node at +0x0C (the walk 0x004C2D20 at 0x004C2D58); an object's position +0x18 (the skater's too), its id +0x58.
void t3_object_lines()
{
    const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
    if (skate != 0) {
        object_list_lines(read<uintptr_t>(skate + 0x78 + 0x0C), 0x58, 0x18);
    }
}
// (round TWINSPOT) The objects as the O lines walk them (id, position) - the spots' records.
std::vector<std::pair<uint32_t, twin_side::Vec3>> object_list(uintptr_t first_node, uint32_t id_at, uint32_t position_at)
{
    std::vector<std::pair<uint32_t, twin_side::Vec3>> out;
    uintptr_t node = first_node;
    for (int count = 0; node != 0 && count < 4096; ++count) {
        const uintptr_t object = read<uintptr_t>(node + 4);
        if (object == 0xFFFFFFFFU || object == 0) {
            break;
        }
        out.emplace_back(read<uint32_t>(object + id_at), vec_at(object + position_at));
        node = read<uintptr_t>(node + 0xC);
    }
    return out;
}
std::vector<std::pair<uint32_t, twin_side::Vec3>> t3_spot_objects()
{
    const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
    return skate != 0 ? object_list(read<uintptr_t>(skate + 0x78 + 0x0C), 0x58, 0x18)
                      : std::vector<std::pair<uint32_t, twin_side::Vec3>>{};
}
// (round TWINSPOT) The spot pictures' pieces (twin_spots.h).
// The drawn camera: the viewport list 0x008E1E78 (made by 0x0042D4D0; its viewport n at +0x6C + 4n - 0x004309C0),
// a viewport's RenderWare camera at +0x10 and that camera's frame at the camera's +0x04 (ResetCamera 0x0041ACA0 puts
// each viewport's [[+0x10] +0x04] to the identity through 0x0055ADE0, which writes a frame's modelling matrix +0x10..
// +0x4C and its flags +0x1C and links it into the root's (+0xA0) dirty list - RenderWare's RwFrame). The frame's
// world matrix (+0x50: right, up +0x60, at +0x70 - the way it looks -, position +0x80) is what the last frame was drawn
// from; the camera's view window (+0x68 / +0x6C: the tangents of half the horizontal / vertical angle) its field of
// view.
constexpr uintptr_t kT3Viewports = 0x008E1E78;
constexpr uint32_t kT3FirstViewport = 0x6C;
constexpr uint32_t kT3ViewportCamera = 0x10;
constexpr uint32_t kT3CameraFrame = 0x04;
constexpr uint32_t kT3CameraViewWindow = 0x68;
constexpr uint32_t kT3FrameWorld = 0x50;
bool t3_spot_camera(twin_side::SpotCamera* out)
{
    const uintptr_t viewport = read<uintptr_t>(read<uintptr_t>(kT3Viewports) + kT3FirstViewport);
    const uintptr_t camera = read<uintptr_t>(viewport + kT3ViewportCamera);
    const uintptr_t frame = read<uintptr_t>(camera + kT3CameraFrame);
    if (viewport == 0 || camera == 0 || frame == 0) {
        return false;
    }
    static bool logged = false;
    if (!logged) {
        logged = true;
        // (once: the camera's words +0x14..+0x93 - the view window's place checked against them)
        std::string words;
        for (uint32_t at = 0x14; at < 0x94; at += 4) {
            char text[32];
            std::snprintf(text, sizeof(text), " +%02X=%g", at, static_cast<double>(read<float>(camera + at)));
            words += text;
        }
        twin_side::log("spots: THPS3's camera 0x%08X (viewport 0x%08X, frame 0x%08X):%s", static_cast<unsigned>(camera),
                       static_cast<unsigned>(viewport), static_cast<unsigned>(frame), words.c_str());
    }
    out->up = vec_at(frame + kT3FrameWorld + 0x10);
    out->fwd = vec_at(frame + kT3FrameWorld + 0x20);
    out->pos = vec_at(frame + kT3FrameWorld + 0x30);
    out->tan_x = read<float>(camera + kT3CameraViewWindow);
    out->tan_y = read<float>(camera + kT3CameraViewWindow + 4);
    return out->tan_x > 0.0F && out->tan_y > 0.0F;
}
// The world held: PauseGame's (0x0041E910) own call, the front end 0x008E1FB0's pause 0x00449EB0 (thiscall (front end,
// bool), RET 4): the skate module's objects, every skater, the scripts, the game clock, the panel - and no menu (the
// pause menu is a script of its own). Its first bytes checked first.
constexpr uintptr_t kT3FrontEnd = 0x008E1FB0;
constexpr uintptr_t kT3PauseGame = 0x00449EB0;
bool t3_spot_freeze(bool on)
{
    static const uint8_t kHead[] = {0x6A, 0xFF, 0x68, 0x40, 0xFA, 0x57, 0x00};
    uint8_t head[sizeof(kHead)] = {};
    const uintptr_t front_end = read<uintptr_t>(kT3FrontEnd);
    if (front_end == 0 || !twin_side::read_bytes(kT3PauseGame, head, sizeof(head)) ||
        std::memcmp(head, kHead, sizeof(kHead)) != 0) {
        twin_side::log("spots: THPS3's pause 0x%08X isn't as known (or no front end) - the world not held",
                       static_cast<unsigned>(kT3PauseGame));
        return false;
    }
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT3PauseGame)(front_end, nullptr, on ? 1 : 0);
    return read<uint8_t>(front_end + 0x49) == (on ? 1 : 0); // (its paused byte, 0x00449FFB)
}
// The HUD: TogglePanel (0x004221C0) sets the panel 0x008E1FC4's +0x54 (shown) and +0x5D (1) through 0x0045AE80 - while
// +0x54 is clear the panel draws only its messages (the score, trick text and meters put away: 0x0045ACA0).
constexpr uintptr_t kT3Panel = 0x008E1FC4;
bool t3_spot_hud(bool shown)
{
    const uintptr_t panel = read<uintptr_t>(kT3Panel);
    if (panel == 0) {
        return false;
    }
    const uint8_t bytes[2] = {static_cast<uint8_t>(shown ? 1 : 0), 1};
    return twin_side::write_code(panel + 0x54, &bytes[0], 1) && twin_side::write_code(panel + 0x5D, &bytes[1], 1);
}
// THPS3's own gamma / brightness: none on the PC - its ApplyChangeGamma (0x004259F0) is MOV AL, 1 / RET (checked), and
// neither THPS3.exe nor PartyMod's DLL names a gamma ramp; the frames are drawn as they are.
std::string t3_spot_display()
{
    uint8_t head[3] = {};
    twin_side::read_bytes(0x004259F0, head, sizeof(head));
    const bool stub = head[0] == 0xB0 && head[1] == 0x01 && head[2] == 0xC3;
    return stub ? "THPS3 has no gamma or brightness setting: ApplyChangeGamma (0x004259F0) returns at once (MOV AL,1; RET), "
                  "no gamma ramp is set by THPS3.exe or partymod.dll - frames drawn as they are"
                : "THPS3's ApplyChangeGamma (0x004259F0) isn't the known stub here - its gamma unknown";
}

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
// (round TWINTH5) and what decides the ground step's friction, by ours' K names: the auto kick +0x8810 and the rolling
// friction +0x881C (the friction 0x0049E590 runs the stance and rolling friction 0x0049E380 / 0x0049E550 only while the
// auto kick is on, bailing +0x83B0 or the rolling friction isn't Physics_Rolling_Friction).
// (round TWINTH5) Its ten stats at +0x83D0 (the stat values 0x0049F3C0 reads - thps3.fields stat.0-9).
constexpr uint32_t kT3Stats = 0x83D0;
constexpr uint32_t kT3StatCount = 10;
int t3_stats(uintptr_t skater, std::array<float, 16>* out)
{
    for (uint32_t i = 0; i < kT3StatCount; ++i) {
        (*out)[i] = read<float>(skater + kT3Stats + 4 * i);
    }
    return static_cast<int>(kT3StatCount);
}
// (round TWINTH7) The script symbols: start-up (0x0042BF70) registers each command of the table 0x005B7510 through
// 0x0042B900 (the name's checksum): the symbol is a 20-byte entry of the hash table 0x0087D8F8, bucket checksum & 0xFFF,
// chained at +0x10 from the bucket's own entry (its +0x08 bit 2: in use). Its first word keeps checksum >> 12 in its low
// 20 bits (the bucket is the rest), +0x04 the type (8 a command), +0x0C the command's function - what the interpreter
// calls, so the one to wrap.
constexpr uintptr_t kT3Symbols = 0x0087D8F8;
uintptr_t t3_command_slot(uint32_t name)
{
    uintptr_t entry = kT3Symbols + (name & 0xFFFU) * 20U;
    if ((read<uint8_t>(entry + 8) & 2U) == 0) {
        return 0;
    }
    for (int hops = 0; entry != 0 && hops < 4096; ++hops, entry = read<uintptr_t>(entry + 0x10)) {
        if ((read<uint32_t>(entry) & 0xFFFFFU) == (name >> 12) && read<uint8_t>(entry + 4) == 8) {
            return entry + 0xC;
        }
    }
    return 0;
}
constexpr uint32_t kT3AutoKick = 0x8810;
constexpr uint32_t kT3Rolling = 0x881C;
// (round TWINTH9) The ground check (0x0049ED30, thiscall (skater), from the ground step 0x004A2130 at 0x004A23E8 only) and
// the frame-end ground feeler (0x004A7120, thiscall (skater, int), RET 4, from the update 0x004A8620 at 0x004A8B6E) wrapped:
// " gc=" / " fe=" step notes with THPS4's / THUG1's keys and ours', so twin_bits compares them. The ground check's feeler
// runs from +0x865C to +0x866C (it makes both from the up row, 0x0049ED89-0x0049EE96), the hit point +0x8694 (the snap's
// position, 0x0049EF3A), the vector added to it +0x8688 (0x0049EF49), the flag +0x8740 (set: no snap, 0x0049EF23); the
// rows right +0x354, up +0x364, at +0x374, the position +0x18, the state +0x8498. THPS3 writes no last position or
// ground normal of its own (ours' old= / ground_n= are not compared).
constexpr uintptr_t kT3GroundCheck = 0x0049ED30;
constexpr uintptr_t kT3GroundCheckCall = 0x004A23E8;
constexpr uintptr_t kT3FrameEndFeeler = 0x004A7120;
constexpr uintptr_t kT3FrameEndFeelerCall = 0x004A8B6E;
constexpr uint32_t kT3FeelerStart = 0x865C;
constexpr uint32_t kT3FeelerEnd = 0x866C;
constexpr uint32_t kT3HitAt = 0x8694;
constexpr uint32_t kT3HitOffset = 0x8688;
constexpr uint32_t kT3NoSnap = 0x8740;
constexpr uint32_t kT3State = 0x8498;
uintptr_t g_t3_noted_skater = 0;
std::string g_t3_notes;
void t3_note(uintptr_t skater, const std::string& note)
{
    if (skater != g_t3_noted_skater) {
        g_t3_notes.clear();
        g_t3_noted_skater = skater;
    }
    g_t3_notes += note;
}
void __fastcall t3_ground_check(uintptr_t skater)
{
    const std::string entry = " gc=facing:" + bits_text(skater + 0x374, 3) + ";up:" + bits_text(skater + 0x364, 3) +
                              ";pos:" + bits_text(skater + 0x18, 3);
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3GroundCheck)(skater);
    char text[64];
    std::snprintf(text, sizeof(text), ";no_snap:%u;state:%d", read<uint8_t>(skater + kT3NoSnap),
                  read<int32_t>(skater + kT3State));
    t3_note(skater, entry + ";hit_add:" + bits_text(skater + kT3HitOffset, 3) + ";hit_at:" + bits_text(skater + kT3HitAt, 3) +
                        text + ";now:" + bits_text(skater + 0x18, 3) + ";start:" + bits_text(skater + kT3FeelerStart, 3) +
                        ";end:" + bits_text(skater + kT3FeelerEnd, 3) + ";facing_now:" + bits_text(skater + 0x374, 3) +
                        ";up_now:" + bits_text(skater + 0x364, 3));
}
void __fastcall t3_frame_end_feeler(uintptr_t skater, void* /*edx*/, int flag)
{
    const std::string before = bits_text(skater + 0x18, 3);
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT3FrameEndFeeler)(skater, nullptr, flag);
    t3_note(skater, " fe=pos:" + before + ">" + bits_text(skater + 0x18, 3));
}
// (round TWINTH13) The velocity's bits at the points ours' vb= notes are taken (as THUG1's, twin_thug1.cpp): the speed
// cap 0x0049E260 (thiscall (skater), from the update 0x004A8620 at 0x004A8ABD) in / out; the ground step 0x004A2130's
// align of the velocity (+0x334) to the floor (+0x87E4: 0x0040FA90, thiscall (vector, normal), RET 4, at 0x004A21AE) in /
// out and its flatten of gravity onto the floor (0x0040FA20, the same convention, at 0x004A2203: " gg=" the gravity after
// and the normal); the friction 0x0049E590's entry (at 0x004A22EB) and the side feelers 0x004A1A00's exit (thiscall
// (skater, int), RET 4, at 0x004A22F3). THPS3's align runs whatever the speed (ours' only above kMoving: a skater at
// rest writes no align_in / aligned in ours).
constexpr uint32_t kT3Velocity = 0x334;
constexpr uint32_t kT3FloorNormal = 0x87E4;
constexpr uintptr_t kT3SpeedCap = 0x0049E260;
constexpr uintptr_t kT3SpeedCapCall = 0x004A8ABD;
constexpr uintptr_t kT3AlignToPlane = 0x0040FA90;
constexpr uintptr_t kT3AlignVelocityCall = 0x004A21AE;
constexpr uintptr_t kT3FlattenOntoPlane = 0x0040FA20;
constexpr uintptr_t kT3FlattenGravityCall = 0x004A2203;
constexpr uintptr_t kT3GroundFriction = 0x0049E590;
constexpr uintptr_t kT3GroundFrictionCall = 0x004A22EB;
constexpr uintptr_t kT3SideFeelers = 0x004A1A00;
constexpr uintptr_t kT3SideFeelersCall = 0x004A22F3;
void t3_note_velocity(uintptr_t skater, const char* label)
{
    t3_note(skater, std::string(" vb=") + label + ":" + bits_text(skater + kT3Velocity, 3));
}
void __fastcall t3_speed_cap(uintptr_t skater)
{
    t3_note_velocity(skater, "cap_in");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3SpeedCap)(skater);
    t3_note_velocity(skater, "cap_out");
}
void __fastcall t3_align_velocity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const uintptr_t skater = vector - kT3Velocity;
    t3_note_velocity(skater, "align_in");
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT3AlignToPlane)(vector, normal);
    t3_note_velocity(skater, "aligned");
}
void __fastcall t3_flatten_gravity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT3FlattenOntoPlane)(vector, normal);
    const auto at = reinterpret_cast<uintptr_t>(normal);
    t3_note(at - kT3FloorNormal, " gg=g:" + bits_text(vector, 3) + ";n:" + bits_text(at, 3));
}
void __fastcall t3_ground_friction(uintptr_t skater)
{
    t3_note_velocity(skater, "gravity");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3GroundFriction)(skater);
}
void __fastcall t3_side_feelers(uintptr_t skater, void* /*edx*/, int flag)
{
    t3_note_velocity(skater, "fric"); // (round TWINTH14: after the friction, before the side feelers)
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT3SideFeelers)(skater, nullptr, flag);
    t3_note_velocity(skater, "fsf");
}
// (round TWINTH14) " sf=" - the side feelers 0x004A1A00's steps, ours' check_side_feelers notes: after each side's probe
// 0x004A1900 (thiscall (skater, start, end, name, side), RET 0x10; at 0x004A1BA7 / 0x004A1C4C / 0x004A1CF7 / 0x004A1D3E)
// side:<n>;sum:<the hit normals' sum +0x87B0>;near:<the nearest hit +0x87C0>; the push set to its length (0x004A1E80,
// thiscall (vector, length), RET 4, at 0x004A1D6B) push:<the sum after>; the velocity's align to the floor after the
// push is added (0x0040FA90 at 0x004A1D89) pv:<before>;al:<after>; the turn along the wall (0x0040FFB0, cdecl (facing,
// along, up), at 0x004A1DEC) angle:<its result>; the display matrix's yaw (0x004A1EE0, thiscall (matrix, angle), RET 4,
// at 0x004A1E69 - after the skater's own at 0x004A1E50) step:<the angle>;facing:<the facing +0x374 after>.
constexpr uintptr_t kT3SideProbe = 0x004A1900;
constexpr uint32_t kT3SideSum = 0x87B0;
constexpr uint32_t kT3SideNearest = 0x87C0;
constexpr uintptr_t kT3SetLength = 0x004A1E80;
constexpr uintptr_t kT3SidePushLengthCall = 0x004A1D6B;
constexpr uintptr_t kT3SidePushAlignCall = 0x004A1D89;
constexpr uintptr_t kT3TurnAngle = 0x0040FFB0;
constexpr uintptr_t kT3SideTurnAngleCall = 0x004A1DEC;
constexpr uintptr_t kT3YawMatrix = 0x004A1EE0;
constexpr uintptr_t kT3SideDisplayYawCall = 0x004A1E69;
constexpr uint32_t kT3DisplayMatrix = 0x83F8;
std::string float_bits_text(float value)
{
    uint32_t word = 0;
    std::memcpy(&word, &value, sizeof(word));
    char text[16];
    std::snprintf(text, sizeof(text), "%08x", word);
    return text;
}
void __fastcall t3_side_probe(uintptr_t skater, void* /*edx*/, const float* start, const float* end, uint32_t name,
                              uint32_t side)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*, const float*, uint32_t, uint32_t)>(kT3SideProbe)(
        skater, start, end, name, side);
    t3_note(skater, " sf=side:" + std::to_string(side) + ";sum:" + bits_text(skater + kT3SideSum, 3) +
                        ";near:" + bits_text(skater + kT3SideNearest, 1));
}
void __fastcall t3_side_push_length(uintptr_t vector, void* /*edx*/, float length)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, float)>(kT3SetLength)(vector, length);
    t3_note(vector - kT3SideSum, " sf=push:" + bits_text(vector, 3));
}
void __fastcall t3_side_push_align(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const std::string before = bits_text(vector, 3);
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kT3AlignToPlane)(vector, normal);
    t3_note(vector - kT3Velocity, " sf=pv:" + before + ";al:" + bits_text(vector, 3));
}
float __cdecl t3_side_turn_angle(float* facing, float* along, float* up)
{
    const float angle = reinterpret_cast<float(__cdecl*)(float*, float*, float*)>(kT3TurnAngle)(facing, along, up);
    t3_note(reinterpret_cast<uintptr_t>(facing) - 0x374, " sf=angle:" + float_bits_text(angle));
    return angle;
}
void __fastcall t3_side_display_yaw(uintptr_t matrix, void* /*edx*/, float angle)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, float)>(kT3YawMatrix)(matrix, angle);
    const uintptr_t skater = matrix - kT3DisplayMatrix;
    t3_note(skater, " sf=step:" + float_bits_text(angle) + ";facing:" + bits_text(skater + 0x374, 3));
}
// (round TWINTH13) and after the move: the velocity along the facing (0x0049E5E0, thiscall (skater), at 0x004A2517)
// " vb=along", the lateral hits (0x004A1520) and the lean off a wall (0x004A1160, thiscall (skater), at 0x004A2538)
// " vb=side".
constexpr uintptr_t kT3AlongFacing = 0x0049E5E0;
constexpr uintptr_t kT3AlongFacingCall = 0x004A2517;
constexpr uintptr_t kT3LeanPush = 0x004A1160;
constexpr uintptr_t kT3LeanPushCall = 0x004A2538;
void __fastcall t3_along_facing(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3AlongFacing)(skater);
    t3_note_velocity(skater, "along");
}
void __fastcall t3_lean_push(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3LeanPush)(skater);
    t3_note_velocity(skater, "side");
}
// (round TWINTH13) " mx=<label>:<row 0>/<row 1>/<row 2>;<label>_v:<velocity>" - the skater's matrix (+0x354, +0x364,
// +0x374) and velocity after a labelled step, ours' collision_events::note_rows: the vert air start 0x0049D1B0 (thiscall
// (skater); every call - the ground check's 0x0049EFA4, the jump's 0x0049FB25, the ground step's 0x004A2551) "vert",
// breaking out of vert 0x0049D3F0 (thiscall (skater); 0x0049EFDA, the air step's 0x004A2950) "break", and before the
// update's square-up of the matrix about up (0x0040F0E0, thiscall (matrix, axis), RET 4, at 0x004A8DB8) "sq".
constexpr uintptr_t kT3StartVertAir = 0x0049D1B0;
constexpr uintptr_t kT3BreakVert = 0x0049D3F0;
constexpr uintptr_t kT3SquareUp = 0x0040F0E0;
constexpr uintptr_t kT3FinalSquareUpCall = 0x004A8DB8;
constexpr uint32_t kT3Rows = 0x354;
void t3_note_rows(uintptr_t skater, const char* label)
{
    t3_note(skater, std::string(" mx=") + label + ":" + bits_text(skater + kT3Rows, 3) + "/" +
                        bits_text(skater + kT3Rows + 0x10, 3) + "/" + bits_text(skater + kT3Rows + 0x20, 3) + ";" + label +
                        "_v:" + bits_text(skater + kT3Velocity, 3) + ";" + label + "_n:" + bits_text(skater + 0x87D4, 3));
}
void __fastcall t3_start_vert_air(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3StartVertAir)(skater);
    t3_note_rows(skater, "vert");
}
void __fastcall t3_break_vert(uintptr_t skater)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kT3BreakVert)(skater);
    t3_note_rows(skater, "break");
}
void __fastcall t3_final_square_up(uintptr_t matrix, void* /*edx*/, int axis)
{
    t3_note_rows(matrix - kT3Rows, "sq");
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(kT3SquareUp)(matrix, nullptr, axis);
}
bool t3_install_extras(const std::string& /*calls*/)
{
    using twin_side::redirect_call_at;
    bool ok = redirect_call_at(kT3GroundCheckCall, kT3GroundCheck, reinterpret_cast<const void*>(&t3_ground_check),
                               "the ground check");
    ok = redirect_call_at(kT3FrameEndFeelerCall, kT3FrameEndFeeler, reinterpret_cast<const void*>(&t3_frame_end_feeler),
                          "the frame-end ground feeler") &&
         ok;
    // (round TWINTH13) vb= / gg= / mx=
    ok = redirect_call_at(kT3SpeedCapCall, kT3SpeedCap, reinterpret_cast<const void*>(&t3_speed_cap), "the speed cap") && ok;
    ok = redirect_call_at(kT3AlignVelocityCall, kT3AlignToPlane, reinterpret_cast<const void*>(&t3_align_velocity),
                          "the ground step's velocity align") &&
         ok;
    ok = redirect_call_at(kT3FlattenGravityCall, kT3FlattenOntoPlane, reinterpret_cast<const void*>(&t3_flatten_gravity),
                          "the ground step's gravity flatten") &&
         ok;
    ok = redirect_call_at(kT3GroundFrictionCall, kT3GroundFriction, reinterpret_cast<const void*>(&t3_ground_friction),
                          "the ground friction") &&
         ok;
    ok = redirect_call_at(kT3SideFeelersCall, kT3SideFeelers, reinterpret_cast<const void*>(&t3_side_feelers),
                          "the side feelers") &&
         ok;
    // (round TWINTH14) sf=
    ok = twin_side::redirect_calls(kT3SideProbe, reinterpret_cast<const void*>(&t3_side_probe), "the side feelers' probe") ==
             4 &&
         ok;
    ok = redirect_call_at(kT3SidePushLengthCall, kT3SetLength, reinterpret_cast<const void*>(&t3_side_push_length),
                          "the side push's length") &&
         ok;
    ok = redirect_call_at(kT3SidePushAlignCall, kT3AlignToPlane, reinterpret_cast<const void*>(&t3_side_push_align),
                          "the side push's align") &&
         ok;
    ok = redirect_call_at(kT3SideTurnAngleCall, kT3TurnAngle, reinterpret_cast<const void*>(&t3_side_turn_angle),
                          "the side feelers' turn angle") &&
         ok;
    ok = redirect_call_at(kT3SideDisplayYawCall, kT3YawMatrix, reinterpret_cast<const void*>(&t3_side_display_yaw),
                          "the side feelers' display yaw") &&
         ok;
    ok = redirect_call_at(kT3AlongFacingCall, kT3AlongFacing, reinterpret_cast<const void*>(&t3_along_facing),
                          "the velocity along the facing") &&
         ok;
    ok = redirect_call_at(kT3LeanPushCall, kT3LeanPush, reinterpret_cast<const void*>(&t3_lean_push), "the lean off a wall") &&
         ok;
    ok = twin_side::redirect_calls(kT3StartVertAir, reinterpret_cast<const void*>(&t3_start_vert_air), "the vert air start") ==
             3 &&
         ok;
    ok = twin_side::redirect_calls(kT3BreakVert, reinterpret_cast<const void*>(&t3_break_vert), "breaking out of vert") == 2 &&
         ok;
    ok = redirect_call_at(kT3FinalSquareUpCall, kT3SquareUp, reinterpret_cast<const void*>(&t3_final_square_up),
                          "the update's square-up") &&
         ok;
    return ok;
}
std::string t3_physics_line(uintptr_t skater)
{
    std::string notes;
    if (skater == g_t3_noted_skater) {
        notes.swap(g_t3_notes);
    }
    g_t3_notes.clear();
    char text[128];
    std::snprintf(text, sizeof(text), " auto_kick=%u rolling=%g state=%d", read<uint8_t>(skater + kT3AutoKick),
                  static_cast<double>(read<float>(skater + kT3Rolling)), read<int32_t>(skater + 0x8498));
    std::string stats = " stats=";
    for (uint32_t i = 0; i < kT3StatCount; ++i) {
        char one[16];
        std::snprintf(one, sizeof(one), i == 0 ? "%g" : ",%g", static_cast<double>(read<float>(skater + kT3Stats + 4 * i)));
        stats += one;
    }
    return std::string(text) + stats + notes + " pb=" + bits_text(skater + 0x18, 3) + " ub=" + bits_text(skater + 0x364, 3) +
           " fb=" + bits_text(skater + 0x374, 3) +
           " vl=" + bits_text(skater + 0x334, 3); // (round TWINTH12: vl= the velocity, +0x334)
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
    // (round TWINTH9) an object's id - its node's name, what the keyed streams key it by on both sides - is at +0x7C:
    // SendFlag's test of each object against name= (0x0050C980, at 0x0050C989). +0x14 (THUG1's) held another word: every
    // THPS4 consumer on an object was keyed apart from ours' (the car generators' waits from frame 9).
    p.object_id = 0x7C;
    p.set_script = kT4SetScript;
    p.set_script_args = 4;
    p.params_readable = false; // (THPS4's structure is {first, last}: its components' layout not yet read)
    p.skater_view = &t4_skater_view;
    p.vblanks = &t4_vblanks;
    p.clock_ms = &t4_clock_ms;
    p.physics_line = &t4_physics_line;
    p.stats = &t4_stats;
    p.career_progress = &t4_career_progress;
    p.install_extras = &t4_install_extras;
    p.object_lines = &t4_object_lines;
    return p;
}

twin_side::Profile thps3()
{
    twin_side::Profile p;
    p.game = "THPS3";
    p.streams = {kT3Stream1, kT3Stream2};
    p.rnd = {kT3Rnd1, kT3Rnd2};
    p.rnd_head = {{{0x8B, 0x0D, 0xC8, 0x10, 0x85}, {0x8B, 0x0D, 0xD0, 0x10, 0x85}}};
    p.seed = 0x0040E430; // (round TWINTH28: its callers 0x0040A340, the run start 0x00408490, the replay 0x004084F0)
    p.seed_head = {0x8B, 0x44, 0x24, 0x04, 0xBA};
    p.checksum = kT3Checksum;
    p.level = &t3_level;
    p.running_script = 0; // (tracked: physrec_hook.cpp wraps the script update)
    p.script_name = kT3ScriptName;
    p.script_object = kT3ScriptObject;
    // (round TWINTH9) its node's name at +0x58: SendFlag's test of each object against name= (0x0041D960, at 0x0041D969)
    p.object_id = 0x58;
    p.set_script = kT3SetScript;
    p.set_script_args = 3;
    p.params_readable = false;
    p.skater_view = &t3_skater_view;
    p.physics_line = &t3_physics_line;
    p.install_extras = &t3_install_extras;
    p.stats = &t3_stats;
    p.career_progress = &t3_career_progress;
    p.run_end_script = 0xA25A5E3AU; // EndRunScript (round TWINTH22: a career run's end - twin_side.h run_end_script)
    p.command_slot = &t3_command_slot;
    p.object_lines = &t3_object_lines;
    // (round TWINSPOT) the spot pictures: thps3.fields' pos / t3.old_pos / mat / t3.disp_mat / vel / state / t3.paused
    p.spots.skater = {.pos = 0x18,
                      .old_pos = 0x28,
                      .mat = 0x354,
                      .disp_mat = 0x83F8,
                      .vel = 0x334,
                      .state = 0x8498,
                      .paused = 0xC0,
                      .ground_state = 0};
    p.spots.camera = &t3_spot_camera;
    p.spots.put_camera = nullptr; // (not found yet: a spot of its own camera is refused - twin_spots.cpp missing_piece)
    p.spots.freeze = &t3_spot_freeze;
    p.spots.hud = &t3_spot_hud;
    p.spots.display = &t3_spot_display;
    p.spots.objects = &t3_spot_objects;
    p.spots.moving = "THPS3's own pause (PauseGame 0x0041E910 -> 0x00449EB0) holds the objects, skaters, scripts, the "
                     "game clock and the panel; what still moves under it shows between two runs' pictures";
    return p;
}

} // namespace twin_profiles
