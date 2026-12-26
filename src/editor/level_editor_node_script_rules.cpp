// NOT ORIGINAL - the level editor's script on a node's TriggerScript, its pure parts. See
// level_editor_node_script_rules.h.
#include "editor/level_editor_node_script_rules.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/format.h"

namespace frontend::level_editor::node_scripts {

namespace {

// The .qb format's bytes these scripts use (engine/script/qb.h's QbToken - the rules don't include the engine).
constexpr uint8_t kNewLine = 0x01;
constexpr uint8_t kName = 0x16;
constexpr uint8_t kScriptStart = 0x23;
constexpr uint8_t kScriptEnd = 0x24;
constexpr uint8_t kChecksumName = 0x2B;
constexpr uint8_t kAllArguments = 0x2C;
constexpr int kBitsPerByte = 8;
constexpr std::size_t kScriptNameSize = 32; // "ed_node_" and eight digits

void put4(std::vector<uint8_t>* out, uint32_t value)
{
    for (int i = 0; i < 4; ++i) {
        out->push_back(static_cast<uint8_t>(value >> (kBitsPerByte * i)));
    }
}

void put_name(std::vector<uint8_t>* out, uint32_t checksum)
{
    out->push_back(kName);
    put4(out, checksum);
}

} // namespace

std::string script_name(uint32_t node)
{
    std::array<char, kScriptNameSize> text{};
    text::format_to(text, "ed_node_%08X", node);
    return text.data();
}

std::vector<uint8_t> body(uint32_t original, const Parts& parts)
{
    std::vector<uint8_t> out;
    if (original != 0U) {
        put_name(&out, original);
        out.push_back(kAllArguments);
        out.push_back(kNewLine);
    }
    for (const std::vector<uint8_t>& part : parts) {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

std::vector<uint8_t> qb_file(const std::vector<Script>& scripts)
{
    std::vector<uint8_t> out;
    for (const Script& script : scripts) {
        out.push_back(kScriptStart);
        put_name(&out, checksums::hash_from_text(script_name(script.node).c_str()));
        out.push_back(kNewLine);
        const std::vector<uint8_t> made = body(script.original, script.parts);
        out.insert(out.end(), made.begin(), made.end());
        out.push_back(kScriptEnd);
        out.push_back(kNewLine);
    }
    for (const Script& script : scripts) {
        const std::string name = script_name(script.node);
        out.push_back(kChecksumName);
        put4(&out, checksums::hash_from_text(name.c_str()));
        out.insert(out.end(), name.begin(), name.end());
        out.push_back(0x00);
    }
    out.push_back(0x00);
    return out;
}

bool any_part(const Parts& parts)
{
    return std::ranges::any_of(parts, [](const std::vector<uint8_t>& part) { return !part.empty(); });
}

} // namespace frontend::level_editor::node_scripts
