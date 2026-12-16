// NOT ORIGINAL (round CASSETTE) - a ported career's level select of 3D models flown out of a node (front_end_models.h).

#include "game/skate/front_end_models.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/maths/mat4.h"
#include "base/maths/trig.h"
#include "base/maths/vec4.h"
#include "engine/gfx/view_cam.h"
#include "engine/gfx/view_frame.h"
#include "engine/gfx/viewport.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/objects/model_component.h"
#include <gsl/pointers>
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/sound/sound_cfuncs.h"
#include "platform/run_log.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module_calls.h"

namespace ported_career::front_end_models {

namespace {

// The scripts the front end's Element3d runs on a model's new object (engine/ui/model_widget.cpp): its components,
// then its model - here a LevelObject's, the sector of the name (MeshInstanceModule::init_from_sector).
constexpr uint32_t kAddComponentsScript = 0xDF835908; // element3d_add_components
constexpr uint32_t kInitModelScript = 0xFA03586F;     // element3d_init_model
constexpr uint32_t kLevelObject = 0xB7B3BD86;         // LevelObject
constexpr uint32_t kModelModule = 0x286A8D26;         // the model component's type

// THPS3's layout the slots are in (0x00445030 / 0x00444180: x scaled by the raster's width / 640, y by its height / 448
// - 0x0058DDC8, 0x0058DDC4 - and the middle at 320, 0x0058DDC0).
constexpr float kLayoutWidth = 640.0F;
constexpr float kLayoutHeight = 448.0F;
constexpr float kLayoutMiddle = 320.0F;
constexpr float kFourByThree = 0.75F; // (the camera's angle is the horizontal one at 4:3)
// (round CASSETTE3, port decision D-95d) THPS3's screen - 4:3, its edges where a cassette standing across them was cut:
// the models are drawn cut at the view's centred 4:3 frame (engine/gfx/view_frame.h). (Round CASSETTE2 concealed a
// model whose middle was off that frame instead.)
constexpr float kFrameAspect = 4.0F / 3.0F;

constexpr int kMaxModels = 32;

// A model's move (Obj::CCassette +0x430): still; waiting, then to a screen point / to a world point; moving there.
enum class Move : uint8_t { kStill, kWaitScreen, kWaitWorld, kToScreen, kToWorld };

struct Model {
    objects::SharedRef<objects::GameEntity> object;
    maths::Vec4 position{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F}; // (+0x18)
    maths::Vec4 from{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};     // (+0x420: where the move began)
    maths::Vec4 target{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};   // (+0x408)
    std::array<float, 3> screen{};                                    // (+0x3F8: x, y, z of a screen target)
    Move move = Move::kStill;
    int delay = 0;  // (+0x3F4 / +0x404)
    int step = 0;   // (+0x418)
    int frames = 0; // (+0x41C)
};

struct Level {
    uint32_t load = 0;
    uint32_t tv = 0;
    uint32_t tv_locked = 0;
    std::string title;
};

// The source menu's appearance (THPS3 CassetteMenuParams) and the near plane the front-end level set.
struct Params {
    uint32_t source_node = 0;
    int fan_out_frames = 0;
    int fan_out_pause = 0;
    int fan_in_frames = 0;
    int fan_in_pause = 0;
    int num_visible = 1;
    int sideways_frames = 0;
    float x_separation = 0.0F;
    float y_coord = 0.0F;
    float unselected_z = 1.0F;
    float selected_z = 1.0F;
    float near_plane = 0.0F;
};

struct State {
    std::array<Model, kMaxModels> models;
    std::array<Level, kMaxModels> levels;
    int count = 0;
    Params params;
    int selected = 0;
    int first = 0;
    bool fanning_out = false; // (THPS3 +0x1CA: fanned out, not yet still)
    bool armed = false;       // (+0x1C8: takes the pad)
    bool up = false;
    uint32_t career = 0;
    std::map<uint32_t, int> remembered; // (+0x1C4: the selection the screen last left, per career)
};

State& state()
{
    static State s;
    return s;
}

// A number of the parameters - THPS3's float reader takes an integer too.
float number(script::Struct* params, const char* name, float fallback)
{
    float value = fallback;
    if (params->fetch_float(name, &value, 0)) {
        return value;
    }
    int whole = 0;
    if (params->fetch_int_value(name, &whole, 0)) {
        return static_cast<float>(whole);
    }
    return fallback;
}
int whole_number(script::Struct* params, const char* name, int fallback)
{
    int value = fallback;
    if (params->fetch_int_value(name, &value, 0)) {
        return value;
    }
    float real = 0.0F;
    if (params->fetch_float(name, &real, 0)) {
        return static_cast<int>(real);
    }
    return fallback;
}

// The camera the scene is drawn with.
gfx::ViewCam* camera() { return render::fetch_live_camera(0); }

} // namespace

// (round SHOPCAM3, D-116) The side of the view a world point is on: its position along the camera's right (row 0) and
// in front of it (-row 2).
int view_side(const maths::Vec4& pos)
{
    gfx::ViewCam* view = camera();
    if (view == nullptr) {
        return 0;
    }
    const maths::Mat4& m = *view->fetch_mat();
    const maths::Vec4& at = *view->fetch_location();
    const float dx = pos.x - at.x;
    const float dy = pos.y - at.y;
    const float dz = pos.z - at.z;
    const maths::Vec4& right = core::at(m.row, 0);
    const maths::Vec4& back = core::at(m.row, 2);
    const float across = (dx * right.x) + (dy * right.y) + (dz * right.z);
    const float ahead = -((dx * back.x) + (dy * back.y) + (dz * back.z));
    if (ahead <= 0.0F) {
        return 0;
    }
    return across > 0.0F ? 1 : -1;
}

// (round SHOPCAM) The skater's side.
int home_skater_side()
{
    objects::GameEntity* skater = modules::Skate::sole() == nullptr ? nullptr : skate_calls::get_home_rider();
    return skater == nullptr ? 0 : view_side(skater->at_point());
}

namespace {

// (round SHOPCAM3) The node FrontEnd_FocusNode named last (0: none - the skater is the focus).
uint32_t& focus_node()
{
    static uint32_t node = 0;
    return node;
}

// FrontEnd_FocusNode name=<node>: the screen's focus is that node's object (THPS4's level select: the focused level's
// taxi sign, career_front_end.ts level_tv); without a name, the skater again.
bool cfunc_focus_node(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    params->read_hash_value("name", &name, 0);
    focus_node() = name;
    return true;
}

} // namespace

int focus_side()
{
    maths::Vec4 at{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    if (focus_node() != 0 && level_nodes::fetch_place(focus_node(), &at)) {
        at.w = 1.0F;
        return view_side(at);
    }
    return home_skater_side();
}

namespace {

// THPS3 0x00485910: the world point at screen point (x, y) of its 640 x 448 layout, `z` past the near plane along the
// view. False without a camera.
bool unproject(const std::array<float, 3>& screen, maths::Vec4* out)
{
    gfx::ViewCam* view = camera();
    if (view == nullptr) {
        return false;
    }
    const maths::Mat4& m = *view->fetch_mat();
    const maths::Vec4& at = *view->fetch_location();
    const float depth = state().params.near_plane + core::at(screen, 2);
    const float tan_across = std::tan(view->h_fov() * maths::kPi / 360.0F);
    const float tan_up = tan_across * kFourByThree;
    const float across = ((2.0F * core::at(screen, 0) / kLayoutWidth) - 1.0F) * tan_across * depth;
    const float up = (1.0F - (2.0F * core::at(screen, 1) / kLayoutHeight)) * tan_up * depth;
    // (the camera's rows: x across to the right, y up, z back - it looks along -z)
    const maths::Vec4& right = core::at(m.row, 0);
    const maths::Vec4& upward = core::at(m.row, 1);
    const maths::Vec4& back = core::at(m.row, 2);
    out->x = at.x + (right.x * across) + (upward.x * up) - (back.x * depth);
    out->y = at.y + (right.y * across) + (upward.y * up) - (back.y * depth);
    out->z = at.z + (right.z * across) + (upward.z * up) - (back.z * depth);
    out->w = 1.0F;
    return true;
}

// THPS3 0x004860A0: the model faced to the camera - its x the camera's "right" (RenderWare's camera right: the view's
// left), its y the camera's "at" (away from it), its z the camera's "up" turned down.
maths::Mat4 facing()
{
    maths::Mat4 out;
    out.reset_to_identity();
    gfx::ViewCam* view = camera();
    if (view == nullptr) {
        return out;
    }
    const maths::Mat4& m = *view->fetch_mat();
    const auto negated = [](const maths::Vec4& v) { return maths::Vec4{.x = -v.x, .y = -v.y, .z = -v.z, .w = 0.0F}; };
    core::at(out.row, 0) = negated(core::at(m.row, 0));
    core::at(out.row, 1) = negated(core::at(m.row, 2));
    core::at(out.row, 2) = negated(core::at(m.row, 1));
    return out;
}

// The source node's position (0x00486270's node).
maths::Vec4 source_position()
{
    maths::Vec4 at{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    level_nodes::fetch_place(state().params.source_node, &at);
    at.w = 1.0F;
    return at;
}

// THPS3 0x00486270: to the source node - at once (frames 0) or over `frames` after `delay`.
void to_node(Model& model, int frames, int delay)
{
    const maths::Vec4 node = source_position();
    if (frames == 0) {
        model.position = node;
        model.move = Move::kStill;
        return;
    }
    model.target = node;
    model.step = 0;
    model.frames = frames;
    model.from = model.position;
    model.delay = delay;
    model.move = delay != 0 ? Move::kWaitWorld : Move::kToWorld;
}

// THPS3 0x004861B0: to a screen point - at once (frames 0) or over `frames` after `delay`.
void to_screen(Model& model, std::array<float, 3> screen, int frames, int delay)
{
    if (frames == 0) {
        unproject(screen, &model.position);
        model.move = Move::kStill;
        return;
    }
    model.screen = screen;
    model.step = 0;
    model.frames = frames;
    model.from = model.position;
    model.delay = delay;
    model.move = delay != 0 ? Move::kWaitScreen : Move::kToScreen;
}

// The slot of model `k` (0x00445030 / 0x00444180): THPS3's x - the visible ones centred, the first visible at the
// left -, y and z (the selected one nearer).
std::array<float, 3> slot(int k)
{
    const State& s = state();
    const Params& p = s.params;
    const float left = kLayoutMiddle - (static_cast<float>(p.num_visible - 1) * p.x_separation * 0.5F) -
                       (static_cast<float>(s.first) * p.x_separation);
    return {left + (static_cast<float>(k) * p.x_separation), p.y_coord,
            k == s.selected ? p.selected_z : p.unselected_z};
}

bool moving()
{
    const State& s = state();
    for (int i = 0; i < s.count; ++i) {
        if (core::at(s.models, i).move != Move::kStill) {
            return true;
        }
    }
    return false;
}

void close_models()
{
    State& s = state();
    render::view_frame::clear();
    for (int i = 0; i < s.count; ++i) {
        Model& model = core::at(s.models, i);
        if (model.object) {
            model.object->conceal(true);
            model.object->flag_as_dead();
        }
        model = Model{};
        core::at(s.levels, i) = Level{};
    }
    s.count = 0;
    s.up = false;
    s.armed = false;
    s.fanning_out = false;
}

// A new object with the LevelObject model of `sector` (as the front end's Element3d makes one: ModelWidget::
// attach_model).
void make_object(Model& model, uint32_t sector)
{
    gsl::owner<objects::GameEntity*> object = objects::object_hub_slot()->create_composite_object();
    model.object.assign_value(object);
    script::Struct params;
    params.put_name_key("class", kLevelObject);
    params.put_name_key("name", sector);
    script::launch_script(kAddComponentsScript, &params, model.object.get_pull(), false, nullptr);
    model.object->seal();
    script::launch_script(kInitModelScript, &params, model.object.get_pull(), false, nullptr);
    params.get_clear();
}

uint32_t role_sound(const char* role);

// The career's level_models and its levels with a model (the entry of the career whose screens are up).
bool open_models()
{
    State& s = state();
    close_models();
    script::Struct* entry = shown_entry();
    script::Struct* look = nullptr;
    script::Array* levels = nullptr;
    if (entry == nullptr || !entry->read_sub_struct("level_models", &look, 0) ||
        !entry->fetch_list("levels", &levels, 0)) {
        get_log("front-end models: the career has no level models");
        return false;
    }
    entry->read_hash_value("career", &s.career, 0);
    Params& p = s.params;
    p = Params{};
    look->read_hash_value("SourceNodeName", &p.source_node, 0);
    p.fan_out_frames = whole_number(look, "NumFramesToFanOut", 0);
    p.fan_out_pause = whole_number(look, "FanOutPause", 0);
    p.fan_in_frames = whole_number(look, "NumFramesToFanIn", 0);
    p.fan_in_pause = whole_number(look, "FanInPause", 0);
    p.num_visible = std::max(1, whole_number(look, "NumVisible", 1));
    p.sideways_frames = whole_number(look, "NumFramesToMoveSideways", 0);
    p.x_separation = number(look, "XSeparation", 0.0F);
    p.y_coord = number(look, "YCoord", 0.0F);
    p.unselected_z = number(look, "UnselectedZ", 1.0F);
    p.selected_z = number(look, "SelectedZ", 1.0F);
    p.near_plane = number(look, "near", 0.0F);
    for (const char* role : {"move_sound", "choose_sound", "refuse_sound", "back_sound"}) {
        role_sound(role); // (loaded before the first is played)
    }
    const maths::Vec4 node = source_position();
    const maths::Mat4 face = facing();
    for (uint32_t i = 0; i < levels->extent() && s.count < kMaxModels; ++i) {
        script::Struct* level = levels->struct_at(i);
        uint32_t sector = 0;
        if (level == nullptr || !level->read_hash_value("model", &sector, 0)) {
            continue;
        }
        Level& l = core::at(s.levels, s.count);
        level->read_hash_value("load_script", &l.load, 0);
        level->read_hash_value("tv", &l.tv, 0);
        level->read_hash_value("tv_locked", &l.tv_locked, 0);
        const char* title = nullptr;
        l.title = level->fetch_text("title", &title, 0) && title != nullptr ? title : "";
        Model& model = core::at(s.models, s.count);
        make_object(model, sector);
        model.position = node;
        model.move = Move::kStill;
        if (model.object) {
            model.object->at_point() = node;
            model.object->display_matrix() = face;
        }
        ++s.count;
    }
    const auto found = s.remembered.find(s.career);
    s.selected = found == s.remembered.end() ? 0 : std::min(found->second, std::max(0, s.count - 1));
    s.first = 0;
    s.up = s.count > 0;
    get_log("front-end models: %d made at node %08X (near plane %.1f)", s.count, p.source_node,
            static_cast<double>(p.near_plane));
    return s.up;
}

// Whether level `index` is open now (the career's own state - its list's).
bool level_open(int index)
{
    const std::optional<CareerProgress> progress = read_progress();
    if (!progress) {
        return false;
    }
    const std::string& title = core::at(state().levels, index).title;
    for (const LevelProgress& level : progress->levels) {
        if (level.title == title) {
            return level.open;
        }
    }
    return false;
}

// The sound of `role` (move_sound, choose_sound, refuse_sound, back_sound) of the career's level_models: {file=<under
// data\sounds, its extension left out> load_vol= load_pitch=} - a file of its own name (the converter's: THUG2 loads
// sounds of the same names - RevertWood), loaded the first time; its name's checksum (the base name's, as LoadSound
// names it), 0 without one.
uint32_t role_sound(const char* role)
{
    static std::vector<std::string> loaded;
    script::Struct* entry = shown_entry();
    script::Struct* look = nullptr;
    script::Struct* sound = nullptr;
    const char* file = nullptr;
    if (entry == nullptr || !entry->read_sub_struct("level_models", &look, 0) ||
        !look->read_sub_struct(role, &sound, 0) || !sound->fetch_text("file", &file, 0) || file == nullptr) {
        return 0;
    }
    const std::string_view path(file);
    if (std::find(loaded.begin(), loaded.end(), path) == loaded.end()) {
        script::Struct params;
        params.append_word(0U, file);
        params.push_float("vol", number(sound, "load_vol", 100.0F));
        params.push_float("pitch", number(sound, "load_pitch", 100.0F));
        commands::cfunc_load_sound(&params, script::Context());
        params.get_clear();
        loaded.emplace_back(path);
    }
    const size_t slash = path.find_last_of("\\/");
    const std::string name(slash == std::string_view::npos ? path : path.substr(slash + 1));
    return checksums::hash_from_text(name.c_str());
}

// THPS3.exe's cassette menu plays each at 100 / 100, pitch 100 (0x00444180); the move's sound stops its last play
// first (0x004C4F50 on the handle it kept).
void play(const char* role, bool stop_first)
{
    const uint32_t sound = role_sound(role);
    if (sound == 0U) {
        return;
    }
    script::Struct params;
    params.put_name_key(checksums::Name{0U}, sound);
    if (stop_first) {
        commands::cfunc_stop_sound(&params, script::Context());
    }
    params.push_float("vol", 100.0F);
    params.push_float("pitch", 100.0F);
    commands::cfunc_play_sound(&params, script::Context());
    params.get_clear();
}

bool cfunc_open(script::Struct* /*params*/, script::Context /*context*/) { return open_models(); }

// (0x00444180, event 0x338D3C05)
bool cfunc_fan_out(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    if (!s.up) {
        return false;
    }
    const Params& p = s.params;
    s.first = s.selected < p.num_visible ? 0 : s.selected - p.num_visible + 1;
    for (int k = 0; k < s.count; ++k) {
        Model& model = core::at(s.models, k);
        to_node(model, 0, 0);
        to_screen(model, slot(k), p.fan_out_frames, k * p.fan_out_pause);
    }
    s.fanning_out = true;
    s.armed = false;
    return true;
}

// (0x00444180, event 0x10C1C887 press 0 / 1, then 0x00445030)
bool cfunc_step(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    if (!s.up || !s.armed) {
        return false;
    }
    int dir = 0;
    params->fetch_int_value("dir", &dir, 0);
    const int before = s.selected;
    if (dir > 0 && s.selected < s.count - 1) {
        ++s.selected;
        if (s.selected >= s.first + s.params.num_visible) {
            ++s.first;
        }
    } else if (dir < 0 && s.selected > 0) {
        --s.selected;
        s.first = std::min(s.first, s.selected);
    }
    if (s.selected == before) {
        return false;
    }
    play("move_sound", true);
    for (int k = 0; k < s.count; ++k) {
        to_screen(core::at(s.models, k), slot(k), s.params.sideways_frames, 0);
    }
    s.remembered[s.career] = s.selected;
    return true;
}

bool cfunc_selected(script::Struct* /*params*/, script::Context context)
{
    const State& s = state();
    if (!s.up || s.count == 0) {
        return false;
    }
    const Level& level = core::at(s.levels, s.selected);
    const script::StructPtr& out = context.args();
    out->put_name_key("level", level.load);
    out->put_int("open", level_open(s.selected) ? 1 : 0);
    if (level.tv != 0U) {
        out->put_name_key("tv", level.tv);
        out->put_name_key("tv_locked", level.tv_locked);
    }
    out->put_int("index", s.selected);
    return true;
}

// (0x00444180, event 0xC5F953C2 button 2: each to the node, FanInPause frames apart)
bool cfunc_fan_in(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    if (!s.up) {
        return false;
    }
    for (int k = 0; k < s.count; ++k) {
        to_node(core::at(s.models, k), s.params.fan_in_frames, k * s.params.fan_in_pause);
    }
    s.armed = false;
    s.fanning_out = false;
    s.remembered[s.career] = s.selected;
    return true;
}

bool cfunc_ready(script::Struct* /*params*/, script::Context /*context*/) { return state().up && state().armed; }

bool cfunc_moving(script::Struct* /*params*/, script::Context /*context*/) { return state().up && moving(); }

bool cfunc_close(script::Struct* /*params*/, script::Context /*context*/)
{
    close_models();
    return true;
}

// The sound of `role` (move_sound, choose_sound, refuse_sound, back_sound) of the career's level_models.
bool cfunc_sound(script::Struct* params, script::Context /*context*/)
{
    for (const char* role : {"move_sound", "choose_sound", "refuse_sound", "back_sound"}) {
        if (params->has_bare_flag(role)) {
            play(role, false);
        }
    }
    return true;
}

} // namespace

void tick_frame()
{
    State& s = state();
    if (!s.up) {
        return;
    }
    const maths::Mat4 face = facing();
    std::vector<render::Geom*> framed;
    for (int i = 0; i < s.count; ++i) {
        Model& model = core::at(s.models, i);
        // (THPS3 0x00485D90)
        switch (model.move) {
        case Move::kWaitScreen:
            if (model.delay == 0 || --model.delay == 0) {
                model.move = Move::kToScreen;
            }
            break;
        case Move::kWaitWorld:
            if (model.delay == 0 || --model.delay == 0) {
                model.move = Move::kToWorld;
            }
            break;
        case Move::kToScreen:
        case Move::kToWorld:
            if (model.move == Move::kToScreen) {
                unproject(model.screen, &model.target);
            }
            if (++model.step > model.frames) {
                model.position = model.target;
                model.move = Move::kStill;
            } else {
                const float t = static_cast<float>(model.step) / static_cast<float>(model.frames);
                model.position.x = model.from.x + ((model.target.x - model.from.x) * t);
                model.position.y = model.from.y + ((model.target.y - model.from.y) * t);
                model.position.z = model.from.z + ((model.target.z - model.from.z) * t);
                model.position.w = 1.0F;
            }
            break;
        case Move::kStill:
            break;
        }
        if (model.object) {
            model.object->at_point() = model.position;
            model.object->display_matrix() = face;
            if (objects::ObjectModule* component = model.object->fetch_module(kModelModule)) {
                component->tick_frame();
                render::view_frame::geoms_of(core::down_cast<objects::MeshInstanceModule>(component)->mesh_instance().get(),
                                             &framed);
            }
        }
    }
    render::view_frame::set_geoms(framed, kFrameAspect);
    // (0x00444060: fanned out and still - the pad taken)
    if (s.fanning_out && !moving()) {
        s.fanning_out = false;
        s.armed = true;
    }
}

bool shown() { return state().up; }

namespace {

// An entry's list of numbers into `out` (as many as both hold).
template <size_t N>
void read_numbers(script::Struct* params, const char* name, std::array<int, N>* out)
{
    script::Array* list = nullptr;
    if (!params->fetch_list(name, &list, 0)) {
        return;
    }
    for (uint32_t i = 0; i < list->extent() && i < N; ++i) {
        core::at(*out, i) = static_cast<int>(list->fetch_float(i));
    }
}

} // namespace

PanelLook panel_look()
{
    PanelLook look;
    script::Struct* entry = shown_entry();
    script::Struct* models = nullptr;
    script::Struct* panel = nullptr;
    if (entry == nullptr || !entry->read_sub_struct("level_models", &models, 0) ||
        !models->read_sub_struct("panel", &panel, 0)) {
        return look;
    }
    const char* text = nullptr;
    for (const bool heading : {true, false}) {
        script::Struct* part = nullptr;
        if (!panel->read_sub_struct(heading ? "heading" : "line", &part, 0)) {
            continue;
        }
        PanelText& out = heading ? look.heading : look.line;
        if (part->fetch_text("font", &text, 0) && text != nullptr) {
            out.font = text;
        }
        out.scale = number(part, "scale", 1.0F);
        read_numbers(part, "rgba", &out.rgba);
        script::Array* offset = nullptr;
        if (part->fetch_list("shadow", &offset, 0) && offset->extent() >= 2U) {
            out.shadow_x = offset->fetch_float(0);
            out.shadow_y = offset->fetch_float(1);
        }
    }
    script::Array* medals = nullptr;
    if (panel->fetch_list("medals", &medals, 0)) {
        for (uint32_t i = 0; i < medals->extent() && i < look.medals.size(); ++i) {
            script::Struct* medal = medals->struct_at(i);
            const char* picture = nullptr;
            if (medal != nullptr && medal->fetch_text("picture", &picture, 0) && picture != nullptr) {
                core::at(look.medals, i) = picture;
                read_numbers(medal, "rgba", &core::at(look.medal_rgba, i));
            }
        }
    }
    if (panel->fetch_text("pip", &text, 0) && text != nullptr) {
        look.pip = text;
    }
    look.pip_spacing = number(panel, "pip_spacing", 0.0F);
    read_numbers(panel, "pip_lit", &look.pip_lit);
    read_numbers(panel, "pip_unlit", &look.pip_unlit);
    return look;
}

const char* selected_title()
{
    const State& s = state();
    return s.up && s.count > 0 ? core::at(s.levels, s.selected).title.c_str() : "";
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "FrontEndModels_Open", .function = &cfunc_open},
        {.name = "FrontEndModels_FanOut", .function = &cfunc_fan_out},
        {.name = "FrontEndModels_Step", .function = &cfunc_step},
        {.name = "FrontEndModels_Selected", .function = &cfunc_selected},
        {.name = "FrontEndModels_FanIn", .function = &cfunc_fan_in},
        {.name = "FrontEndModels_Ready", .function = &cfunc_ready},
        {.name = "FrontEndModels_Moving", .function = &cfunc_moving},
        {.name = "FrontEndModels_Close", .function = &cfunc_close},
        {.name = "FrontEndModels_Sound", .function = &cfunc_sound},
        {.name = "FrontEnd_FocusNode", .function = &cfunc_focus_node},
    });
    script::install_script_functions(kFunctions);
}

} // namespace ported_career::front_end_models
