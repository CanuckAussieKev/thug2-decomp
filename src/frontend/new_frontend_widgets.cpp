// NOT ORIGINAL - the new front end reading the original menus' widgets (ours): the element tree, a menu's items,
// the stats and keyboard screens, into the mirror's records. See new_frontend.h.

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#include <array>
#include "engine/ui/menu_reading.h"
#include "frontend/new_frontend_game.h"
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_text.h"
#include "engine/ui/screen_element_manager.h"
#include "engine/ui/sprite_element.h"
#include "engine/ui/text_element.h"
#include "engine/gfx/font.h"
#include "engine/gfx/glyphs.h"
#include "engine/pad_input/sdl_input.h"
#include "engine/pad_input/device.h"
#include "base/core/str.h"
#include "engine/script/param_struct.h"
#include "engine/script/names.h"
#include "engine/script/cscript.h"
#include "engine/objects/signal.h"
#include "engine/objects/entity.h"
#include "game/goals/goal_view.h"
#include "game/goals/trick_bindings.h"
#include "game/skate/ported_career.h"
#include "game/skate/profile_manager.h"
#include "platform/run_log.h"
#include "imgui.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "frontend/new_frontend_internal.h"

namespace frontend::new_frontend {
// What the source file's anonymous namespace held that its pieces share (new_frontend_internal.h): visible as it was.
// (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::new_frontend

namespace frontend::new_frontend {
namespace {

constexpr float kVisibleAlpha = 0.02F;          // an element needs more alpha than this to count as shown
constexpr int kWalkBudget = 8192;               // the most elements a tree walk visits

constexpr float kScaleArrowLeft = -49.0F;       // the scaling menus' arrow markers
constexpr float kScaleArrowRight = 76.0F;
constexpr float kColourArrowLeft = -53.0F; // the colour menus' arrow markers
constexpr float kColourArrowRight = 80.0F;
constexpr int kLitRedThreshold = 40;            // a stat cap sprite counts as lit when its red reaches this
constexpr float kLitAlpha = 0.6F;
constexpr uint32_t kMaxStatNames = 16;
constexpr int kMaxMenuChildren = 80;
constexpr int kSpriteBudget = 256;
constexpr int kValueBudget = 256;
constexpr float kRowSpacing = 24.0F; // the default spacing between a menu's rows
constexpr float kRowSlack = 2.0F;    // rows closer than this belong to one line
constexpr float kHalf = 0.5F;
constexpr std::size_t kStatNameSize = 32;
constexpr int kMaxKeyboardChildren = 32;
constexpr std::size_t kLogLineSize = 512;
constexpr int kMaxDumpDepth = 8;
constexpr int kTextBudget = 400;
constexpr std::size_t kMaxTexts = 6;
constexpr int kScreenBudget = 600;
constexpr std::size_t kTextLineSize = 160;
constexpr int kKeyTextBudget = 256;             // a wide key: a container of a score of cap sprites before its words
constexpr int kMinSingles = 20;                 // single-letter children that make a container a keyboard
constexpr int kChildTextBudget = 32;
constexpr int kButtonY = 0;                     // the game's button numbers (pad_button_label_for)
constexpr int kButtonX = 1;
constexpr int kButtonB = 2;
constexpr int kButtonA = 3;
constexpr int kButtonDown = 4;
constexpr int kButtonRight = 5;
constexpr int kButtonLeft = 6;
constexpr int kButtonUp = 7;
constexpr int kButtonDownRight = 10;
constexpr int kButtonUpLeft = 11;
constexpr int kButtonDownLeft = 12;
constexpr int kButtonUpRight = 13;
constexpr int kButtonStartPad = 8;
constexpr int kButtonSelectPad = 9;
constexpr int kButtonLeftTrigger = 14;
constexpr int kButtonRightTrigger = 15;
constexpr int kButtonLeftBumper = 16;
constexpr int kButtonRightBumper = 17;
constexpr int kButtonBothTriggers = 0x12;
constexpr int kButtonAcceptKey = 22;
constexpr int kButtonCancelKey = 23;

// --- phase 3: the original screens restyled (new_frontend_mirror.h) ---

uint32_t type_of(const UiWidget* element) { return static_cast<const objects::Entity*>(element)->kind_tag(); }

} // namespace
namespace internal {

uint32_t id_of_element(const UiWidget* element) { return static_cast<const objects::Entity*>(element)->ident(); }
UiWidget* first_child(const UiWidget* element) { return element->eldest().get_pull(); }
UiWidget* get_next(const UiWidget* element) { return element->following().get_pull(); }

} // namespace internal
namespace {

bool element_hidden(const UiWidget* element)
{
    return (static_cast<const objects::Entity*>(element)->object_flags() & UiWidget::kHidden) != 0;
}
bool get_visible(const UiWidget* element)
{
    return !element_hidden(element) && element->aim_point().alpha > kVisibleAlpha && core::at(element->aim_point().rgba, 3) > 2;
}

uint32_t text_type()
{
    static const uint32_t kType = name_hash("TextElement");
    return kType;
}
uint32_t sprite_type()
{
    static const uint32_t kType = name_hash("SpriteElement");
    return kType;
}

UiWidget* root_element()
{
    const UiTree* manager = UiTree::sole();
    return manager ? manager->tree_root().get_pull() : nullptr;
}

// (round CAREERUI2) The screen's key hint bars - create_helper_text's anchors (its anchor_id: helper_text_anchor, the
// light tool's helper_text_anchor2 - every anchor_id the game's scripts and the overlay's give it) - added to `out`:
// their words are the keys' hints, never the screen's own words.
void add_key_hint_bars(std::vector<const UiWidget*>& out)
{
    for (const char* id : {"helper_text_anchor", "helper_text_anchor2"}) {
        if (const UiWidget* bar = game_screens::get_find(name_hash(id))) {
            out.push_back(bar);
        }
    }
}

// Whether a menu has items and none of them can take the focus: a row of words, not a menu - create_helper_text's key
// hint bar (an HMenu of not_focusable texts under helper_text_anchor), a menu used as a layout. (Round FEFIX: the key
// hint bar of a screen worked by its own pad handlers - THPS4's pro challenge intro - was taken for the menu being made
// and drawn as a list of one row, its hint.)
bool only_words(const UiWidget* menu)
{
    const UiWidget* child = first_child(menu);
    if (!child) {
        return false; // (nothing in it yet: a menu being made)
    }
    for (; child; child = get_next(child)) {
        if (menu_reading::item_focusable(child)) {
            return false;
        }
    }
    return true;
}

} // namespace
namespace internal {

// The menu that takes the pad events now: of the focused menus, one in a dialog box first, else the last in the tree
// (the newest screen). `inDialog`: it is in dialog_box_container. `coming`: a menu not taking them yet counts too, when
// it is shown and has an item that can take the focus - the screen being made (the pause menu animates in for 13
// frames before it takes the pad).
UiWidget* active_menu(bool* in_dialog, bool coming)
{
    const UiWidget* root = root_element();
    if (!root) {
        return nullptr;
    }
    static const uint32_t kDialogContainer = name_hash("dialog_box_container");
    UiWidget* found = nullptr;
    UiWidget* dialog = nullptr;
    int budget = kWalkBudget;
    // (depth first, without recursion: the element, its first child, its next sibling, back up through the parents)
    struct Walk {
        UiWidget* element;
        bool in_dialog_;
    };
    std::vector<Walk> stack;
    stack.push_back({.element = first_child(root), .in_dialog_ = false});
    while (!stack.empty() && --budget > 0) {
        Walk& top = stack.back();
        UiWidget* widget = top.element;
        if (!widget) {
            stack.pop_back();
            continue;
        }
        const bool here = top.in_dialog_ || id_of_element(widget) == kDialogContainer;
        top.element = get_next(widget);
        if (menu_reading::is_menu(widget) &&
            (coming ? get_visible(widget) && !only_words(widget) : menu_reading::menu_takes_pad_events(widget))) {
            found = widget;
            if (here) {
                dialog = widget;
            }
        }
        if (UiWidget* child = first_child(widget)) {
            stack.push_back({.element = child, .in_dialog_ = here});
        }
    }
    if (in_dialog) {
        *in_dialog = dialog != nullptr;
    }
    return dialog ? dialog : found;
}

} // namespace internal
namespace {

// The strings of the text elements in `element` (itself included), in tree order; `skip`: subtrees left out.
void collect_texts(const UiWidget* element, std::vector<std::string>* out, const std::vector<const UiWidget*>& skip,
                   int* budget, bool visible_only)
{
    if (!element || --*budget <= 0) {
        return;
    }
    if (std::ranges::find(skip, element) != skip.end()) {
        return;
    }
    if (visible_only && !get_visible(element)) {
        return;
    }
    if (type_of(element) == text_type()) {
        const char* text = core::down_cast<const LabelWidget>(element)->chars();
        if (text && (*text != '\0')) {
            out->emplace_back(text);
        }
    }
    for (const UiWidget* child = first_child(element); child && *budget > 0; child = get_next(child)) {
        collect_texts(child, out, skip, budget, visible_only);
    }
}

// An element's height on the 640 x 480 layout: its position and its parents' added up (justification and scale aside -
// enough to tell rows apart).
float absolute_y(const UiWidget* element)
{
    float y = 0.0F;
    for (int guard = 0; element && guard < kMaxParentDepth; ++guard, element = element->container().get_pull()) {
        y += element->aim_point().y;
    }
    return y;
}

// The visible texts in `element` (itself included) for a screen with no menu: each one's top, its drawn height, the
// text block it is a line of (round FEFIX - mirror::ScreenText); `skip`: subtrees left out.
void collect_screen_texts(const UiWidget* element, std::vector<mirror::ScreenText>& out,
                          const std::vector<const UiWidget*>& skip, int* budget)
{
    if (!element || --*budget <= 0 || !get_visible(element)) {
        return;
    }
    if (std::ranges::find(skip, element) != skip.end()) {
        return;
    }
    if (type_of(element) == text_type()) {
        const auto* label = core::down_cast<const LabelWidget>(element);
        if (label->chars() && (*label->chars() != '\0')) {
            out.push_back({.text = label->chars(),
                           .y = absolute_y(element),
                           .size = static_cast<float>(element->get_layout_height()),
                           .block = label->block_line() ? element->container().get_pull() : nullptr,
                           .after_line_end = label->after_line_end()});
        }
    }
    for (const UiWidget* child = first_child(element); child && *budget > 0; child = get_next(child)) {
        collect_screen_texts(child, out, skip, budget);
    }
}

// The visible texts in `element` (itself included) with their heights, in tree order; `skip`: subtrees left out.
void collect_texts_at(const UiWidget* element, std::vector<std::pair<std::string, float>>* out,
                      const std::vector<const UiWidget*>& skip, int* budget)
{
    if (!element || --*budget <= 0 || !get_visible(element)) {
        return;
    }
    if (std::ranges::find(skip, element) != skip.end()) {
        return;
    }
    if (type_of(element) == text_type()) {
        const char* text = core::down_cast<const LabelWidget>(element)->chars();
        if (text && (*text != '\0')) {
            out->emplace_back(text, absolute_y(element));
        }
    }
    for (const UiWidget* child = first_child(element); child && *budget > 0; child = get_next(child)) {
        collect_texts_at(child, out, skip, budget);
    }
}

// A visible sprite in `element` that isn't a highlight bar (those are drawn at alpha 0 until their item is focused).
bool has_visible_sprite(const UiWidget* element, int* budget)
{
    if (!element || --*budget <= 0 || element_hidden(element) || element->aim_point().alpha <= kVisibleAlpha) {
        return false;
    }
    if (type_of(element) == sprite_type() && core::at(element->aim_point().rgba, 3) > 2 &&
        std::fabs(element->aim_point().scale_x_) > kInvisibleThreshold) {
        return true;
    }
    for (const UiWidget* child = first_child(element); child; child = get_next(child)) {
        if (has_visible_sprite(child, budget)) {
            return true;
        }
    }
    return false;
}

// A slider item's marker (its up_arrow sprite): where it is along the bar, and which colour slider it is.
void read_slider_marker(const UiWidget* widget, mirror::ItemRead* item)
{
    static const uint32_t kHueArrow = name_hash("hue_up_arrow");
    static const auto kColourArrows =
        std::to_array<uint32_t>({name_hash("hue_up_arrow"), name_hash("saturation_up_arrow"),
                                 name_hash("value_up_arrow"), name_hash("alpha_up_arrow")});
    // (colormenu_nowrap_arrow_left / right -53 .. 80 for the colour menus' markers, scalingmenu_arrow_left /
    // right -49 .. 76 for the scaling ones)
    const uint32_t id = id_of_element(widget);
    float left = -kScaleArrowLeft;
    float right = kScaleArrowRight;
    for (const uint32_t colour : kColourArrows) {
        if (id == colour) {
            left = -kColourArrowLeft;
            right = kColourArrowRight;
        }
    }
    item->adjustable = true;
    item->slider_at_ = std::clamp((widget->aim_point().x - left) / (right - left), 0.0F, 1.0F);
    item->slider_hue_ = id == kHueArrow;
    item->slider_kind_ = 0; // (the colour arrows' sliders: 1-4)
    for (int arrow = 0; arrow < 4; ++arrow) {
        if (id == core::at(kColourArrows, arrow)) {
            item->slider_kind_ = arrow + 1;
            break;
        }
    }
}

// The texture of the first visible sprite in `element` (itself included), 0 none.
uint32_t shown_texture(const UiWidget* element, int depth = 0)
{
    if (!element || depth > kMaxDumpDepth || !get_visible(element)) {
        return 0;
    }
    if (type_of(element) == sprite_type()) {
        return core::down_cast<const ImageWidget>(element)->texture();
    }
    for (const UiWidget* child = first_child(element); child; child = get_next(child)) {
        if (const uint32_t texture = shown_texture(child, depth + 1)) {
            return texture;
        }
    }
    return 0;
}

// An item's checkbox ("checkbox" sprite shown: ticked when its "checkmark" is) and whether its value changes with Left /
// Right (left_arrow / right_arrow sprites in it, shown on the focused item).
//
// A slider item (sliderbar_add_item: the CAS colour menus' HUE / SAT. / VAL., the scaling menus' bars) has no left_arrow
// sprites: a bar picture and an up_arrow / down_arrow marker pair that its scripts slide along the bar (SetScreenElementProps
// pos=(x_val, 0), x_val between the menu script's arrow_left and arrow_right) after every change - Left / Right on the
// focused item are its pad_left / pad_right handlers. So the marker's x is the value.
void read_value_sprites(const UiWidget* element, mirror::ItemRead* item, int* budget)
{
    static const uint32_t kCheckbox = name_hash("checkbox");
    static const uint32_t kCheckmark = name_hash("checkmark");
    static const uint32_t kLeft = name_hash("left_arrow");
    static const uint32_t kRight = name_hash("right_arrow");
    static const uint32_t kUp = name_hash("up_arrow");
    static const uint32_t kStar = name_hash("star");
    static const uint32_t kCircle = name_hash("circle");
    for (const UiWidget* widget = element; widget && --*budget > 0; widget = get_next(widget)) {
        if (type_of(widget) == sprite_type()) {
            const uint32_t texture = core::down_cast<const ImageWidget>(widget)->texture();
            if (texture == kLeft || texture == kRight) {
                item->adjustable = true;
            }
            if (texture == kUp) {
                read_slider_marker(widget, item);
            }
            if (item->stat_index_ >= 0 && (texture == kStar || texture == kCircle)) {
                // A stat's star (build_stat_slider: ten of them; stats_menu_update_row lights the first `value` in
                // stats_menu_star_highlight [85 85 0], the rest stats_menu_star_lowlight [10 10 10] - the story's earned
                // but unspent ones lit at alpha 0.3)
                item->stat_value_ = std::max(item->stat_value_, 0);
                item->stat_cap_ = std::max(item->stat_cap_, 0);
                if (core::at(widget->aim_point().rgba, 0) >= kLitRedThreshold) {
                    ++item->stat_cap_;
                    if (widget->aim_point().alpha > kLitAlpha) {
                        ++item->stat_value_;
                    }
                }
            }
            if (texture == kCheckbox && get_visible(widget)) {
                item->checkbox = 0;
                for (const UiWidget* mark = first_child(widget); mark; mark = get_next(mark)) {
                    if (type_of(mark) == sprite_type() && get_visible(mark) &&
                        core::down_cast<const ImageWidget>(mark)->texture() == kCheckmark) {
                        item->checkbox = 1;
                    }
                }
            }
        }
        if (const UiWidget* child = first_child(widget)) {
            read_value_sprites(child, item, budget);
        }
    }
}

// The skater select's stats for the template `name`: the skater's stat set (ported_career::stat_names - a ported
// career's own stats, its game's; round SKATERUI: THPS3's select listed THUG2's RUN and FLIP, at 0) - each one's
// short_string (else string) and the template's value.
std::vector<std::pair<std::string, int>> skater_stats(uint32_t name)
{
    std::vector<std::pair<std::string, int>> stats;
    objects::ProfileRoster* manager = objects::profile_roster();
    objects::RiderIdentity* profile = manager ? manager->get_template(name) : nullptr;
    script::Array* names = ported_career::stat_names();
    if (!profile || !names || names->kind_tag() != script::QbValueKind::kStruct) {
        return stats;
    }
    for (uint32_t i = 0; i < names->extent() && i < kMaxStatNames; ++i) {
        auto* entry = names->struct_at(i);
        uint32_t stat = 0;
        const char* label = nullptr;
        if (!entry || !entry->read_hash_value(name_hash("name"), &stat, 0)) {
            continue;
        }
        if (!entry->fetch_text(name_hash("short_string"), &label, 0)) {
            entry->fetch_text(name_hash("string"), &label, 0);
        }
        stats.emplace_back(label ? label : "?", profile->fetch_tally(stat));
    }
    return stats;
}

} // namespace
namespace internal {

ChooseHandler choose_handler(const UiWidget* element)
{
    ChooseHandler handler;
    const script::Script* script = static_cast<const objects::Entity*>(element)->own_script();
    if (!script || !script->signal_routes()) {
        return handler;
    }
    for (const objects::SignalRouteTable::TableRow& entry : script->signal_routes()->entries()) {
        if (entry.type != modules::FrontEnd::kPadChoose || entry.script == objects::kNullScript) {
            continue;
        }
        if (handler.script == 0 || entry.params != nullptr) {
            handler.script = entry.script;
            handler.params = entry.params;
        }
    }
    return handler;
}

std::string action_words(const UiWidget* item)
{
    const ChooseHandler handler = choose_handler(item);
    if (handler.params) {
        for (const char* key : {"text", "name", "title"}) {
            const char* text = nullptr;
            if (handler.params->fetch_text(key, &text, 0) && text &&
                std::string_view(text).find_first_not_of("? ") != std::string_view::npos) {
                return text;
            }
        }
        uint32_t level = 0;
        if (handler.params->read_hash_value("level", &level, 0) && level != 0) {
            for (const Section& section : new_frontend_state().catalogue_.sections()) {
                for (const StageMap& stage : section.levels) {
                    if (name_hash(stage.load.c_str()) == level) {
                        return stage.name;
                    }
                }
            }
        }
    }
    // (the script's name in words: "create_view_cutscenes_menu" -> "create view cutscenes menu"; without a handler
    // with a known name, the item's own id - "menu_options" -, else the picture it shows - its first visible sprite's
    // texture: an icon's name. Round FEFIX: no item is a bare number in the list any more)
    const char* name = handler.script != 0 ? script::look_up_hash_name(handler.script) : nullptr;
    if (!name) {
        name = script::look_up_hash_name(id_of_element(item));
    }
    if (!name) {
        name = script::look_up_hash_name(shown_texture(item));
    }
    std::string words = name ? name : "";
    std::ranges::replace(words, '_', ' ');
    return words;
}

} // namespace internal
namespace {

// NOT ORIGINAL (round CAREERSHOP) - whether an item's focus / unfocus handler's params carry `bought`: the source game's
// own mark of a bought item (THPS4's secrets_menu.qb rows, its edit_skater_menu_add_secret_item - focus_params =
// {bought}: the row drawn green).
bool marked_bought(const UiWidget* item)
{
    static const uint32_t kFocusEvent = name_hash("focus");
    static const uint32_t kUnfocusEvent = name_hash("unfocus");
    static const uint32_t kBought = name_hash("bought");
    const script::Script* script = static_cast<const objects::Entity*>(item)->own_script();
    if (!script || !script->signal_routes()) {
        return false;
    }
    for (const objects::SignalRouteTable::TableRow& entry : script->signal_routes()->entries()) {
        if ((entry.type == kFocusEvent || entry.type == kUnfocusEvent) && entry.params &&
            entry.params->has_bare_flag(kBought)) {
            return true;
        }
    }
    return false;
}

// A menu's item: its id, whether it takes the focus, its texts; its graphic and its value's sprites (not on the
// skater select, where it's the skater's name); the words of what it does (round NEWUI) when it has none.
mirror::ItemRead read_menu_item(const UiWidget* child, bool skaters, bool selected, int& budget)
{
    mirror::ItemRead item;
    item.id = id_of_element(child);
    item.focusable = menu_reading::item_focusable(child);
    item.owned_ = !skaters && marked_bought(child);
    collect_texts(child, &item.texts, {}, &budget, false);
    if (!skaters && !selected) {
        int sprite_budget = kSpriteBudget;
        item.graphic_value_ = has_visible_sprite(child, &sprite_budget);
    }
    if (!skaters) {
        int value_budget = kValueBudget;
        if (const UiWidget* first = first_child(child)) {
            read_value_sprites(first, &item, &value_budget);
        }
    }
    if (!skaters && item.focusable) {
        bool words = false;
        for (const std::string& text : item.texts) {
            words = words || !mirror::clean_text(text).empty();
        }
        if (!words) {
            item.action = action_words(child);
        }
    }
    if (skaters) {
        objects::ProfileRoster* manager = objects::profile_roster();
        objects::RiderIdentity* profile = manager ? manager->get_template(item.id) : nullptr;
        const char* name = profile ? profile->fetch_shown_name() : nullptr;
        item.display = name ? name : "";
    }
    return item;
}

// (round T3CEND2) A text block's words: its lines in order, a line after a line end of its text on a line of its own
// ("\n" kept - LabelWidget::after_line_end), a wrapped one joined to the line before with a space. Before, every line
// was joined with a space: a dialog's line ends showed as spaces.
std::string block_words(const UiWidget* block, int& budget)
{
    std::string joined;
    for (const UiWidget* child = first_child(block); child && --budget > 0; child = get_next(child)) {
        if (type_of(child) != text_type()) {
            continue;
        }
        const auto* line = core::down_cast<const LabelWidget>(child);
        const char* text = line->chars();
        if (text == nullptr || *text == '\0') {
            continue;
        }
        if (!joined.empty()) {
            joined += line->after_line_end() ? "\\n" : " ";
        }
        joined += text;
    }
    return joined;
}

// A dialog's title (the menu's first text) and text (the text block's lines, its children).
void read_dialog_texts(UiWidget* menu, mirror::MenuRead& read, int& budget)
{
    // The title: the menu's first text; the text: the text block's lines (its children).
    static const uint32_t kTextBlock = name_hash("TextBlockElement");
    for (UiWidget* child = first_child(menu); child; child = get_next(child)) {
        if (read.dialog_title_.empty() && type_of(child) == text_type()) {
            const char* text = core::down_cast<LabelWidget>(child)->chars();
            read.dialog_title_ = text ? text : "";
        } else if (type_of(child) == kTextBlock) {
            read.dialog_lines_.push_back(block_words(child, budget));
        }
    }
}

// The skater select's skater name and the selected skater's stats.
// (round CAREERUI) In a ported career, the skater's progress in it - the all-skaters overview THPS3's skater select and
// THPS4's game progress gave: its goals won of the career's (each skater its own in a career kept per skater), its
// competition medals (THPS3), its pro challenge (THPS4: Complete / Not Finished). None outside a career.
std::vector<mirror::Note> skater_career_notes(uint32_t skater)
{
    std::vector<mirror::Note> notes;
    const std::optional<ported_career::SkaterProgress> one = ported_career::skater_progress(skater);
    if (!one) {
        static uint32_t logged = 0;
        if (logged != skater && ported_career::read_progress()) {
            logged = skater;
            get_log("new front end: the skater select's %08x isn't one of the career's skaters", skater);
        }
        return notes;
    }
    notes.push_back({.label = text_tools::kNoteCareer});
    notes.push_back({.label = text_tools::kNoteGoals,
                     .text = std::to_string(one->goals_won) + " " + text_tools::kNoteOf + " " +
                             std::to_string(one->goals_total),
                     .done = one->goals_total > 0 && one->goals_won == one->goals_total});
    for (const auto& [level, medal] : one->medals) {
        static constexpr std::array<const char*, 4> kMedals = {text_tools::kNoteNone, text_tools::kNoteGold,
                                                               text_tools::kNoteSilver, text_tools::kNoteBronze};
        notes.push_back({.label = level, .text = core::at(kMedals, static_cast<size_t>(std::clamp(medal, 0, 3))),
                         .done = medal > 0});
    }
    if (one->own_goal >= 0) {
        notes.push_back({.label = text_tools::kNoteProChallenge,
                         .text = one->own_goal == 1 ? text_tools::kNoteComplete : text_tools::kNoteNotFinished,
                         .done = one->own_goal == 1});
    }
    return notes;
}

void read_skater_select(mirror::MenuRead& read)
{
    if (UiWidget* name = game_screens::get_find(name_hash("select_skater_name"))) {
        if (type_of(name) == text_type() && core::down_cast<LabelWidget>(name)->chars()) {
            read.skater_name_ = core::down_cast<LabelWidget>(name)->chars();
        }
    }
    if (read.selected_index_ >= 0 && std::cmp_less(read.selected_index_, read.items.size())) {
        read.stats = skater_stats(core::at(read.items, read.selected_index_).id);
        read.skater_notes_ = skater_career_notes(core::at(read.items, read.selected_index_).id);
    }
}

// NOT ORIGINAL (round EDITTRICKS) - the rows that stand for a key binding: each one's binding read from the skater's
// own trick mapping / special slots (game/goals/trick_bindings.h), so every row says what its binding does. Facts of
// edit_tricks_menu.qb: a key-combo row's pad_choose params carry its key_combo (edit_tricks_sub_menu_add_key_combo,
// every list but the specials); the list's menu is focused with its type, and the lip tricks' list shows no extra
// trick (edit_tricks_menu_create_current_mapping_list); a special slot's params carry its slot number from 1
// (special_tricks_menu_add_slot) on the menu create_special_tricks_menu hands the focus handler
// edit_tricks_menu_special_tricks_focus.
void read_bindings(const UiWidget* menu, mirror::MenuRead& read)
{
    static const uint32_t kFocus = name_hash("focus");
    static const uint32_t kKeyCombo = name_hash("key_combo");
    static const uint32_t kType = name_hash("type");
    static const uint32_t kLipTricks = name_hash("lip_tricks");
    static const uint32_t kIndex = name_hash("index");
    static const uint32_t kSpecialsFocus = name_hash("edit_tricks_menu_special_tricks_focus");
    uint32_t focus_script = 0;
    script::Struct* focus_params = nullptr;
    if (const script::Script* script = static_cast<const objects::Entity*>(menu)->own_script();
        script && script->signal_routes()) {
        for (const objects::SignalRouteTable::TableRow& entry : script->signal_routes()->entries()) {
            if (entry.type == kFocus && entry.script != objects::kNullScript) {
                focus_script = entry.script;
                focus_params = entry.params;
            }
        }
    }
    uint32_t type = 0;
    const bool with_extra = !(focus_params && focus_params->read_hash_value(kType, &type, 0) && type == kLipTricks);
    const bool specials = focus_script == kSpecialsFocus;
    read.tricks_extra_ = with_extra && !specials;
    size_t index = 0;
    for (const UiWidget* child = first_child(menu); child && index < read.items.size();
         child = get_next(child), ++index) {
        // (its pad_choose params - the handler may be nullscript: a list the player may only look at,
        // edit_tricks_menu_can_edit; a removed handler has none)
        const script::Script* script = static_cast<const objects::Entity*>(child)->own_script();
        if (!script || !script->signal_routes()) {
            continue;
        }
        mirror::ItemRead& item = core::at(read.items, index);
        for (const objects::SignalRouteTable::TableRow& entry : script->signal_routes()->entries()) {
            if (entry.type != modules::FrontEnd::kPadChoose || !entry.params || item.bound_) {
                continue;
            }
            uint32_t key_combo = 0;
            int slot = 0;
            if (entry.params->read_hash_value(kKeyCombo, &key_combo, 0) && key_combo != 0U) {
                item.bound_ = true;
                item.binding_ = goals::key_binding_words(key_combo, with_extra);
            } else if (specials && entry.params->fetch_int_value(kIndex, &slot, 0)) {
                item.bound_ = goals::special_slot_words(slot - 1, &item.binding_, &item.binding_keys_);
            }
        }
        read.tricks_ = read.tricks_ || item.bound_;
    }
}

// The menus on `screen` other than `menu` (not looking inside a menu, nor inside `menu`).
void find_other_menus(const UiWidget* screen, const UiWidget* menu, std::vector<const UiWidget*>& out, int depth = 0)
{
    if (!screen || depth > kMaxDumpDepth) {
        return;
    }
    for (const UiWidget* child = first_child(screen); child; child = get_next(child)) {
        if (child == menu) {
            continue;
        }
        if (menu_reading::is_menu(child)) {
            out.push_back(child);
        } else {
            find_other_menus(child, menu, out, depth + 1);
        }
    }
}

// Whether a menu on `screen` other than `menu` has rows that stand for key bindings (Edit Tricks: its combo list or
// special slots beside the trick picker / the specials' categories that take the pad); `extra`: whether that list's
// tricks show their extra trick (round GRINDMAP: the picker's own focus handler names no type - the lip tricks' list
// is the one whose focus params say lip_tricks, so the picker's heading follows that list, as the original's
// double_tap_info text does: "Trick" for the lip tricks, "Single tap / Double tap" for the others).
bool beside_bindings(const UiWidget* screen, const UiWidget* menu, bool* extra)
{
    std::vector<const UiWidget*> others;
    find_other_menus(screen, menu, others);
    return std::ranges::any_of(others, [extra](const UiWidget* other) {
        mirror::MenuRead read;
        for (const UiWidget* item = first_child(other); item && std::cmp_less(read.items.size(), kMaxMenuChildren);
             item = get_next(item)) {
            read.items.emplace_back();
        }
        read_bindings(other, read);
        if (read.tricks_) {
            *extra = read.tricks_extra_;
        }
        return read.tricks_;
    });
}

// Whether a word of the screen is the original's copy of a bound row's words (its column beside the list).
bool copies_a_binding(const mirror::MenuRead& read, const std::string& text)
{
    return std::ranges::any_of(read.items, [&](const mirror::ItemRead& item) {
        return item.bound_ && (text == item.binding_ || (!item.binding_keys_.empty() && text == item.binding_keys_));
    });
}

// A column beside the menu on its screen (the grab tricks' names beside their key combos): a word at a row's height
// is that row's value; the rest are the screen's other words. A row that stands for a key binding has its value
// from the binding itself (read_bindings): the column's words at its height are the original's copy of it, dropped.
void read_texts_beside(const UiWidget* screen, const std::vector<const UiWidget*>& skip, const UiWidget* menu,
                       mirror::MenuRead& read, int& budget)
{
    // A column beside the menu (the grab tricks' names beside their key combos): a word at a row's height is that
    // row's value; the rest are the screen's other words. Another menu's words are that menu's, never a row's value
    // here (round FEFIX: the trick picker took the key combo list's combos, still on the screen, as its rows' combos) -
    // they stay the screen's other words.
    std::vector<const UiWidget*> other_menus;
    find_other_menus(screen, menu, other_menus);
    // (round CAREERUI2) A menu inside a part left out - the key hint bar (create_helper_text's HMenu under its anchor):
    // its words are never the screen's (they were taken as such and drawn faded beside the career's own menu - "Up/Down =
    // Select / Esc = Back / Enter = Accept", the user's report of 2026-12-15).
    std::erase_if(other_menus, [&skip](const UiWidget* other) {
        for (const UiWidget* at = other; at; at = at->container().get_pull()) {
            if (std::ranges::find(skip, at) != skip.end()) {
                return true;
            }
        }
        return false;
    });
    std::vector<const UiWidget*> skip_menus = skip;
    skip_menus.insert(skip_menus.end(), other_menus.begin(), other_menus.end());
    std::vector<std::pair<std::string, float>> beside;
    collect_texts_at(screen, &beside, skip_menus, &budget);
    for (const UiWidget* other : other_menus) {
        std::vector<std::pair<std::string, float>> words;
        collect_texts_at(other, &words, skip, &budget);
        for (const auto& [text, y] : words) {
            if (!copies_a_binding(read, text)) {
                read.extra_texts_.push_back(text);
            }
        }
    }
    // A row the original hides has nothing beside it on the screen (round GRINDMAP: a scrolling window's rows scrolled
    // out of it - alpha 0, WindowedList::tick_frame - moved up over Edit Tricks' headings, which became the first
    // row's combo and pushed the table right): only the rows it shows take the words at their height.
    std::vector<float> row_y;
    std::vector<bool> row_shown;
    for (const UiWidget* child = first_child(menu); child; child = get_next(child)) {
        row_shown.push_back(!element_hidden(child) && child->aim_point().alpha > kVisibleAlpha);
        float y = absolute_y(child);
        for (const UiWidget* text_child = first_child(child); text_child; text_child = get_next(text_child)) {
            if (type_of(text_child) == text_type()) {
                y = absolute_y(text_child);
                break;
            }
        }
        row_y.push_back(y);
    }
    // (the nearest row, within half the rows' spacing)
    float spacing = kRowSpacing;
    for (size_t i = 1; i < row_y.size(); ++i) {
        if (core::at(row_y, i) - core::at(row_y, i - 1) > kRowSlack) {
            spacing = std::min(spacing, core::at(row_y, i) - core::at(row_y, i - 1));
        }
    }
    for (const auto& [text, y] : beside) {
        size_t row = row_y.size();
        float best = spacing * kHalf;
        for (size_t i = 0; i < row_y.size() && i < read.items.size(); ++i) {
            if (std::fabs(core::at(row_y, i) - y) < best && core::at(read.items, i).focusable &&
                core::at(row_shown, i)) {
                best = std::fabs(core::at(row_y, i) - y);
                row = i;
            }
        }
        if (row < row_y.size()) {
            if (!core::at(read.items, row).bound_) {
                core::at(read.items, row).texts.push_back(text);
            }
        } else if (!copies_a_binding(read, text)) {
            read.extra_texts_.push_back(text);
        }
    }
}

} // namespace
namespace internal {

mirror::MenuRead read_menu(UiWidget* menu, bool in_dialog)
{
    mirror::MenuRead read;
    if (!menu) {
        return read;
    }
    read.found = true;
    read.menu_id_ = id_of_element(menu);
    read.menu_key_ = menu;
    read.vertical = menu_reading::menu_runs_top_to_bottom(menu);
    read.selected_index_ = menu_reading::selected_index(menu);
    read.in_dialog_ = in_dialog;
    read.in_level_ = screens_over_level();
    read.goal_active_ = goals::view::goal_is_active();
    read.career_list_ = ported_career::active_career() != 0;
    read.graphic_editor_ = script::fetch_int_value("EG_in_create_a_graphic") == 1;
    static const uint32_t kSkaterMenu = name_hash("select_skater_hmenu");
    const bool skaters = read.menu_id_ == kSkaterMenu;
    int budget = kWalkBudget;
    int index = 0;
    for (const UiWidget* child = first_child(menu); child && index < kMaxMenuChildren; child = get_next(child), ++index) {
        read.items.push_back(read_menu_item(child, skaters, index == read.selected_index_, budget));
    }
    if (in_dialog) {
        read_dialog_texts(menu, read, budget);
        return read;
    }
    if (skaters) {
        // (round T3LOAD) the screen's Load Skater: its pad_option handler - THUG2's skateshop.qb gives it one
        // (ss_overwrite_warning), which in a ported career is its game's Load Skater (ported_careers.ts) - there only
        // when its game's skater select had one (round T3LOAD2: its entry's cas_files with select_load,
        // game/skate/career_cas_file.h - THPS3's had none)
        static const uint32_t kPadOption = name_hash("pad_option");
        static const uint32_t kCasFiles = name_hash("cas_files");
        static const uint32_t kSelectLoad = name_hash("select_load");
        script::Struct* career = ported_career::active_entry();
        script::Struct* cas_files = nullptr;
        const bool career_loads =
            career == nullptr ||
            (career->read_sub_struct(kCasFiles, &cas_files, 0) && cas_files != nullptr && cas_files->has_bare_flag(kSelectLoad));
        if (const script::Script* script = static_cast<const objects::Entity*>(menu)->own_script();
            career_loads && script && script->signal_routes()) {
            read.load_skater_ = std::ranges::any_of(
                script->signal_routes()->entries(), [](const objects::SignalRouteTable::TableRow& entry) {
                    return entry.type == kPadOption && entry.script != objects::kNullScript;
                });
        }
        read_skater_select(read);
        return read;
    }
    // A list: its title (title_text, the themed menus'), the other words on its screen (under the same child of the
    // root: not the menu, its title or the helper text).
    if (UiWidget* title = game_screens::get_find(name_hash("title_text"))) {
        if (type_of(title) == text_type() && core::down_cast<LabelWidget>(title)->chars() && get_visible(title)) {
            read.title = core::down_cast<LabelWidget>(title)->chars();
        }
    }
    const UiWidget* root = root_element();
    const UiWidget* screen = menu;
    for (int guard = 0; screen && guard < kMaxParentDepth; ++guard) {
        const UiWidget* parent = screen->container().get_pull();
        if (!parent || parent == root) {
            break;
        }
        screen = parent;
    }
    std::vector<const UiWidget*> skip = {menu};
    for (const char* id : {"submenu_title_anchor", "title_text"}) {
        if (const UiWidget* widget = game_screens::get_find(name_hash(id))) {
            skip.push_back(widget);
        }
    }
    add_key_hint_bars(skip);
    read_bindings(menu, read);
    if (!read.tricks_ && screen && screen != menu && beside_bindings(screen, menu, &read.tricks_extra_)) {
        read.tricks_ = true; // (the trick picker, the specials' categories: Edit Tricks' table too - round FEFIX)
    }
    if (screen && screen != menu) {
        read_texts_beside(screen, skip, menu, read, budget);
    }
    return read;
}

UiWidget* focused_screen()
{
    const UiTree* manager = UiTree::sole();
    if (!manager) {
        return nullptr;
    }
    constexpr int kMaxFocusEntries = 64;
    UiWidget* found = nullptr;
    int guard = 0;
    for (const UiTree::FocusEntry* entry = core::at(manager->focus_lists(), 0); entry && guard < kMaxFocusEntries;
         entry = entry->next, ++guard) {
        UiWidget* element = entry->element.get_pull();
        if (!element || menu_reading::is_menu(element) || element == root_element() || !get_visible(element)) {
            continue;
        }
        const script::Script* script = static_cast<const objects::Entity*>(element)->own_script();
        if (!script || !script->signal_routes()) {
            continue;
        }
        for (const objects::SignalRouteTable::TableRow& row : script->signal_routes()->entries()) {
            if ((row.type == modules::FrontEnd::kPadBack || row.type == modules::FrontEnd::kPadChoose) &&
                row.script != objects::kNullScript) {
                found = element;
                break;
            }
        }
    }
    return found;
}

mirror::ScreenRead read_screen(UiWidget* element)
{
    mirror::ScreenRead read;
    if (!element) {
        return read;
    }
    read.found = true;
    read.id = id_of_element(element);
    read.key = element;
    read.in_level_ = screens_over_level();
    // (its pad handlers)
    if (const script::Script* script = static_cast<const objects::Entity*>(element)->own_script();
        script && script->signal_routes()) {
        for (const objects::SignalRouteTable::TableRow& row : script->signal_routes()->entries()) {
            if (row.script == objects::kNullScript) {
                continue;
            }
            read.choose = read.choose || row.type == modules::FrontEnd::kPadChoose ||
                          row.type == modules::FrontEnd::kPadStart;
            read.back = read.back || row.type == modules::FrontEnd::kPadBack;
        }
    }
    // (its screen: the child of the root it is under - its words with where they stand, the key hint bar's apart)
    const UiWidget* root = root_element();
    const UiWidget* screen = element;
    for (int guard = 0; screen && guard < kMaxParentDepth; ++guard) {
        const UiWidget* parent = screen->container().get_pull();
        if (!parent || parent == root) {
            break;
        }
        screen = parent;
    }
    std::vector<const UiWidget*> skip;
    add_key_hint_bars(skip);
    for (const UiWidget* helper : skip) {
        if (get_visible(helper)) {
            int budget = kTextBudget;
            collect_texts(helper, &read.hints, {}, &budget, true);
        }
    }
    int budget = kScreenBudget;
    collect_screen_texts(screen, read.texts, skip, &budget);
    return read;
}

} // namespace internal
namespace {

// --- the stats screen (EDIT STATS, the story's STATS) ---

// The stat a stats screen's row stands for (stats_menu_add_item: its id stats_menu_names_<n>); -1 for any other element.
int stat_row_index(uint32_t id)
{
    static const std::array<uint32_t, 16> kIds = [] {
        std::array<uint32_t, 16> ids{};
        for (size_t i = 0; i < ids.size(); ++i) {
            std::array<char, kStatNameSize> name{};
            text::format_to(name, "stats_menu_names_%u", static_cast<unsigned>(i));
            core::at(ids, i) = name_hash(name.data());
        }
        return ids;
    }();
    for (size_t i = 0; i < kIds.size(); ++i) {
        if (core::at(kIds, i) == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool has_stat_rows(const UiWidget* menu)
{
    for (const UiWidget* child = menu ? first_child(menu) : nullptr; child; child = get_next(child)) {
        if (stat_row_index(id_of_element(child)) >= 0) {
            return true;
        }
    }
    return false;
}

} // namespace
namespace internal {

// Whether the stats screen is up: its menu takes the pad (classic_stats_vmenu, the story's sub_vmenu / sub_vmenu2), or
// the story's stat is being changed (stats_menu_build_change_menu: its change_stat_sub_anchor takes the pad - no stats
// menu does then).
bool stats_screen_up(const UiWidget* menu)
{
    return has_stat_rows(menu) || game_screens::get_find(name_hash("change_stat_sub_anchor")) != nullptr;
}

// The stats screen read: every stat row of its menus (the story's two columns both), what the stars show, the row
// selected (the one with the pad, or the one being changed), the screen's other words. The game's scripts do the rest:
// Left / Right reach its own handlers (stats_change_menu_left / right, the story's column change), Back its pad_back.
mirror::MenuRead read_stats(UiWidget* active)
{
    mirror::MenuRead read;
    read.found = true;
    read.stats_screen_ = true;
    read.in_level_ = screens_over_level();
    const UiWidget* editing = game_screens::get_find(name_hash("change_stat_sub_anchor"));
    read.stats_editing_ = editing != nullptr;
    const UiWidget* editing_row = editing ? editing->container().get_pull() : nullptr;
    static const uint32_t kColumn1 = name_hash("sub_vmenu");
    static const uint32_t kColumn2 = name_hash("sub_vmenu2");
    std::vector<const UiWidget*> menus;
    if (has_stat_rows(active) && id_of_element(active) != kColumn1 && id_of_element(active) != kColumn2) {
        menus.push_back(active);
    } else {
        for (const uint32_t column : {kColumn1, kColumn2}) {
            if (const UiWidget* menu = game_screens::get_find(column); menu && has_stat_rows(menu)) {
                menus.push_back(menu);
            }
        }
    }
    if (menus.empty()) {
        return read;
    }
    read.menu_id_ = id_of_element(menus.front());
    read.menu_key_ = menus.front();
    int budget = kWalkBudget;
    int selected_stat = -1;
    for (size_t column = 0; column < menus.size(); ++column) {
        const UiWidget* menu = core::at(menus, column);
        const bool takes_pad = menu == active && (editing == nullptr);
        const int selected = takes_pad ? menu_reading::selected_index(menu) : -1;
        int index = 0;
        for (const UiWidget* child = first_child(menu); child && index < kMaxKeyboardChildren; child = get_next(child), ++index) {
            const int stat = stat_row_index(id_of_element(child));
            if (stat < 0) {
                continue;
            }
            mirror::ItemRead item;
            item.id = id_of_element(child);
            item.focusable = menu_reading::item_focusable(child);
            item.stat_index_ = stat;
            item.stat_column_ = static_cast<int>(column);
            item.stat_child_ = takes_pad ? index : -1;
            collect_texts(child, &item.texts, {}, &budget, false);
            int value_budget = kValueBudget;
            if (const UiWidget* first = first_child(child)) {
                read_value_sprites(first, &item, &value_budget);
            }
            if ((takes_pad && index == selected) || child == editing_row) {
                selected_stat = stat;
            }
            read.items.push_back(std::move(item));
        }
    }
    std::ranges::stable_sort(read.items, {}, &mirror::ItemRead::stat_index_);
    for (size_t i = 0; i < read.items.size(); ++i) {
        if (core::at(read.items, i).stat_index_ == selected_stat) {
            read.stats_selected_ = static_cast<int>(i);
        }
    }
    // The other words: the screen's texts (the points left, the description, the story's goals) - the stats menus and the
    // helper text left out.
    if (UiWidget* title = game_screens::get_find(name_hash("title_text"))) {
        if (type_of(title) == text_type() && core::down_cast<LabelWidget>(title)->chars() && get_visible(title)) {
            read.title = core::down_cast<LabelWidget>(title)->chars();
        }
    }
    const UiWidget* root = root_element();
    const UiWidget* screen = menus.front();
    for (int guard = 0; screen && guard < kMaxParentDepth; ++guard) {
        const UiWidget* parent = screen->container().get_pull();
        if (!parent || parent == root) {
            break;
        }
        screen = parent;
    }
    std::vector<const UiWidget*> skip(menus.begin(), menus.end());
    if (const UiWidget* widget = game_screens::get_find(name_hash("title_text"))) {
        skip.push_back(widget);
    }
    add_key_hint_bars(skip);
    if (screen) {
        collect_texts(screen, &read.extra_texts_, skip, &budget, true);
    }
    return read;
}

} // namespace internal
namespace {

// The guard (round NEWUI): a menu the new front end doesn't know (drawn with the generic menu) logged once with its
// screen's element tree - what the reader would have to understand to restyle it properly (each element: type, id,
// text, texture, position, hidden).
const char* current_type_name(uint32_t type)
{
    static const auto kTypes = std::to_array<const char*>({
        "TextElement",    "SpriteElement",    "ContainerElement", "VMenu",         "HMenu", "VScrollingMenu",
        "HScrollingMenu", "TextBlockElement", "Element3d",        "WindowElement", "Menu"});
    for (const char* name : kTypes) {
        if (name_hash(name) == type) {
            return name;
        }
    }
    return nullptr;
}

void dump_tree(const UiWidget* element, int depth, int* budget)
{
    for (; element && --*budget > 0; element = get_next(element)) {
        std::array<char, kLogLineSize> line{};
        const char* type = current_type_name(type_of(element));
        const size_t at =
            text::format_to(line, "%*s%s %08X (%.0f, %.0f)%s", depth * 2, "", type ? type : "?", id_of_element(element),
                            element->aim_point().x, element->aim_point().y, get_visible(element) ? "" : " hidden");
        if (type_of(element) == text_type()) {
            const char* text = core::down_cast<const LabelWidget>(element)->chars();
            const std::span<char> rest = std::span<char>(line).subspan(at);
            text::format_to(rest, " \"%.80s\"", text ? text : "");
        } else if (type_of(element) == sprite_type()) {
            text::format_to(std::span<char>(line).subspan(at), " texture %08X",
                            core::down_cast<const ImageWidget>(element)->texture());
        }
        get_log("new front end: unknown screen %s", line.data());
        if (depth < kMaxDumpDepth) {
            dump_tree(first_child(element), depth + 1, budget);
        }
    }
}

} // namespace
namespace internal {

void dump_left_menu(UiWidget* menu, const std::string& why)
{
    // (each menu once by what it holds: menus share ids and are rebuilt in the same element)
    static std::set<std::string> logged;
    std::vector<std::string> texts;
    int text_budget = kTextBudget;
    collect_texts(menu, &texts, {}, &text_budget, false);
    std::string key = std::to_string(id_of_element(menu));
    for (size_t i = 0; i < texts.size() && i < kMaxTexts; ++i) {
        key += "|" + core::at(texts, i);
    }
    if ((menu == nullptr) || !logged.insert(key).second) {
        return;
    }
    const UiWidget* root = root_element();
    const UiWidget* screen = menu;
    for (int guard = 0; screen && guard < kMaxParentDepth; ++guard) {
        const UiWidget* parent = screen->container().get_pull();
        if (!parent || parent == root) {
            break;
        }
        screen = parent;
    }
    get_log("new front end: unknown screen - the menu %08X (%s), its screen %08X:", id_of_element(menu), why.c_str(),
            id_of_element(screen));
    int budget = kScreenBudget;
    const UiWidget* one = screen;
    std::array<char, kTextLineSize> line{};
    text::format_to(line, "%s %08X", current_type_name(type_of(one)) ? current_type_name(type_of(one)) : "?",
                    id_of_element(one));
    get_log("new front end: unknown screen %s", line.data());
    dump_tree(first_child(screen), 1, &budget);
}

} // namespace internal
namespace {

uint32_t v_menu_type()
{
    static const uint32_t kType = name_hash("VMenu");
    return kType;
}
uint32_t h_menu_type()
{
    static const uint32_t kType = name_hash("HMenu");
    return kType;
}

} // namespace
namespace internal {

// The on-screen keyboard around `menu` (a row of keys - an HMenu - in a VMenu of such rows): the VMenu, else null.
UiWidget* keyboard_of(UiWidget* menu)
{
    if (!menu || type_of(menu) != h_menu_type()) {
        return nullptr;
    }
    UiWidget* parent = menu->container().get_pull();
    if (!parent || type_of(parent) != v_menu_type()) {
        return nullptr;
    }
    int rows = 0;
    int singles = 0;
    for (const UiWidget* row = first_child(parent); row; row = get_next(row)) {
        if (type_of(row) != h_menu_type()) {
            continue;
        }
        ++rows;
        for (const UiWidget* key = first_child(row); key; key = get_next(key)) {
            std::vector<std::string> texts;
            int budget = kKeyTextBudget;
            collect_texts(key, &texts, {}, &budget, false);
            for (const std::string& text : texts) {
                singles += text.size() == 1 ? 1 : 0;
            }
        }
    }
    return rows >= 3 && singles >= kMinSingles ? parent : nullptr;
}

// The keyboard read: its rows of keys (a key's words: the last that isn't a button tag, e.g. "Backspace"), the key
// selected, the text typed (the first row that isn't keys - its text, the cursor's "_" left in). `active`: the menu
// whose keyboard it is (keyboard_of).
mirror::MenuRead read_keyboard(UiWidget* active)
{
    const UiWidget* keys = keyboard_of(active);
    mirror::MenuRead read;
    read.found = true;
    read.keyboard = true;
    read.menu_id_ = id_of_element(keys);
    read.menu_key_ = keys;
    read.in_level_ = screens_over_level();
    int row = 0;
    bool entry_read = false;
    for (const UiWidget* child = first_child(keys); child; child = get_next(child)) {
        if (type_of(child) != h_menu_type()) {
            if (!entry_read) {
                std::vector<std::string> texts;
                int budget = kChildTextBudget;
                collect_texts(child, &texts, {}, &budget, false);
                if (!texts.empty()) {
                    read.entry = texts.front();
                }
                entry_read = true;
            }
            continue;
        }
        std::vector<std::string> key_row;
        for (const UiWidget* key = first_child(child); key; key = get_next(key)) {
            std::vector<std::string> texts;
            int budget = kKeyTextBudget; // (a wide key: a container of a score of cap sprites before its words)
            collect_texts(key, &texts, {}, &budget, false);
            std::string label;
            for (const std::string& text : texts) {
                if (!(text.size() >= 2 && core::at(text, 0) == '\\')) {
                    label = text;
                }
            }
            key_row.push_back(label);
        }
        if (child == active) {
            read.key_row_ = row;
            read.key_col_ = menu_reading::selected_index(active);
        }
        read.keys.push_back(std::move(key_row));
        ++row;
    }
    if (UiWidget* title = game_screens::get_find(name_hash("title_text"))) {
        if (type_of(title) == text_type() && core::down_cast<LabelWidget>(title)->chars() && get_visible(title)) {
            read.title = core::down_cast<LabelWidget>(title)->chars();
        }
    }
    return read;
}

} // namespace internal
namespace {

// The d-pad's directions in words (the game's arrow glyphs), null for any other button.
const char* direction_words(int button)
{
    switch (button) {
    case kButtonDown:
        return text_tools::kKeyDown;
    case kButtonRight:
        return text_tools::kKeyRight;
    case kButtonLeft:
        return text_tools::kKeyLeft;
    case kButtonUp:
        return text_tools::kKeyUp;
    case kButtonDownRight:
        return text_tools::kKeyDownRight; // (the grab tricks' order: Down, Down-Left \bc, Down-Right \ba, ... Up-Left
    case kButtonUpLeft:
        return text_tools::kKeyUpLeft; // \bb, Up-Right \bd)
    case kButtonDownLeft:
        return text_tools::kKeyDownLeft;
    case kButtonUpRight:
        return text_tools::kKeyUpRight;
    default:
        return nullptr;
    }
}

// A key's name as the game spells it in words (sio::key_name_words - one table with the game's own text, round BATCH9).
std::string key_words(const std::string& name) { return sio::key_name_words(name); }

} // namespace
namespace internal {

// A button tag in the new front end's words (round FEFIX). With a pad, the pad's button names its own hints use ("A
// Select", "B Back", "LB RB Group"): the explicit tags (\b<d>) read without the keyboard's reading of m-t
// (gfx/glyphs.cpp: m-p the face buttons, q-t the shoulders), the meta tags (\m<d>) through the meta map - THPS4's the
// same as THUG2's (round FEFIX's audit). The game's button numbers: 0 grind, 1 flip, 2 grab, 3 ollie (input/device.cpp's
// play_key) - Y X B A -, 4-7 and 10-13 the d-pad's, 8 Start, 9 Select, 14 / 15 the triggers, 16 / 17 the bumpers, 0x12
// both triggers, 22 / 23 the keyboard's accept / cancel (A / B). With the keyboard (the game's own test: no glyphs then),
// the key the button is on, as the game reads it, in words: the game's PC text spelled its short key names - "SB", "LA",
// "LC" (the space bar, left Alt, left Ctrl) - that read as broken escapes. The d-pad's directions are words either way.
std::string pad_button_label_for(mirror::ButtonTag button_tag)
{
    const char tag = button_tag.tag;
    const char digit = button_tag.digit;
    const bool keyboard = sio::using_keyboard() && !render::prefer_glyphs();
    int button = 0;
    if (tag == 'm' || tag == 'M') {
        button = text::hex_digit_value(render::button_glyph(digit));
    } else if (keyboard) {
        button = static_cast<int>(render::button_for_tag(digit));
    } else {
        switch (digit) {
        case 'm':
        case 'M':
            button = kButtonA;
            break;
        case 'n':
        case 'N':
            button = kButtonB;
            break;
        case 'o':
        case 'O':
            button = kButtonX;
            break;
        case 'p':
        case 'P':
            button = kButtonY;
            break;
        case 'q':
        case 'Q':
            button = kButtonLeftTrigger;
            break;
        case 'r':
        case 'R':
            button = kButtonRightTrigger;
            break;
        case 's':
        case 'S':
            button = kButtonLeftBumper;
            break;
        case 't':
        case 'T':
            button = kButtonRightBumper;
            break;
        default:
            button = text::hex_digit_value(digit);
            break;
        }
    }
    if (const char* direction = direction_words(button)) {
        return direction;
    }
    if (keyboard) {
        const char* name = sio::get_button_key_name(button);
        return key_words(name ? name : "");
    }
    switch (button) {
    case kButtonY:
        return text_tools::kPadY;
    case kButtonX:
        return text_tools::kPadX;
    case kButtonB:
    case kButtonCancelKey:
        return text_tools::kPadB;
    case kButtonA:
    case kButtonAcceptKey:
        return text_tools::kPadA;
    case kButtonStartPad:
        return text_tools::kPadStart;
    case kButtonSelectPad:
        return text_tools::kPadSelect;
    case kButtonLeftTrigger:
        return text_tools::kPadLT;
    case kButtonRightTrigger:
        return text_tools::kPadRT;
    case kButtonLeftBumper:
        return text_tools::kPadLB;
    case kButtonRightBumper:
        return text_tools::kPadRB;
    case kButtonBothTriggers:
        return text_tools::kPadBothTriggers;
    default:
        break;
    }
    const char* name = sio::get_button_key_name(button);
    return key_words(name ? name : "");
}

} // namespace internal
} // namespace frontend::new_frontend
