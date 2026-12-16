// The model component's script members (GameObjects::MeshInstanceModule::invoke_method_by_name, 0x00421AE0). From its disassembly
// (0x00421AE0-0x00422CF4: a binary search on the name; each member's code below in the order of their names).
// Parameters the original reads without giving them a default are left as they were (unset) - noted where so.

#include <cstdint>
#include <array>

#include "engine/gfx/engine_model_lights.h"
#include "wire/message_ids.h"
#include "engine/gfx/model.h"
#include "engine/gfx/model_appearance.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/net/net_app.h"
#include "engine/net/net_client.h"
#include "engine/net/session_query.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/model_component.h"
#include "engine/objects/model_component_nx.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/script_errors.h"
#include "base/core/format.h"
#include "platform/run_log.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/stopwatch.h"
#include "base/core/checksums.h"
#include "engine/objects/control_pad.h"
#include "engine/gfx/engine_geom.h"
#include "wire/skater_messages.h"
#include "formats/byte_stream.h"
#include "base/core/checked_index.h"
#include <cstring>

namespace objects {

using namespace model_nx;

namespace {
constexpr uint8_t kHalfAlpha = 0x80;
constexpr float kPivotHeight = 30.0F;
constexpr unsigned kFullByte = 0xFF;

// The members (their names' checksums).
constexpr uint32_t kSwitchOnAtomic = 0x07D0C128;
constexpr uint32_t kObjSetGroundOffset = 0xBF9FFFE5; // Obj_SetGroundOffset (NOT ORIGINAL: THPS3's)
constexpr uint32_t kInches = 0xF915B4F3;             // inches
constexpr float kInchesPerFoot = 12.0F;              // (THPS3.exe 0x0058D780)
constexpr uint32_t kObjUpdateBrightness = 0x1C16332E;
constexpr uint32_t kObjGetModelName = 0x1C2E9E21;
constexpr uint32_t kObjUpdateModel = 0x1C31AC56;
constexpr uint32_t kObjSetVisibility = 0x220884B6;
constexpr uint32_t kObjEnableScaling = 0x347FF11B;
constexpr uint32_t kObjSetLightAmbientColor = 0x3CF63049;
constexpr uint32_t kCancelRotateDisplay = 0x4424C267;
constexpr uint32_t kObjSetBoundingSphere = 0x452FB315;
constexpr uint32_t kObjSetLightDirection = 0x46A1F4A4;
constexpr uint32_t kDisableDisplayFlip = 0x4AF3B1F7;
constexpr uint32_t kObjInitModel = 0x4D8E11AB;
constexpr uint32_t kObjGetScaling = 0x57B8D888;
constexpr uint32_t kObjSetUvOffset = 0x57EB306E;
constexpr uint32_t kObjRestoreBoundingSphere = 0x5B41DA8F;
constexpr uint32_t kClearGeom = 0x5BE3432A;
constexpr uint32_t kObjClearColor = 0x6052480A;
constexpr uint32_t kObjApplyScaling = 0x657FF1ED;
constexpr uint32_t kObjSetLightDiffuseColor = 0x70E6466B;
constexpr uint32_t kEnableDisplayFlip = 0x721184C7;
constexpr uint32_t kObjSetColor = 0x76ECFA1C;
constexpr uint32_t kObjTestModelCollision = 0x7ADD91D2;
constexpr uint32_t kObjSetUvParams = 0x812FF44D;
constexpr uint32_t kObjReplaceTexture = 0x83F9BE15;
constexpr uint32_t kAddGeom = 0x890E57ED;
constexpr uint32_t kObjDisableAmbientLight = 0x8A445E26;
constexpr uint32_t kObjSetColorRgb = 0x8CA6BC2C;
constexpr uint32_t kObjInitModelFromProfile = 0x98ED5C8B;
constexpr uint32_t kObjReplaceSpriteTexture = 0x9A478AFE;
constexpr uint32_t kObjEnableAmbientLight = 0xA14D6372;
constexpr uint32_t kRotateDisplay = 0xA4C25C2F;
constexpr uint32_t kObjGetBoneVolume = 0xA6CD4402;
constexpr uint32_t kObjClearVisibility = 0xA98B0648;
constexpr uint32_t kObjClearGeoms = 0xBD18E2E3;
constexpr uint32_t kObjDisableDiffuseLight = 0xC6542804;
constexpr uint32_t kObjHasModelLights = 0xE11F85E8;
constexpr uint32_t kSwitchOffAtomic = 0xE48FD084;
constexpr uint32_t kAtomicIsHidden = 0xE7FA7DD0;
constexpr uint32_t kObjEnableDiffuseLight = 0xED5D1550;
constexpr uint32_t kObjDisableScaling = 0xF951AA64;

// Their parameters and results.
constexpr uint32_t kFilename = 0xC3F4169A;
constexpr uint32_t kViewport = 0x9FD29151;
constexpr uint32_t kR = 0x93F60062, kG = 0xFE2BE489, kB = 0x8E411006;
constexpr uint32_t kH = 0x6E94F918, kS = 0xE4F130F4, kV = 0x949BC47B;
constexpr uint32_t kIndex = 0x7F8C98FE;
constexpr uint32_t kDirection = 0xC1B52E4C;
constexpr uint32_t kHeading = 0xFD4BC03E;
constexpr uint32_t kPitch = 0xD8604126;
constexpr uint32_t kScaling = 0x8B7FC3F8;
constexpr uint32_t kMaterial = 0x83418A6A;
constexpr uint32_t kU = 0x0D9295C1;
constexpr uint32_t kPass = 0x318F2BDB;
constexpr uint32_t kName = 0xA1DC81F9;
constexpr uint32_t kAll = 0xC4E78E22;
constexpr uint32_t kUScale = 0x3FB610B7, kVScale = 0xB9226219;
constexpr uint32_t kRot = 0xE2C6589E;
constexpr uint32_t kUOff = 0x56A7F41C, kVOff = 0x44125BF2;
constexpr uint32_t kCollisionArg = 0x7B66ECC5; // (passed on to the line test; its name isn't in THUG2's scripts)
constexpr uint32_t kLine = 0x2EEB4B09;
constexpr uint32_t kStart = 0x6086AA70, kEnd = 0xFF03CC4E;
constexpr uint32_t kCollisionResult = 0xED615AF5; // (the line test's result; its name isn't in THUG2's scripts)
constexpr uint32_t kBone = 0xCAB94088;
constexpr uint32_t kBoneVolume = 0x6D433FDD;
constexpr uint32_t kArray = 0x5EF31148;
constexpr uint32_t kSrc = 0x9FBBDB72, kDest = 0x7799D66C, kIn = 0xA01371B1;
constexpr uint32_t kModel = 0x286A8D26;
constexpr uint32_t kTexDictOffset = 0xF891AC27, kUseAssetManager = 0xC63C8D38;
constexpr uint32_t kStruct = 0x456D28D1, kBuildScript = 0x299EE352;
constexpr uint32_t kDuration = 0x79A07F3F;
constexpr uint32_t kSeconds = 0xD029F619, kSecond = 0x49E0EE96, kFrames = 0x019176C5, kFrame = 0x4A07C332;
constexpr uint32_t kStartAngle = 0x9DE2A72F, kEndAngle = 0x8C9946A9, kSinePower = 0xF164F03D;
constexpr uint32_t kRotationOffset = 0x8F38F109, kHoldOnLastAngle = 0xE14BC9AC, kDontPause = 0x4B309471;
constexpr uint32_t kX = 0x7323E97C, kY = 0x0424D9EA, kZ = 0x9D2D8850;
constexpr uint32_t kHidden = 0x77A21642;

constexpr float kRadiansPerDegree = 0.0174532924F; // 0x00645464
constexpr float kFramesToMs = 16.666666F;          // 0x006460DC
constexpr float kSecondsToMs = 1000.0F;            // 0x006453C0
constexpr float kPercent = 0.01F;                  // 0x0064544C

// The original's _ftol (0x006236FC): truncated towards zero, the low 32 bits of the 64-bit result.
int get_truncated(double value) { return static_cast<int>(static_cast<int64_t>(value)); }

// The model's lights (not rewritten yet): ambient colour (0x0048E450) and on (0x0048DE30), a diffuse light's colour
// (0x0048E480), on (0x0048E4C0) and direction (0x004E3F90).
void change_ambient_tint(void* lights, const uint8_t* rgba)
{
    uint32_t packed = 0;
    std::memcpy(&packed, rgba, sizeof(packed)); // (four bytes: R, G, B, A)
    static_cast<render::ModelLights*>(lights)->change_ambient_tint(&packed);
}
void enable_ambient(void* lights, bool on) { static_cast<render::ModelLights*>(lights)->switch_ambient_light(on); }
void change_diffuse_hue(void* lights, int index, const uint8_t* rgba)
{
    uint32_t packed = 0;
    std::memcpy(&packed, rgba, sizeof(packed)); // (four bytes: R, G, B, A)
    static_cast<render::ModelLights*>(lights)->change_diffuse_hue(index, &packed);
}
void enable_diffuse(void* lights, int index, bool on)
{
    static_cast<render::ModelLights*>(lights)->switch_diffuse_light(index, on);
}
void set_light_direction(void* lights, int index, const maths::Vec4* direction)
{
    model_nx::set_lights_direction(lights, index, direction);
}

// The members that work on the model's lights. The original runs each on them unchecked (Obj_EnableAmbientLight:
// 0x00421D68 -> 0x0048DE30, a virtual call through the lights): a model made without UseModelLights has none.
bool is_light_member(uint32_t name)
{
    switch (name) {
    case kObjSetLightAmbientColor:
    case kObjEnableAmbientLight:
    case kObjDisableAmbientLight:
    case kObjSetLightDiffuseColor:
    case kObjEnableDiffuseLight:
    case kObjDisableDiffuseLight:
    case kObjSetLightDirection:
    case kObjUpdateBrightness:
        return true;
    default:
        return false;
    }
}

} // namespace

// 0x00421AE0
int MeshInstanceModule::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script)
{
    bool result = true;
    if (is_light_member(name) && !(mesh_instance_ && model_lights(mesh_instance_.get()))) {
        // NOT ORIGINAL - the original reads through the missing lights (a crash): the object's node didn't ask for them
        // (UseModelLights). A logged script error and false instead, as for a member of a missing component
        // (script_errors.h).
        const uint32_t object = entity() ? entity()->ident() : 0U;
        script::report_script_error(
            script ? script->script_title() : 0U, object,
            text::format("model: ERROR - %s on %s, whose model has no lights (its node has no UseModelLights)",
                         script::name_text(name).c_str(), script::name_text(object).c_str()));
        return 0;
    }
    switch (name) {
    case kSwitchOnAtomic: {
        uint32_t geom = 0;
        params->read_hash_value(0U, &geom, 1);
        conceal_mesh(geom, false, true);
        break;
    }
    case kSwitchOffAtomic: {
        uint32_t geom = 0;
        params->read_hash_value(0U, &geom, 1);
        conceal_mesh(geom, true, true);
        break;
    }
    case kAtomicIsHidden: {
        uint32_t geom = 0;
        params->read_hash_value(0U, &geom, 1);
        const bool hidden = mesh_instance_->is_part_concealed(geom);
        script->args()->put_int(checksums::Name{kHidden}, hidden ? 1 : 0);
        break;
    }
    case kObjUpdateBrightness:
        update_lights_brightness(model_lights(mesh_instance_.get()));
        break;
    case kObjGetModelName:
        script->args()->put_name_key(checksums::Name{kFilename}, model_file_checksum(mesh_instance_.get()));
        break;
    case kObjUpdateModel:
        tick_frame();
        break;
    case kObjSetVisibility:
    case kObjClearVisibility: {
        // The viewports the model is drawn in (a bit each).
        int viewport = 0;
        params->fetch_int_value(kViewport, &viewport, 0);
        const uint32_t bit = 1U << viewport;
        const uint32_t mask = mesh_instance_->fetch_shown();
        mesh_instance_->toggle_shown(name == kObjSetVisibility ? mask | bit : mask & ~bit);
        break;
    }
    case kObjEnableScaling:
        if (mesh_instance_) {
            allow_resizing(mesh_instance_.get(), true);
        }
        break;
    case kObjDisableScaling:
        if (mesh_instance_) {
            allow_resizing(mesh_instance_.get(), false);
        }
        break;
    case kObjApplyScaling:
        if (mesh_instance_) {
            maths::Vec4 scale = {.x = 1.0F, .y = 1.0F, .z = 1.0F, .w = 1.0F};
            if (fetch_magnification(&scale, params)) {
                change_scale(mesh_instance_.get(), &scale);
                allow_resizing(mesh_instance_.get(), true);
            }
        }
        break;
    case kObjGetScaling:
        if (mesh_instance_) {
            const maths::Vec4 scale = mesh_instance_->size_factor(); // (0x0041A680: its +0x1C)
            script->args()->put_vec3(checksums::Name{kScaling}, script::VectorValue{.x = scale.x, .y = scale.y, .z = scale.z, .w = scale.w});
        }
        break;
    case kObjSetLightAmbientColor: {
        int red = 0;
        int green = 0;
        int blue = 0; // (unset when not given)
        params->fetch_int_value(kR, &red, 0);
        params->fetch_int_value(kG, &green, 0);
        params->fetch_int_value(kB, &blue, 0);
        std::array<uint8_t, 4> rgba = {
            {static_cast<uint8_t>(red), static_cast<uint8_t>(green), static_cast<uint8_t>(blue), kHalfAlpha}};
        change_ambient_tint(model_lights(mesh_instance_.get()), rgba.data());
        enable_ambient(model_lights(mesh_instance_.get()), true);
        break;
    }
    case kObjEnableAmbientLight:
        enable_ambient(model_lights(mesh_instance_.get()), true);
        break;
    case kObjDisableAmbientLight:
        enable_ambient(model_lights(mesh_instance_.get()), false);
        break;
    case kObjSetLightDiffuseColor: {
        int index = 0;
        int red = 0;
        int green = 0;
        int blue = 0; // (unset when not given)
        params->fetch_int_value(kIndex, &index, 0);
        params->fetch_int_value(kR, &red, 0);
        params->fetch_int_value(kG, &green, 0);
        params->fetch_int_value(kB, &blue, 0);
        std::array<uint8_t, 4> rgba = {
            {static_cast<uint8_t>(red), static_cast<uint8_t>(green), static_cast<uint8_t>(blue), kHalfAlpha}};
        change_diffuse_hue(model_lights(mesh_instance_.get()), index, rgba.data());
        enable_diffuse(model_lights(mesh_instance_.get()), index, true);
        break;
    }
    case kObjEnableDiffuseLight:
    case kObjDisableDiffuseLight: {
        int index = 0; // (unset when not given)
        params->fetch_int_value(kIndex, &index, 0);
        enable_diffuse(model_lights(mesh_instance_.get()), index, name == kObjEnableDiffuseLight);
        break;
    }
    case kObjSetLightDirection:
        aim_light(params);
        break;
    case kCancelRotateDisplay:
        stop_display_spins();
        break;
    case kRotateDisplay:
        spin_display(params);
        break;
    case kEnableDisplayFlip:
        flip_ = true;
        break;
    case kDisableDisplayFlip:
        flip_ = false;
        break;
    case kObjSetBoundingSphere: {
        float radius = 0.0F;
        params->fetch_float(0U, &radius, 1);
        if (mesh_instance_) {
            const maths::Vec4 sphere = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = radius};
            mesh_instance_->change_bound_sphere(&sphere);
        }
        break;
    }
    case kObjRestoreBoundingSphere:
        if (mesh_instance_) {
            mesh_instance_->change_bound_sphere(&enclosing_ball_);
        }
        break;
    case kClearGeom: {
        uint32_t geom = 0; // (unset when not given)
        if (!params->read_hash_value(kName, &geom, 0)) {
            params->read_hash_value(0U, &geom, 1);
        }
        mesh_instance_->detach_geom(geom);
        break;
    }
    case kObjClearGeoms:
        if (mesh_instance_) {
            mesh_instance_->drop_geoms();
        }
        break;
    case kAddGeom: {
        uint32_t geom = 0; // (unset when not given)
        if (!params->read_hash_value(kName, &geom, 0)) {
            params->read_hash_value(0U, &geom, 1);
        }
        const char* file = nullptr;
        params->fetch_text(kModel, &file, 1);
        load_asset(mesh_instance_.get(), checksums::hash_from_text(file), geom, false);
        break;
    }
    case kObjSetUvOffset: {
        uint32_t material = 0; // (unset when not given)
        params->read_hash_value(kMaterial, &material, 0);
        float u = 0.0F;
        float v = 0.0F; // (unset when not given)
        params->fetch_float(kU, &u, 0);
        params->fetch_float(kV, &v, 0);
        int pass = 0;
        params->fetch_int_value(kPass, &pass, 0);
        mesh_instance_->choose_uv_shift(material, pass, u, v);
        break;
    }
    case kObjSetUvParams:
        set_uv_params(params);
        break;
    case kObjClearColor:
        if (mesh_instance_) {
            mesh_instance_->clear_geom_color(kAll);
        }
        break;
    case kObjSetColor:
        if (mesh_instance_) {
            int hue = 0;
            int saturation = 0;
            int v = 0;
            if (params->fetch_int_value(kH, &hue, 0) && params->fetch_int_value(kS, &saturation, 0) &&
                params->fetch_int_value(kV, &v, 0)) {
                mesh_instance_->set_geom_color_hsv(checksums::Name{kAll}, static_cast<float>(hue),
                                                   static_cast<float>(static_cast<double>(saturation) * kPercent),
                                                   static_cast<float>(static_cast<double>(v) * kPercent));
            }
        }
        break;
    case kObjSetColorRgb:
        if (mesh_instance_) {
            int red = 0;
            int green = 0;
            int blue = 0;
            if (params->fetch_int_value(kR, &red, 0) && params->fetch_int_value(kG, &green, 0) &&
                params->fetch_int_value(kB, &blue, 0)) {
                mesh_instance_->change_tint(static_cast<uint8_t>(red), static_cast<uint8_t>(green),
                                            static_cast<uint8_t>(blue), static_cast<uint8_t>(kFullByte));
            }
        }
        break;
    case kObjHasModelLights:
        return model_lights(mesh_instance_.get()) ? 1 : 0;
    case kObjInitModel:
        set_up_mesh(params);
        break;
    case kObjInitModelFromProfile:
        init_model_from_profile(params);
        break;
    case kObjReplaceTexture:
        result = replace_textures(params);
        break;
    case kObjReplaceSpriteTexture: {
        // (dest: a checksum here, passed on as the name)
        const char* src = nullptr;
        params->fetch_text(kSrc, &src, 1);
        uint32_t dest = 0;
        params->read_hash_value(kDest, &dest, 1);
        uint32_t in = kAll;
        params->read_hash_value(kIn, &in, 0);
        result = (mesh_instance_ != nullptr) && mesh_instance_->replace_texture_with(in, src, dest);
        break;
    }
    case kObjTestModelCollision:
    case kObjGetBoneVolume:
        bone_volume(name, params, script);
        break;
    case kObjSetGroundOffset: {
        // NOT ORIGINAL (round BATCH12) - THPS3's Obj_SetGroundOffset (THPS3.exe 0x0048E551, its moving objects' member
        // function: their +0x330): the model drawn this far along the object's up axis (0x0048A467) - the unnamed
        // number in feet (x 12), in inches with `inches`. THUG2's own scripts never call it; THPS3's vehicle scripts do
        // (Los Angeles' cars).
        float offset = 0.0F;
        params->fetch_float(0U, &offset, 0);
        if (!params->has_bare_flag(kInches)) {
            offset *= kInchesPerFoot;
        }
        ground_offset_ = offset;
        break;
    }
    default:
        return 2;
    }
    return result ? 1 : 0;
}

