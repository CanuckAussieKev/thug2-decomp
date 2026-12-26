// NOT ORIGINAL - tools/editor_text.ts (round EDUI): what it gathers from the editor's code, and the shipped English
// table is what src/editor gives (run `node tools/editor_text.ts --write` after changing the editor's text).
import assert from "node:assert/strict";
import * as fs from "node:fs";
import { test } from "node:test";
import { callLiterals, editorTexts, isText, literalAt, TABLE, tableText, textsOf } from "./editor_text.ts";

test("a literal's escapes: \\n, \\t, and \\xHH bytes as their UTF-8", () => {
    assert.deepEqual(literalAt('"a\\tb\\n"', 0), { value: "a\tb\n", end: 8 });
    assert.equal(literalAt('"Search\\xE2\\x80\\xA6"', 0)?.value, "Search\u2026");
    assert.equal(literalAt("x", 0), null);
});

test("a call's literal arguments: alone, adjacent ones joined; one in an expression left out", () => {
    const text = 'f("Save", "Saved " "now", std::string("Gap ") + name, g("inner"), "%s: %s")';
    assert.deepEqual(callLiterals(text, 2), ["Save", "Saved now", "%s: %s"]);
    assert.deepEqual(callLiterals('get_make("save", "Save", "File")', 9, true), ["Save", "File"]);
});

test("a text has words outside its id and its conversions; a log line's isn't one", () => {
    assert.ok(isText("Log###editorLog"));
    assert.ok(!isText("##triggerSearch"));
    assert.ok(!isText("%s: %d"));
    assert.ok(isText("%d selected"));
    assert.ok(!isText("level editor: saved %s"));
});

test("the sinks: messages, panels, actions, dialogs, menus, assigned messages", () => {
    const source = [
        'hud::get_message("Nothing selected");',
        'gui::text_colored(kRed, "%d problems", count);',
        'get_make("paste", "Paste", "Edit", Kind::kPress, {}, "Paste at the cursor"),',
        'log_panel::error("Couldn\'t save", why);',
        'ImGui::Button(lang::tr("Show Log##log"));',
        '*message = "Not in a level";',
        '*message = std::string("No level editor in ") + mode;',
        'get_log("level editor: placed %s", name);',
    ].join("\n");
    const texts = textsOf(source);
    for (const expected of [
        "Nothing selected",
        "%d problems",
        "Paste",
        "Edit",
        "Paste at the cursor",
        "Couldn't save",
        "Show Log",
        "Not in a level",
    ])
        assert.ok(texts.includes(expected), expected);
    assert.ok(!texts.includes("No level editor in "), "a fragment of a made text");
    assert.ok(!texts.some((t) => t.startsWith("level editor:")), "the log's lines");
});

test('a table\'s titles: .title = "..." in a designated initializer; a made one left out', () => {
    const source = [
        '{.word = "near", .title = "Skater Comes Near", .object = true},',
        '{.word = "lost", .title = "Goal Lost"}',
        '{.word = "x", .title = "Made " + name},',
    ].join("\n");
    assert.deepEqual(textsOf(source), ["Skater Comes Near", "Goal Lost"]);
});

test("the shipped English table is what src/editor gives", () => {
    const now = fs.readFileSync(TABLE, "utf8").replaceAll("\r\n", "\n");
    assert.equal(now, tableText(editorTexts()), "run node tools/editor_text.ts --write");
});
