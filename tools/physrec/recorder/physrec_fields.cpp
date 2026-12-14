#include "physrec_fields.h"

#include <cstdlib>
#include <sstream>

namespace physrec {

namespace {

bool parse_number(const std::string& text, uint32_t* out)
{
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const unsigned long value = std::strtoul(text.c_str(), &end, 0);
    if (end == nullptr || *end != '\0') {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parse_type(const std::string& text, FieldType* type, uint32_t* count)
{
    struct Name {
        const char* text;
        FieldType type;
    };
    static const Name kNames[] = {{"f32", FieldType::kF32}, {"f64", FieldType::kF64},     {"i32", FieldType::kI32},
                                  {"u32", FieldType::kU32}, {"u16", FieldType::kU16},     {"i16", FieldType::kI16},
                                  {"u8", FieldType::kU8},   {"i8", FieldType::kI8},       {"u64", FieldType::kU64},
                                  {"cs", FieldType::kChecksum}, {"vec3", FieldType::kVec3}, {"vec4", FieldType::kVec4},
                                  {"mat3", FieldType::kMat3}, {"flags16", FieldType::kFlags16}};
    for (const Name& name : kNames) {
        if (text == name.text) {
            *type = name.type;
            *count = 0;
            return true;
        }
    }
    if (text.rfind("u8x", 0) == 0) {
        *type = FieldType::kBytes;
        return parse_number(text.substr(3), count) && *count > 0 && *count <= 4096;
    }
    return false;
}

} // namespace

bool parse_fields(const std::string& text, FieldList* out, std::string* error)
{
    std::istringstream lines(text);
    std::string line;
    int number = 0;
    auto fail = [&](const char* why) {
        *error = "line " + std::to_string(number) + ": " + why + " - " + line;
        return false;
    };
    while (std::getline(lines, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == '#') {
            continue;
        }
        std::istringstream words(line);
        std::string word;
        words >> word;
        if (word == "base") {
            // base <name> = <from> + <offset> *   |   base <name> = <address> *
            std::string name;
            std::string eq;
            std::string from;
            words >> name >> eq >> from;
            if (name.empty() || eq != "=" || from.empty()) {
                return fail("a base is: base <name> = <base> + <offset> *");
            }
            Base base{.name = name};
            std::string next;
            words >> next;
            if (next == "+") {
                std::string offset;
                words >> offset >> next;
                base.from = from;
                if (!parse_number(offset, &base.offset)) {
                    return fail("the offset isn't a number");
                }
            } else if (!parse_number(from, &base.offset)) {
                return fail("the address isn't a number");
            }
            if (next != "*") {
                return fail("a base ends with * (the pointer read there)");
            }
            out->bases.push_back(base);
        } else if (word == "dump") {
            Dump dump;
            std::string offset;
            std::string bytes;
            words >> dump.name >> dump.base >> offset >> bytes;
            if (!parse_number(offset, &dump.offset) || !parse_number(bytes, &dump.bytes) || dump.bytes == 0 ||
                dump.bytes > 0x100000) {
                return fail("a dump is: dump <name> <base> <offset> <bytes>");
            }
            out->dumps.push_back(dump);
        } else {
            Field field{.name = word};
            std::string offset;
            std::string type;
            words >> field.base >> offset >> type;
            if (!parse_number(offset, &field.offset)) {
                return fail("the offset isn't a number");
            }
            if (!parse_type(type, &field.type, &field.count)) {
                return fail("unknown type");
            }
            std::getline(words, field.source);
            const size_t start = field.source.find_first_not_of(" \t");
            field.source = start == std::string::npos ? "" : field.source.substr(start);
            out->fields.push_back(field);
        }
    }
    return true;
}

std::vector<std::string> columns_of(const Field& field)
{
    switch (field.type) {
    case FieldType::kVec3:
        return {field.name + ".x", field.name + ".y", field.name + ".z"};
    case FieldType::kVec4:
        return {field.name + ".x", field.name + ".y", field.name + ".z", field.name + ".w"};
    case FieldType::kMat3: {
        std::vector<std::string> names;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                names.push_back(field.name + "." + std::to_string(row) + "." + std::to_string(col));
            }
        }
        return names;
    }
    default:
        return {field.name};
    }
}

} // namespace physrec