// Obj_SetLightDirection: a light's direction (direction=, else heading= and pitch=).
void MeshInstanceModule::aim_light(script::Struct* params)
{
    int index = 0; // (unset when not given)
    params->fetch_int_value(kIndex, &index, 0);
    maths::Vec4 direction = {.x = 0.0F, .y = 0.0F, .z = 1.0F, .w = 0.0F};
    if (params->fetch_vec(kDirection, &direction, 0)) {
        direction.w = 0.0F;
    } else {
        float heading = 0.0F;
        float pitch = 0.0F;
        if (params->fetch_float(kHeading, &heading, 0) && params->fetch_float(kPitch, &pitch, 0)) {
            direction.rotate_about_x(pitch * kRadiansPerDegree);
            direction.rotate_about_y(heading * kRadiansPerDegree);
        }
    }
    set_light_direction(model_lights(mesh_instance_.get()), index, &direction);
}

// CancelRotateDisplay: the display spins cleared (told to the host for the own player).
void MeshInstanceModule::stop_display_spins()
{
    get_clear(core::at(twist_rate_, 0));
    get_clear(core::at(twist_rate_, 1));
    get_clear(core::at(twist_rate_, 2));
    net::Guest* app = nullptr;
    if (net::own_player_client(entity()->ident(), &app)) {
        net::NetMessageInfo message;
        auto object = static_cast<uint8_t>(entity()->ident());
        message.set_content(&object);
        message.set_byte_count(1);
        message.set_ident(online::MessageId::kCancelSpins);
        net::send_to_host(app, &message); // (round QUITNET)
    }
}

