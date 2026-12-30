// NOT ORIGINAL - tests of tools/game/light_merge.ts and the hand-edit rules of lights_draft.ts collect / install and
// lights_sync.ts (round LD4b): a hand-marked light is never replaced or removed by a draft, a redraft, an install (--force
// too) or a sync; a hand-switched-off light stays in the file; a pull is three-way and runs twice to the same result.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { mergeAroundHand, threeWay, writeLightFile } from "./light_merge.ts";
import { collect, install, type Light, type LightFile, readLightFile } from "./lights_draft.ts";
import { sync } from "./lights_sync.ts";

const light = (id: string, sector: string, at: number, flux = 1000, extra: Partial<Light> = {}): Light => ({
    id,
    surface: { sector, material: "aaaaaaaa", texture: "bbbbbbbb", triangles: [[at, 0, 0]] },
    colour: { kelvin: 4000 },
    flux_lm: flux,
    emitting_m2: 1,
    faces: "front",
    pattern: "whole",
    switch: "always",
    draft: { lamp: 1, fixture: "tube" },
    ...extra,
});

const file = (lights: Light[], extra: Partial<LightFile> = {}): LightFile => ({
    version: 1,
    scene: "4b7e41e2",
    level: "TR",
    lights,
    cards: { hide: ["7f51d464"], show: [] },
    unplaced: [],
    seals: [],
    ...extra,
});

const text = (f: LightFile): string => writeLightFile(f);
const scratch = (): string => fs.mkdtempSync(path.join(os.tmpdir(), "lights-merge-"));

test("the written text reads back, with its hand marks, off lights and outside", () => {
    const f = file([light("a", "11111111", 1, 1000, { by: "hand", off: true })], { outside: "none", north: 105.6 });
    const back = readLightFile(text(f));
    assert.equal(back.outside, "none");
    assert.equal(back.lights[0]!.by, "hand");
    assert.equal(back.lights[0]!.off, true);
    assert.equal(back.north, 105.6);
    assert.equal(text(back), text(f));
});

test("a redraft keeps every hand light and every hand off, in the draft's places", () => {
    const hand = file(
        [
            light("tube-1", "11111111", 1, 5555, { by: "hand" }), // an edited drafted light
            light("tube-2", "11111111", 50, 1000, { by: "hand", off: true }), // a drafted lamp switched off
            light("tag-1", "22222222", 9, 800, { by: "hand" }), // a light the editor made
            light("tube-3", "33333333", 70),
        ],
        { outside: "none" },
    );
    const draft = file([
        light("tube-1", "11111111", 1),
        light("tube-2", "11111111", 50),
        light("tube-3", "33333333", 70, 4000), // a redraft's new number for an unedited light
        light("tube-9", "22222222", 9.5), // a draft light on the triangle the hand tag covers
        light("tube-4", "44444444", 90),
    ]);
    const merged = mergeAroundHand(hand, draft);
    const ids = merged.file.lights.map((l) => l.id);
    assert.deepEqual(ids, ["tube-1", "tube-2", "tube-3", "tag-1", "tube-4"]); // (the tag takes the place of the draft light it covers)
    assert.equal(merged.file.lights[0]!.flux_lm, 5555);
    assert.equal(merged.file.lights[1]!.off, true);
    assert.equal(merged.file.lights[2]!.flux_lm, 4000); // (not a hand light: the redraft's)
    assert.equal(merged.file.outside, "none");
    assert.deepEqual(merged.dropped.sort(), ["tube-1", "tube-2", "tube-9"]);
    // a second redraft over the merged file gives the same file
    assert.equal(text(mergeAroundHand(merged.file, draft).file), text(merged.file));
});

