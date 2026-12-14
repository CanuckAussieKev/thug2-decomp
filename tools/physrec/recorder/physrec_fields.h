#pragma once

// The physrec recorder's field list (tools/physrec/recorder/thps3.fields, thps4.fields): which of a game's values each
// recorded frame holds, read from the game's memory by base + offset. Plain C++ (no Windows): the test reads it too.

#include <cstdint>
#include <string>
#include <vector>

namespace physrec {

enum class FieldType : uint8_t {
    kF32,
    kF64,
    kI32,
    kU32,
    kU16,
    kI16,
    kU8,
    kI8,
    kU64,
    kChecksum,
    kVec3,
    kVec4,
    kMat3,
    kFlags16,
    kBytes
};

// A base: a pointer the hook gives (skater, payload, global = 0) or one read from another base + offset.
struct Base {
    std::string name;
    std::string from; // the base read from ("" for a fixed address)
    uint32_t offset = 0;
};

struct Field {
    std::string name;
    std::string base;
    uint32_t offset = 0;
    FieldType type = FieldType::kF32;
    uint32_t count = 0; // kBytes: how many
    std::string source;
};

struct Dump {
    std::string name;
    std::string base;
    uint32_t offset = 0;
    uint32_t bytes = 0;
};

struct FieldList {
    std::vector<Base> bases;
    std::vector<Field> fields;
    std::vector<Dump> dumps;
};

// The list from the file's text; `error` names the first bad line (and the list is what came before it).
bool parse_fields(const std::string& text, FieldList* out, std::string* error);
// The columns a field writes (vec3: name.x name.y name.z; mat3: name.0.0 ... name.2.2).
std::vector<std::string> columns_of(const Field& field);

} // namespace physrec
