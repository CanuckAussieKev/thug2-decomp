// The twin's THUG1 side (round T1TWIN; a Profile of the shared layer twin_side.h since round TWINTH4). THUGPM.exe's
// addresses (the PartyMod build of THUG.exe - the one PartyMod's patcher makes; partymod.dll replaces its window, its
// message pump and its pad read, not what is hooked here). Besides what every game gives the shared layer, THUG1's side
// traces the skater's member function calls and fills its K line with the core physics' step notes (rounds TWIN9-15).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <array>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "twin_profiles.h"
#include "twin_side.h"

namespace twin_profiles {
namespace {

using twin_side::bits_text;
using twin_side::read;
using twin_side::vec_text;

// The random streams (THUG1's Rnd 0x00403440: add 0x00698130, mul 0x00698134, value 0x00698138; its second stream
// 0x00403490: 0x00698124 / 0x00698128 / 0x0069812C; the spread 0x004034E0 steps the first inline; seeded by 0x00403400)
constexpr twin_side::Stream kStream1{0x00698130, 0x00698134, 0x00698138};
constexpr twin_side::Stream kStream2{0x00698124, 0x00698128, 0x0069812C};
constexpr uintptr_t kRnd1 = 0x00403440;
constexpr uintptr_t kRnd2 = 0x00403490;
constexpr uintptr_t kSpread = 0x004034E0;
constexpr uintptr_t kChecksum = 0x00401920; // cdecl (const char*): the name's checksum
// The skate module (0x0076A788 -> the module): its level's load script checksum at +0x398 (Skate::ChangeLevel
// 0x004F90B0 sets it)
constexpr uintptr_t kSkateModule = 0x0076A788;
constexpr uint32_t kLevelOffset = 0x398;
// An object's position at +0x40 (the composite object's debug print 0x0041BFE0 "Obj details: pos" prints +0x40..+0x48),
// its id at +0x14, the matrix's forward row +0x80 (round T1WALK: +0x60 right, +0x70 up), its velocity +0xA0
constexpr uint32_t kObjectPosition = 0x40;
constexpr uint32_t kObjectForward = 0x80;
constexpr uint32_t kObjectVelocity = 0xA0;
constexpr uint32_t kObjectId = 0x14;
// (round T1TURNMS) The vblank count (a u64: 0x00582A00, the main loop's 0x00421B5F, adds one a pass) and the ms clock
// 0x00582C20 (cdecl, no arguments - the button times, 0x005199E0, read it).
constexpr uintptr_t kVblankCount = 0x007CC868;
constexpr uintptr_t kClockMs = 0x00582C20;
// A script's SetScript (0x0040F8B0, thiscall (script, name, code, params, object), RET 0x10 - RunScript 0x0040FD00,
// the spawns and the objects' scripts all start through it); the running script 0x0069842C (set by the script's update
// 0x0040F0A0 while it runs; its name at +0xBC - a called script's while it runs -, its object at +0xB0)
constexpr uintptr_t kSetScript = 0x0040F8B0;
constexpr uintptr_t kRunningScript = 0x0069842C;
constexpr uint32_t kScriptName = 0xBC;
constexpr uint32_t kScriptObject = 0xB0;
// (round TWIN6) A script's member function calls, traced as the host traces them (a C line for a name the calls list
// gives whole: StartGap, EndGap, FirstTimeOnThisRail - the skater's members, which the command table hasn't). Both go
// to the object's CallMemberFunction (vtable +8: (name, params, script)) with the statement's parameters at the script's
// +0x10:
//   0x0040E940 (thiscall (script), RET) - a statement's command: token 0x44 (a member function, its name the next word
//     - 0x0040A8F0 reads it) at the script's pc (+0xC); the other tokens (0x43 a C function...) go on as they were;
//   0x0040DE60 (thiscall (script, name, object), RET 8) - a name the statement found to be a member function, on
//     `object` (null: the script's own, +0xB0) - the "Tried to call member function" path.
constexpr uintptr_t kExecuteCommand = 0x0040E940;
constexpr uintptr_t kCallMember = 0x0040DE60;
constexpr uint32_t kScriptPc = 0xC;
constexpr uint32_t kScriptParams = 0x10;
constexpr uint8_t kMemberToken = 0x44;
// (round TWIN6) THUG1's profile global flags: the career's bit array at [[0x0076A788] + 0x20] + 0x584 (GetGlobalFlag
// 0x00534DB0 -> 0x00519C50: bit n of word n / 32 - twin_channel.h kGlobalFlagWords)
constexpr uint32_t kCareerOffset = 0x20;
constexpr uint32_t kGlobalFlagsOffset = 0x584;
// (round TWIN6) The local skater's score (CSkater +0x274 -> +0x18: 0x005164F0, as SkaterGetScoreInfo 0x005338C0 reads
// it): the total at +4 (its value outside net games - 0x004F4C90), the score pot +0x54 x +0xC (scorepot), the last
// score landed +0x18 (lastscorelanded)
constexpr uint32_t kSkaterScoreHolder = 0x274;
constexpr uint32_t kScoreOf = 0x18;
constexpr uint32_t kScoreTotal = 0x4;
constexpr uint32_t kScorePotBase = 0x54;
constexpr uint32_t kScorePotScale = 0xC;
constexpr uint32_t kScoreLastLanded = 0x18;

const double k5000 = 5000.0;
// THUG1's 0x004034E0 (float (float range)): the sample's x87 steps as the original's, after the keyed draw.
__declspec(naked) void t1_spread()
{
    __asm {
        call twin_side_spread_sample
        push eax
        fild dword ptr [esp]
        fld qword ptr [k5000]
        fsub st(1), st
        fxch st(1)
        fstp dword ptr [esp]
        fld dword ptr [esp]
        fmul dword ptr [esp + 8]
        fdivrp st(1), st
        fstp dword ptr [esp + 8]
        fld dword ptr [esp + 8]
        pop ecx
        ret
    }
}

uint32_t level()
{
    const uintptr_t skate = read<uintptr_t>(kSkateModule);
    return skate != 0 ? read<uint32_t>(skate + kLevelOffset) : 0;
}
twin_side::Vec3 vec_at(uintptr_t at) { return {read<float>(at), read<float>(at + 4), read<float>(at + 8)}; }
void skater_view(uintptr_t skater, twin_side::SkaterView* out)
{
    out->pos = vec_at(skater + kObjectPosition);
    out->vel = vec_at(skater + kObjectVelocity);
    out->fwd = vec_at(skater + kObjectForward);
}
bool vblanks(uint64_t* out)
{
    *out = read<uint64_t>(kVblankCount);
    return true;
}
int clock_ms() { return reinterpret_cast<int(__cdecl*)()>(kClockMs)(); }
bool global_flags(std::array<uint32_t, 16>* out)
{
    const uintptr_t career = read<uintptr_t>(read<uintptr_t>(kSkateModule) + kCareerOffset);
    for (size_t i = 0; i < out->size(); ++i) {
        (*out)[i] = career != 0 ? read<uint32_t>(career + kGlobalFlagsOffset + static_cast<uintptr_t>(i) * 4U) : 0U;
    }
    return true;
}
bool score(uintptr_t skater, std::array<int32_t, 3>* out)
{
    const uintptr_t holder = read<uintptr_t>(read<uintptr_t>(skater + kSkaterScoreHolder) + kScoreOf);
    if (holder == 0) {
        return false;
    }
    *out = {read<int32_t>(holder + kScoreTotal),
            read<int32_t>(holder + kScorePotBase) * read<int32_t>(holder + kScorePotScale),
            read<int32_t>(holder + kScoreLastLanded)};
    return true;
}

// --- (round TWIN6) the member function calls ---
std::vector<std::pair<uint32_t, std::string>> g_members; // the calls list's whole names, by checksum
const std::string* member_traced(uint32_t name)
{
    for (const auto& [value, text] : g_members) {
        if (value == name) {
            return &text;
        }
    }
    return nullptr;
}
void member_line(const std::string& name, uintptr_t script)
{
    std::string line = twin_side::stamp('C') + " " + name + " ";
    twin_side::append_struct(line, read<uintptr_t>(script + kScriptParams), 0);
    twin_side::trace_line(line);
}
using ExecuteFn = uint32_t(__fastcall*)(void* script, void* edx);
uint32_t __fastcall t1_execute_command(void* script, void* edx)
{
    const auto at = reinterpret_cast<uintptr_t>(script);
    const std::string* traced = nullptr;
    if (twin_side::tracing()) {
        const uintptr_t pc = read<uintptr_t>(at + kScriptPc);
        if (read<uint8_t>(pc) == kMemberToken) {
            traced = member_traced(read<uint32_t>(pc + 1));
        }
    }
    const uint32_t result = reinterpret_cast<ExecuteFn>(kExecuteCommand)(script, edx);
    // (after the call: its parameters parsed - the host writes its line before the call, the frame is the same)
    if (traced != nullptr) {
        member_line(*traced, at);
    }
    return result;
}
using CallMemberFn = uint32_t(__fastcall*)(void* script, void* edx, uint32_t name, void* object);
uint32_t __fastcall t1_call_member(void* script, void* edx, uint32_t name, void* object)
{
    if (twin_side::tracing()) {
        if (const std::string* traced = member_traced(name)) {
            member_line(*traced, reinterpret_cast<uintptr_t>(script));
        }
    }
    return reinterpret_cast<CallMemberFn>(kCallMember)(script, edx, name, object);
}

// (round TWIN11) The wall-ahead check (THUG.exe 0x005640D0, fastcall (core), from the ground step 0x0056DF80 only) and
// its bounce (0x00561530, thiscall (core, const normal*), RET 4, from 0x005640D0 only) wrapped: each time they run for
// the K line's skater, what the feeler hit - at the bounce's entry, before the corner feeler reuses it - and the
// velocity before and after, as " wa=" fields of the frame's K line. The feeler (core +0xA8): the hit face's flags
// +0xF8 (u16), its terrain +0xFC, the hit point +0x120, the normal +0x130, the hit object's smart pointer +0x140 (the
// object's id at +0x14); the line probe_touches_zone (0x005602F0) runs along +0x208 -> +0x218; skatable +0x228.
// Raw words +0xE8..+0x11C too: THUG1's hit record isn't laid out quite as THUG2's (its terrain is a word further on).
constexpr uintptr_t kWallAhead = 0x005640D0;
constexpr uintptr_t kBounceOffWallAhead = 0x00561530;
uintptr_t g_traced_core = 0;
std::string g_notes; // (the frame's step notes, in the order they were taken: wa= gc= fe= vb= gg=)
std::string feeler_text(uintptr_t core)
{
    const uintptr_t hit_object = read<uintptr_t>(core + 0x140);
    char text[256];
    std::snprintf(text, sizeof(text), "flags:0x%04X;terrain:%u;obj:%08x;skatable:%u;n:", read<uint16_t>(core + 0xF8),
                  read<uint32_t>(core + 0xFC), hit_object != 0 ? read<uint32_t>(hit_object + kObjectId) : 0U,
                  read<uint8_t>(core + 0x228));
    std::string out = text;
    out += vec_text(core + 0x130) + ";at:" + vec_text(core + 0x120) + ";ray:" + vec_text(core + 0x208) + ">" +
           vec_text(core + 0x218);
    // (the hit collision object, +0x100: a movable's position at its +0x10, as THUG2's HitMovingMesh; the hit object's
    // own position beside it - a collision placed a frame behind its object shows as the two apart)
    if (const uintptr_t mesh = read<uintptr_t>(core + 0x100); mesh != 0 && hit_object != 0) {
        out += ";mesh_at:" + vec_text(mesh + 0x10) + ";obj_at:" + vec_text(hit_object + kObjectPosition);
    }
    out += ";raw:";
    for (uintptr_t at = 0xE8; at < 0x120; at += 4) {
        std::snprintf(text, sizeof(text), "%s%08x", at == 0xE8 ? "" : ",", read<uint32_t>(core + at));
        out += text;
    }
    return out;
}
// (round TWINTH15) Whether its feeler hit (probe_touches_zone 0x005602F0, thiscall (core, flags, ignore), RET 8, at
// 0x005642AF): " hit:0" without a hit - the hit fields are then an earlier feeler's leftovers, not compared.
constexpr uintptr_t kProbeTouchesZone = 0x005602F0;
constexpr uintptr_t kWallAheadProbeCall = 0x005642AF;
bool g_wall_ahead_hit = false;
bool __fastcall t1_wall_ahead_probe(uintptr_t core, void* /*edx*/, uint32_t flags, uint32_t ignore)
{
    g_wall_ahead_hit = reinterpret_cast<bool(__fastcall*)(uintptr_t, void*, uint32_t, uint32_t)>(kProbeTouchesZone)(
        core, nullptr, flags, ignore);
    return g_wall_ahead_hit;
}
void __fastcall t1_wall_ahead(uintptr_t core)
{
    g_wall_ahead_hit = false;
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const std::string before = object != 0 ? vec_text(object + kObjectVelocity) : std::string("-");
    // (round TWIN14) the position before and after as float bits, the feeler's line (+0x208 / +0x218), its hit point
    // (+0x120), normal (+0x130) and skatable byte (+0x228) - ours' wa= note (core_ground.cpp) has the same fields
    const std::string position = object != 0 ? bits_text(object + kObjectPosition, 3) : std::string("-");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kWallAhead)(core);
    if (core == g_traced_core && object != 0) {
        g_notes += " wa=vel:" + before + ">" + vec_text(object + kObjectVelocity) + ";pos:" + position + ">" +
                   bits_text(object + kObjectPosition, 3) + ";start:" + bits_text(core + 0x208, 3) +
                   ";end:" + bits_text(core + 0x218, 3) +
                   (g_wall_ahead_hit ? ";hit:1;hit_at:" + bits_text(core + 0x120, 3) + ";hit_n:" + bits_text(core + 0x130, 3) +
                                           ";skatable:" + std::to_string(static_cast<unsigned>(read<uint8_t>(core + 0x228)))
                                     : std::string(";hit:0"));
    }
}
void __fastcall t1_bounce_off_wall_ahead(uintptr_t core, void* /*edx*/, const float* normal)
{
    if (core == g_traced_core) {
        g_notes += " wa_bounce=" + feeler_text(core);
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kBounceOffWallAhead)(core, normal);
}

// (round TWIN14) The end-of-frame ground feeler (THUG.exe 0x0055B530, thiscall (the adjust-physics component), called
// only from 0x0055BC52): " fe=" with the position before and after as float bits, its line (+0x208 / +0x218 of the
// core, +0x20 of the component) and its hit (+0x120) - ours' keep_above_ground notes the same fields.
constexpr uintptr_t kFrameEndFeeler = 0x0055B530;
constexpr uintptr_t kFrameEndFeelerCall = 0x0055BC52;
void __fastcall t1_frame_end_feeler(uintptr_t adjust)
{
    const uintptr_t object = read<uintptr_t>(adjust + 0xC);
    const uintptr_t core = read<uintptr_t>(adjust + 0x20);
    const bool traced = core == g_traced_core && object != 0;
    const std::string before = traced ? bits_text(object + 0x40, 3) : std::string();
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kFrameEndFeeler)(adjust);
    if (traced) {
        g_notes += " fe=pos:" + before + ">" + bits_text(object + 0x40, 3) + ";start:" + bits_text(core + 0x208, 3) +
                   ";end:" + bits_text(core + 0x218, 3) + ";hit_at:" + bits_text(core + 0x120, 3);
    }
}
// (round TWIN15) The velocity as float bits at the points ours' vb= notes are taken (core_update.cpp, core_ground.cpp):
// the speed cap 0x00560CF0 (fastcall (core), from the update 0x0056F931) in / out; the ground step 0x0056DF80's align
// of the velocity to the floor (0x00405B50, thiscall (vector, normal), RET 4, at 0x0056E09F) in / out and its flatten
// of gravity onto the floor (0x00405AD0, the same convention, at 0x0056E118: " gg=" the gravity after and the
// normal); the friction 0x00563B80's entry and the side feelers 0x00563BF0's exit (fastcall (core), the ground step's
// 0x0056E2BF / 0x0056E2C6 only).
constexpr uintptr_t kSpeedCap = 0x00560CF0;
constexpr uintptr_t kAlignToPlane = 0x00405B50;
constexpr uintptr_t kAlignVelocityCall = 0x0056E09F;
constexpr uintptr_t kFlattenOntoPlane = 0x00405AD0;
constexpr uintptr_t kFlattenGravityCall = 0x0056E118;
constexpr uintptr_t kGroundFriction = 0x00563B80;
constexpr uintptr_t kSideFeelers = 0x00563BF0;
void note_velocity(uintptr_t core, const char* label)
{
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    if (core == g_traced_core && object != 0) {
        g_notes += std::string(" vb=") + label + ":" + bits_text(object + kObjectVelocity, 3);
    }
}
void __fastcall t1_speed_cap(uintptr_t core)
{
    note_velocity(core, "cap_in");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSpeedCap)(core);
    note_velocity(core, "cap_out");
}
bool traced_velocity(uintptr_t vector)
{
    const uintptr_t object = g_traced_core != 0 ? read<uintptr_t>(g_traced_core + 0xC) : 0;
    return object != 0 && vector == object + kObjectVelocity;
}
void __fastcall t1_align_velocity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const bool traced = traced_velocity(vector);
    if (traced) {
        note_velocity(g_traced_core, "align_in");
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kAlignToPlane)(vector, normal);
    if (traced) {
        note_velocity(g_traced_core, "aligned");
    }
}
void __fastcall t1_flatten_gravity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kFlattenOntoPlane)(vector, normal);
    if (g_traced_core != 0 && reinterpret_cast<uintptr_t>(normal) == g_traced_core + 0x68) {
        g_notes += " gg=g:" + bits_text(vector, 3) + ";n:" + bits_text(reinterpret_cast<uintptr_t>(normal), 3);
    }
}
void __fastcall t1_ground_friction(uintptr_t core)
{
    note_velocity(core, "gravity");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kGroundFriction)(core);
}
void __fastcall t1_side_feelers(uintptr_t core)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSideFeelers)(core);
    note_velocity(core, "fsf");
}

