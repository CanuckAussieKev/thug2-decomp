// The test-automation channel's reports (devtools/automation.h): a command described, the status as JSON. NOT
// ORIGINAL.

#include "devtools/automation.h"
#include <windows.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <array>
#include <span>
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"

namespace frontend::automation {
namespace {

constexpr char32_t kFirstPrintableChar = 0x20;
constexpr char32_t kDeleteChar = 0x7F;
constexpr std::size_t kEscapeTextSize = 8;

constexpr std::size_t kNumberTextSize = 32;

std::string json_string(const std::string& text)
{
    std::string out = "\"";
    for (const char character : text) {
        auto u = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\') {
            out += '\\';
            out += character;
        } else if (u < kFirstPrintableChar || u >= kDeleteChar) {
            std::array<char, kEscapeTextSize> escaped{};
            text::format_to(escaped, "\\u%04x", u);
            out += escaped.data();
        } else {
            out += character;
        }
    }
    return out + "\"";
}

std::string json_list(const std::vector<std::string>& items)
{
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        out += ((i != 0U) ? ", " : "") + json_string(::core::at(items, i));
    }
    return out + "]";
}

} // namespace

std::string describe(const OrderCode& command)
{
    switch (command.op) {
    case Op::kRun: {
        std::string text = "run " + command.target;
        for (const Param& param : command.params) {
            text += " ";
            if (param.kind == Param::Kind::kBitMark) {
                text += param.text;
            } else {
                text += param.name + "=" + (param.kind == Param::Kind::kChars ? "\"" + param.text + "\"" : param.text);
            }
        }
        return text;
    }
    case Op::kChoose:
        return "choose " + command.target;
    case Op::kFocus:
        return "focus " + command.target;
    case Op::kPress:
        return "press " + command.target + " " + std::to_string(command.frames);
    case Op::kHold:
        return "hold " + command.target + " " + std::to_string(command.frames);
    case Op::kStick:
        return "stick " + std::to_string(::core::at(command.numbers, 0)) + " " + std::to_string(::core::at(command.numbers, 1)) + " " +
               std::to_string(command.frames);
    case Op::kStall:
        return "wait " + std::to_string(command.frames);
    case Op::kWaitFor: {
        static const auto kConditions =
            std::to_array<const char*>({"?", "ready", "frontend", "ingame", "level", "menu", "focus", "fe", "pt", "lan", "lanplayers"});
        std::string text = std::string("waitfor ") + ::core::at(kConditions, static_cast<int>(command.condition));
        if (!command.target.empty()) {
            text += " " + command.target;
        }
        return text;
    }
    case Op::kStageMap:
        return "level " + command.target;
    case Op::kEcho:
        return "echo " + command.target;
    case Op::kConsole:
        return "console " + command.target;
    case Op::kFrontend:
        return "fe " + command.target;
    case Op::kQuit:
        return "quit";
    case Op::kLan: {
        std::string text = command.target;
        for (const Param& param : command.params) {
            text += " " + param.text;
        }
        return text;
    }
    case Op::kScreenshot:
        return command.target.empty() ? std::string("screenshot") : "screenshot " + command.target;
    case Op::kWhere:
        return "where";
    case Op::kSkater:
        return "skater";
    case Op::kStill:
        return "still " + std::to_string(command.frames);
    case Op::kStillObject:
        return "still_object " + command.target;
    case Op::kObjects:
        return "objects";
    case Op::kScore:
        return "score " + std::to_string(command.frames);
    case Op::kBail:
        return "bail " + command.target;
    case Op::kGoal:
        return "goal " + command.target;
    case Op::kClip:
        return "clip " + command.target;
    case Op::kCrash:
        return "crash " + command.target;
    case Op::kJumpTo:
    case Op::kViewCam: {
        if (command.target == "off") {
            return "camera off";
        }
        std::string text = command.op == Op::kJumpTo ? "teleport" : "camera";
        const bool air = command.op == Op::kJumpTo && command.target == "air"; // (its speed the last number)
        for (std::size_t i = 0; i < command.numbers.size(); ++i) {
            std::array<char, kNumberTextSize> value{};
            if (air && i + 1 == command.numbers.size()) {
                text::format_to(value, " board air %g", static_cast<double>(::core::at(command.numbers, i)));
            } else {
                text::format_to(value, " %g", static_cast<double>(::core::at(command.numbers, i)));
            }
            text += value.data();
        }
        if (command.op == Op::kJumpTo && command.target == "board") {
            text += " board";
        }
        if (command.op == Op::kJumpTo && !command.relative_to.empty()) {
            text += " on " + command.relative_to;
        }
        return text;
    }
    case Op::kCapture:
        return "capture " + std::to_string(command.frames) + (command.target.empty() ? "" : " " + command.target) +
               (command.after_load ? " afterload" : "");
    case Op::kRayProbe:
    case Op::kCollisionProbe: {
        std::string text = command.op == Op::kRayProbe ? "rtprobe" : "colprobe";
        for (const float number : command.numbers) {
            std::array<char, kNumberTextSize> value{};
            text::format_to(value, " %g", static_cast<double>(number));
            text += value.data();
        }
        return text;
    }
    case Op::kLogTricks:
        return "logtricks" + ((command.frames != 0) ? " " + std::to_string(command.frames) : std::string());
    case Op::kTrace:
        return "trace " + std::to_string(command.frames) + (command.target.empty() ? "" : " " + command.target);
    }
    return "?";
}

std::string status_json(const Standing& status)
{
    std::string out = "{\n";
    auto field = [&out](const char* name, const std::string& value, bool last = false) {
        out += std::string("  \"") + name + "\": " + value + (last ? "\n" : ",\n");
    };
    auto boolean = [](bool value) { return std::string(value ? "true" : "false"); };
    field("frames", std::to_string(status.frames));
    field("ready", boolean(status.ready));
    field("main_menu", boolean(status.main_menu_));
    field("where", json_string(status.where));
    field("paused", boolean(status.paused));
    field("live_paused", boolean(status.live_paused));
    field("loading", boolean(status.loading));
    field("level", json_string(status.level));
    field("game_mode", json_string(status.game_mode_));
    field("focus", json_list(status.focus));
    field("selected", json_list(status.selected));
    field("lines_read", std::to_string(status.lines_read_));
    field("lines_done", std::to_string(status.lines_done_));
    field("queued", std::to_string(status.queued));
    field("current", json_string(status.current));
    field("last", json_string(status.last));
    field("result", json_string(status.result));
    field("errors", std::to_string(status.errors));
    if (!status.frontend.empty()) {
        field("frontend", json_string(status.frontend));
    }
    if (!status.goals.empty()) {
        field("goals", json_list(status.goals));
    }
    if (!status.competition.empty()) {
        field("competition", json_string(status.competition));
    }
    field("refusals", std::to_string(status.refusals), true);
    return out + "}\n";
}

} // namespace frontend::automation