// RotateDisplay: a spin of the display about the axes named (told to the host for the own player).
void MeshInstanceModule::spin_display(script::Struct* params)
{
    float duration = 0.0F;
    params->fetch_float(kDuration, &duration, 0);
    if (params->has_bare_flag(kSeconds) || params->has_bare_flag(kSecond)) {
        duration *= kSecondsToMs;
    } else if (params->has_bare_flag(kFrames) || params->has_bare_flag(kFrame)) {
        duration *= kFramesToMs;
    }
    float start = 0.0F;
    params->fetch_float(kStartAngle, &start, 0);
    float end = 0.0F;
    params->fetch_float(kEndAngle, &end, 0);
    int power = 0;
    params->fetch_int_value(kSinePower, &power, 0);
    pivot_ = {.x = 0.0F, .y = kPivotHeight, .z = 0.0F, .w = 1.0F};
    params->fetch_vec(kRotationOffset, &pivot_, 0);
    const bool hold = params->has_bare_flag(kHoldOnLastAngle);
    const bool dont_pause = params->has_bare_flag(kDontPause);
    const uint32_t now = dont_pause ? frame_clock::get_time()
                                    : static_cast<uint32_t>(frame_clock::game_clock_elapsed() + clock_offset());
    uint8_t axes = 0;
    static const std::array<uint32_t, 3> kAxes = {{kX, kY, kZ}};
    for (int axis = 0; axis < 3; ++axis) {
        if (!params->has_bare_flag(core::at(kAxes, axis))) {
            continue;
        }
        append_one(core::at(twist_rate_, axis),
                   {.period = duration, .start = now, .base = start, .range = end - start, .power = power}, hold,
                   dont_pause);
        axes |= static_cast<uint8_t>(1 << axis);
    }
    net::Guest* app = nullptr;
    if (net::own_player_client(entity()->ident(), &app)) {
        net::NetMessageInfo message;
        online::SpinModelMessage sent;
        sent.period = get_truncated(duration);
        sent.start = static_cast<int16_t>(get_truncated(start));
        sent.range = static_cast<int16_t>(get_truncated(static_cast<double>(end) - start));
        sent.power = power;
        sent.object_id = static_cast<uint8_t>(entity()->ident());
        sent.hold = static_cast<uint8_t>(hold);
        sent.axes = axes;
        std::array<uint8_t, online::kSpinModelSize> data{};
        util::ByteWriter writer(data.data(), sizeof(data));
        online::write_spin_model(writer, sent);
        message.set_content(data.data());
        message.set_byte_count(sizeof(data));
        message.set_ident(online::MessageId::kSpinModel);
        net::send_to_host(app, &message); // (round QUITNET)
    }
}

