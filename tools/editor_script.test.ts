// NOT ORIGINAL - the level editor's script file (src/editor/level_editor_script_rules.h, round EDSCRIPT): the TypeScript
// the editor writes - every kind of region, from tools/editor_script_sample.txt - compiles with the content pipeline's
// compile_qb (as the editor's tools compile a level's <key>.editor.ts), and the compiled file defines every script the
// regions write. The sample is the editor's own output: `thug2_editor_check --sample-ts > tools/editor_script_sample.txt`
// writes it again (src/editor/check/script_checks.cpp) - a change to what the editor writes changes it.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { translateQb } from "thug2-level-converter-core/level_port/qbts/qb_to_ts.ts";

const SAMPLE = path.join(import.meta.dirname, "editor_script_sample.txt");

// The scripts a file defines (script("<name>", ...) at a line's start - level_editor_script_rules.cpp script_names).
function scriptNames(text: string): string[] {
    return [...text.matchAll(/^script\("([^"]+)"/gm)].map((match) => match[1] ?? "");
}

test("the editor's script file compiles and defines every script its regions write", () => {
    const ts = fs.readFileSync(SAMPLE, "utf8").replaceAll("\r\n", "\n");
    const names = scriptNames(ts);
    assert.ok(names.includes("ed_block01") && names.includes("ed_script_setup") && names.includes("ed_goal01_add"));
    const bytes = compileQb(ts, null, { file: "SAMPLE.editor.ts" });
    assert.ok(bytes.length > 0);
    const back = translateQb(bytes, "editor\\SAMPLE.editor.qb");
    assert.deepEqual(scriptNames(back.ts).sort(), [...names].sort());
});

test("a hand edit that calls a command the file doesn't bind is a fault with its line", () => {
    const ts = fs.readFileSync(SAMPLE, "utf8").replaceAll("\r\n", "\n");
    const lines = ts.split("\n");
    const at = lines.findIndex((line) => line.includes("yield* Wait("));
    assert.ok(at >= 0);
    lines[at] = (lines[at] ?? "").replace("yield* Wait(", "yield* Wiat(");
    assert.throws(
        () => compileQb(lines.join("\n"), null, { file: "SAMPLE.editor.ts" }),
        (error: Error) => error.message.includes(`SAMPLE.editor.ts:${at + 1}:`) && error.message.includes("Wiat"),
    );
});
