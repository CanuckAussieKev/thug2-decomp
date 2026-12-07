// NOT ORIGINAL - received text made safe once: see received_text.h.

#include "wire/received_text.h"

#include <cstring>
#include <string>

#include "base/core/checked_index.h"

namespace wire::received_text {

namespace {

constexpr unsigned char kFirstPrintable = 0x20;
constexpr unsigned char kDelete = 0x7F;

bool decimal_digit(char c) { return c >= '0' && c <= '9'; }
// The game's base-32 digits (text::hex_digit_value: 0-9, a-v, A-V).
bool base32_digit(char c) { return decimal_digit(c) || (c >= 'a' && c <= 'v') || (c >= 'A' && c <= 'V'); }

// The bytes of the valid escape code at `at` (a backslash) within the first `end` bytes of `text`; 0: not one.
std::size_t escape_length(std::span<const char> text, std::size_t at, std::size_t end)
{
    if (at + 1 >= end) {
        return 0;
    }
    const char tag = core::at(text, at + 1);
    switch (tag) {
    case '\\':
    case '_':
    case 'n':
        return 2;
    case 'c':
    case 'C':
        return at + 2 < end && decimal_digit(core::at(text, at + 2)) ? 3 : 0;
    case 'm':
    case 'M':
    case 'b':
    case 'B':
    case 's':
    case 'S':
        return at + 2 < end && base32_digit(core::at(text, at + 2)) ? 3 : 0;
    default:
        return 0;
    }
}

} // namespace

std::size_t normalise(std::span<char> field, Limits limits)
{
    if (field.empty()) {
        return 0;
    }
    std::size_t end = 0;
    while (end < field.size() && core::at(field, end) != '\0') {
        ++end;
    }
    if (end == field.size()) {
        end = field.size() - 1; // (ended inside its field)
    }
    if (limits.max_length != 0 && end > limits.max_length) {
        end = limits.max_length;
    }
    core::at(field, end) = '\0';
    int lines = 1;
    std::size_t word = 0;
    for (std::size_t at = 0; at < end;) {
        char& character = core::at(field, at);
        const auto byte = static_cast<unsigned char>(character);
        if (byte < kFirstPrintable || byte == kDelete) {
            character = ' ';
        }
        if (character == ' ') {
            word = 0;
            ++at;
            continue;
        }
        std::size_t bytes = 1;
        if (character == '\\') {
            bytes = escape_length(field, at, end);
            if (bytes == 0) {
                character = '/'; // (drawn, not read)
                bytes = 1;
            } else if (core::at(field, at + 1) == 'n') {
                if (lines < limits.max_lines) {
                    ++lines;
                } else {
                    character = ' ';
                    core::at(field, at + 1) = ' ';
                }
                word = 0;
                at += 2;
                continue;
            }
        }
        if (limits.max_word != 0 && word + bytes > limits.max_word) {
            character = ' '; // (the word broken here)
            word = 0;
            ++at;
            continue;
        }
        word += bytes;
        at += bytes;
    }
    return end;
}

std::size_t normalise(std::span<uint8_t> field, Limits limits)
{
    // (the same bytes seen as characters)
    return normalise(std::span<char>(reinterpret_cast<char*>(field.data()), field.size()), limits);
}

bool is_normal(const char* text, Limits limits)
{
    std::string copy(text);
    copy.push_back('\0');
    normalise(std::span<char>(copy), limits);
    return std::strcmp(copy.c_str(), text) == 0;
}

} // namespace wire::received_text