// Obj_SetUVParams: a material pass's texture matrix (scale, rotation, offset).
void MeshInstanceModule::set_uv_params(script::Struct* params)
{
    uint32_t material = 0; // (unset when not given)
    params->read_hash_value(kMaterial, &material, 0);
    int pass = 0; // (unset when not given)
    params->fetch_int_value(kPass, &pass, 0);
    maths::Mat4 uv;
    uv.reset_to_identity();
    float u_scale = 1.0F;
    float v_scale = 1.0F;
    const bool scaled = params->fetch_float(kUScale, &u_scale, 0);
    if (params->fetch_float(kVScale, &v_scale, 0) || scaled) {
        core::at(uv.row, 0).x *= u_scale;
        core::at(uv.row, 1).y *= v_scale;
    }
    float rot = 0.0F;
    if (params->fetch_float(kRot, &rot, 0)) {
        uv.spin_around_z(rot * kRadiansPerDegree);
    }
    float u_off = 0.0F;
    float v_off = 0.0F;
    const bool offset = params->fetch_float(kUOff, &u_off, 0);
    if (params->fetch_float(kVOff, &v_off, 0) || offset) {
        core::at(uv.row, 3).x = u_off;
        core::at(uv.row, 3).y = v_off;
    }
    mesh_instance_->choose_uv_matrix(material, pass, &uv);
}

