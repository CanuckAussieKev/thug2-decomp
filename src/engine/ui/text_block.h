#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>

#include "engine/ui/screen_element.h"

namespace frontend {

struct SmearEffect;

// TextBlockElement (vtable 0x0064A264, 0x1C4 bytes): text wrapped into lines that fit the element's width, each
// line a text element child. Its blur, shadow and colour overrides are passed on to the lines. NOT ORIGINAL: the lines
// are the text elements it made (LabelWidget::block_line); another element a script parents to it is a child, not a
// line - the original took every child for a line.
class ParagraphWidget final : public UiWidget {
public:
    ParagraphWidget(const ParagraphWidget&) = delete;
    ParagraphWidget& operator=(const ParagraphWidget&) = delete;
    // 0x004B0810: no font, internal_scale and line_spacing 1, shadow colour black at
    // half alpha, no blur, no lines; type TextBlockElement.
    ParagraphWidget();
    // 0x004B08B0 (0x004B0B30 the deleting one): the blur freed, then UiWidget's.
    ~ParagraphWidget() override;
    // 0x004B1B60 (slot 1): UiWidget's, then internal_scale, line_spacing, font, internal_just,
    // allow_expansion, text (a string or an array of them), blur_effect / no_blur_effect, blur_rgba, shadow_offs,
    // Shadow / no_shadow, shadow_rgba, the encoded colour overrides; then the lines take them.
    void change_traits(script::Struct* params) override;
    // 0x004B0B60 (slot 9): with the blur, the block's update, the blur's settings and each line's blur aimed at
    // the block's middle; then UiWidget's.
    void blend_towards(script::Struct* params) override;
    // 0x004B1EC0 (slot 10): after a change, the lines placed one under another (internal_just), in its colour;
    // then they take the block's settings.
    void tick_frame() override;

    // 0x004AF6C0: the font (by checksum) and how many lines fit the height.
    void change_typeface(uint32_t font);
    // 0x004AF720: `text`'s words added to the lines, a new line when a word doesn't fit the width (or after a
    // line end, or at 0x60 characters); the lines wrap round at the most that fit. NOT ORIGINAL (round T3TUT2): with
    // soft_line_ends (a bare flag of change_traits) a line ends only at a line end once it has run past the width.
    void add_words(const char* text);
    // 0x004B0CD0: the lines made again from `texts` (run together): the old line elements destroyed, a text
    // element per line (the last ones that fit; with allow_expansion the block grows to fit them all).
    void change_caption(std::span<const char* const> texts);
    // 0x004B11C0: the lines' text, joined with spaces, into `out` (false if it doesn't fit `size`).
    bool fetch_caption(char* out, int size);
    // 0x004B1390: the length of that text.
    int fetch_magnitude();
    // 0x004B14A0: the last character taken off (an escaped backslash both); false if there's no text.
    bool backspace();
    // 0x004B16D0: `text` added at the end; with `enforce_max_width` (unless it is a space) or `last_line`, refused
    // when the last word is wider than the block.
    bool join_onto(const char* text, bool enforce_max_width, bool last_line);
    // 0x004B1540: each line takes the block's blur, shadow (offset, colour) and encoded colour override.
    void update_lines();

private:
    uint32_t font_name_{0};               // +0x178
    char** lines_{};                      // +0x17C (while the lines are made: 30 of 0x60 characters)
    int num_lines_{};                     // +0x180 lines made
    int line_{};                          // +0x184 the line being filled
    int line_length_{};                   // +0x188
    float line_width_{};                  // +0x18C
    int line_capacity_{};                 // +0x190 how many fit
    float inner_align_h_{}, inner_align_v_{}; // +0x194
    float internal_scale_{1.0F};              // +0x19C
    float line_spacing_{1.0F};                // +0x1A0
    float lines_height_{0.0F};                // +0x1A4 the lines' height in all
    int rows_filled_{0};                      // +0x1A8 line elements
    SmearEffect* blur_{nullptr};              // +0x1AC
    bool shadow_{};                       // +0x1B0
    bool may_grow_{false};                // +0x1B1
    float shadow_x_{}, shadow_y_{};       // +0x1B4
    std::array<uint8_t, 4> shadow_rgba_{};            // +0x1BC
    bool override_rgba_{false};           // +0x1C0
    bool remembered_override_{false};     // +0x1C1
    bool override_alpha_{};               // +0x1C2
    bool plain_shadow_{false};            // NOT ORIGINAL (round FONT2): plain_shadow, given to the lines (text_element.h)
    // NOT ORIGINAL (round T3TUT2): soft_line_ends - a line ends only at a line end, once it has run past the width
    // (THPS3's text box: add_words); the two conditions met so far on the line being filled
    bool soft_line_ends_{false};
    bool soft_overflow_{false};
    bool soft_mark_{false};
    // NOT ORIGINAL (round T3CEND2) - which line buffers begin after a line end ("\n": next_word's 1), bit by buffer
    // (kLineBuffers of them): given to the lines made (LabelWidget::after_line_end), so a reader of the block's words
    // (the new front end's dialogs and notices) can tell a line end from a wrap. The original kept only the lines.
    uint32_t line_end_marks_{0};
};

} // namespace frontend
