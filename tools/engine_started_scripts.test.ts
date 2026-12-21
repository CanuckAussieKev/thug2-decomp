// NOT ORIGINAL - tools/engine_started_scripts.ts (round SRCDEFS2): the call forms it reads, and the pipeline's list is
// what src/ gives (run `node tools/engine_started_scripts.ts --write` after changing a script the engine starts).
import assert from "node:assert/strict";
import * as fs from "node:fs";
import { test } from "node:test";
import { checksum } from "thug2-level-converter-core/level_port/qb.ts";
import { constantsOf, engineStarted, LIST, listText, nthArgument, resolve } from "./engine_started_scripts.ts";

test("a constant's name: the comment when it spells the value, a name_hash literal, a ternary's both", () => {
    const text = [
        `constexpr uint32_t kHorse = 0x${checksum("goal_horse_next_spot").toString(16).toUpperCase()}; // goal_horse_next_spot`,
        "constexpr uint32_t kUnknown = 0x12345678; // (name unknown)",
        'const uint32_t kNamed = name_hash("show_panel_stuff");',
    ].join("\n");
    const local = constantsOf(text);
    assert.equal(local.get("kHorse")?.name, "goal_horse_next_spot");
    assert.equal(local.get("kUnknown")?.name, null);
    assert.equal(local.get("kNamed")?.name, "show_panel_stuff");
    const names = (arg: string): (string | null)[] => resolve(arg, local, new Map()).map((v) => v.name);
    assert.deepEqual(names("on ? kHorse : kNamed"), ["goal_horse_next_spot", "show_panel_stuff"]);
    assert.deepEqual(names('ported_career::hook_script("goal_play_stream", kX)'), ["goal_play_stream"]);
    assert.deepEqual(names('"level_select_change_level"'), ["level_select_change_level"]);
    assert.deepEqual(names("name"), []); // (a parameter: not a constant)
});

test("(round T1CASBODY) a script handed on as another argument: a model's build script", () => {
    const text = "builder.get_build(look, model, rig, flag ? f(a, b) : kBuild);";
    const open = text.indexOf("(") + 1;
    assert.equal(nthArgument(text, open, 3).trim(), "flag ? f(a, b) : kBuild");
    assert.equal(nthArgument(text, open, 0), "look");
    assert.equal(nthArgument(text, open, 4), ""); // (fewer arguments)
    const local = constantsOf(
        `constexpr uint32_t kBuild = 0x${checksum("create_model_from_appearance").toString(16).toUpperCase()}; // create_model_from_appearance`,
    );
    const names = (arg: string): (string | null)[] => resolve(arg, local, new Map()).map((v) => v.name);
    assert.deepEqual(names("checksums::Name{kBuild}"), ["create_model_from_appearance"]);
    assert.deepEqual(names("(build_script != 0U) ? build_script : kBuild"), ["create_model_from_appearance"]);
    const started = engineStarted().map((s) => s.name);
    for (const n of [
        "create_model_from_appearance",
        "color_model_from_appearance",
        "replace_cutscene_skater_from_appearance",
    ])
        assert.ok(started.includes(n), n);
});

test("the pipeline's engine_started_scripts.json is src/'s list", () => {
    const have = fs.readFileSync(LIST, "utf-8").replace(/\r\n/g, "\n");
    assert.equal(have, listText(engineStarted()), "run node tools/engine_started_scripts.ts --write");
});
