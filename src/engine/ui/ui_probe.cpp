// NOT ORIGINAL - the UI probe (ours; see ui_probe.h): Dear ImGui's test-engine hooks noting what was drawn, and the
// automation channel's virtual mouse and keyboard.

#include "engine/ui/ui_probe.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "engine/pad_input/input_event.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "platform/sdl_window.h"

namespace frontend::ui_probe {

namespace {

constexpr Uint64 kStepMs = 80;        // a queued step's least time after the one before
constexpr std::size_t kKeptEvents = 256; // the virtual devices' events kept for contexts not yet given them
constexpr int kScancodes = 512;
// The item state bits the test engine's ImGuiItemStatusFlags add (imgui_internal.h, under IMGUI_ENABLE_TEST_ENGINE -
// the imgui target is built with it; this file isn't).
constexpr uint32_t kOpenable = 1U << 20;
constexpr uint32_t kOpened = 1U << 21;
constexpr uint32_t kCheckable = 1U << 22;
constexpr uint32_t kChecked = 1U << 23;

struct Item {
    ImGuiID id = 0;
    ImRect rect;
    bool visible = false;
    bool disabled = false;
    uint32_t status = 0;
    std::string window;
    std::string label;
};

struct Record {
    std::vector<Item> building;
    std::vector<Item> last;
    std::map<ImGuiID, std::size_t> index; // (building's)
    uint64_t applied = 0;                 // the last virtual event given to this context
    std::string name;                     // its first window's name of the last frame ("" none)
};

enum class EventKind : uint8_t { kPos, kButton, kWheel, kKey, kText };
struct Event {
    uint64_t serial = 0;
    EventKind kind{};
    float x = 0.0F;
    float y = 0.0F;
    int button = 0;
    bool down = false;
    int scancode = 0;
    std::string text;
};

struct Step {
    enum class Kind : uint8_t { kMove, kButton, kWheel, kKey, kText, kWait } kind{};
    float x = 0.0F;
    float y = 0.0F;
    int button = 0;
    bool down = false;
    int scancode = 0;
    std::string text;
};

struct Probe {
    bool on = false;
    std::map<ImGuiContext*, Record> records;
    ImGuiContext* main = nullptr; // the context the commands look at (the last one that drew items with a window)
    // the virtual devices
    bool mouse_used = false;
    float x = 0.0F;
    float delivered_x = 0.0F; // (where the last move event left the mouse: its dx / dy)
    float delivered_y = 0.0F;
    float y = 0.0F;
    uint32_t buttons = 0; // input::kMouseLeftMask...
    std::array<uint8_t, kScancodes> keys{};
    bool any_key = false;
    std::deque<Event> events;
    uint64_t serial = 0;
    std::deque<Step> queue;
    Uint64 last_step = 0;
    std::vector<uint8_t> merged; // keys(): the real keyboard with the virtual keys added
};

Probe& probe()
{
    static Probe state;
    return state;
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// A label as shown (the part before "##"; "###" ids too).
std::string shown(const std::string& label)
{
    const std::size_t hashes = label.find("##");
    return hashes == std::string::npos ? label : label.substr(0, hashes);
}

ImGuiKey imgui_key(int scancode)
{
    if (scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z) {
        return static_cast<ImGuiKey>(ImGuiKey_A + (scancode - SDL_SCANCODE_A));
    }
    if (scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_9) {
        return static_cast<ImGuiKey>(ImGuiKey_1 + (scancode - SDL_SCANCODE_1));
    }
    if (scancode >= SDL_SCANCODE_F1 && scancode <= SDL_SCANCODE_F12) {
        return static_cast<ImGuiKey>(ImGuiKey_F1 + (scancode - SDL_SCANCODE_F1));
    }
    switch (scancode) {
    case SDL_SCANCODE_0: return ImGuiKey_0;
    case SDL_SCANCODE_RETURN: return ImGuiKey_Enter;
    case SDL_SCANCODE_ESCAPE: return ImGuiKey_Escape;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;
    case SDL_SCANCODE_INSERT: return ImGuiKey_Insert;
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_RCTRL: return ImGuiKey_RightCtrl;
    case SDL_SCANCODE_LSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_RSHIFT: return ImGuiKey_RightShift;
    case SDL_SCANCODE_LALT: return ImGuiKey_LeftAlt;
    case SDL_SCANCODE_RALT: return ImGuiKey_RightAlt;
    case SDL_SCANCODE_LEFTBRACKET: return ImGuiKey_LeftBracket;
    case SDL_SCANCODE_RIGHTBRACKET: return ImGuiKey_RightBracket;
    case SDL_SCANCODE_MINUS: return ImGuiKey_Minus;
    case SDL_SCANCODE_EQUALS: return ImGuiKey_Equal;
    case SDL_SCANCODE_GRAVE: return ImGuiKey_GraveAccent;
    case SDL_SCANCODE_SLASH: return ImGuiKey_Slash;
    case SDL_SCANCODE_PERIOD: return ImGuiKey_Period;
    case SDL_SCANCODE_COMMA: return ImGuiKey_Comma;
    default: return ImGuiKey_None;
    }
}

ImGuiKey modifier_of(int scancode)
{
    switch (scancode) {
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL: return ImGuiMod_Ctrl;
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT: return ImGuiMod_Shift;
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT: return ImGuiMod_Alt;
    default: return ImGuiKey_None;
    }
}

void push_event(Event event)
{
    Probe& state = probe();
    event.serial = ++state.serial;
    state.events.push_back(std::move(event));
    while (state.events.size() > kKeptEvents) {
        state.events.pop_front();
    }
}

// The modifier keys the probe holds, as the engine's events give them (input_event.h).
uint16_t modifiers_held()
{
    const Probe& state = probe();
    const auto held = [&state](SDL_Scancode left, SDL_Scancode right) {
        return state.keys.at(static_cast<std::size_t>(left)) != 0 || state.keys.at(static_cast<std::size_t>(right)) != 0;
    };
    uint16_t modifiers = 0;
    if (held(SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT)) {
        modifiers |= input::kModifierShift;
    }
    if (held(SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL)) {
        modifiers |= input::kModifierCtrl;
    }
    if (held(SDL_SCANCODE_LALT, SDL_SCANCODE_RALT)) {
        modifiers |= input::kModifierAlt;
    }
    return modifiers;
}

// The step as the engine's input event too (input::deliver): the handlers that read events rather than the devices'
// state - the level editor's Scene, the menus - see the probe's mouse and keys as the window's. (No source event with
// it: Dear ImGui has the probe's own, feed.)
void deliver_event(const Step& step)
{
    const Probe& state = probe();
    input::Event event;
    SDL_Window* window = sys::sdl_window();
    event.window = (window != nullptr) ? SDL_GetWindowID(window) : 0;
    event.x = static_cast<int>(state.x);
    event.y = static_cast<int>(state.y);
    event.modifiers = modifiers_held();
    switch (step.kind) {
    case Step::Kind::kMove:
        event.type = input::EventType::kMouseMotion;
        event.dx = static_cast<int>(step.x - state.delivered_x);
        event.dy = static_cast<int>(step.y - state.delivered_y);
        break;
    case Step::Kind::kButton:
        event.type = step.down ? input::EventType::kMouseButtonDown : input::EventType::kMouseButtonUp;
        event.button = static_cast<uint8_t>(step.button == 0 ? input::kMouseLeft
                                            : step.button == 1 ? input::kMouseRight
                                                               : input::kMouseMiddle);
        break;
    case Step::Kind::kWheel: event.type = input::EventType::kMouseWheel; event.wheel = static_cast<int>(step.y); break;
    case Step::Kind::kKey:
        event.type = step.down ? input::EventType::kKeyDown : input::EventType::kKeyUp;
        event.key = step.scancode;
        break;
    case Step::Kind::kText:
    case Step::Kind::kWait: return;
    }
    input::deliver(event);
}

// A step done now: the devices' state changed and the change kept as an event for every context.
void apply(const Step& step)
{
    Probe& state = probe();
    if (step.kind == Step::Kind::kMove) {
        state.delivered_x = state.x;
        state.delivered_y = state.y;
    }
    switch (step.kind) {
    case Step::Kind::kMove:
        state.mouse_used = true;
        state.x = step.x;
        state.y = step.y;
        push_event({.kind = EventKind::kPos, .x = step.x, .y = step.y});
        break;
    case Step::Kind::kButton: {
        state.mouse_used = true;
        const uint32_t mask = 1U << static_cast<uint32_t>(step.button);
        state.buttons = step.down ? (state.buttons | mask) : (state.buttons & ~mask);
        push_event({.kind = EventKind::kButton, .button = step.button, .down = step.down});
        break;
    }
    case Step::Kind::kWheel: push_event({.kind = EventKind::kWheel, .y = step.y}); break;
    case Step::Kind::kKey:
        if (step.scancode > 0 && step.scancode < kScancodes) {
            state.keys.at(static_cast<std::size_t>(step.scancode)) = step.down ? 1 : 0;
            state.any_key = std::ranges::any_of(state.keys, [](uint8_t k) { return k != 0; });
        }
        push_event({.kind = EventKind::kKey, .down = step.down, .scancode = step.scancode});
        break;
    case Step::Kind::kText: push_event({.kind = EventKind::kText, .text = step.text}); break;
    case Step::Kind::kWait: break;
    }
    deliver_event(step);
}

void advance()
{
    Probe& state = probe();
    const Uint64 now = SDL_GetTicks();
    if (state.queue.empty() || now - state.last_step < kStepMs) {
        return;
    }
    apply(state.queue.front());
    state.queue.pop_front();
    state.last_step = now;
}

// The virtual events this context hasn't had, in order (the position again each frame while the mouse is ours: a real
// mouse over the window doesn't take it away).
void feed(Record& record)
{
    Probe& state = probe();
    ImGuiIO& io = ImGui::GetIO();
    for (const Event& event : state.events) {
        if (event.serial <= record.applied) {
            continue;
        }
        switch (event.kind) {
        case EventKind::kPos: break; // (below)
        case EventKind::kButton:
            io.AddMousePosEvent(state.x, state.y);
            io.AddMouseButtonEvent(event.button, event.down);
            break;
        case EventKind::kWheel: io.AddMouseWheelEvent(0.0F, event.y); break;
        case EventKind::kKey: {
            const ImGuiKey modifier = modifier_of(event.scancode);
            if (modifier != ImGuiKey_None) {
                io.AddKeyEvent(modifier, event.down);
            }
            const ImGuiKey key = imgui_key(event.scancode);
            if (key != ImGuiKey_None) {
                io.AddKeyEvent(key, event.down);
            }
            break;
        }
        case EventKind::kText: io.AddInputCharactersUTF8(event.text.c_str()); break;
        }
        record.applied = event.serial;
    }
    if (state.mouse_used) {
        io.AddMouseViewportEvent(0);
        io.AddMousePosEvent(state.x, state.y);
    }
}

Record* main_record()
{
    Probe& state = probe();
    const auto found = state.records.find(state.main);
    return found == state.records.end() ? nullptr : &found->second;
}

// The items whose shown label is `want` (any case), else those holding it; in `window` (a part of its name) if given.
std::vector<const Item*> find_items(const std::string& want, const std::string& window)
{
    std::vector<const Item*> exact;
    std::vector<const Item*> partial;
    const Record* record = main_record();
    if (record == nullptr) {
        return {};
    }
    const std::string key = lower(want);
    for (const Item& item : record->last) {
        if (item.label.empty() || !item.visible) {
            continue;
        }
        if (!window.empty() && lower(item.window).find(lower(window)) == std::string::npos) {
            continue;
        }
        const std::string label = lower(shown(item.label));
        if (label == key || lower(item.label) == key) {
            exact.push_back(&item);
        } else if (label.find(key) != std::string::npos) {
            partial.push_back(&item);
        }
    }
    // (the best first: the label as typed, any case after; an item before a window of that name - a dialog titled
    // "Reset Level" with its button "Reset level")
    std::vector<const Item*>& found = exact.empty() ? partial : exact;
    const auto rank = [&want](const Item* item) {
        const bool same_case = shown(item->label) == want || item->label == want;
        const bool window = item->label == item->window;
        return (same_case ? 0 : 2) + (window ? 1 : 0);
    };
    std::ranges::stable_sort(found, [&rank](const Item* a, const Item* b) { return rank(a) < rank(b); });
    return found;
}

std::string describe(const Item& item)
{
    char rect[96];
    std::snprintf(rect, sizeof(rect), "%.0f,%.0f %.0fx%.0f", item.rect.Min.x, item.rect.Min.y, item.rect.GetWidth(),
                  item.rect.GetHeight());
    std::string text = "\"" + item.label + "\" [" + item.window + "] " + rect;
    if (item.disabled) {
        text += " disabled";
    }
    if ((item.status & kCheckable) != 0U) {
        text += (item.status & kChecked) != 0U ? " checked" : " unchecked";
    }
    if ((item.status & kOpenable) != 0U) {
        text += (item.status & kOpened) != 0U ? " open" : " closed";
    }
    if (!item.visible) {
        text += " hidden";
    }
    return text;
}

bool parse_chord(const std::string& text, int* scancode, std::vector<int>* modifiers)
{
    std::string rest = text;
    while (true) {
        const std::size_t plus = rest.find('+');
        if (plus == std::string::npos || plus == 0 || plus + 1 >= rest.size()) {
            break;
        }
        const std::string mod = lower(rest.substr(0, plus));
        if (mod == "ctrl" || mod == "control") {
            modifiers->push_back(SDL_SCANCODE_LCTRL);
        } else if (mod == "shift") {
            modifiers->push_back(SDL_SCANCODE_LSHIFT);
        } else if (mod == "alt") {
            modifiers->push_back(SDL_SCANCODE_LALT);
        } else {
            return false;
        }
        rest = rest.substr(plus + 1);
    }
    const std::string name = lower(rest);
    SDL_Scancode code = SDL_GetScancodeFromName(rest.c_str());
    if (name == "enter") {
        code = SDL_SCANCODE_RETURN;
    } else if (name == "esc") {
        code = SDL_SCANCODE_ESCAPE;
    } else if (name == "del") {
        code = SDL_SCANCODE_DELETE;
    } else if (name == "ctrl") {
        code = SDL_SCANCODE_LCTRL;
    } else if (name == "shift") {
        code = SDL_SCANCODE_LSHIFT;
    } else if (name == "alt") {
        code = SDL_SCANCODE_LALT;
    }
    *scancode = code;
    return code != SDL_SCANCODE_UNKNOWN;
}

void queue_click(float x, float y, int button, int count)
{
    std::deque<Step>& queue = probe().queue;
    queue.push_back({.kind = Step::Kind::kMove, .x = x, .y = y});
    queue.push_back({.kind = Step::Kind::kWait});
    for (int i = 0; i < count; ++i) {
        queue.push_back({.kind = Step::Kind::kButton, .button = button, .down = true});
        queue.push_back({.kind = Step::Kind::kButton, .button = button, .down = false});
    }
    queue.push_back({.kind = Step::Kind::kWait});
}

int button_of(const std::string& word)
{
    if (word == "right" || word == "r") {
        return 1;
    }
    if (word == "middle" || word == "m") {
        return 2;
    }
    return 0;
}

constexpr const char* kHelp =
    "ui windows | ui items [text] [@window] | ui find <label> [@window] | ui click <label> [@window] [right|double] | "
    "ui hover <label> [@window] | ui mouse <x> <y> | ui clickat <x> <y> [right|double] | ui down|up [left|right|middle] | "
    "ui drag <x0> <y0> <x1> <y1> [right|middle] | ui wheel <steps> | ui key <chord> | ui keydown|keyup <chord> | "
    "ui text <text> | ui focus | ui busy | ui release";

} // namespace

void enable() { probe().on = true; }
bool on() { return probe().on; }

void begin_frame(ImGuiContext* context)
{
    Probe& state = probe();
    if (!state.on || context == nullptr) {
        return;
    }
    context->TestEngineHookItems = true;
    Record& record = state.records[context];
    record.last = std::move(record.building);
    record.building.clear();
    record.index.clear();
    // the context the commands look at: the one with the most windows drawn (the editor's over a console's)
    std::size_t best = 0;
    for (const auto& [other, other_record] : state.records) {
        if (other == state.main) {
            best = other_record.last.size();
        }
    }
    if (state.main == nullptr || record.last.size() > best) {
        state.main = context;
    }
    advance();
    feed(record);
}

bool mouse(input::MouseState* out)
{
    const Probe& state = probe();
    if (!state.on || !state.mouse_used) {
        return false;
    }
    out->x = static_cast<int>(state.x);
    out->y = static_cast<int>(state.y);
    out->buttons = state.buttons;
    return true;
}

input::KeyState keys(input::KeyState real)
{
    Probe& state = probe();
    if (!state.on || !state.any_key) {
        return real;
    }
    state.merged.assign(real.begin(), real.end());
    if (state.merged.size() < kScancodes) {
        state.merged.resize(kScancodes, 0);
    }
    for (std::size_t i = 0; i < kScancodes; ++i) {
        state.merged.at(i) = static_cast<uint8_t>(state.merged.at(i) | state.keys.at(i));
    }
    return {state.merged.data(), state.merged.size()};
}

std::string command(const std::string& line)
{
    Probe& state = probe();
    if (!state.on) {
        return "the UI probe is off (the automation channel's only)";
    }
    std::istringstream in(line);
    std::vector<std::string> words;
    for (std::string word; in >> word;) {
        words.push_back(word);
    }
    // (`ui` itself may lead)
    if (!words.empty() && lower(words.front()) == "ui") {
        words.erase(words.begin());
    }
    if (words.empty() || lower(words.front()) == "help") {
        return kHelp;
    }
    const std::string verb = lower(words.front());
    // the label: the words after the verb up to an @window / an option word
    std::string label;
    std::string window;
    int button = 0;
    int count = 1;
    for (std::size_t i = 1; i < words.size(); ++i) {
        const std::string& word = words.at(i);
        if (word.starts_with("@")) {
            window = word.substr(1);
            for (std::size_t j = i + 1; j < words.size(); ++j) { // (a window's name with spaces: the rest)
                window += " " + words.at(j);
            }
            break;
        }
        if ((verb == "click" || verb == "clickat") && (word == "right" || word == "double")) {
            if (word == "right") {
                button = 1;
            } else {
                count = 2;
            }
            continue;
        }
        label += (label.empty() ? "" : " ") + word;
    }
    const auto number = [&](std::size_t at, float* out) {
        if (at >= words.size()) {
            return false;
        }
        char* end = nullptr;
        *out = std::strtof(words.at(at).c_str(), &end);
        return end != words.at(at).c_str();
    };
    if (verb == "windows") {
        std::string out;
        if (ImGuiContext* context = state.main) {
            for (ImGuiWindow* window_of : context->Windows) {
                if (window_of->Active && !window_of->Hidden) {
                    char text[200];
                    std::snprintf(text, sizeof(text), "%s @ %.0f,%.0f %.0fx%.0f\n", window_of->Name, window_of->Pos.x,
                                  window_of->Pos.y, window_of->Size.x, window_of->Size.y);
                    out += text;
                }
            }
        }
        return out.empty() ? "no windows" : out;
    }
    if (verb == "items" || verb == "find") {
        std::string out;
        int listed = 0;
        if (verb == "find") {
            for (const Item* item : find_items(label, window)) {
                out += describe(*item) + "\n";
                ++listed;
            }
        } else if (const Record* record = main_record()) {
            const std::string key = lower(label);
            for (const Item& item : record->last) {
                if (item.label.empty() || !item.visible) {
                    continue;
                }
                if (!window.empty() && lower(item.window).find(lower(window)) == std::string::npos) {
                    continue;
                }
                if (!key.empty() && lower(item.label).find(key) == std::string::npos) {
                    continue;
                }
                out += describe(item) + "\n";
                ++listed;
            }
        }
        return listed == 0 ? "none" : out;
    }
    if (verb == "click" || verb == "hover") {
        const std::vector<const Item*> found = find_items(label, window);
        if (found.empty()) {
            return "error: no item \"" + label + "\"" + (window.empty() ? "" : " in " + window);
        }
        const Item& item = *found.front();
        const ImVec2 centre = item.rect.GetCenter();
        if (verb == "hover") {
            state.queue.push_back({.kind = Step::Kind::kMove, .x = centre.x, .y = centre.y});
        } else {
            queue_click(centre.x, centre.y, button, count);
        }
        return std::string(item.disabled ? "warning: disabled " : "ok ") + describe(item) +
               (found.size() > 1 ? " (" + std::to_string(found.size()) + " matched, the first)" : "");
    }
    float x = 0.0F;
    float y = 0.0F;
    if (verb == "mouse" || verb == "clickat") {
        if (!number(1, &x) || !number(2, &y)) {
            return "error: ui " + verb + " <x> <y>";
        }
        if (verb == "mouse") {
            state.queue.push_back({.kind = Step::Kind::kMove, .x = x, .y = y});
        } else {
            queue_click(x, y, button, count);
        }
        return "ok";
    }
    if (verb == "down" || verb == "up") {
        const int which = words.size() > 1 ? button_of(lower(words.at(1))) : 0;
        state.queue.push_back({.kind = Step::Kind::kButton, .button = which, .down = verb == "down"});
        return "ok";
    }
    if (verb == "drag") {
        float x1 = 0.0F;
        float y1 = 0.0F;
        if (!number(1, &x) || !number(2, &y) || !number(3, &x1) || !number(4, &y1)) {
            return "error: ui drag <x0> <y0> <x1> <y1> [right|middle]";
        }
        const int which = words.size() > 5 ? button_of(lower(words.at(5))) : 0;
        constexpr int kDragSteps = 8;
        state.queue.push_back({.kind = Step::Kind::kMove, .x = x, .y = y});
        state.queue.push_back({.kind = Step::Kind::kButton, .button = which, .down = true});
        for (int i = 1; i <= kDragSteps; ++i) {
            const float t = static_cast<float>(i) / kDragSteps;
            state.queue.push_back({.kind = Step::Kind::kMove, .x = x + ((x1 - x) * t), .y = y + ((y1 - y) * t)});
        }
        state.queue.push_back({.kind = Step::Kind::kButton, .button = which, .down = false});
        return "ok";
    }
    if (verb == "wheel") {
        if (!number(1, &y)) {
            return "error: ui wheel <steps>";
        }
        state.queue.push_back({.kind = Step::Kind::kWheel, .y = y});
        return "ok";
    }
    if (verb == "key" || verb == "keydown" || verb == "keyup") {
        int scancode = 0;
        std::vector<int> modifiers;
        if (words.size() < 2 || !parse_chord(words.at(1), &scancode, &modifiers)) {
            return "error: ui " + verb + " <chord> (Ctrl+Z, F5, Escape, Enter, Delete, Shift+A...)";
        }
        if (verb != "keyup") {
            for (int modifier : modifiers) {
                state.queue.push_back({.kind = Step::Kind::kKey, .down = true, .scancode = modifier});
            }
            state.queue.push_back({.kind = Step::Kind::kKey, .down = true, .scancode = scancode});
        }
        if (verb != "keydown") {
            state.queue.push_back({.kind = Step::Kind::kWait});
            state.queue.push_back({.kind = Step::Kind::kKey, .down = false, .scancode = scancode});
            for (auto it = modifiers.rbegin(); it != modifiers.rend(); ++it) {
                state.queue.push_back({.kind = Step::Kind::kKey, .down = false, .scancode = *it});
            }
        }
        return "ok";
    }
    if (verb == "text") {
        const std::size_t at = line.find("text");
        const std::size_t from = line.find_first_not_of(' ', at + 4);
        state.queue.push_back({.kind = Step::Kind::kText, .text = from == std::string::npos ? "" : line.substr(from)});
        return "ok";
    }
    if (verb == "focus") {
        // (the main context's focused window, the item taking the keys and whether ImGui wants them)
        ImGuiContext* context = state.main;
        if (context == nullptr) {
            return "no UI";
        }
        const ImGuiWindow* focused = context->NavWindow;
        std::array<char, 256> text{};
        std::snprintf(text.data(), text.size(), "focused %s; active id %08X; wants keys %s, text %s",
                      focused != nullptr ? focused->Name : "(none)", context->ActiveId,
                      context->IO.WantCaptureKeyboard ? "yes" : "no", context->IO.WantTextInput ? "yes" : "no");
        return text.data();
    }
    if (verb == "busy") {
        return state.queue.empty() ? "idle" : "busy " + std::to_string(state.queue.size());
    }
    if (verb == "release") {
        state.queue.clear();
        for (std::size_t i = 0; i < kScancodes; ++i) {
            if (state.keys.at(i) != 0) {
                apply({.kind = Step::Kind::kKey, .down = false, .scancode = static_cast<int>(i)});
            }
        }
        for (int b = 0; b < 3; ++b) {
            if ((state.buttons & (1U << static_cast<uint32_t>(b))) != 0U) {
                apply({.kind = Step::Kind::kButton, .button = b, .down = false});
            }
        }
        state.mouse_used = false;
        return "ok";
    }
    return std::string("error: ") + kHelp;
}

} // namespace frontend::ui_probe

// --- Dear ImGui's test-engine hooks (imgui_internal.h; called only for a context whose TestEngineHookItems is set -
// begin_frame sets it) ------------------------------------------------------------------------------------------------

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* item_data)
{
    using namespace frontend::ui_probe;
    auto& records = probe().records;
    const auto found = records.find(ctx);
    if (found == records.end() || id == 0) {
        return;
    }
    Record& record = found->second;
    Item item;
    item.id = id;
    item.rect = bb;
    ImGuiWindow* window = ctx->CurrentWindow;
    if (window != nullptr) {
        item.window = window->Name;
        ImRect clip = window->ClipRect;
        if (item_data != nullptr && (item_data->StatusFlags & ImGuiItemStatusFlags_HasClipRect) != 0) {
            clip = item_data->ClipRect;
        }
        item.visible = clip.Overlaps(bb) && !window->Hidden && !window->SkipItems;
    }
    if (item_data != nullptr) {
        item.disabled = (item_data->ItemFlags & ImGuiItemFlags_Disabled) != 0;
    }
    const auto at = record.index.find(id);
    if (at != record.index.end()) {
        std::string label = std::move(record.building.at(at->second).label);
        record.building.at(at->second) = std::move(item);
        record.building.at(at->second).label = std::move(label);
        return;
    }
    record.index.emplace(id, record.building.size());
    record.building.push_back(std::move(item));
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID id, const char* label, ImGuiItemStatusFlags flags)
{
    using namespace frontend::ui_probe;
    auto& records = probe().records;
    const auto found = records.find(ctx);
    if (found == records.end() || label == nullptr) {
        return;
    }
    Record& record = found->second;
    const auto at = record.index.find(id);
    if (at == record.index.end()) {
        return;
    }
    Item& item = record.building.at(at->second);
    item.label = label;
    item.status = static_cast<uint32_t>(flags);
}

void ImGuiTestEngineHook_Log(ImGuiContext* /*ctx*/, const char* /*fmt*/, ...) {}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext* /*ctx*/, ImGuiID /*id*/) { return nullptr; }
