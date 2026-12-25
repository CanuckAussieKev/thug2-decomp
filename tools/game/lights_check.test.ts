// NOT ORIGINAL - tests of tools/game/lights_check.ts.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { missingLightFiles, scenesOf, unlitLevels } from "./lights_check.ts";

function folders(): { from: string; game: string } {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "lights-check-"));
    const from = path.join(root, "lights"),
        game = path.join(root, "game");
    fs.mkdirSync(from);
    fs.mkdirSync(path.join(game, "thug2-decomp-lights"), { recursive: true });
    fs.writeFileSync(path.join(from, "17534f73.json"), "{}");
    fs.writeFileSync(path.join(from, "4b7e41e2.json"), "{}");
    fs.writeFileSync(path.join(from, "index.json"), JSON.stringify({ "17534f73": "sj", "4b7e41e2": "TR" }));
    return { from, game };
}

test("a game folder without a level's light file is named; an installed one isn't", () => {
    const { from, game } = folders();
    assert.deepEqual(scenesOf(from), { "17534f73": "sj", "4b7e41e2": "TR" });
    assert.deepEqual(missingLightFiles(from, game), ["17534f73 (sj)", "4b7e41e2 (TR)"]);
    fs.writeFileSync(path.join(game, "thug2-decomp-lights", "17534f73.json"), "{}");
    assert.deepEqual(missingLightFiles(from, game), ["4b7e41e2 (TR)"]);
});

test("with a level, only that level's file counts - by its name in any case; a level without a file is never refused", () => {
    const { from, game } = folders();
    fs.writeFileSync(path.join(game, "thug2-decomp-lights", "17534f73.json"), "{}");
    assert.deepEqual(missingLightFiles(from, game, "SJ"), []);
    assert.deepEqual(missingLightFiles(from, game, "tr"), ["4b7e41e2 (TR)"]);
    assert.deepEqual(missingLightFiles(from, game, "nj"), []);
});

test("a folder with no lights folder at all lacks every file", () => {
    const { from, game } = folders();
    fs.rmSync(path.join(game, "thug2-decomp-lights"), { recursive: true });
    assert.equal(missingLightFiles(from, game).length, 2);
});

test("a log's levels without their light file: only those the data has a file for", () => {
    const { from } = folders();
    const log = [
        "lights: level 072538eb - no light file (C:\\Games\\THUG2-3\\thug2-decomp-lights\\072538eb.json: none) - no lamps",
        "lights: level 17534f73 - no light file (C:\\Games\\THUG2-3\\thug2-decomp-lights\\17534f73.json: none) - no lamps",
        "lights: level 4b7e41e2 - 38 of 38 lights match the level",
    ].join("\n");
    assert.deepEqual(unlitLevels(log, from), ["17534f73 (sj)"]);
    assert.deepEqual(unlitLevels("lights: level 17534f73 - 75 of 75 lights match the level", from), []);
});