// (round TWIN12) The ground check (THUG.exe 0x00568C80, fastcall (core), the ground step's keep-to-ground) wrapped: for
// the K line's skater, " gc=" with its inputs and outcome as exact float bits - the facing (object +0x80) and up (+0x70),
// the ground normal (core +0x68), the position (+0x40) and last position (+0x50) at entry; the feeler's hit (normal
// +0x130, point +0x120, flags +0xF8, skatable +0x228) and the physics state (state +0x18) after.
constexpr uintptr_t kGroundCheck = 0x00568C80;
// (round TWIN16) The skitch (THUG.exe 0x005610E0, fastcall (core), from the ground step at 0x0056E3AA and 0x005672D0
// at 0x0056730F) and its hook point (0x0044E330, thiscall (the car's skitch handler, out*, index), RET 8, at
// 0x00561304): " sk=" the hook point, the car's position (+0x40) and axes (+0x60 / +0x70 / +0x80) as float bits, and,
// from the ground step's call, a second " sk=" with the skater's position after it - ours' sk= notes
// (core_physics_skitch.cpp, core_ground.cpp) have the same fields.
constexpr uintptr_t kSkitch = 0x005610E0;
constexpr uintptr_t kSkitchGroundCall = 0x0056E3AA;
constexpr uintptr_t kSkitchOtherCall = 0x0056730F;
constexpr uintptr_t kHookPoint = 0x0044E330;
constexpr uintptr_t kHookPointCall = 0x00561304;
uintptr_t g_skitching_core = 0;
uintptr_t g_noted_car = 0; // (round TWIN17) the car the traced skater last skitched (pf= notes)
bool __fastcall t1_hook_point(uintptr_t handler, void* /*edx*/, float* out, int index)
{
    const bool found = reinterpret_cast<bool(__thiscall*)(uintptr_t, float*, int)>(kHookPoint)(handler, out, index);
    const uintptr_t car = read<uintptr_t>(handler + 0xC);
    if (found && g_skitching_core != 0 && g_skitching_core == g_traced_core && car != 0) {
        g_noted_car = car;
        g_notes += " sk=hook:" + bits_text(reinterpret_cast<uintptr_t>(out), 3) + ";car:" +
                        bits_text(car + kObjectPosition, 3) + ";r0:" + bits_text(car + 0x60, 3) +
                        ";r1:" + bits_text(car + 0x70, 3) + ";r2:" + bits_text(car + 0x80, 3);
    }
    return found;
}
void __fastcall t1_skitch_other(uintptr_t core)
{
    g_skitching_core = core;
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSkitch)(core);
    g_skitching_core = 0;
}
void __fastcall t1_skitch_ground(uintptr_t core)
{
    t1_skitch_other(core);
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    if (core == g_traced_core && object != 0) {
        g_notes += " sk=pos:" + bits_text(object + kObjectPosition, 3);
    }
}
// (round TWIN17) The path follower's step (THUG.exe 0x005107A0, thiscall (follower, float distance, const Vec4*
// direction), RET 8, from the motion component's path update at 0x0043EF1A): for the car the traced skater skitched,
// " pf=" the phase (+0xDC) before and after, the distance asked for, the direction, the distance along (+0xA4) before
// and after, the segment's length (+0xA0), the position (+0x04) and heading (+0x38) after - ours' pf= note
// (core_physics_skitch.cpp note_car_path_step) has the same fields. The owner is at +0x14.
constexpr uintptr_t kPathStep = 0x005107A0;
constexpr uintptr_t kPathStepCall = 0x0043EF1A;
bool __fastcall t1_path_step(uintptr_t follower, void* /*edx*/, float distance, const float* direction)
{
    const int phase_before = read<int>(follower + 0xDC);
    const uint32_t along_before = read<uint32_t>(follower + 0xA4);
    const bool done =
        reinterpret_cast<bool(__thiscall*)(uintptr_t, float, const float*)>(kPathStep)(follower, distance, direction);
    if (g_noted_car != 0 && read<uintptr_t>(follower + 0x14) == g_noted_car) {
        char head[64];
        uint32_t distance_bits = 0;
        std::memcpy(&distance_bits, &distance, sizeof(distance_bits));
        std::snprintf(head, sizeof(head), " pf=ph:%d>%d;d:%08x;dir:", phase_before, read<int>(follower + 0xDC),
                      distance_bits);
        char along[40];
        std::snprintf(along, sizeof(along), ";along:%08x>%08x;len:", along_before, read<uint32_t>(follower + 0xA4));
        g_notes += std::string(head) +
                        (direction != nullptr ? bits_text(reinterpret_cast<uintptr_t>(direction), 3) : std::string("-")) +
                        along + bits_text(follower + 0xA0, 1) + ";at:" + bits_text(follower + 0x04, 3) +
                        ";h:" + bits_text(follower + 0x38, 3);
    }
    return done;
}
// (round TWIN17) The deflection off a wall (THUG.exe 0x0055ED10, thiscall (core, const Vec4* normal, float* turn, float
// scale), RET 0xC, returns the angle): " dw=" the side row before (+0x60), the normal, the turn, the angle, the facing
// (+0x80) and the velocity after - ours' dw= note (core_physics_turning.cpp deflect_from_wall) has the same fields.
constexpr uintptr_t kDeflectFromWall = 0x0055ED10;
float __fastcall t1_deflect_from_wall(uintptr_t core, void* /*edx*/, const float* normal, float* turn, float scale)
{
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const std::string side = object != 0 ? bits_text(object + 0x60, 3) : std::string("-");
    const float angle = reinterpret_cast<float(__thiscall*)(uintptr_t, const float*, float*, float)>(kDeflectFromWall)(
        core, normal, turn, scale);
    if (core == g_traced_core && object != 0) {
        uint32_t angle_bits = 0;
        std::memcpy(&angle_bits, &angle, sizeof(angle_bits));
        char text[24];
        std::snprintf(text, sizeof(text), ";angle:%08x;f:", angle_bits);
        g_notes += " dw=side:" + side + ";n:" + bits_text(reinterpret_cast<uintptr_t>(normal), 3) +
                        ";turn:" + bits_text(reinterpret_cast<uintptr_t>(turn), 1) + text +
                        bits_text(object + 0x80, 3) + ";v:" + bits_text(object + kObjectVelocity, 3);
    }
    return angle;
}
// (round TWIN19) The turn step's rotation (THUG.exe 0x00404BB0, cdecl (Mat4* out, int axis, float angle), from the
// rotate component's step 0x005774A0 at 0x00577534 - only skaters have that component): " rt=" the axis and the angle
// as float bits - ours' rt= note (rotate_component.cpp step_turns) has the same fields.
constexpr uintptr_t kTurnMatrix = 0x00404BB0;
constexpr uintptr_t kTurnMatrixCall = 0x00577534;
float* __cdecl t1_turn_matrix(float* out, int axis, float angle)
{
    float* const made = reinterpret_cast<float*(__cdecl*)(float*, int, float)>(kTurnMatrix)(out, axis, angle);
    uint32_t angle_bits = 0;
    std::memcpy(&angle_bits, &angle, sizeof(angle_bits));
    char text[40];
    std::snprintf(text, sizeof(text), " rt=ax:%d;a:%08x", axis, angle_bits);
    g_notes += text;
    return made;
}
// (round TWIN19) The skater's matrix as its finalize component (0x00570070) squares it up (0x00404C60, thiscall
// (Mat4*, int axis), called at 0x00570148): " sq=" its three rows before, as float bits - ours' finalize notes the same.
constexpr uintptr_t kSquareUp = 0x00404C60;
constexpr uintptr_t kSquareUpCall = 0x00570148;
uintptr_t __fastcall t1_square_up(uintptr_t matrix, uintptr_t /*edx*/, int axis)
{
    g_notes += " sq=" + bits_text(matrix, 3) + "/" + bits_text(matrix + 16, 3) + "/" + bits_text(matrix + 32, 3);
    return reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, int)>(kSquareUp)(matrix, axis);
}
// (round TWIN19) The air step's turns (0x0056BAD0): its spin 0x0055F050 (from 0x0056BB46), lean 0x0055F6A0 (0x0056BB4D)
// and recover 0x0055F920 (0x0056BB7C), each thiscall (the core) without arguments: " ar=" a letter and the skater's up
// and facing rows (its object +0x0C, rows +0x70 / +0x80) after - ours' do_air_physics notes the same.
constexpr uintptr_t kAirSpin = 0x0055F050, kAirSpinCall = 0x0056BB46;
constexpr uintptr_t kAirLean = 0x0055F6A0, kAirLeanCall = 0x0056BB4D;
constexpr uintptr_t kAirRecover = 0x0055F920, kAirRecoverCall = 0x0056BB7C;
void note_air_turn(uintptr_t core, const char* tag)
{
    const auto object = read<uintptr_t>(core + 0x0C);
    g_notes += std::string(" ar=") + tag + ":" + bits_text(object + 0x70, 3) + "/" + bits_text(object + 0x80, 3);
}
void __fastcall t1_air_spin(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirSpin)(core);
    note_air_turn(core, "s");
}
void __fastcall t1_air_lean(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirLean)(core);
    note_air_turn(core, "l");
}
constexpr uintptr_t kAirAcid = 0x0055F810, kAirAcidCall = 0x0056BB54;
constexpr uintptr_t kAirStep = 0x0056BAD0, kAirStepCall = 0x0056F9C6;
void __fastcall t1_air_acid(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirAcid)(core);
    note_air_turn(core, "a");
}
void __fastcall t1_air_step(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirStep)(core);
    note_air_turn(core, "e");
}
void __fastcall t1_air_recover(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirRecover)(core);
    note_air_turn(core, "r");
}
int restore_wrapped_calls();
void __fastcall t1_ground_check(uintptr_t core)
{
    // (PartyMod wraps its calls after the recorder is installed - checked again at the first ground check.)
    static const int restored_late = restore_wrapped_calls();
    (void)restored_late;
    // (round TWIN14) the game thread's x87 precision at its ground check, once (_PC_24 0x20000, _PC_53 0x10000, _PC_64
    // 0) - THUG.exe makes its Direct3D 9 device with 0x44 / 0x24 (0x004B79C5...), no FPU-preserve
    static const bool word_logged = [] {
        unsigned int x87 = 0;
        unsigned int sse = 0;
        __control87_2(0, 0, &x87, &sse);
        twin_side::log("twin: THUG1's x87 precision at the ground check: 0x%05X", x87 & _MCW_PC);
        return true;
    }();
    (void)word_logged;
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const bool traced = core == g_traced_core && object != 0;
    std::string entry;
    if (traced) {
        entry = " gc=facing:" + bits_text(object + 0x80, 3) + ";up:" + bits_text(object + 0x70, 3) +
                ";ground_n:" + bits_text(core + 0x68, 3) + ";pos:" + bits_text(object + 0x40, 3) +
                ";old:" + bits_text(object + 0x50, 3);
    }
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kGroundCheck)(core);
    if (traced) {
        const uintptr_t state = read<uintptr_t>(core + 0x4D0);
        char text[96];
        std::snprintf(text, sizeof(text), ";skatable:%u;state:%d", read<uint8_t>(core + 0x228),
                      state != 0 ? read<int32_t>(state + 0x18) : -1);
        g_notes += entry + ";hit_n:" + bits_text(core + 0x130, 3) + ";hit_at:" + bits_text(core + 0x120, 3) +
                   ";flags:" + bits_text(core + 0xF8, 1) + text + ";now:" + bits_text(object + 0x40, 3) +
                   ";start:" + bits_text(core + 0x208, 3) + ";end:" + bits_text(core + 0x218, 3) +
                   ";facing_now:" + bits_text(object + 0x80, 3); // (TWIN14)
    }
}

