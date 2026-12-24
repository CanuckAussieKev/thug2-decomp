#include "base/core/str.h"

#include <cstdio>
#include <cstring>
#include <array>
#include <span>
#include <string_view>

#include "base/core/checked_index.h"
#include "base/core/cursor.h"
#include "base/core/format.h"
#include "base/core/language.h"

namespace text {

bool is_utf8(std::string_view text)
{
    constexpr unsigned kLeadTwoMin = 0xC2;    // (0xC0 / 0xC1 would be overlong)
    constexpr unsigned kLeadFour = 0xF0;
    constexpr unsigned kLeadFourMax = 0xF4;   // (past it: beyond U+10FFFF)
    constexpr unsigned kSurrogateLead = 0xED; // (ED A0..BF: the surrogates)
    constexpr unsigned kSurrogateSecond = 0xA0;
    constexpr unsigned kOverlongThree = 0xA0; // (E0 80..9F: overlong)
    constexpr unsigned kOverlongFour = 0x90;  // (F0 80..8F: overlong)
    constexpr unsigned kPastLastFour = 0x90;  // (F4 90..: past U+10FFFF)
    std::size_t at = 0;
    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(core::at(text, at));
        if (lead < kUtf8OneByteLimit) {
            ++at;
            continue;
        }
        std::size_t extra = 0;
        if (lead >= kLeadTwoMin && lead < static_cast<unsigned>(kUtf8LeadThree)) {
            extra = 1;
        } else if (lead >= static_cast<unsigned>(kUtf8LeadThree) && lead < kLeadFour) {
            extra = 2;
        } else if (lead >= kLeadFour && lead <= kLeadFourMax) {
            extra = 3;
        } else {
            return false;
        }
        if (extra >= text.size() - at) {
            return false; // (cut short)
        }
        for (std::size_t i = 1; i <= extra; ++i) {
            if ((static_cast<unsigned char>(core::at(text, at + i)) & static_cast<unsigned>(kUtf8ContinuationMask)) !=
                static_cast<unsigned>(kUtf8Continuation)) {
                return false;
            }
        }
        const auto second = static_cast<unsigned char>(core::at(text, at + 1));
        if ((lead == static_cast<unsigned>(kUtf8LeadThree) && second < kOverlongThree) ||
            (lead == kSurrogateLead && second >= kSurrogateSecond) || (lead == kLeadFour && second < kOverlongFour) ||
            (lead == kLeadFourMax && second >= kPastLastFour)) {
            return false;
        }
        at += extra + 1;
    }
    return true;
}
namespace {
constexpr size_t kSeparatedNumberSize = 16;
constexpr size_t kDigitsSize = 32;
constexpr int kLetterDigitOffset = 10;    // 'a' is the digit ten
} // namespace

// 0x00402080
void to_lower_text(char* string)
{
    for (char& character : std::span<char>(string, std::strlen(string))) {
        if (character >= 'A' && character <= 'Z') {
            character += 'a' - 'A';
        }
    }
}

// 0x004020B0
void to_capitals(char* string)
{
    for (char& character : std::span<char>(string, std::strlen(string))) {
        if (character >= 'a' && character <= 'z') {
            character -= 'a' - 'A';
        }
    }
}

namespace {

char get_lower(char character) { return (character >= 'A' && character <= 'Z') ? static_cast<char>(character + ('a' - 'A')) : character; }

} // namespace

// 0x00401FF0
const char* find_caseless(CaselessSearch search)
{
    const auto* const haystack = search.haystack;
    const auto* const needle = search.needle;
    if (*needle == '\0') {
        return nullptr;
    }
    const std::string_view hay(haystack);
    const std::string_view wanted(needle);
    const char first = get_lower(*needle);
    for (std::size_t at = 0; at < hay.size(); ++at) {
        if (get_lower(core::at(hay, at)) != first) {
            continue;
        }
        std::size_t matched = 1;
        // (the haystack's terminator ends a partial match, as it differs from the needle's next character)
        while (matched < wanted.size() && at + matched < hay.size() &&
               get_lower(core::at(wanted, matched)) == get_lower(core::at(hay, at + matched))) {
            ++matched;
        }
        if (matched == wanted.size()) {
            return hay.substr(at).data();
        }
    }
    return nullptr;
}

