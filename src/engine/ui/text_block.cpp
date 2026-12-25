// The text block element: see text_block.h.

#include "engine/ui/text_block.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <array>
#include <span>
#include <string>

#include "base/core/cursor.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "base/core/str.h"
#include "base/core/stubs.h"
#include "engine/ui/screen_element_manager.h"
#include "engine/ui/text_element.h"
#include "engine/gfx/font.h"
#include "engine/script/param_struct.h"
#include "engine/objects/entity.h"
#include "engine/ui/screen_element.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "engine/gfx/tod_manager.h"
#include "engine/objects/anim_movies.h"
#include "base/maths/vec2.h"
#include "base/maths/rect.h"
#include <gsl/pointers>

namespace frontend {

namespace {

constexpr int kShadowAlpha = 0x80;
constexpr std::size_t kWordSize = 0x64;
constexpr std::size_t kCaptionSize = 0x200;

using script::Struct;

// Names (checksums).
constexpr uint32_t kTextBlockElement = 0x40D92263, kTextElement = 0x5200DFB6, kFont = 0x2F6BF72D;
constexpr uint32_t kInnerAlign = 0x67E093E4;
constexpr uint32_t kInternalScale = 0x1FE341D2, kLineSpacing = 0xE3FA22FC, kMayGrow = 0x322839A2;
constexpr uint32_t kText = 0xC4745838, kBlurEffect = 0xD1653C6C, kNoBlurEffect = 0x4B73E4F8;
constexpr uint32_t kHaloColor = 0x4F0E1182, kShadowOffs = 0x2A1FE0CC, kShadow = 0x8A897DD2;
constexpr uint32_t kShadowOffFlag = 0x95B5B9A0, kShadowRgba = 0x1E7BB1F5;
constexpr uint32_t kRememberOverrideRgbaState = 0x0BF51A0C, kRestoreOverrideRgbaState = 0x61B7B58B;
constexpr uint32_t kOverrideEncodedRgba = 0xB7686F92, kDontOverrideEncodedRgba = 0xD25BC6CD;
constexpr uint32_t kPlainShadow = 0xE003EC73; // plain_shadow (NOT ORIGINAL - round FONT2)
constexpr uint32_t kSoftLineEnds = 0x9A6E7DC4; // soft_line_ends (NOT ORIGINAL - round T3TUT2)
constexpr uint32_t kOverrideEncodedAlpha = 0x1A226DCD, kDontOverrideEncodedAlpha = 0xE1931201;

constexpr int kLineBuffers = 30; // lines while they are made
constexpr int kLineChars = 0x60;
constexpr int kMaxTexts = 29; // (the original's stack room for an array's strings)

using text::append_unbounded;

// The line buffers: the pointer table's entries, and the block they are cut from (kLineBuffers lines of kLineChars).
std::span<char> line_block(char* const* lines) { return {*lines, static_cast<std::size_t>(kLineBuffers) * kLineChars}; }
std::span<char> line_buffer(char* const* lines, int line)
{
    return line_block(lines).subspan(static_cast<std::size_t>(line) * kLineChars, kLineChars);
}

// NOT ORIGINAL: the lines a block makes are at most its line buffers (the original's count could pass them: a tall
// block, or a growing one given more than 30 lines, wrote past its 30 line buffers).
int held_lines(int lines) { return lines > kLineBuffers ? kLineBuffers : lines; }

float get_half() { return ::gfx::kHalf; }
float get_one() { return ::objects::kAnimMoviesOne; }

// The original's _ftol (0x006236FC): truncated towards zero.
int get_truncated(double value) { return static_cast<int>(static_cast<int64_t>(value)); }

// A capital's size in a font (the lines' height): "AAA" (0x0064A260).
const char* sizing_text() { return "AAA"; }
// " " (0x0064A2BC): what joins the lines.
const char* get_space() { return " "; }

void* get_font(uint32_t name) { return render::get_font(name); }
void read_string_param(void* font, const char* text, maths::Size* size)
{
    static_cast<render::Typeface*>(font)->read_string_param(text, size);
}

void* front_end_new(unsigned int size)
{
    memory::Hub* memory = memory::Hub::get_pull();
    memory->enter_heap_scope(memory->front_end_heap());
    void* block = memory::alloc(size);
    memory::Hub::get_pull()->leave_heap_scope();
    return block;
}

void delete_blur(SmearEffect* blur)
{
    if (blur) {
        stubs::do_nothing(); // (its destructor: the shared empty stub the original calls)
        memory::dealloc(blur);
    }
}

// NOT ORIGINAL - the block's lines are the text elements change_caption made for it, nothing else among its children.
// The original took every child for a line; a script can parent any element to a text block (THPS4's goal scripts
// put the key-combo text block under the goal text block, current_goal), and the original then worked on that
// element as a line - SetScreenElementProps on the goal text freed "text objects" read out of a text block's fields.
// `widget` as a line of the block, or null.
LabelWidget* line_of(UiWidget* widget)
{
    if (widget == nullptr || widget->kind_tag() != kTextElement) {
        return nullptr;
    }
    auto* line = core::down_cast<LabelWidget>(widget);
    return line->block_line() ? line : nullptr;
}
// The first of the block's lines from `widget` on (it or a later sibling), or null.
UiWidget* line_from(UiWidget* widget)
{
    while (widget != nullptr && line_of(widget) == nullptr) {
        widget = widget->following().get_pull();
    }
    return widget;
}
LabelWidget* as_text(UiWidget* widget) { return core::down_cast<LabelWidget>(widget); }

} // namespace

// 0x004B0810
ParagraphWidget::ParagraphWidget()
{
    core::at(shadow_rgba_, 0) = core::at(shadow_rgba_, 1) = core::at(shadow_rgba_, 2) = 0;
    core::at(shadow_rgba_, 3) = kShadowAlpha;
    change_species(kTextBlockElement);
}

// 0x004B08B0
ParagraphWidget::~ParagraphWidget() { delete_blur(blur_); }

// 0x004AF6C0 (a font with no height: a division by zero, as the original)
void ParagraphWidget::change_typeface(uint32_t font)
{
    font_name_ = font;
    maths::Size measured{.width = 0.0F, .height = 0.0F};
    read_string_param(get_font(font), sizing_text(), &measured);
    const float height = measured.height;
    const int line_height = get_truncated(static_cast<double>(height) * internal_scale_);
    line_capacity_ = held_lines(get_truncated(level_y()) / line_height);
    object_flags() |= kVisibleNow;
}

// 0x004AF720 (a new line from an empty one "trims" the byte before it, as the original)
void ParagraphWidget::add_words(const char* text)
{
    void* font = get_font(font_name_);
    // NOT ORIGINAL (round T3TUT2): in a soft_line_ends box a "|" is THPS3's line end (its text box, THPS3.exe
    // 0x004C8270) - read as the line end "\\n" (a backslash and an n), also in text that reaches the box at run time (a
    // script's parameter).
    std::string soft_text;
    if (soft_line_ends_) {
        for (const char* at = text; *at != '\0'; ++at) {
            if (*at == '|') {
                soft_text += "\\n";
            } else {
                soft_text += *at;
            }
        }
        text = soft_text.c_str();
    }
    core::CStringCursor cursor(text);
    int previous = 0;
    int result = 0;
    for (bool again = true; again; again = result != 2) {
        std::array<char, kWordSize> word{};
        // NOT ORIGINAL: a word is at most what a line holds (next_word splits a longer one) - the original's word could
        // be up to 99 bytes, copied with no limit into a 96-byte line.
        result = text::next_word(std::span<char>(word).first(static_cast<std::size_t>(kLineChars) + text::kWordSpare - 1), cursor);
        maths::Size measured{.width = 0.0F, .height = 0.0F};
        read_string_param(font, word.data(), &measured);
        float width = measured.width;
        width = static_cast<float>(static_cast<double>(width) * internal_scale_);
        const bool full = line_width_ > 0.0F && static_cast<double>(width) + line_width_ > span();
        bool new_line = full || previous == 1;
        if (soft_line_ends_) {
            // NOT ORIGINAL (round T3TUT2) - THPS3's text box (THPS3.exe 0x004C8270): a line end ("|" there, "\n" here)
            // is only a place a line may end, and a line only ends at one - once the line has run past the width. Both
            // are remembered until the line ends: a word that runs past the width after a line end, or the first word
            // after a line end once one has run past it, starts the next line. No other word wraps.
            soft_overflow_ = soft_overflow_ || static_cast<double>(width) + line_width_ > span();
            soft_mark_ = soft_mark_ || previous == 1;
            new_line = soft_overflow_ && soft_mark_;
            if (new_line) {
                soft_overflow_ = soft_mark_ = false;
            }
        }
        if (new_line || std::strlen(word.data()) + static_cast<size_t>(line_length_) >= kLineChars) {
            // (the byte before the line: with an empty line, the end of the line before it - and before the first
            // line, the byte before the block, which the original read and maybe wrote; here nothing)
            const std::span<char> block = line_block(lines_);
            const std::ptrdiff_t last = (static_cast<std::ptrdiff_t>(line_) * kLineChars) + line_length_ - 1;
            if (last >= 0 && core::at(block, last) == ' ') {
                core::at(block, last) = 0;
            }
            ++num_lines_;
            if (++line_ >= line_capacity_) {
                line_ = 0;
            }
            line_length_ = 0;
            line_width_ = 0.0F;
            // (NOT ORIGINAL - round T3CEND2: whether this line begins after a line end, for the readers of the words)
            const uint32_t bit = 1U << static_cast<uint32_t>(line_);
            line_end_marks_ = previous == 1 ? (line_end_marks_ | bit) : (line_end_marks_ & ~bit);
        }
        text::copy_into(line_buffer(lines_, line_).subspan(static_cast<std::size_t>(line_length_)), word.data());
        line_length_ += static_cast<int>(std::strlen(word.data()));
        line_width_ = static_cast<float>(static_cast<double>(width) + line_width_);
        previous = result;
    }
}

// 0x004B0CD0
void ParagraphWidget::change_caption(std::span<const char* const> texts)
{
    UiTree* manager = UiTree::sole();
    set_focus_sent(0);
    {
        // (its lines only: an element a script put under the block stays)
        ElementPtr child;
        child.assign_value(line_from(eldest().get_pull()));
        while (child) {
            ElementPtr next;
            next.assign_value(line_from(child->following().get_pull()));
            manager->dismantle_part(child->ident(), true, false, nullptr);
            child.assign_value(next.get_pull());
        }
    }
    memory::Hub* memory = memory::Hub::get_pull();
    memory->enter_heap_scope(memory->front_end_heap());
    lines_ = static_cast<char**>(memory::alloc(kLineBuffers * sizeof(char*)));
    const std::span<char*> line_table(lines_, kLineBuffers);
    core::at(line_table, 0) = static_cast<char*>(memory::alloc(kLineBuffers * kLineChars));
    memory::Hub::get_pull()->leave_heap_scope();
    for (int i = 1; i < kLineBuffers; ++i) {
        core::at(line_table, i) = line_block(lines_).subspan(static_cast<std::size_t>(kLineChars) * i).data();
    }
    for (int i = 0; i < kLineBuffers; ++i) {
        core::at(line_buffer(lines_, i), 0) = 0;
    }
    line_length_ = 0;
    num_lines_ = 0;
    line_ = 0;
    line_width_ = 0.0F;
    soft_overflow_ = soft_mark_ = false; // (NOT ORIGINAL - round T3TUT2: add_words)
    line_end_marks_ = 0U;                // (NOT ORIGINAL - round T3CEND2)
    if (may_grow_) {
        set_level_y(0.0F);
        line_capacity_ = 0;
    }
    for (const char* text : texts) {
        add_words(text);
    }
    if (!texts.empty()) {
        ++num_lines_;
        ++line_;
    }
    rows_filled_ = line_;
    int first = 0;
    if (num_lines_ >= line_capacity_) {
        if (may_grow_) {
            // the block grows to the lines' height and they are made again
            maths::Size measured{.width = 0.0F, .height = 0.0F};
            read_string_param(get_font(font_name_), sizing_text(), &measured);
            const float height = measured.height;
            const double line_height = static_cast<double>(line_spacing_) * internal_scale_ * height;
            const double total = static_cast<double>(num_lines_) * line_height;
            set_level_y(static_cast<float>(total));
            const int max_lines = get_truncated(total) / get_truncated(line_height);
            line_length_ = 0;
            num_lines_ = 0;
            line_ = 0;
            line_width_ = 0.0F;
            line_end_marks_ = 0U; // (NOT ORIGINAL - round T3CEND2)
            line_capacity_ = held_lines(max_lines);
            for (const char* text : texts) {
                add_words(text);
            }
            rows_filled_ = line_capacity_;
            if (line_capacity_ < max_lines) {
                // NOT ORIGINAL: more lines than the block makes (any text with 31 line breaks): the block shows the last
                // ones, oldest first, and is as tall as they are - the original went on past its 30 line buffers.
                set_level_y(static_cast<float>(line_height * line_capacity_));
                first = (num_lines_ + 1) % line_capacity_;
            }
        } else {
            // the last lines that fit (the lines wrapped round: the oldest kept first)
            first = num_lines_ % line_capacity_;
            rows_filled_ = line_capacity_;
        }
    }
    lines_height_ = 0.0F;
    for (int k = 0; k < rows_filled_; ++k) {
        memory = memory::Hub::get_pull();
        memory->enter_heap_scope(memory->front_end_heap());
        gsl::owner<frontend::LabelWidget*> line{memory::make_owned<LabelWidget>()};
        memory::Hub::get_pull()->leave_heap_scope();
        // (NOT ORIGINAL - round T3CEND2: a line after a line end says so - not the first line shown)
        line->set_block_line(k > 0 && ((line_end_marks_ >> static_cast<uint32_t>(first)) & 1U) != 0U);
        manager->enrol_subject(line);
        {
            ElementPtr child;
            ElementPtr self;
            child.assign_value(line);
            self.assign_value(this);
            manager->change_owner(&self, &child, 1);
        }
        line->set_font_name(font_name_);
        line->set_typeface(get_font(font_name_));
        line->object_flags() |= kVisibleNow;
        line->change_caption(line_buffer(lines_, first).data());
        line->change_scale(internal_scale_, internal_scale_, false, false);
        lines_height_ = static_cast<float>((static_cast<double>(line->level_y()) * internal_scale_ * line_spacing_) +
                                           lines_height_);
        if (++first >= line_capacity_) {
            first = 0;
        }
    }
    memory::dealloc(*lines_);
    memory::dealloc(static_cast<void*>(lines_));
    set_focus_sent(1);
    object_flags() |= kVisibleNow;
}

// 0x004B11C0
bool ParagraphWidget::fetch_caption(char* out, int size)
{
    *out = 0;
    int total = 0;
    ElementPtr child;
    child.assign_value(line_from(eldest().get_pull()));
    while (child) {
        ElementPtr next;
        next.assign_value(line_from(child->following().get_pull()));
        const char* text = as_text(child.get_pull())->chars();
        total += static_cast<int>(std::strlen(text));
        if (next) {
            ++total;
        }
        if (total >= size) {
            return false;
        }
        append_unbounded(out, text);
        if (next) {
            append_unbounded(out, get_space());
        }
        child.assign_value(next.get_pull());
    }
    return true;
}

// 0x004B1390
int ParagraphWidget::fetch_magnitude()
{
    int total = 0;
    ElementPtr child;
    child.assign_value(line_from(eldest().get_pull()));
    while (child) {
        ElementPtr next;
        next.assign_value(line_from(child->following().get_pull()));
        total += static_cast<int>(std::strlen(as_text(child.get_pull())->chars()));
        if (next) {
            ++total;
        }
        child.assign_value(next.get_pull());
    }
    return total;
}

// 0x004B14A0
bool ParagraphWidget::backspace()
{
    const int length = fetch_magnitude();
    if (length == 0) {
        return false;
    }
    std::array<char, kCaptionSize> text{};
    fetch_caption(text.data(), sizeof(text));
    if (length > 1 && core::at(text, length - 1) == '\\' && core::at(text, length - 2) == '\\') {
        core::at(text, length - 2) = 0;
    }
    std::array<const char*, 1> texts = {{text.data()}};
    core::at(text, length - 1) = 0;
    change_caption(texts);
    return true;
}

// 0x004B16D0 (the joined text in a block from the current heap)
bool ParagraphWidget::join_onto(const char* text, bool enforce_max_width, bool last_line)
{
    char* joined = static_cast<char*>(memory::alloc(kCaptionSize));
    fetch_caption(joined, kCaptionSize);
    append_unbounded(joined, text);
    if ((enforce_max_width && std::strcmp(text, get_space()) != 0) || last_line) {
        // the last word must fit the width
        void* font = get_font(font_name_);
        core::CStringCursor cursor(joined);
        std::array<char, kWordSize> word{};
        while (text::next_word(word, cursor) != 2) {
        }
        maths::Size measured{.width = 0.0F, .height = 0.0F};
        read_string_param(font, word.data(), &measured);
        float width = measured.width;
        width = static_cast<float>(static_cast<double>(width) * internal_scale_);
        if (width > span()) {
            memory::dealloc(joined);
            return false;
        }
    }
    std::array<const char*, 1> texts = {{joined}};
    change_caption(texts);
    memory::dealloc(joined);
    return true;
}

// 0x004B1540
void ParagraphWidget::update_lines()
{
    ElementPtr child;
    child.assign_value(line_from(eldest().get_pull()));
    while (child) {
        LabelWidget* line = as_text(child.get_pull());
        if (blur_) {
            line->enable_blur();
        } else {
            line->disable_blur();
        }
        if (shadow_) {
            if (!line->shadow()) {
                line->set_shadow(true);
                line->make_text_objects(line->num(), true);
            }
        } else if (line->shadow()) {
            line->set_shadow(false);
            line->free_text_objects(true);
        }
        line->set_shadow_x(shadow_x_);
        line->set_shadow_y(shadow_y_);
        std::memcpy(line->shadow_rgba().data(), shadow_rgba_.data(), 4);
        line->set_override_rgba(override_rgba_);
        line->set_plain_shadow(plain_shadow_);
        child.assign_value(line_from(child->following().get_pull()));
    }
}

// 0x004B1B60 (an array of more than 29 strings overran the original's stack)
void ParagraphWidget::change_traits(Struct* params)
{
    UiWidget::change_traits(params);
    if (params->fetch_float(kInternalScale, &internal_scale_, 0)) {
        object_flags() |= kVisibleNow;
    }
    params->fetch_float(kLineSpacing, &line_spacing_, 0);
    uint32_t font = 0;
    if (params->read_hash_value(kFont, &font, 0)) {
        change_typeface(font);
    }
    maths::Vec2 align{.x = inner_align_h_, .y = inner_align_v_};
    if (read_alignment_param(params, kInnerAlign, &align)) {
        object_flags() |= kVisibleNow;
    }
    inner_align_h_ = align.x;
    inner_align_v_ = align.y;
    if (params->has_bare_flag(kMayGrow)) {
        may_grow_ = true;
    }
    if (params->has_bare_flag(kSoftLineEnds)) { // (NOT ORIGINAL - round T3TUT2: add_words)
        soft_line_ends_ = true;
    }
    std::array<const char*, kMaxTexts> texts{};
    script::Array* array = nullptr;
    if (params->fetch_text(kText, &core::at(texts, 0), 0)) {
        change_caption(std::span<const char* const>(texts).first(1));
    } else if (params->fetch_list(kText, &array, 0)) {
        const int count = static_cast<int>(array->extent());
        for (int i = 0; i < count && i < kMaxTexts; ++i) {
            core::at(texts, i) = array->fetch_text(static_cast<uint32_t>(i));
        }
        change_caption(std::span<const char* const>(texts).first(static_cast<std::size_t>(count < kMaxTexts ? count : kMaxTexts)));
    }
    if (params->has_bare_flag(kBlurEffect) && !blur_) {
        memory::Hub* memory = memory::Hub::get_pull();
        memory->enter_heap_scope(memory->front_end_heap());
        blur_ = static_cast<SmearEffect*>(memory::alloc(sizeof(SmearEffect)));
        std::memcpy(&blur_->rgba_value(), shown().rgba.data(), 4);
        memory::Hub::get_pull()->leave_heap_scope();
    } else if (params->has_bare_flag(kNoBlurEffect) && blur_) {
        delete_blur(blur_);
        blur_ = nullptr;
    }
    uint32_t rgba = 0;
    if (read_colour_param(params, kHaloColor, &rgba) && blur_) {
        blur_->rgba_value() = rgba;
    }
    script::Pair offset;
    if (params->fetch_pair(kShadowOffs, &offset, false)) {
        shadow_x_ = offset.x();
        shadow_y_ = offset.y();
    }
    if (params->has_bare_flag(kShadow)) {
        shadow_ = true;
    }
    if (params->has_bare_flag(kShadowOffFlag)) {
        shadow_ = false;
    }
    if (uint32_t shadow = 0; read_colour_param(params, kShadowRgba, &shadow)) {
        std::memcpy(shadow_rgba_.data(), &shadow, 4); // (RGBA, red the low byte)
    }
    if (params->has_bare_flag(kRememberOverrideRgbaState)) {
        remembered_override_ = override_rgba_;
    }
    if (params->has_bare_flag(kRestoreOverrideRgbaState)) {
        override_rgba_ = remembered_override_;
    }
    if (params->has_bare_flag(kOverrideEncodedRgba)) {
        override_rgba_ = true;
    }
    if (params->has_bare_flag(kDontOverrideEncodedRgba)) {
        override_rgba_ = false;
    }
    if (params->has_bare_flag(kPlainShadow)) { // (NOT ORIGINAL - round FONT2)
        plain_shadow_ = true;
    }
    if (params->has_bare_flag(kOverrideEncodedAlpha)) {
        override_alpha_ = true;
    }
    if (params->has_bare_flag(kDontOverrideEncodedAlpha)) {
        override_alpha_ = false;
    }
    update_lines();
}

// 0x004B0B60
void ParagraphWidget::blend_towards(Struct* params)
{
    if (blur_) {
        tick_frame();
        int ms = 0;
        const SmearEffect::Settings* target = blur_->set_from_params(params, &ms);
        ElementPtr child;
        child.assign_value(line_from(eldest().get_pull()));
        while (child) {
            // each line's blur displaced towards the block's middle by how far its middle is from it
            SmearEffect::Settings settings = *target;
            const float y =
                static_cast<float>((static_cast<double>(child->level_y()) * get_half()) + child->fetch_location().y);
            const double offset = (static_cast<double>(level_y()) * get_half()) - y;
            core::at(settings.max_displacement_, 1) = static_cast<float>(
                (offset * core::at(target->bottom_scales_, 1)) - offset + core::at(settings.max_displacement_, 1));
            as_text(child.get_pull())->blur()->set_target(&settings, ms);
            child.assign_value(line_from(child->following().get_pull()));
        }
    }
    UiWidget::blend_towards(params);
}

// 0x004B1EC0 (as many lines as were made: the original doesn't check for fewer children)
void ParagraphWidget::tick_frame()
{
    if ((object_flags() & kVisibleNow) == 0U) {
        return;
    }
    auto y = static_cast<float>((static_cast<double>(level_y()) - lines_height_) *
                                (static_cast<double>(inner_align_v_) + get_one()) * get_half());
    ElementPtr child;
    child.assign_value(line_from(eldest().get_pull()));
    for (int i = 0; i < rows_filled_; ++i) {
        child->change_alignment(inner_align_h_, -1.0F);
        uint32_t rgba = 0;
        std::memcpy(&rgba, shown().rgba.data(), 4);
        child->change_rgba(rgba, true);
        auto x = static_cast<float>((static_cast<double>(inner_align_h_) + get_one()) * span() * get_half());
        child->change_location(x, y, false);
        y = static_cast<float>((static_cast<double>(child->level_y()) * internal_scale_ * line_spacing_) + y);
        child.assign_value(line_from(child->following().get_pull()));
    }
    update_lines();
}

} // namespace frontend