// (round TWIN12) The twin's THUG1 runs THUG.exe's own calls where a DLL wrapped them. PartyMod (partymod.dll, loaded by
// THUGPM.exe) points some CALL rel32 of the exe at code of its own that ends by calling the call's original target
// (`push <target>` in its first bytes - its acos clamp, partymod.dll +0x11F0, for the ground check's acos at
// 0x00569081 and the net skater's at 0x005746FB). That clamp's jumps read the CPU's flags of its own SUB ESP, 8, not
// the FPU's compare, so it always hands acos 1: the reach became Physics_Ground_Snap_Down alone, which THUG.exe never
// did (its acos of a turn past 1 is NaN - kGroundSnapAcosUnclamped). The rule: every CALL in the code whose bytes on
// disk called X, now calling into another module (not this recorder) whose first 64 bytes push X, is given its disk
// bytes back. Calls a DLL replaced outright (no push of the original) are left alone - PartyMod's window / input work.
int restore_wrapped_calls()
{
    char exe_path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    FILE* file = std::fopen(exe_path, "rb");
    if (file == nullptr) {
        twin_side::log("twin: wrapped calls not checked - the exe can't be read");
        return -1;
    }
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<uintptr_t>(dos->e_lfanew));
    const uintptr_t code = base + nt->OptionalHeader.BaseOfCode;
    const uintptr_t code_end = code + nt->OptionalHeader.SizeOfCode;
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    long raw = -1;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (base + section->VirtualAddress == code) {
            raw = static_cast<long>(section->PointerToRawData);
        }
    }
    std::vector<uint8_t> disk(code_end - code);
    size_t got = 0;
    if (raw >= 0 && std::fseek(file, raw, SEEK_SET) == 0) {
        got = std::fread(disk.data(), 1, disk.size(), file);
    }
    std::fclose(file);
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&restore_wrapped_calls), &self);
    int restored = 0;
    for (size_t i = 0; i + 5 <= got; ++i) {
        const uintptr_t at = code + i;
        if (disk[i] != 0xE8 || *reinterpret_cast<const uint8_t*>(at) != 0xE8 ||
            std::memcmp(reinterpret_cast<const void*>(at + 1), &disk[i + 1], 4) == 0) {
            continue;
        }
        int32_t was_rel = 0;
        int32_t now_rel = 0;
        std::memcpy(&was_rel, &disk[i + 1], 4);
        std::memcpy(&now_rel, reinterpret_cast<const void*>(at + 1), 4);
        const uintptr_t was = at + 5 + static_cast<uintptr_t>(was_rel);
        const uintptr_t now = at + 5 + static_cast<uintptr_t>(now_rel);
        HMODULE owner = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(now), &owner) == 0 ||
            owner == self || owner == GetModuleHandleA(nullptr)) {
            continue;
        }
        std::array<uint8_t, 64> head{};
        if (!twin_side::read_bytes(now, head.data(), head.size())) {
            continue;
        }
        bool pushes = false;
        for (size_t k = 0; k + 5 <= head.size() && !pushes; ++k) {
            uint32_t value = 0;
            std::memcpy(&value, &head[k + 1], 4);
            pushes = head[k] == 0x68 && value == was;
        }
        if (!pushes) {
            continue;
        }
        char name[MAX_PATH] = "?";
        GetModuleFileNameA(owner, name, MAX_PATH);
        const char* base_name = std::strrchr(name, '\\');
        twin_side::write_code(at + 1, &disk[i + 1], 4);
        twin_side::log("twin: the call at 0x%08X to 0x%08X given back (%s +0x%X wrapped it)", static_cast<unsigned>(at),
                       static_cast<unsigned>(was), base_name != nullptr ? base_name + 1 : name,
                       static_cast<unsigned>(now - reinterpret_cast<uintptr_t>(owner)));
        ++restored;
        i += 4;
    }
    twin_side::log("twin: %d wrapped calls given back to THUG.exe's own targets", restored);
    return restored;
}

