#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "engine/script/param_struct.h"

// NOT ORIGINAL - the shape a script structure another game sent must have before a C++ reader walks it (round
// FIX-TEXT, RT-A-01). The game's readers of such structures (the created goals, 0x87) fetch fields by name and use
// what they get: an array's elements as structures, a count as the size of a fixed table, a text copied into a field.
// The network's structure decoder (struct_buffer.cpp) makes only values the game's writer writes, but any of them, in
// any field - so each received structure is checked against a schema, a table of the fields its reader uses: the kind
// each must be, how many elements / characters at most, an integer's range, and the shape of its structures. A field
// the schema doesn't list is ignored by the reader and not checked. A structure that doesn't conform isn't read at
// all.
//
// Besides the listed fields, a received structure may not lean on the game's own data: an unnamed name that names a
// global structure would be searched by every lookup (an "include") and a named name standing for a global value
// would be read as that value - both refused, in every structure and array the schema walks.
namespace script::schema {

struct Shape;

struct Field {
    uint32_t name = 0;
    QbValueKind kind = QbValueKind::kNone; // kString for a text; an integer field takes an integer only, a float
                                           // field an integer or a float (as the getters read them)
    uint32_t most = 0;                     // a text's characters, an array's elements (0: no limit)
    QbValueKind element = QbValueKind::kNone; // an array's element kind (kNone: any kind but pointers)
    const Shape* shape = nullptr;             // a structure's / structure elements' shape (null: any, checked for
                                              // includes only)
    int32_t lo = 0;                           // an integer's range when lo < hi, also each element of an integer array
    int32_t hi = 0;
};

struct Shape {
    std::span<const Field> fields;
};

// Why a structure doesn't conform (for the log), or null.
struct Refusal {
    const char* why = nullptr;
    uint32_t name = 0; // the field concerned
};

// Whether `structure` (null: no) is what `shape` says.
Refusal check(Struct* structure, const Shape& shape);

} // namespace script::schema
