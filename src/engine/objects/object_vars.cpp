// NOT ORIGINAL (round NODROP) - object variables: THPS3's / THPS4's Obj_Var... member functions on every object
// (object_vars.h).

#include "engine/objects/object_vars.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/script_errors.h"
#include "platform/run_log.h"

namespace objects::object_vars {

namespace {

// The member functions (THPS4 0x00424690 tests these checksums; the names are its scripts').
constexpr uint32_t kVarSet = 0x7BF06083;   // Obj_VarSet Var= value=: the variable set
constexpr uint32_t kVarGet = 0x60DF6B2F;   // Obj_VarGet Var= name=: the variable into the script's parameters
constexpr uint32_t kVarInc = 0x0A661A29;   // Obj_VarInc Var=: + 1
constexpr uint32_t kVarDec = 0xE14A50B1;   // Obj_VarDec Var=: - 1
constexpr uint32_t kVarNeg = 0xEBB0117E;   // Obj_VarNeg Var=: negated
constexpr uint32_t kVarAdd = 0x60FE36B8;   // Obj_VarAdd Var= value=: + value
constexpr uint32_t kVarEQ = 0x47094C14;    // Obj_VarEQ Var= value=: variable == value
constexpr uint32_t kVarGT = 0x0555DA19;    // Obj_VarGT Var= value=: variable > value
constexpr uint32_t kVarLT = 0xE6A103D2;    // Obj_VarLT Var= value=: variable < value
constexpr uint32_t kVarGE = 0x6FE5FAEB;     // Obj_VarGE Var= value=: variable >= value
constexpr uint32_t kVarLE = 0x8C112320;     // Obj_VarLE Var= value=: variable <= value
constexpr uint32_t kVarNE = 0xBE2741A2;     // Obj_VarNE Var= value=: variable != value
constexpr uint32_t kVarSub = 0xC5E6C783;    // Obj_VarSub Var= value=: - value
constexpr uint32_t kVarAnd = 0x9A11DE32;    // Obj_VarAND Var= value=: a bit of value set in the variable
constexpr uint32_t kVarPrint = 0x6F9A07F9;  // Obj_VarPrint Var=: the variable in the log (THPS4: its debug output)
constexpr uint32_t kVarPrintf = 0x60DF14D2; // Obj_VarPrintf: the same

constexpr std::array<const char*, 16> kNames = {
    "Obj_VarSet", "Obj_VarGet", "Obj_VarInc", "Obj_VarDec", "Obj_VarNeg", "Obj_VarAdd", "Obj_VarEQ",    "Obj_VarGT",
    "Obj_VarLT",  "Obj_VarGE",  "Obj_VarLE",  "Obj_VarNE",  "Obj_VarSub", "Obj_VarAND", "Obj_VarPrint", "Obj_VarPrintf"};

constexpr uint32_t kVar = 0x922F78F9;   // Var
constexpr uint32_t kValue = 0xE288A7CB; // value
constexpr uint32_t kName = 0xA1DC81F9;  // name

using Vars = std::array<int, kCount>;

std::unordered_map<const Entity*, Vars>& all_vars()
{
    static std::unordered_map<const Entity*, Vars> vars;
    return vars;
}

bool is_member(uint32_t name)
{
    switch (name) {
    case kVarSet:
    case kVarGet:
    case kVarInc:
    case kVarDec:
    case kVarNeg:
    case kVarAdd:
    case kVarEQ:
    case kVarGT:
    case kVarLT:
    case kVarGE:
    case kVarLE:
    case kVarNE:
    case kVarSub:
    case kVarAnd:
    case kVarPrint:
    case kVarPrintf:
        return true;
    default:
        return false;
    }
}

} // namespace

int run_member(Entity* object, uint32_t name, script::Struct* params, script::Script* script)
{
    if (!is_member(name)) {
        return 2;
    }
    int index = 0; // (THPS4: Var= defaults to 0)
    params->fetch_int_value(kVar, &index, 0);
    if (index < 0 || index >= kCount) {
        script::report_script_error(script != nullptr ? script->script_title() : 0U, name,
                                    script::name_text(name) + " on " + script::name_text(object->ident()) +
                                        ": object variable " + std::to_string(index) + " out of range (0 to " +
                                        std::to_string(kCount - 1) + ")");
        return 0;
    }
    int& var = all_vars()[object][static_cast<size_t>(index)];
    int value = 0;
    params->fetch_int_value(kValue, &value, 0);
    switch (name) {
    case kVarSet:
        var = value;
        return 1;
    case kVarGet: {
        uint32_t into = 0;
        params->read_hash_value(kName, &into, 0);
        if (script != nullptr) {
            script->args()->put_int(checksums::Name{into}, var);
        }
        return 1;
    }
    case kVarInc:
        ++var;
        return 1;
    case kVarDec:
        --var;
        return 1;
    case kVarNeg:
        var = -var;
        return 1;
    case kVarAdd:
        var += value;
        return 1;
    case kVarEQ:
        return var == value ? 1 : 0;
    case kVarGT:
        return var > value ? 1 : 0;
    case kVarLT:
        return var < value ? 1 : 0;
    case kVarGE:
        return var >= value ? 1 : 0;
    case kVarLE:
        return var <= value ? 1 : 0;
    case kVarNE:
        return var != value ? 1 : 0;
    case kVarSub:
        var -= value;
        return 1;
    case kVarAnd:
        return (var & value) != 0 ? 1 : 0;
    default: // kVarPrint, kVarPrintf
        get_log("object %s: variable %d = %d", script::name_text(object->ident()).c_str(), index, var);
        return 1;
    }
}

void forget(const Entity* object) { all_vars().erase(object); }

void register_script_functions() { script::publish_method_table(kNames); }

} // namespace objects::object_vars
