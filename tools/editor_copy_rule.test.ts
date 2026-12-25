// NOT ORIGINAL - the level editor's two refusals (src/editor/level_editor_layout.h). An edited copy plays what it
// carries - its layout, script file, goals, triggers, lighting, node scripts, rail and path speeds, emitter sounds - by
// one rule, layout::copy_play_refused (offline: the mode's refusal; a LAN session: the session's own copy; online:
// never). layout::get_refused is the editor's own (opening it, editing, autosaves, play tests): offline only. This test
// keeps get_refused to the editor's own files, so a play path can't go back to it (round EDSCRIPT3: chains, triggers,
// lighting, node scripts and the script file asked get_refused, and a LAN session's copy played without them).

import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";

const EDITOR = join(import.meta.dirname, "..", "src", "editor");

// The editor's own: where it opens, its level list, its play test, the layout file's own commands.
const EDITOR_OWN = new Set([
    "level_editor.cpp",
    "level_editor_layout.cpp",
    "level_editor_levels.cpp",
    "level_editor_open.cpp",
    "level_editor_play.cpp",
    "level_editor_playtest.cpp",
]);

function callers(pattern: RegExp): string[] {
    const found: string[] = [];
    for (const name of readdirSync(EDITOR)) {
        if (!name.endsWith(".cpp")) continue;
        const text = readFileSync(join(EDITOR, name), "utf8");
        if (pattern.test(text)) found.push(name);
    }
    return found.sort();
}

test("the edited copy's play paths ask copy_play_refused, not the editor's get_refused", () => {
    const outside = callers(/layout::get_refused\(|\bget_refused\(/).filter((name) => !EDITOR_OWN.has(name));
    assert.deepEqual(outside, []);
});

test("no play path asks network_active alone (the copy rule decides in a network session)", () => {
    // entities: network_refused (network_active AND copy_play_refused); the play test stops in any network session.
    const outside = callers(/layout::network_active\(\)/).filter(
        (name) => name !== "level_editor_entities.cpp" && name !== "level_editor_playtest.cpp",
    );
    assert.deepEqual(outside, []);
    const entities = readFileSync(join(EDITOR, "level_editor_entities.cpp"), "utf8");
    assert.equal(entities.match(/layout::network_active\(\)/g)?.length, 1, "entities: only network_refused asks it");
    assert.match(entities, /layout::network_active\(\) && layout::copy_play_refused\(\) != nullptr/);
});