// Obj_ReplaceTexture: src= by dest= (in=, or every one of array=). Whether one was replaced.
bool MeshInstanceModule::replace_textures(script::Struct* params)
{
    bool result = false;
    script::Array* array = nullptr;
    if (params->fetch_list(kArray, &array, 0)) {
        // Each of the array's structures.
        for (uint32_t i = 0; i < array->extent(); ++i) {
            auto* entry = array->struct_at(i);
            const char* src = nullptr;
            const char* dest = nullptr;
            entry->fetch_text(kSrc, &src, 1);
            entry->fetch_text(kDest, &dest, 1);
            uint32_t in = kAll;
            entry->read_hash_value(kIn, &in, 0);
            if (mesh_instance_.get() && mesh_instance_->swap_texture(in, src, dest)) {
                result = true;
            }
        }
    } else {
        const char* src = nullptr;
        const char* dest = nullptr;
        params->fetch_text(kSrc, &src, 1);
        params->fetch_text(kDest, &dest, 1);
        uint32_t in = kAll;
        params->read_hash_value(kIn, &in, 0);
        if (mesh_instance_.get() && mesh_instance_->swap_texture(in, src, dest)) {
            result = true;
        }
    }
    return result;
}

// Obj_TestModelCollision (a line against a bone) and Obj_GetBoneVolume: the bone's volume.
void MeshInstanceModule::bone_volume(uint32_t name, script::Struct* params, script::Script* script)
{
    if (name == kObjTestModelCollision) {
        uint32_t arg = 0;
        params->read_hash_value(kCollisionArg, &arg, 0);
        script::Struct* line_params = nullptr;
        if (params->read_sub_struct(kLine, &line_params, 0)) {
            maths::Seg line{maths::Vec4{}, maths::Vec4{}};
            line_params->fetch_vec(kStart, &line.start, 1);
            line_params->fetch_vec(kEnd, &line.end, 1);
            const int hit = test_collision(&line, render::BoneLineTest{.bone = arg});
            if (hit != 0) {
                script->args()->put_name_key(checksums::Name{kCollisionResult}, static_cast<uint32_t>(hit));
            }
        }
    }
    // (the line test goes on into the bone's volume)
    uint32_t bone = 0;
    params->read_hash_value(kBone, &bone, 1);
    gfx::Rig* skeleton = skeleton_of(bone_rig_);
    maths::Mat4 matrix;
    get_draw_matrix(&matrix);
    auto volume = mesh_instance_->get_bone_volume(skeleton, &matrix, bone);
    script->args()->push_float(checksums::Name{kBoneVolume}, volume);
}