// (round TWIN13) The vert air's wall feeler (the air step 0x0056BAD0 follows the vert wall with probe_touches_zone
// 0x005602F0, thiscall (core, ignore, require), RET 8): its three calls there - the try a step up (0x0056C1E3), at the
// takeoff's height (0x0056C22C) and each try lower down (0x0056C266) - wrapped, so the K line's vw= fields say what
// each found: the try, whether it hit, the face and the dot of its normal with the wall's (x, z), which 0x0056C2DC
// takes the root of with no fabs (a face turned away from the wall: no root, the wall lost). As ours'
// (collision_events::note_vert_wall), the wall normal read before the hit replaces it.
// (kProbeTouchesZone: above, at the wall-ahead check)
constexpr uintptr_t kVertWallStepped = 0x0056C1E3;
constexpr uintptr_t kVertWallLevel = 0x0056C22C;
constexpr uintptr_t kVertWallLowered = 0x0056C266;
std::string g_vert_wall;
bool vert_wall_probe(uintptr_t core, uint32_t ignore, uint32_t require, const char* stage)
{
    const float wall_x = read<float>(core + 0x278);
    const float wall_z = read<float>(core + 0x280);
    const bool hit =
        reinterpret_cast<bool(__thiscall*)(uintptr_t, uint32_t, uint32_t)>(kProbeTouchesZone)(core, ignore, require);
    if (core == g_traced_core) {
        const double dot = (static_cast<double>(wall_z) * read<float>(core + 0x138)) +
                           (static_cast<double>(wall_x) * read<float>(core + 0x130));
        char text[96];
        std::snprintf(text, sizeof(text), "%s%s;hit:%d;dot:%.6f;", g_vert_wall.empty() ? "" : " ", stage, hit ? 1 : 0, dot);
        g_vert_wall += text;
        g_vert_wall += feeler_text(core);
    }
    return hit;
}
bool __fastcall t1_vert_wall_stepped(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "stepped");
}
bool __fastcall t1_vert_wall_level(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "level");
}
bool __fastcall t1_vert_wall_lowered(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "lowered");
}