test("collect keeps the repo's hand lights when a fresh draft arrives", () => {
    const root = scratch();
    try {
        const game = path.join(root, "game");
        const into = path.join(root, "lights");
        fs.mkdirSync(path.join(game, "thug2-decomp-lights-draft"), { recursive: true });
        fs.mkdirSync(into);
        const hand = file(
            [
                light("tube-1", "11111111", 1, 5555, { by: "hand" }),
                light("tube-2", "11111111", 50, 1000, { by: "hand", off: true }),
            ],
            { outside: "none" },
        );
        fs.writeFileSync(path.join(into, "4b7e41e2.json"), text(hand));
        fs.writeFileSync(
            path.join(game, "thug2-decomp-lights-draft", "4b7e41e2.json"),
            text(
                file([light("tube-1", "11111111", 1), light("tube-2", "11111111", 50), light("tube-5", "55555555", 3)]),
            ),
        );
        const lines = collect(game, into, {});
        assert.match(lines[0]!, /2 hand lights kept/);
        const out = readLightFile(fs.readFileSync(path.join(into, "4b7e41e2.json"), "utf-8"));
        assert.deepEqual(
            out.lights.map((l) => [l.id, l.flux_lm, l.off ?? false, l.by ?? ""]),
            [
                ["tube-1", 5555, false, "hand"],
                ["tube-2", 1000, true, "hand"],
                ["tube-5", 1000, false, ""],
            ],
        );
        assert.equal(out.outside, "none");
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test("install never overwrites a hand-marked light, even with --force", () => {
    const root = scratch();
    try {
        const repo = path.join(root, "repo");
        const game = path.join(root, "game");
        fs.mkdirSync(repo);
        fs.mkdirSync(game);
        const there = path.join(game, "thug2-decomp-lights");
        fs.writeFileSync(
            path.join(repo, "4b7e41e2.json"),
            text(file([light("tube-1", "11111111", 1), light("tube-2", "22222222", 5)])),
        );
        install(repo, game);
        // the game's file: a hand edit of tube-1, a hand-off tube-2, a plain change nobody marked, outside none
        const edited = file(
            [
                light("tube-1", "11111111", 1, 7777, { by: "hand" }),
                light("tube-2", "22222222", 5, 1000, { by: "hand", off: true }),
            ],
            { outside: "none" },
        );
        fs.writeFileSync(path.join(there, "4b7e41e2.json"), text(edited));
        // the repo changes (a redraft): another number for tube-1, a new light
        fs.writeFileSync(
            path.join(repo, "4b7e41e2.json"),
            text(
                file([
                    light("tube-1", "11111111", 1, 2000),
                    light("tube-2", "22222222", 5),
                    light("tube-7", "77777777", 7),
                ]),
            ),
        );
        let r = install(repo, game);
        assert.deepEqual(r.kept, ["4b7e41e2.json"]);
        r = install(repo, game, true);
        assert.deepEqual(r.copied, ["4b7e41e2.json"]);
        const out = readLightFile(fs.readFileSync(path.join(there, "4b7e41e2.json"), "utf-8"));
        assert.equal(out.lights.find((l) => l.id === "tube-1")!.flux_lm, 7777);
        assert.equal(out.lights.find((l) => l.id === "tube-2")!.off, true);
        assert.ok(
            out.lights.some((l) => l.id === "tube-7"),
            "the repo's new light came with the install",
        );
        assert.equal(out.outside, "none");
        assert.ok(fs.existsSync(path.join(there, ".installed", "4b7e41e2.json")));
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test("install replaces its own earlier file whole: the repo dropping outside and changing seals reaches the game", () => {
    // (round FOUNLOOK) Foundry: the install before put "outside": "none" there; the repo then dropped it (glazed windows,
    // seals) - the next install kept the old outside, as if it were a hand edit, and the hall stayed sealed from daylight
    const root = scratch();
    try {
        const repo = path.join(root, "repo");
        const game = path.join(root, "game");
        fs.mkdirSync(repo);
        fs.mkdirSync(game);
        const there = path.join(game, "thug2-decomp-lights", "4b7e41e2.json");
        const seal = (id: string, y: number) => ({
            id,
            polygon: [
                [0, y, 0],
                [1, y, 0],
                [1, y, 1],
            ] as [number, number, number][],
        });
        fs.writeFileSync(
            path.join(repo, "4b7e41e2.json"),
            text(
                file([light("tube-1", "11111111", 1, 1000, { by: "hand" })], {
                    outside: "none",
                    seals: [seal("old", 1)],
                }),
            ),
        );
        install(repo, game);
        assert.equal(readLightFile(fs.readFileSync(there, "utf-8")).outside, "none");
        fs.writeFileSync(
            path.join(repo, "4b7e41e2.json"),
            text(file([light("tube-1", "11111111", 1, 2000, { by: "hand" })], { seals: [seal("new", 2)] })),
        );
        assert.deepEqual(install(repo, game).copied, ["4b7e41e2.json"]);
        const out = readLightFile(fs.readFileSync(there, "utf-8"));
        assert.equal(out.outside, undefined, "the repo's dropped outside reaches the game");
        assert.deepEqual(
            out.seals?.map((s) => s.id),
            ["new"],
        );
        assert.equal(
            out.lights[0]!.flux_lm,
            2000,
            "the repo's own hand light, changed in the repo, installed as it is now",
        );
        // a game folder edit since that install: --force keeps the user's outside, takes the repo's seals
        const edited = readLightFile(fs.readFileSync(there, "utf-8"));
        edited.outside = "none";
        fs.writeFileSync(there, text(edited));
        fs.writeFileSync(
            path.join(repo, "4b7e41e2.json"),
            text(file([light("tube-1", "11111111", 1, 2000, { by: "hand" })], { seals: [seal("newer", 3)] })),
        );
        assert.deepEqual(install(repo, game, true).copied, ["4b7e41e2.json"]);
        const forced = readLightFile(fs.readFileSync(there, "utf-8"));
        assert.equal(forced.outside, "none", "the user's own outside kept");
        assert.deepEqual(
            forced.seals?.map((s) => s.id),
            ["newer"],
        );
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test("pull brings a game folder's edits into the repo, marked; a second pull changes nothing", () => {
    const root = scratch();
    try {
        const repo = path.join(root, "repo");
        const game = path.join(root, "game");
        fs.mkdirSync(repo);
        fs.mkdirSync(game);
        const base = file([
            light("tube-1", "11111111", 1),
            light("tube-2", "22222222", 5),
            light("tube-3", "33333333", 9),
        ]);
        fs.writeFileSync(path.join(repo, "4b7e41e2.json"), text(base));
        install(repo, game);
        // the old editor: tube-1 edited (unmarked), tube-2 deleted, a new tag added
        const there = path.join(game, "thug2-decomp-lights", "4b7e41e2.json");
        fs.writeFileSync(
            there,
            text(
                file([
                    light("tube-1", "11111111", 1, 3000),
                    light("tube-3", "33333333", 9),
                    light("tag-1", "99999999", 2, 800),
                ]),
            ),
        );
        const status = sync(game, repo, false);
        assert.equal(status.files[0]!.state, "game ahead");
        const first = sync(game, repo, true);
        assert.deepEqual(first.written, ["4b7e41e2.json"]);
        const pulled = readLightFile(fs.readFileSync(path.join(repo, "4b7e41e2.json"), "utf-8"));
        const by = Object.fromEntries(pulled.lights.map((l) => [l.id, `${l.by ?? "-"}${l.off ? " off" : ""}`]));
        assert.deepEqual(by, { "tube-1": "hand", "tube-2": "hand off", "tube-3": "-", "tag-1": "hand" });
        assert.equal(pulled.lights.find((l) => l.id === "tube-1")!.flux_lm, 3000);
        const after = fs.readFileSync(path.join(repo, "4b7e41e2.json"), "utf-8");
        const second = sync(game, repo, true);
        assert.deepEqual(second.written, []);
        assert.equal(fs.readFileSync(path.join(repo, "4b7e41e2.json"), "utf-8"), after);
        // an install of the pulled repo leaves the game's file alone (kept: it changed in the game since its install)
        assert.deepEqual(install(repo, game).kept, ["4b7e41e2.json"]);
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});

test("a file changed on both sides merges per light - the hand light wins - or stops with a report", () => {
    const base = file([light("a", "11111111", 1), light("b", "22222222", 5), light("c", "33333333", 9)]);
    const repo = file([
        light("a", "11111111", 1, 2000),
        light("b", "22222222", 5),
        light("c", "33333333", 9, 3000, { by: "hand" }),
    ]);
    const game = file([
        light("a", "11111111", 1),
        light("b", "22222222", 5, 6000, { by: "hand" }),
        light("c", "33333333", 9, 4000),
    ]);
    const merged = threeWay(base, repo, game);
    assert.deepEqual(merged.conflicts, ["light c: changed in the game and in the repo"]);
    const ok = threeWay(
        base,
        repo,
        file([light("a", "11111111", 1), light("b", "22222222", 5, 6000, { by: "hand" }), light("c", "33333333", 9)]),
    );
    assert.deepEqual(ok.conflicts, []);
    const flux = Object.fromEntries(ok.file.lights.map((l) => [l.id, l.flux_lm]));
    assert.deepEqual(flux, { a: 2000, b: 6000, c: 3000 });
    // both sides changed the same light and one is a hand edit: the hand edit wins
    const hand = threeWay(
        base,
        repo,
        file([light("a", "11111111", 1, 111, { by: "hand" }), light("b", "22222222", 5), light("c", "33333333", 9)]),
    );
    assert.equal(hand.file.lights.find((l) => l.id === "a")!.flux_lm, 111);
    assert.deepEqual(hand.conflicts, []);
});

test("placed fixtures (round REMASTER2): written, read back, kept through a redraft and a three-way merge", () => {
    const fixture = {
        id: "row-1",
        kind: "copy" as const,
        of: ["c2160c9c"],
        at: [10, -743.645, 20] as [number, number, number],
        turn: 90,
        by: "hand" as const,
    };
    const lens: Light = {
        id: "row-1",
        surface: { fixture: "row-1", material: "a0ecd179", texture: "0e34b714" },
        colour: { kelvin: 4000 },
        flux_lm: 8700,
        emitting_m2: 1.65,
        faces: "front",
        pattern: "whole",
        switch: "always",
        by: "hand",
    };
    const repo = file([light("lamp-01", "aaaaaaaa", 0), lens], { fixtures: [fixture] });
    const written = text(repo);
    assert.ok(written.includes('"fixtures": [\n    { "id": "row-1", "kind": "copy"'));
    assert.deepEqual(readLightFile(written).fixtures, repo.fixtures);
    assert.deepEqual(readLightFile(written).lights, repo.lights);
    assert.ok(
        !text(file([light("lamp-01", "aaaaaaaa", 0)])).includes("fixtures"),
        "a file without fixtures is written as before",
    );
    // a redraft has no fixtures of its own: the existing file's stay, and the hand light on the lens with them
    const merged = mergeAroundHand(file([light("lamp-01", "aaaaaaaa", 0, 2000)]), repo);
    assert.deepEqual(merged.file.fixtures, [fixture]);
    assert.ok(merged.file.lights.some((l) => l.surface?.fixture === "row-1"));
    // the game's file moved a fixture, the repo's didn't: the game's fixtures are taken
    const moved = { ...repo, fixtures: [{ ...fixture, at: [10, -743.645, 60] as [number, number, number] }] };
    assert.deepEqual(threeWay(repo, repo, moved).file.fixtures, moved.fixtures);
});

test("a level's look is written, kept by a redraft and an install, and the game's wins a pull", () => {
    const plain = file([light("a", "11111111", 1)]);
    const dressed = file([light("a", "11111111", 1)], { look: { tod: "18:30", rt_exposure: "0.3" } });
    assert.ok(!text(plain).includes('"look"'));
    assert.deepEqual(readLightFile(text(dressed)).look, dressed.look);
    assert.deepEqual(mergeAroundHand(dressed, plain).file.look, dressed.look);
    const other = file([light("a", "11111111", 1)], { look: { tod: "noon" } });
    assert.deepEqual(threeWay(plain, other, plain).file.look, other.look); // (only the repo's changed: the repo's)
    assert.deepEqual(threeWay(plain, other, dressed).file.look, dressed.look);
});