namespace {
std::array<char, kSeparatedNumberSize>& separated_number()
{
    static std::array<char, kSeparatedNumberSize> separated_number{};
    return separated_number;
}
} // namespace

// 0x00402200
const char* format_with_separators(int value, InLanguage in)
{
    core::Cursor<char> out{std::span<char>(separated_number())}; // shared with the original code
    if (value < 0) {
        *out++ = '-';
        value = static_cast<int>(0U - static_cast<unsigned>(value)); // INT_MIN stays negative, as in the original
    }

    std::array<char, kDigitsSize> digits{};
    text::format_to(digits, "%d", value);

    char separator = 0;
    switch (in.language) { // the game's language setting, from the caller
    case core::kLanguageFrench:
        separator = ' ';
        break;
    case core::kLanguageSpanish:
    case core::kLanguageGerman:
    case core::kLanguageItalian:
        separator = '.';
        break;
    default:
        separator = ',';
        break;
    }

    const std::string_view shown(digits.data());
    int remaining = static_cast<int>(shown.size());
    for (const char digit : shown) {
        *out++ = digit;
        if (--remaining == 0) {
            break;
        }
        if (remaining % 3 == 0) {
            *out++ = separator;
        }
    }
    *out = '\0';
    return separated_number().data();
}

// 0x00402120
int compare_caseless(const char* a, const char* b)
{
    const std::string_view left(a);
    const std::string_view right(b);
    for (std::size_t i = 0;; ++i) {
        // (both texts end at their terminators: equal there, or the first to end is the lesser)
        const char ca = i < left.size() ? get_lower(core::at(left, i)) : '\0';
        const char cb = i < right.size() ? get_lower(core::at(right, i)) : '\0';
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        if (ca == '\0') {
            return 0;
        }
    }
}

// 0x004020E0
int hex_digit_value(char digit)
{
    const char character = digit;
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'v') {
        return character - 'a' + kLetterDigitOffset;
    }
    if (character >= 'A' && character <= 'V') {
        return character - 'A' + kLetterDigitOffset;
    }
    return 0;
}

// 0x00402170
// NOT ORIGINAL: bounded by `word` - the original copied the word with no limit into a 100-byte stack buffer, so a
// longer word in any text (another player's chat or console line) ran over the stack. A word that would not fit is
// split: the part that fits is returned as a word (0) without its space, and the next call goes on from there. Two
// bytes are always left spare (one caller adds a space and a terminator after a word that ends the text). A lone
// backslash at the end of the text is dropped (the original copied it and the terminator and read on past the text).
int next_word(std::span<char> word, core::CStringCursor& cursor)
{
    Expects(word.size() >= kWordSpare + 2);
    const std::size_t room = word.size() - kWordSpare; // the most bytes a word takes, its space included
    std::size_t length = 0;
    const auto fits = [&](std::size_t bytes) { return length + bytes <= room; };
    const auto split = [&] {
        core::at(word, length) = '\0';
        return 0;
    };
    for (;;) {
        const char character = *cursor;
        if (character == '\0') {
            core::at(word, length) = '\0';
            return 2;
        }
        if (character == ' ') {
            break;
        }
        if (character == '\\') {
            const char escaped = cursor[1];
            if (escaped == '\0') {
                ++cursor;
                core::at(word, length) = '\0';
                return 2;
            }
            if (escaped == 'n') {
                cursor += 2;
                core::at(word, length) = '\0';
                return 1;
            }
            const std::size_t bytes = escaped == '_' ? 1 : 2;
            if (!fits(bytes)) {
                return split();
            }
            cursor += 2;
            if (escaped == '_') {
                core::at(word, length++) = ' ';
            } else {
                core::at(word, length++) = '\\';
                core::at(word, length++) = escaped;
            }
        } else {
            if (!fits(1)) {
                return split();
            }
            core::at(word, length++) = character;
            ++cursor;
        }
    }
    // The terminating space is kept as part of the word.
    if (!fits(1)) {
        return split();
    }
    core::at(word, length++) = *cursor;
    ++cursor;
    core::at(word, length) = '\0';
    return 0;
}

} // namespace text