// (round TWIN9) The K line: the skater's core physics as the host's K line has it (devtools/twin.cpp physics_line,
// speed_hold_text) - what decides its pushing and what can hold its speed. The component: the object's list at +0xF0
// (each +0x4 its type, +0x10 the next - GetComponent 0x0041BDC0), type 0x5BD63B29. Its fields, as THUG.exe's ground
// step 0x0056DF80, the push test 0x0055D410, the push 0x0055D4F0 and the speed cap 0x00560CF0 read them: +0x8C the
// frame's length; +0x2D0 auto kick, +0x2D8 kicking off (no kick), +0x2DC the rolling friction, +0x2EC braking;
// +0x314..+0x324 OverrideLimits' limits (time, max, max max, friction, gravity); +0x34C the velocity lock; +0x36C the
// speed override's factor (0x0055E3B0); +0x4B4 the input (+0x40 down, +0x180 the push button held); +0x4CC the balance
// trick (+0x18 its kind); +0x4D0 the state (+0x18 the physics state, +0x20 crouched); +0x4D4 the movable contact (+0x18
// the ride, null when not riding).
constexpr uint32_t kComponentList = 0xF0;
constexpr uint32_t kComponentType = 0x4;
constexpr uint32_t kComponentNext = 0x10;
constexpr uint32_t kCorePhysicsType = 0x5BD63B29;
uintptr_t component_of(uintptr_t object, uint32_t type)
{
    uintptr_t component = read<uintptr_t>(object + kComponentList);
    for (int guard = 0; component != 0 && guard < 256; ++guard) {
        if (read<uint32_t>(component + kComponentType) == type) {
            return component;
        }
        component = read<uintptr_t>(component + kComponentNext);
    }
    return 0;
}
std::string physics_line(uintptr_t skater)
{
    const uintptr_t core = component_of(skater, kCorePhysicsType);
    if (core == 0) {
        return {};
    }
    g_traced_core = core;
    const uintptr_t input = read<uintptr_t>(core + 0x4B4);
    const uintptr_t balance = read<uintptr_t>(core + 0x4CC);
    const uintptr_t state = read<uintptr_t>(core + 0x4D0);
    const uintptr_t contact = read<uintptr_t>(core + 0x4D4);
    char text[512];
    std::snprintf(text, sizeof(text),
                  " auto_kick=%u no_kick=%u crouched=%u state=%d rolling=%.3g down=%u box=%u braking=%u balance=%08x"
                  " limits=%.4g,%.6g,%.6g,%.4g,%.4g override=%.4g lock=%u ride=%d dt=%.6g",
                  read<uint8_t>(core + 0x2D0), read<uint8_t>(core + 0x2D8), read<uint8_t>(state + 0x20),
                  read<int32_t>(state + 0x18), static_cast<double>(read<float>(core + 0x2DC)),
                  read<uint8_t>(input + 0x40), read<uint8_t>(input + 0x180), read<uint8_t>(core + 0x2EC),
                  balance != 0 ? read<uint32_t>(balance + 0x18) : 0U, static_cast<double>(read<float>(core + 0x314)),
                  static_cast<double>(read<float>(core + 0x318)), static_cast<double>(read<float>(core + 0x31C)),
                  static_cast<double>(read<float>(core + 0x320)), static_cast<double>(read<float>(core + 0x324)),
                  static_cast<double>(read<float>(core + 0x36C)), read<uint8_t>(core + 0x34C),
                  contact != 0 && read<uintptr_t>(contact + 0x18) != 0 ? 1 : 0,
                  static_cast<double>(read<float>(core + 0x8C)));
    // (round TWIN11) the ridden object (the ride tracker's first word: the object), its id and position
    std::string ridden;
    if (contact != 0) {
        const uintptr_t tracker = read<uintptr_t>(contact + 0x18);
        const uintptr_t object = tracker != 0 ? read<uintptr_t>(tracker) : 0;
        if (object != 0) {
            char line[96];
            std::snprintf(line, sizeof(line), " ride_obj=%08x@", read<uint32_t>(object + kObjectId));
            ridden = line;
            char where[96];
            std::snprintf(where, sizeof(where), "%.4f,%.4f,%.4f", static_cast<double>(read<float>(object + kObjectPosition)),
                          static_cast<double>(read<float>(object + kObjectPosition + 4)),
                          static_cast<double>(read<float>(object + kObjectPosition + 8)));
            ridden += where;
        }
    }
    // (round TWIN13) the vert air: its flags (vert air +0x30, on the wall +0x38, left the vert +0x48 of the state), the
    // record (takeoff +0x268, wall normal +0x278, the feeler's step +0x298) and what the wall feeler found (vw=)
    char vert[192];
    std::snprintf(vert, sizeof(vert), " vert=%u%u%u to=%.4f,%.4f,%.4f wn=%.5f,%.5f,%.5f step=%.4g",
                  read<uint8_t>(state + 0x30), read<uint8_t>(state + 0x38), read<uint8_t>(state + 0x48),
                  static_cast<double>(read<float>(core + 0x268)), static_cast<double>(read<float>(core + 0x26C)),
                  static_cast<double>(read<float>(core + 0x270)), static_cast<double>(read<float>(core + 0x278)),
                  static_cast<double>(read<float>(core + 0x27C)), static_cast<double>(read<float>(core + 0x280)),
                  static_cast<double>(read<float>(core + 0x298)));
    std::string wall = g_vert_wall.empty() ? std::string() : " vw=" + g_vert_wall;
    g_vert_wall.clear();
    // (round TWIN14) the position, up and facing rows as float bits - ours' K line pb= / ub= / fb=
    const std::string rows = " pb=" + bits_text(skater + 0x40, 3) + " ub=" + bits_text(skater + 0x70, 3) +
                             " fb=" + bits_text(skater + 0x80, 3);
    std::string out = text + ridden + vert + wall + rows + g_notes;
    g_notes.clear();
    return out;
}

