// The spot pictures' original-game side (twin_spots.h; round TWINSPOT). Nothing game-specific here: the skater's
// fields, the camera, the hold and the HUD come from the Profile's `spots` (twin_thps.cpp...).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "twin_spots.h"

namespace twin_spots {
namespace {

using twin_side::read;
using twin_side::SpotCamera;
using twin_side::Vec3;

struct Spot {
    std::string name;
    float x = 0, y = 0, z = 0, heading = 0;
    bool has_camera = false;
    Vec3 cam_pos{};
    Vec3 cam_dir{};
};

struct Options {
    std::string out;
    int settle = 180;
    float lift = 12.0F;
    int land_frames = 240;
    int hold_frames = 120;
    int freeze_passes = 30;
    float slide = 24.0F;
    std::array<int, 4> window_rect{};
    bool window_behind = false;
    bool quit = true;
    uint32_t level = 0; // ([physrec] level's checksum: the spots begin once it is the game's level)
};

enum class Phase { kOff, kWaitLevel, kPlace, kLand, kHold, kFreeze, kDone };

twin_side::Profile g_profile;
twin_side::LogFn g_log = nullptr;
Options g_options;
std::vector<Spot> g_spots;
Phase g_phase = Phase::kOff;
size_t g_index = 0;
uintptr_t g_skater = 0;
int g_updates = 0;        // the skater's updates (not paused) since the spots' level came up
int g_phase_updates = 0;  // ... since the phase began
int g_ground_run = 0;     // updates in a row on the ground
int g_passes = 0;         // passes since the phase began
float g_landed[3] = {0, 0, 0};
bool g_frozen = false;
SpotCamera g_camera_before{};
SpotCamera g_camera_last{};
int g_camera_still = 0;                 // updates in a row its camera hasn't moved (held)
constexpr int kStillUpdates = 30;
constexpr int kMostCameraUpdates = 600; // (past hold_frames)
int g_ok = 0;
int g_failed = 0;

void log(const char* format, ...)
{
    if (g_log == nullptr) {
        return;
    }
    char text[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    g_log("spots: %s", text);
}

bool poke(uintptr_t address, const void* bytes, size_t count)
{
    if (address < 0x10000) {
        return false;
    }
    __try {
        std::memcpy(reinterpret_cast<void*>(address), bytes, count);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void put_vec(uintptr_t at, float x, float y, float z)
{
    const float v[3] = {x, y, z};
    poke(at, v, sizeof(v));
}
Vec3 vec_at(uintptr_t at) { return {read<float>(at), read<float>(at + 4), read<float>(at + 8)}; }

// The piece of the profile the spots need that this game hasn't ("" when it has them all).
std::string missing_piece(const twin_side::Spots& s, uint32_t (*level)(), uintptr_t checksum, bool any_camera)
{
    const twin_side::SpotSkater& k = s.skater;
    if (k.pos == 0) return "the skater's position";
    if (k.old_pos == 0) return "the skater's last-frame position";
    if (k.mat == 0) return "the skater's physics matrix";
    if (k.disp_mat == 0) return "the skater's display matrix";
    if (k.vel == 0) return "the skater's velocity";
    if (k.state == 0) return "the skater's physics state";
    if (s.camera == nullptr) return "the drawn camera (position, direction, field of view)";
    if (level == nullptr || checksum == 0) return "the level's checksum (when the spots' level is up)";
    if (s.freeze == nullptr) return "the world's hold (the game's pause)";
    if (s.hud == nullptr) return "the HUD's switch";
    if (any_camera && s.put_camera == nullptr) return "a way to put the drawn camera (a spot line gives a camera)";
    return "";
}

std::string num(double v)
{
    char text[48];
    std::snprintf(text, sizeof(text), "%.6f", v);
    return text;
}
std::string vec_json(const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; }
std::string escaped(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c == '\n' ? ' ' : c;
    }
    return out;
}
constexpr double kDegrees = 57.29577951308232;

bool load_spots(const std::string& path)
{
    std::ifstream in(path);
    if (!in) {
        log("no spots file %s", path.c_str());
        return false;
    }
    std::string line;
    int number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (const size_t hash = line.find('#'); hash != std::string::npos) {
            line.resize(hash);
        }
        std::istringstream words(line);
        Spot spot;
        if (!(words >> spot.name)) {
            continue;
        }
        if (!(words >> spot.x >> spot.y >> spot.z >> spot.heading)) {
            log("line %d: <name> <x> <y> <z> <heading> [camera <x> <y> <z> <dx> <dy> <dz>] - not read", number);
            return false;
        }
        std::string word;
        if (words >> word) {
            if (word != "camera" || !(words >> spot.cam_pos.x >> spot.cam_pos.y >> spot.cam_pos.z >> spot.cam_dir.x >>
                                      spot.cam_dir.y >> spot.cam_dir.z)) {
                log("line %d: after the heading only `camera <x> <y> <z> <dx> <dy> <dz>` - not read", number);
                return false;
            }
            spot.has_camera = true;
        }
        g_spots.push_back(spot);
    }
    log("%zu spots from %s", g_spots.size(), path.c_str());
    return !g_spots.empty();
}

void write_file(const std::string& path, const std::string& text)
{
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    }
}

void finish()
{
    g_phase = Phase::kDone;
    log("done: %d pictures, %d spots failed", g_ok, g_failed);
    write_file(g_options.out + "done.txt", "pictures " + std::to_string(g_ok) + " failed " + std::to_string(g_failed) + "\n");
    if (g_options.quit) {
        Sleep(300);
        TerminateProcess(GetCurrentProcess(), 0);
    }
}

void hold(bool on)
{
    if (g_frozen != on && g_profile.spots.freeze(on)) {
        g_frozen = on;
    }
}

// The skater's facing: its at row's heading (degrees, 0 = +z, 90 = +x).
double heading_of(const Vec3& at) { return std::atan2(static_cast<double>(at.x), static_cast<double>(at.z)) * kDegrees; }

std::string camera_json(const SpotCamera& c)
{
    const double hfov = 2.0 * std::atan(static_cast<double>(c.tan_x)) * kDegrees;
    const double vfov = 2.0 * std::atan(static_cast<double>(c.tan_y)) * kDegrees;
    return "{\"pos\":" + vec_json(c.pos) + ",\"dir\":" + vec_json(c.fwd) + ",\"up\":" + vec_json(c.up) +
           ",\"tan_x\":" + num(c.tan_x) + ",\"tan_y\":" + num(c.tan_y) + ",\"hfov\":" + num(hfov) + ",\"vfov\":" +
           num(vfov) + ",\"view_aspect\":" + num(c.tan_y != 0 ? c.tan_x / c.tan_y : 0.0) + "}";
}

std::string spot_json(const Spot& s)
{
    std::string out = "{\"name\":\"" + escaped(s.name) + "\",\"x\":" + num(s.x) + ",\"y\":" + num(s.y) + ",\"z\":" + num(s.z) +
                      ",\"heading\":" + num(s.heading);
    if (s.has_camera) {
        out += ",\"camera\":{\"pos\":" + vec_json(s.cam_pos) + ",\"dir\":" + vec_json(s.cam_dir) + "}";
    }
    return out + "}";
}

// A spot that didn't make a picture: its record says why, and nothing else of it is kept.
void fail(const std::string& why)
{
    const Spot& s = g_spots[g_index];
    log("%s: FAILED - %s", s.name.c_str(), why.c_str());
    ++g_failed;
    const twin_side::SpotSkater& k = g_profile.spots.skater;
    write_file(g_options.out + s.name + "_original.json",
               "{\"game\":\"" + std::string(g_profile.game) + "\",\"ok\":false,\"failed\":\"" + escaped(why) +
                   "\",\"spot\":" + spot_json(s) + ",\"skater\":{\"pos\":" + vec_json(vec_at(g_skater + k.pos)) +
                   ",\"state\":" + std::to_string(read<int32_t>(g_skater + k.state)) + "}}\n");
    hold(false);
    ++g_index;
    g_phase = g_index < g_spots.size() ? Phase::kPlace : Phase::kDone;
    g_passes = 0;
}

void place()
{
    const Spot& s = g_spots[g_index];
    const twin_side::SpotSkater& k = g_profile.spots.skater;
    const double h = static_cast<double>(s.heading) / kDegrees;
    const auto sine = static_cast<float>(std::sin(h));
    const auto cosine = static_cast<float>(std::cos(h));
    const float y = s.y + g_options.lift;
    // (ours' standing rows - game/rider/test_view.cpp standing_rows: at (sin, 0, cos), up (0, 1, 0), right up x at)
    const float rows[3][3] = {{cosine, 0.0F, -sine}, {0.0F, 1.0F, 0.0F}, {sine, 0.0F, cosine}};
    put_vec(g_skater + k.pos, s.x, y, s.z);
    put_vec(g_skater + k.old_pos, s.x, y, s.z);
    for (uintptr_t r = 0; r < 3; ++r) {
        put_vec(g_skater + k.mat + r * 16, rows[r][0], rows[r][1], rows[r][2]);
        put_vec(g_skater + k.disp_mat + r * 16, rows[r][0], rows[r][1], rows[r][2]);
    }
    put_vec(g_skater + k.vel, 0.0F, 0.0F, 0.0F);
    log("%s: the skater put at %.2f %.2f %.2f (the spot's y + %.1f), heading %.2f, no velocity", s.name.c_str(), s.x, y, s.z,
        g_options.lift, s.heading);
    g_phase = Phase::kLand;
    g_phase_updates = 0;
    g_ground_run = 0;
}

// The game's objects as the picture is taken: [[id, x, y, z], ...] (the skater's own id left in - ours skips its own)
std::string objects_json()
{
    std::string out = "[";
    if (g_profile.spots.objects != nullptr) {
        for (const auto& [id, pos] : g_profile.spots.objects()) {
            char text[24];
            std::snprintf(text, sizeof(text), "%u", id);
            out += (out.size() > 1 ? "," : "") + std::string("[") + text + "," + num(pos.x) + "," + num(pos.y) + "," +
                   num(pos.z) + "]";
        }
    }
    return out + "]";
}

void shoot()
{
    const Spot& s = g_spots[g_index];
    const twin_side::SpotSkater& k = g_profile.spots.skater;
    SpotCamera camera;
    if (!g_profile.spots.camera(&camera)) {
        fail("the drawn camera couldn't be read");
        return;
    }
    const float moved = std::fabs(camera.pos.x - g_camera_before.pos.x) + std::fabs(camera.pos.y - g_camera_before.pos.y) +
                        std::fabs(camera.pos.z - g_camera_before.pos.z) + std::fabs(camera.fwd.x - g_camera_before.fwd.x) +
                        std::fabs(camera.fwd.y - g_camera_before.fwd.y) + std::fabs(camera.fwd.z - g_camera_before.fwd.z);
    if (moved > 1e-4F) {
        fail("the camera still moved with the world held (" + num(moved) + ")");
        return;
    }
    if (s.has_camera) {
        const float wrong = std::fabs(camera.pos.x - s.cam_pos.x) + std::fabs(camera.pos.y - s.cam_pos.y) +
                            std::fabs(camera.pos.z - s.cam_pos.z);
        if (wrong > 0.01F) {
            fail("the spot's camera wasn't drawn (the drawn one is " + num(wrong) + " away)");
            return;
        }
    }
    const std::string picture = s.name + "_original.png";
    if (!twin_side::capture_png_now(g_options.out + picture)) {
        fail("the window's picture couldn't be taken");
        return;
    }
    const Vec3 pos = vec_at(g_skater + k.pos);
    const Vec3 at = vec_at(g_skater + k.mat + 32);
    RECT client{};
    GetClientRect(GetForegroundWindow(), &client); // (only for the log; the picture's size is in the PNG)
    write_file(g_options.out + s.name + "_original.json",
               "{\"game\":\"" + std::string(g_profile.game) + "\",\"ok\":true,\"picture\":\"" + picture +
                   "\",\"spot\":" + spot_json(s) + ",\"skater\":{\"pos\":" + vec_json(pos) + ",\"heading\":" +
                   num(heading_of(at)) + ",\"at\":" + vec_json(at) + ",\"state\":" +
                   std::to_string(read<int32_t>(g_skater + k.state)) + ",\"landed_after\":" +
                   std::to_string(g_phase_updates) + "},\"camera\":" + camera_json(camera) + ",\"held_frames\":" +
                   std::to_string(g_options.hold_frames) + ",\"freeze_passes\":" + std::to_string(g_options.freeze_passes) +
                   ",\"display\":\"" + escaped(g_profile.spots.display ? g_profile.spots.display() : "") +
                   "\",\"moving\":\"" + escaped(g_profile.spots.moving) + "\",\"objects\":" + objects_json() + "}\n");
    log("%s: picture %s - skater %.3f %.3f %.3f heading %.3f; camera %.3f %.3f %.3f dir %.5f %.5f %.5f up %.5f %.5f %.5f, "
        "tan %.5f / %.5f",
        s.name.c_str(), picture.c_str(), pos.x, pos.y, pos.z, heading_of(at), camera.pos.x, camera.pos.y, camera.pos.z,
        camera.fwd.x, camera.fwd.y, camera.fwd.z, camera.up.x, camera.up.y, camera.up.z, camera.tan_x, camera.tan_y);
    ++g_ok;
    hold(false);
    ++g_index;
    g_phase = g_index < g_spots.size() ? Phase::kPlace : Phase::kDone;
    g_passes = 0;
}

} // namespace

bool install(const twin_side::Profile& profile, const std::string& ini_path, twin_side::LogFn log_fn)
{
    if (GetPrivateProfileIntA("spots", "on", 0, ini_path.c_str()) == 0) {
        return false;
    }
    g_profile = profile;
    g_log = log_fn;
    std::array<char, 1024> value{};
    const auto text = [&](const char* key) {
        GetPrivateProfileStringA("spots", key, "", value.data(), static_cast<DWORD>(value.size()), ini_path.c_str());
        return std::string(value.data());
    };
    const auto number = [&](const char* key, int fallback) {
        return static_cast<int>(GetPrivateProfileIntA("spots", key, fallback, ini_path.c_str()));
    };
    g_options.out = text("out");
    if (!g_options.out.empty() && g_options.out.back() != '\\' && g_options.out.back() != '/') {
        g_options.out += '\\';
    }
    CreateDirectoryA(g_options.out.c_str(), nullptr);
    g_options.settle = number("settle", g_options.settle);
    g_options.land_frames = number("land_frames", g_options.land_frames);
    g_options.hold_frames = number("hold_frames", g_options.hold_frames);
    g_options.freeze_passes = number("freeze_passes", g_options.freeze_passes);
    g_options.quit = number("quit", 1) != 0;
    g_options.window_behind = number("window_behind", 0) != 0;
    if (const std::string lift = text("lift"); !lift.empty()) g_options.lift = static_cast<float>(std::atof(lift.c_str()));
    if (const std::string slide = text("slide"); !slide.empty()) g_options.slide = static_cast<float>(std::atof(slide.c_str()));
    if (const std::string rect = text("window_rect"); !rect.empty()) {
        std::sscanf(rect.c_str(), "%d,%d,%d,%d", &g_options.window_rect[0], &g_options.window_rect[1],
                    &g_options.window_rect[2], &g_options.window_rect[3]);
    }
    if (!load_spots(text("file"))) {
        write_file(g_options.out + "refused.txt", "no spots read from " + text("file") + "\n");
        return false;
    }
    bool any_camera = false;
    for (const Spot& s : g_spots) {
        any_camera = any_camera || s.has_camera;
    }
    if (const std::string missing = missing_piece(g_profile.spots, g_profile.level, g_profile.checksum, any_camera); !missing.empty()) {
        const std::string why = std::string(g_profile.game) + "'s profile has no " + missing +
                                " (tools/physrec/recorder/twin_profiles.h): no spot pictures from it";
        log("REFUSED - %s", why.c_str());
        write_file(g_options.out + "refused.txt", why + "\n");
        if (g_options.quit) {
            TerminateProcess(GetCurrentProcess(), 3);
        }
        return false;
    }
    std::array<char, 256> level{};
    GetPrivateProfileStringA("physrec", "level", "", level.data(), static_cast<DWORD>(level.size()), ini_path.c_str());
    if (level[0] == 0) {
        log("REFUSED - no [physrec] level= (the level the spots are in)");
        write_file(g_options.out + "refused.txt", "no [physrec] level= (the level the spots are in)\n");
        if (g_options.quit) {
            TerminateProcess(GetCurrentProcess(), 3);
        }
        return false;
    }
    g_options.level = reinterpret_cast<uint32_t(__cdecl*)(const char*)>(g_profile.checksum)(level.data());
    g_phase = Phase::kWaitLevel;
    log("on: %zu spots, settle %d, lift %.1f, land within %d, hold %d, held %d passes before each picture; out %s",
        g_spots.size(), g_options.settle, g_options.lift, g_options.land_frames, g_options.hold_frames,
        g_options.freeze_passes, g_options.out.c_str());
    return true;
}

bool on() { return g_phase != Phase::kOff; }

void skater_updated(uintptr_t skater)
{
    if (g_phase == Phase::kOff || g_phase == Phase::kDone) {
        return;
    }
    const twin_side::SpotSkater& k = g_profile.spots.skater;
    if (k.paused != 0 && read<uint8_t>(skater + k.paused) != 0) {
        return; // (paused: the update didn't run)
    }
    g_skater = skater;
    // (the level's start moves the skater to its restart: the spots' updates count once the level is the one asked
    // for - the front end's skater's don't)
    if (g_phase == Phase::kWaitLevel && g_profile.level() != g_options.level) {
        g_updates = 0;
        return;
    }
    ++g_updates;
    ++g_phase_updates;
    const bool ground = read<int32_t>(skater + k.state) == k.ground_state;
    g_ground_run = ground ? g_ground_run + 1 : 0;
    if (g_phase == Phase::kLand) {
        const Spot& s = g_spots[g_index];
        const Vec3 pos = vec_at(skater + k.pos);
        if (g_phase_updates % 60 == 1) { // (how the landing goes: its position, velocity and state)
            const Vec3 vel = vec_at(skater + k.vel);
            log("%s: landing - update %d at %.3f %.3f %.3f, velocity %.3f %.3f %.3f, state %d", s.name.c_str(), g_phase_updates,
                pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, read<int32_t>(skater + k.state));
        }
        const float off = std::hypot(pos.x - s.x, pos.z - s.z);
        if (off > g_options.slide) {
            fail("slid " + num(off) + " units away before it stood (at " + vec_json(pos) + ")");
        } else if (g_ground_run >= 3) {
            g_landed[0] = pos.x;
            g_landed[1] = pos.y;
            g_landed[2] = pos.z;
            g_camera_still = 0;
            log("%s: on the ground after %d updates at %.3f %.3f %.3f (%.2f units from the spot across)", s.name.c_str(),
                g_phase_updates, pos.x, pos.y, pos.z, off);
            g_phase = Phase::kHold;
            g_phase_updates = 0;
        } else if (g_phase_updates > g_options.land_frames) {
            // (still where it was put: the game found no floor under it and put it back each update - THPS3's
            // frame-end ground ray, 0x004A7120 - the spot is outside the level's collision)
            const bool unmoved = pos.x == s.x && pos.z == s.z && pos.y == s.y + g_options.lift;
            fail("not on the ground after " + std::to_string(g_options.land_frames) + " updates (" +
                 (unmoved ? "never moved from where it was put: no floor under it" : "fell?") + " at " + vec_json(pos) +
                 ", state " + std::to_string(read<int32_t>(skater + k.state)) + ")");
        }
    } else if (g_phase == Phase::kHold) {
        if (!ground) {
            fail("left the ground while held (state " + std::to_string(read<int32_t>(skater + k.state)) + ")");
            return;
        }
        // (held still: where it landed, no velocity - its own update runs, so its normal, animation and camera carry on)
        put_vec(skater + k.pos, g_landed[0], g_landed[1], g_landed[2]);
        put_vec(skater + k.old_pos, g_landed[0], g_landed[1], g_landed[2]);
        put_vec(skater + k.vel, 0.0F, 0.0F, 0.0F);
        // (then held on until its camera has stopped: the same to 0.001 for kStillUpdates updates in a row - a camera
        // that swings round from the last spot takes longer than one that was already behind it)
        SpotCamera now;
        if (g_profile.spots.camera(&now)) {
            const float moved = std::fabs(now.pos.x - g_camera_last.pos.x) + std::fabs(now.pos.y - g_camera_last.pos.y) +
                                std::fabs(now.pos.z - g_camera_last.pos.z) + std::fabs(now.fwd.x - g_camera_last.fwd.x) +
                                std::fabs(now.fwd.y - g_camera_last.fwd.y) + std::fabs(now.fwd.z - g_camera_last.fwd.z);
            g_camera_still = moved < 1e-3F ? g_camera_still + 1 : 0;
            g_camera_last = now;
        }
        if (g_phase_updates >= g_options.hold_frames && g_camera_still >= kStillUpdates) {
            log("%s: held %d updates, its camera still for %d", g_spots[g_index].name.c_str(), g_phase_updates,
                g_camera_still);
            g_phase = Phase::kFreeze;
            g_passes = 0;
        } else if (g_phase_updates >= g_options.hold_frames + kMostCameraUpdates) {
            fail("its camera didn't come to rest in " + std::to_string(g_phase_updates) + " updates");
        }
    }
}

int landing_update()
{
    return g_phase == Phase::kLand ? g_phase_updates + 1 : -1;
}

void pass_end()
{
    static bool finished = false;
    if (g_phase == Phase::kOff || finished) {
        return;
    }
    if (g_phase == Phase::kDone) {
        finished = true;
        finish();
        return;
    }
    twin_side::keep_window_at(g_options.window_rect, g_options.window_behind);
    g_profile.spots.hud(false);
    ++g_passes;
    switch (g_phase) {
    case Phase::kWaitLevel:
        if (g_skater != 0 && g_updates >= g_options.settle) {
            log("the level is up (0x%08x; %d skater updates in it): the first spot", g_profile.level(), g_updates);
            g_phase = Phase::kPlace;
        }
        break;
    case Phase::kPlace:
        place();
        break;
    case Phase::kFreeze: {
        const Spot& s = g_spots[g_index];
        if (!g_frozen) {
            hold(true);
            if (!g_frozen) {
                fail("the world couldn't be held");
                break;
            }
            g_passes = 0;
            if (s.has_camera) {
                SpotCamera c;
                c.pos = s.cam_pos;
                c.fwd = s.cam_dir;
                g_profile.spots.put_camera(c);
            }
            break;
        }
        if (s.has_camera) {
            SpotCamera c;
            c.pos = s.cam_pos;
            c.fwd = s.cam_dir;
            g_profile.spots.put_camera(c);
        }
        if (g_passes == g_options.freeze_passes - 1) {
            g_profile.spots.camera(&g_camera_before);
        } else if (g_passes >= g_options.freeze_passes) {
            shoot();
        }
        break;
    }
    default:
        break;
    }
}

} // namespace twin_spots