// Obj_InitModelFromProfile: the model made from the profile structure (its appearance read).
void MeshInstanceModule::init_model_from_profile(script::Struct* params)
{
    if (mesh_instance_) {
        int tex_dict_offset = 0;
        params->fetch_int_value(kTexDictOffset, &tex_dict_offset, 0);
        int via_resource_store = 0;
        params->fetch_int_value(kUseAssetManager, &via_resource_store, 0);
        script::Struct* profile = nullptr;
        params->read_sub_struct(kStruct, &profile, 1);
        if (!profile) {
            // NOT ORIGINAL - the original asserts here and then reads the missing profile through null (a crash): a
            // profile name with no structure of that name loaded is logged and the object gets no model.
            uint32_t profile_name = 0;
            params->read_hash_value(kStruct, &profile_name, 0);
            const uint32_t object = entity() ? entity()->ident() : 0U;
            const char* profile_text = script::look_up_hash_name(profile_name);
            const char* object_text = script::look_up_hash_name(object);
            get_log("model: ERROR - Obj_InitModelFromProfile: no profile structure %s (%08X) for object %s (%08X) - "
                    "no model made",
                    profile_text ? profile_text : "?", profile_name, object_text ? object_text : "?", object);
            return;
        }
        uint32_t build_script = 0;
        params->read_hash_value(kBuildScript, &build_script, 0);
        gfx::ModelLook appearance; // (destroyed at the end of the block)
        appearance.read_in(profile, true);
        set_up_mesh_from_profile(&appearance, via_resource_store != 0, tex_dict_offset, checksums::Name{build_script});
    }
}

// (no address: the tail jump folded at 0x004E3F90 - model_component_nx.h)
void model_nx::set_lights_direction(void* lights, int index, const maths::Vec4* direction)
{
    static_cast<render::ModelLights*>(lights)->put_light_aim(index, direction); // (the original's slot 2)
}

// NOT ORIGINAL (see model_component.h)
void register_added_model_members()
{
    static constexpr std::array<const char*, 1> kAdded = {"Obj_SetGroundOffset"};
    script::publish_method_table(kAdded);
}

} // namespace objects