bool install_extras(const std::string& calls)
{
    bool ok = true;
    using twin_side::redirect_call_at;
    using twin_side::redirect_calls;
    // (round TWIN11) the wall-ahead check and its bounce, for the K line's wa= fields
    ok = redirect_calls(kWallAhead, reinterpret_cast<const void*>(&t1_wall_ahead), "the wall-ahead check") > 0 && ok;
    ok = redirect_calls(kBounceOffWallAhead, reinterpret_cast<const void*>(&t1_bounce_off_wall_ahead),
                        "the wall-ahead bounce") > 0 &&
         ok;
    // (round TWINTH15) whether the wall-ahead check's feeler hit (wa= hit:)
    ok = redirect_call_at(kWallAheadProbeCall, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_wall_ahead_probe),
                          "the wall-ahead check's feeler") &&
         ok;
    // (round TWIN12) the ground check, for the K line's gc= fields; THUG.exe's own calls where a DLL wrapped them
    ok = redirect_calls(kGroundCheck, reinterpret_cast<const void*>(&t1_ground_check), "the ground check") > 0 && ok;
    restore_wrapped_calls();
    // (round TWIN14) the end-of-frame ground feeler, for the K line's fe= fields
    ok = redirect_call_at(kFrameEndFeelerCall, kFrameEndFeeler, reinterpret_cast<const void*>(&t1_frame_end_feeler),
                          "the end-of-frame ground feeler") &&
         ok;
    // (round TWIN15) the velocity's bits at the speed cap, the floor align, gravity, friction and side feelers (vb=, gg=)
    ok = redirect_calls(kSpeedCap, reinterpret_cast<const void*>(&t1_speed_cap), "the speed cap") > 0 && ok;
    ok = redirect_call_at(kAlignVelocityCall, kAlignToPlane, reinterpret_cast<const void*>(&t1_align_velocity),
                          "the ground step's velocity align") &&
         ok;
    ok = redirect_call_at(kFlattenGravityCall, kFlattenOntoPlane, reinterpret_cast<const void*>(&t1_flatten_gravity),
                          "the ground step's gravity flatten") &&
         ok;
    ok = redirect_calls(kGroundFriction, reinterpret_cast<const void*>(&t1_ground_friction), "the ground friction") > 0 &&
         ok;
    ok = redirect_calls(kSideFeelers, reinterpret_cast<const void*>(&t1_side_feelers), "the side feelers") > 0 && ok;
    // (round TWIN16) the skitch's hook point and the position after it (sk=)
    ok = redirect_call_at(kSkitchGroundCall, kSkitch, reinterpret_cast<const void*>(&t1_skitch_ground),
                          "the ground step's skitch") &&
         ok;
    ok = redirect_call_at(kSkitchOtherCall, kSkitch, reinterpret_cast<const void*>(&t1_skitch_other), "the other skitch call") &&
         ok;
    ok = redirect_call_at(kHookPointCall, kHookPoint, reinterpret_cast<const void*>(&t1_hook_point),
                          "the skitch's hook point") &&
         ok;
    // (round TWIN17) the skitched car's path steps (pf=) and the deflection off a wall (dw=)
    ok = redirect_call_at(kPathStepCall, kPathStep, reinterpret_cast<const void*>(&t1_path_step), "the path step") && ok;
    ok = redirect_calls(kDeflectFromWall, reinterpret_cast<const void*>(&t1_deflect_from_wall), "the wall deflection") >
             0 &&
         ok;
    // (round TWIN19) the air step's spin, lean and recover (ar=)
    ok = redirect_call_at(kAirSpinCall, kAirSpin, reinterpret_cast<const void*>(&t1_air_spin), "the air spin") && ok;
    ok = redirect_call_at(kAirLeanCall, kAirLean, reinterpret_cast<const void*>(&t1_air_lean), "the air lean") && ok;
    ok = redirect_call_at(kAirAcidCall, kAirAcid, reinterpret_cast<const void*>(&t1_air_acid), "the air acid turn") && ok;
    ok = redirect_call_at(kAirStepCall, kAirStep, reinterpret_cast<const void*>(&t1_air_step), "the air step") && ok;
    ok = redirect_call_at(kAirRecoverCall, kAirRecover, reinterpret_cast<const void*>(&t1_air_recover), "the air recover") &&
         ok;
    // (round TWIN19) the skater's matrix before its finalize squares it up (sq=)
    ok = redirect_call_at(kSquareUpCall, kSquareUp, reinterpret_cast<const void*>(&t1_square_up), "the finalize square-up") &&
         ok;
    // (round TWIN19) the rotate component's turn steps (rt=)
    ok = redirect_call_at(kTurnMatrixCall, kTurnMatrix, reinterpret_cast<const void*>(&t1_turn_matrix), "the turn step") &&
         ok;
    // (round TWIN13) the vert wall feeler's three tries, for the K line's vw= fields
    ok = redirect_call_at(kVertWallStepped, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_stepped),
                          "the vert wall feeler a step up") &&
         ok;
    ok = redirect_call_at(kVertWallLevel, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_level),
                          "the vert wall feeler") &&
         ok;
    ok = redirect_call_at(kVertWallLowered, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_lowered),
                          "the vert wall feeler lower down") &&
         ok;
    if (!calls.empty()) {
        // (round TWIN6) the calls list's whole names - the skater's member functions among them - traced on both member
        // call paths
        size_t from = 0;
        while (from <= calls.size()) {
            size_t to = calls.find(',', from);
            if (to == std::string::npos) {
                to = calls.size();
            }
            std::string item = calls.substr(from, to - from);
            from = to + 1;
            item.erase(0, item.find_first_not_of(' '));
            item.erase(item.find_last_not_of(' ') + 1);
            if (!item.empty() && item.back() != '*') {
                g_members.emplace_back(twin_side::checksum(item.c_str()), item);
            }
        }
        ok = redirect_calls(kExecuteCommand, reinterpret_cast<const void*>(&t1_execute_command), "ExecuteCommand") > 0 &&
             ok;
        ok = redirect_calls(kCallMember, reinterpret_cast<const void*>(&t1_call_member), "CallMember") > 0 && ok;
    }
    return ok;
}

} // namespace

twin_side::Profile thug1()
{
    twin_side::Profile p;
    p.game = "THUG1";
    p.streams = {kStream1, kStream2};
    p.rnd = {kRnd1, kRnd2};
    p.rnd_head = {{{0x8B, 0x0D, 0x34, 0x81, 0x69}, {0x8B, 0x0D, 0x28, 0x81, 0x69}}};
    p.spread = kSpread;
    p.spread_head = {0x51, 0x8B, 0x0D, 0x34, 0x81};
    p.spread_impl = reinterpret_cast<const void*>(&t1_spread);
    p.checksum = kChecksum;
    p.level = &level;
    p.running_script = kRunningScript;
    p.script_name = kScriptName;
    p.script_object = kScriptObject;
    p.object_id = kObjectId;
    p.set_script = kSetScript;
    p.set_script_args = 4;
    p.skater_view = &skater_view;
    p.vblanks = &vblanks;
    p.clock_ms = &clock_ms;
    p.global_flags = &global_flags;
    p.score = &score;
    p.physics_line = &physics_line;
    p.install_extras = &install_extras;
    return p;
}

} // namespace twin_profiles
