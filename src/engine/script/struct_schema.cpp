// NOT ORIGINAL - received structures checked against a schema: see struct_schema.h.

#include "engine/script/struct_schema.h"

#include <cstring>

#include "engine/script/cell.h"

namespace script::schema {

namespace {

constexpr int kMostDepth = 64; // (the decoder makes at most 32 levels)

const Field* field_named(const Shape* shape, uint32_t name)
{
    if (!shape || name == 0) {
        return nullptr;
    }
    for (const Field& field : shape->fields) {
        if (field.name == name) {
            return &field;
        }
    }
    return nullptr;
}

bool kind_fits(QbValueKind wanted, QbValueKind got)
{
    return got == wanted || (wanted == QbValueKind::kFloat && got == QbValueKind::kInteger) ||
           (wanted == QbValueKind::kString && got == QbValueKind::kInlineText);
}

bool in_range(const Field& field, int32_t value) { return field.lo >= field.hi || (value >= field.lo && value <= field.hi); }

Refusal check_struct(Struct* structure, const Shape* shape, int depth);

Refusal check_array(Array* array, const Field* field, uint32_t name, int depth)
{
    if (!array) {
        return {.why = "a missing array", .name = name};
    }
    const uint32_t count = array->extent();
    if (field && field->most != 0 && count > field->most) {
        return {.why = "too many elements", .name = name};
    }
    if (count == 0) {
        return {};
    }
    const QbValueKind kind = array->kind_tag();
    if (field && field->element != QbValueKind::kNone && !kind_fits(field->element, kind)) {
        return {.why = "elements of the wrong kind", .name = name};
    }
    for (uint32_t i = 0; i < count; ++i) {
        switch (kind) {
        case QbValueKind::kInteger:
            if (field && !in_range(*field, static_cast<int32_t>(array->fetch_part(i)))) {
                return {.why = "an element out of range", .name = name};
            }
            break;
        case QbValueKind::kString:
        case QbValueKind::kInlineText:
            if (field && field->most != 0 && std::strlen(array->fetch_text(i)) > field->most) {
                return {.why = "an element text too long", .name = name};
            }
            break;
        case QbValueKind::kStruct:
            if (const Refusal refused = check_struct(array->struct_at(i), field ? field->shape : nullptr, depth + 1);
                refused.why) {
                return refused;
            }
            break;
        case QbValueKind::kArray:
            if (const Refusal refused = check_array(array->array_at(i), nullptr, name, depth + 1); refused.why) {
                return refused;
            }
            break;
        default:
            break;
        }
    }
    return {};
}

Refusal check_struct(Struct* structure, const Shape* shape, int depth)
{
    if (!structure) {
        return {.why = "a missing structure", .name = 0};
    }
    if (depth > kMostDepth) {
        return {.why = "nested too deep", .name = 0};
    }
    for (Component* component = structure->step_to_entry(nullptr); component;
         component = structure->step_to_entry(component)) {
        const QbValueKind kind = value_kind(*component);
        const uint32_t name = component->name;
        if (kind == QbValueKind::kName && name == 0) {
            // (a flag; or an include, when it names a global structure)
            const SymbolTableEntry* symbol = resolve_symbol(component->value.word());
            if (symbol && symbol->type() == QbValueKind::kStruct) {
                return {.why = "includes a global structure", .name = component->value.word()};
            }
            continue;
        }
        const Field* field = field_named(shape, name);
        if (field && !kind_fits(field->kind, kind)) {
            return {.why = "a field of the wrong kind", .name = name};
        }
        switch (kind) {
        case QbValueKind::kInteger:
            if (field && !in_range(*field, component->value.integer())) {
                return {.why = "a value out of range", .name = name};
            }
            break;
        case QbValueKind::kString:
        case QbValueKind::kInlineText:
            if (field && field->most != 0 && std::strlen(component->value.text()) > field->most) {
                return {.why = "a text too long", .name = name};
            }
            break;
        case QbValueKind::kStruct:
            if (const Refusal refused = check_struct(component->value.structure(), field ? field->shape : nullptr,
                                                     depth + 1);
                refused.why) {
                return refused;
            }
            break;
        case QbValueKind::kArray:
            if (const Refusal refused = check_array(component->value.array(), field, name, depth + 1); refused.why) {
                return refused;
            }
            break;
        default:
            break;
        }
    }
    return {};
}

} // namespace

Refusal check(Struct* structure, const Shape& shape) { return check_struct(structure, &shape, 0); }

} // namespace script::schema
