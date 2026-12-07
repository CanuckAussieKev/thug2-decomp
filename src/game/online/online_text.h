#pragma once

#include <array>
#include <cstddef>
#include <cstring>

// The C string calls the online code (profiles, buddies, content vault, stats) makes on GameSpy's answers, and
// strtok's one hidden position shared by every caller (the original's).
namespace online::text_tools {

// strcpy into a field - NOT ORIGINAL: cut at the field's size. The original's copies had no limit, and every one copies
// text a server or another player sent (a buddy's nick, status and messages, the stats and vault lists): a longer one
// ran on over what followed the field.
template <std::size_t N>
char* dup_from(std::array<char, N>& to, const char* from)
{
    static_assert(N > 0);
    const std::size_t length = from ? strnlen(from, N - 1) : 0;
    if (length != 0) {
        std::memcpy(to.data(), from, length);
    }
    to[length] = '\0';
    return to.data();
}

// strtok: the next token of `text` (null: of the text given last) split at any of `delimiters`.
inline char* get_token(char* text, const char* delimiters)
{
    static char* s_position = nullptr;
    return strtok_s(text, delimiters, &s_position);
}

} // namespace online::text_tools
