// NOT ORIGINAL - tests of tools/game/lights_draft.ts. SAMPLE is a light file as the game writes it
// (src/engine/gfx/light_file.cpp write_light_file): the format both sides agree on.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import {
    collect,
    install,
    luminanceOf,
    readIndex,
    readLightFile,
    surfacesOf,
    switchText,
    table,
} from "./lights_draft.ts";

const SAMPLE = `{
  "version": 1,
  "scene": "4b7e41e2",
  "level": "",
  "sun": { "toward": [0.600000, 0.800000, 0.000000], "from": "draft" },
  "lights": [
    {
      "id": "high-bay-164",
      "surface": { "sector": "1ef53cb3", "material": "edc9ca04", "texture": "9f12fad0", "triangles": [[1.0, 2.0, 3.0]] },
      "colour": { "kelvin": 4000 },
      "flux_lm": 25000,
      "emitting_m2": 2.5,
      "faces": "both",
      "pattern": "texels",
      "switch": { "node": "36ed8862" },
      "draft": { "lamp": 164, "fixture": "high-bay", "found_as": "lamp texels", "source": "model", "confidence": "low", "score": 1.0, "surface_m2": 8.9 }
    },
    {
      "id": "sign-7",
      "surfaces": [
        { "sector": "11111111", "material": "22222222" },
        { "object": true, "material": "33333333", "triangles": [[4.0, 5.0, 6.0]] }
      ],
      "colour": { "rgb": [0.2, 1, 0.3] },
      "luminance_nits": 870,
      "faces": "front",
      "pattern": "whole",
      "switch": "always"
    }
  ],
  "cards": { "hide": ["7f51d464"], "show": [] },
  "unplaced": [],
  "seals": []
}
`;

test("a light file reads, its parts", () => {
    const file = readLightFile(SAMPLE);
    assert.equal(file.lights.length, 2);
    assert.equal(surfacesOf(file.lights[0]!).length, 1);
    assert.equal(surfacesOf(file.lights[1]!).length, 2);
    assert.equal(switchText(file.lights[0]!.switch), "node 36ed8862");
    assert.equal(switchText(file.lights[1]!.switch), "always");
    assert.ok(Math.abs(luminanceOf(file.lights[0]!) - 25000 / (Math.PI * 2.5)) < 1e-9);
    assert.equal(luminanceOf(file.lights[1]!), 870);
    assert.throws(() => readLightFile(`{"version": 2, "scene": "4b7e41e2", "lights": []}`));
});

test("the table lists every light, brightest first", () => {
    const page = table(readLightFile(SAMPLE));
    assert.match(page[2]!, /2 lights, 25000 lm/);
    const rows = page.filter((l) => l.startsWith("| high-bay") || l.startsWith("| sign"));
    assert.equal(rows.length, 2);
    assert.ok(rows[0]!.startsWith("| high-bay-164 | 164 | high-bay | 25000"));
    assert.match(rows[1]!, /object \/ 33333333 \(1 tris\)/);
});

test("collect takes drafts into the repo's folder and names the level", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "lights-"));
    try {
        const game = path.join(root, "game");
        fs.mkdirSync(path.join(game, "thug2-decomp-lights-draft"), { recursive: true });
        fs.writeFileSync(path.join(game, "thug2-decomp-lights-draft", "4b7e41e2.json"), SAMPLE);
        const into = path.join(root, "lights");
        const lines = collect(game, into, { "4b7e41e2": "TR" });
        assert.equal(lines.length, 1);
        assert.equal(readLightFile(fs.readFileSync(path.join(into, "4b7e41e2.json"), "utf-8")).level, "TR");
        assert.deepEqual(readIndex(into), { "4b7e41e2": "TR" });
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test("install replaces its own files, keeps the ones the user changed", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "lights-"));
    try {
        const repo = path.join(root, "repo");
        const game = path.join(root, "game");
        fs.mkdirSync(repo);
        fs.mkdirSync(game);
        fs.writeFileSync(path.join(repo, "4b7e41e2.json"), SAMPLE);
        fs.writeFileSync(path.join(repo, "index.json"), "{}");
        let r = install(repo, game);
        assert.deepEqual(r.copied, ["4b7e41e2.json"]);
        r = install(repo, game);
        assert.deepEqual(r.same, ["4b7e41e2.json"]);
        // a new draft in the repo: replaces the installed one (unchanged in the game folder)
        const newer = SAMPLE.replace('"flux_lm": 25000', '"flux_lm": 20000');
        fs.writeFileSync(path.join(repo, "4b7e41e2.json"), newer);
        r = install(repo, game);
        assert.deepEqual(r.copied, ["4b7e41e2.json"]);
        // the user's correction in the game folder: kept
        const target = path.join(game, "thug2-decomp-lights", "4b7e41e2.json");
        fs.writeFileSync(target, newer.replace('"flux_lm": 20000', '"flux_lm": 1000'));
        fs.writeFileSync(path.join(repo, "4b7e41e2.json"), SAMPLE);
        r = install(repo, game);
        assert.deepEqual(r.kept, ["4b7e41e2.json"]);
        assert.match(fs.readFileSync(target, "utf-8"), /"flux_lm": 1000/);
        r = install(repo, game, true);
        assert.deepEqual(r.copied, ["4b7e41e2.json"]);
        assert.ok(!fs.existsSync(path.join(game, "thug2-decomp-lights", "index.json")));
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});
