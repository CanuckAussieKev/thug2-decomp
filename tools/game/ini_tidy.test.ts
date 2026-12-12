// NOT ORIGINAL - tests of tools/game/ini_tidy.ts: what is listed (unknown, retired, same as default), what --write's
// removal keeps (comments, order, line ends, sections the model doesn't cover) and the backup's name.

import assert from "node:assert/strict";
import { test } from "node:test";
import { analyse, backupName, parseFollowed, parseModel, without } from "./ini_tidy.ts";

const MODEL = parseModel(
    [
        "features\tmute_audio\t0\t",
        "features\tskip_intro_movies\t0\t",
        "Graphics\tmsaa\t0\t",
        "Graphics\trt_relit\t0\tLevels are lit by their light files now",
        "debug\tsoft_bounds\t0\t",
    ].join("\n"),
);

const INI = [
    "[features]",
    "; the intro",
    "skip_intro_movies=1",
    "new_frontend=1",
    "mute_audio=0",
    "",
    "[Graphics]",
    "RT_RELIT=1",
    "texture_set=original",
    "MSAA=0",
    "",
    "[Keybinds]",
    "Screenshot=F12",
    "",
    "[debug]",
    "hd_ui=1",
    "",
].join("\r\n");

test("ini tidy: unknown, retired and same-as-default keys by section", () => {
    const report = analyse(INI, MODEL);
    assert.deepEqual(
        report.unknown.map((f) => `${f.section}/${f.key}`),
        ["features/new_frontend", "Graphics/texture_set", "debug/hd_ui"],
    );
    assert.deepEqual(
        report.retired.map((f) => `${f.key}:${f.reason}`),
        ["RT_RELIT:Levels are lit by their light files now"],
    );
    assert.deepEqual(
        report.same.map((f) => f.key),
        ["mute_audio", "MSAA"],
    );
    assert.deepEqual(report.left_alone, ["Keybinds"]);
});

test("ini tidy: a key the game reads is never listed for removal, a section the model doesn't cover is left whole", () => {
    const report = analyse("[Keybinds]\nAnything=1\n[features]\nskip_intro_movies=1\n", MODEL);
    assert.equal(report.unknown.length + report.retired.length, 0);
});

test("ini tidy: removal keeps comments, order and line ends; an emptied section goes with its header", () => {
    const report = analyse(INI, MODEL);
    const lines = new Set([...report.unknown, ...report.retired].map((f) => f.line));
    const tidy = without(INI, lines);
    assert.equal(
        tidy,
        [
            "[features]",
            "; the intro",
            "skip_intro_movies=1",
            "mute_audio=0",
            "",
            "[Graphics]",
            "MSAA=0",
            "",
            "[Keybinds]",
            "Screenshot=F12",
            "",
            "",
        ].join("\r\n"),
    );
    // nothing to remove: the text is the same
    assert.equal(without(INI, new Set()), INI);
});

test("ini tidy: a key a level sets over is listed (and removed) with the level and the value read", () => {
    const followed = parseFollowed("Graphics\tmsaa\t0\t2\tImage is at off\n");
    const report = analyse(INI, MODEL, followed);
    assert.deepEqual(
        report.followed.map((f) => `${f.key}=${f.value}:${f.reason}`),
        ["MSAA=0:Image is at off: 2 is read"],
    );
    assert.deepEqual(
        report.same.map((f) => f.key),
        ["mute_audio"],
        "a key a level sets over isn't also 'same as default'",
    );
});

test("ini tidy: the backup sits beside the ini, named with the date", () => {
    assert.equal(
        backupName("C:/Games/THUG2/Game/thug2-decomp.ini", new Date(2026, 11, 12)),
        "C:/Games/THUG2/Game/thug2-decomp.ini.before-tidy-20261212",
    );
});
