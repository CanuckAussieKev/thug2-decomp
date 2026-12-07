#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// NOT ORIGINAL - text another game sent us (or that we pass on to another game), made safe once, where it arrives:
// chat and lobby chat, player / server / team / goal names, console and panel messages, THUGPRO's texts. Every such
// text is shown through the game's text widgets and font code, which read escape codes ("\c3" a colour, "\m1" a
// button...) and cut words and lines into buffers of a fixed size - the original's (and THUG2's and THUGPRO's) with no
// bound: a text ending in "\m" wrote past its buffer, a word of 100+ characters ran over the stack, 31 line breaks
// past the line table (round RT-A, findings A-02 / A-03 / A-04; D-1 for what we relay).
//
// The rule, in place and never longer than the text was (so a message can be made safe where it lies, for a THUG2 or
// THUGPRO receiver too):
//   - the text ends inside its field (the field's last byte becomes the end when there's none before it), and at
//     `max_length` characters;
//   - control bytes (below 0x20, 0x7F) become spaces;
//   - escape codes are kept only when whole and valid: "\\", "\_", "\n" (a line break, while lines are left), "\c"
//     + a digit, "\m" / "\b" / "\s" + a base-32 digit (either case of the letter). Anything else that starts with a
//     backslash - an unknown code, one cut short, a backslash ending the text - has its backslash turned into '/',
//     so it is drawn, not read;
//   - a word (between spaces / line breaks) longer than `max_word` bytes is broken with a space;
//   - at most `max_lines` lines: further line breaks become two spaces.
// A text without escape codes, control bytes or over-long words - what a player types - is left exactly as it was.
namespace wire::received_text {

struct Limits {
    std::size_t max_length = 0; // the most characters (0: the field's room)
    int max_lines = 1;          // 1: no line breaks
    std::size_t max_word = 0;   // 0: no limit
};

// The longest word any received text keeps (the text widgets' word buffer is 100 bytes and a line 96 - THUG2's,
// THUGPRO's and ours - so a word of this length is safe in all three).
constexpr std::size_t kMaxWord = 64;
// A received line of chat or a console message: at most this many lines (a console text block makes 30).
constexpr int kMaxMessageLines = 8;

// Names (players, servers, teams, goals' texts shown in one line): one line.
constexpr Limits kName{.max_length = 0, .max_lines = 1, .max_word = kMaxWord};
// Chat, lobby chat, console and panel messages.
constexpr Limits kMessage{.max_length = 0, .max_lines = kMaxMessageLines, .max_word = kMaxWord};

// The text in `field` (up to its first NUL, or the whole field) made safe in place by `limits`, and ended (a NUL at
// or before the field's last byte; the bytes after it are left as they were). Returns its new length. An empty field
// is left alone (0).
std::size_t normalise(std::span<char> field, Limits limits);
// The same for a message's bytes.
std::size_t normalise(std::span<uint8_t> field, Limits limits);

// Whether `text` (terminated) is already what normalise makes of it.
bool is_normal(const char* text, Limits limits);

} // namespace wire::received_text
