// NOT ORIGINAL (round T4GOALS3) - THPS4's exceptions kept on the object (object_exceptions.h).

#include "engine/objects/object_exceptions.h"

#include <array>
#include <cstdint>

#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"

namespace objects::object_exceptions {

namespace {

constexpr uint32_t kSet = 0xD44AB774;      // Obj_SetObjectException
constexpr uint32_t kClear = 0x5F1AC3A1;    // Obj_ClearObjectException
constexpr uint32_t kClearAll = 0x6882A93B; // Obj_ClearObjectExceptions

constexpr std::array<const char*, 3> kNames = {"Obj_SetObjectException", "Obj_ClearObjectException",
                                               "Obj_ClearObjectExceptions"};

constexpr uint32_t kEx = 0xF8728BEC;           // Ex
constexpr uint32_t kScr = 0xA6D2D890;          // Scr
constexpr uint32_t kParams = 0x7031F10C;       // params
constexpr uint32_t kDefaultGroup = 0x1CA1FF20; // default

} // namespace

int run_member(Entity* object, uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    if (name != kSet && name != kClear && name != kClearAll) {
        return 2;
    }
    if (name == kSet) {
        uint32_t event_type = 0;
        params->read_hash_value(kEx, &event_type, 1);
        uint32_t handler = 0;
        params->read_hash_value(kScr, &handler, 1);
        script::Struct* handler_params = nullptr;
        params->read_sub_struct(kParams, &handler_params, 0);
        object->create_script_if_needed();
        script::host().set_event_handler(object->own_script(), event_type, handler, kDefaultGroup, true, handler_params);
        return 1;
    }
    script::Script* own = object->own_script();
    if (own == nullptr) {
        return 1; // (no script: no handlers to clear)
    }
    if (name == kClear) {
        uint32_t event_type = 0;
        params->read_hash_value(0U, &event_type, 1);
        script::host().clear_event_handler(own, event_type);
    } else {
        script::host().clear_event_handler_group(own, kDefaultGroup);
    }
    own->set_on_exception_script(0U);
    return 1;
}

void register_script_functions() { script::publish_method_table(kNames); }

} // namespace objects::object_exceptions
