// NOT ORIGINAL - tests of tools/game/lamp_card_audit.ts.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import type { Triangle } from "./gltf_scene.ts";
import { boxOf, cardsOf, type LightFile, lampShare, type Surface, verdictOf } from "./lamp_card_audit.ts";

type V3 = [number, number, number];
const tri = (...p: [V3, V3, V3]): Triangle => ({ p, uv: [] });
// an upright sheet facing along z, `w` x `h` with its lower left corner at x, y
const sheet = (x: number, y: number, z: number, w: number, h: number): Triangle[] => [
    tri([x, y, z], [x + w, y, z], [x + w, y + h, z]),
    tri([x, y, z], [x + w, y + h, z], [x, y + h, z]),
];
const surface = (name: string, triangles: Triangle[], share: number): Surface => ({
    name,
    triangles,
    box: boxOf(triangles),
    lampShare: share,
});
// a rack of lamps, its glow 13 units before it
const glow = sheet(0, 0, -13, 2000, 200);
const lamps = surface("rack", sheet(0, 0, 0, 2000, 200), 0.9);

test("a glow over the lamps it is drawn for, and no light there, is a lamp the file doesn't light", () => {
    assert.deepEqual(verdictOf(glow, [], [lamps]), { verdict: "drawn lamp", on: "rack" });
});

test("a light beside the card isn't its lamp, however large the card; one in it is", () => {
    assert.equal(verdictOf(glow, [[1000, 100, -400]], [lamps]).verdict, "drawn lamp");
    assert.equal(verdictOf(glow, [[1000, 100, 0]], [lamps]).verdict, "lit");
});

test("the same outline without lamps in its picture, or a wall round the card, is what the glow is laid on", () => {
    assert.equal(verdictOf(glow, [], [{ ...lamps, lampShare: 0.1 }]).verdict, "laid on");
    const wall = surface("wall", sheet(-3000, -500, 0, 9000, 2000), 0.9);
    assert.deepEqual(verdictOf(glow, [], [wall]), { verdict: "laid on", on: "wall" });
});

test("a surface in the card drawn with the card's own picture is the lamp under its glow, whatever its texels", () => {
    const sign = { ...surface("sign", sheet(900, 90, 0, 50, 25), 0), picture: 7 };
    assert.deepEqual(verdictOf(glow, [], [sign], 7), { verdict: "drawn lamp", on: "sign" });
    assert.equal(verdictOf(glow, [], [sign], 8).verdict, "no fixture");
    const beyond = { ...surface("wall", sheet(-3000, 90, 0, 9000, 25), 0), picture: 7 };
    assert.notEqual(verdictOf(glow, [], [beyond], 7).verdict, "drawn lamp");
});

test("a glow with nothing at it has no fixture", () => {
    assert.equal(verdictOf(glow, [], []).verdict, "no fixture");
});

test("a mesh's cards are its pieces that share no corner", () => {
    assert.deepEqual(
        cardsOf([...sheet(0, 0, 0, 10, 10), ...sheet(50, 0, 0, 10, 10)]).map((c) => c.length),
        [2, 2],
    );
});

test("a picture's lamp texels are counted among its drawn ones", () => {
    const texels = [255, 250, 245, 255, 200, 90, 90, 255, 255, 255, 255, 0];
    assert.equal(lampShare(Uint8Array.from(texels)), 0.5);
});

test("Slam City Jam's file lights the floodlight rack whose glow it hides", () => {
    const at = path.join(import.meta.dirname, "../../data/lights/17534f73.json");
    const file = JSON.parse(fs.readFileSync(at, "utf8")) as LightFile;
    assert.ok(file.cards?.hide?.some((key) => key.endsWith("4fdf3db3")));
    const lit = file.lights.filter((l) => l.surface?.sector === "51bfbce2" && l.surface.material === "f3c70fd5");
    assert.equal(lit.length, 1);
});

test("... and every EXIT sign: fourteen over its doorways in four sectors, six in its passages", () => {
    const at = path.join(import.meta.dirname, "../../data/lights/17534f73.json");
    const file = JSON.parse(fs.readFileSync(at, "utf8")) as LightFile;
    const of = (material: string): number =>
        new Set(file.lights.filter((l) => l.surface?.material === material).map((l) => l.surface?.sector)).size;
    assert.equal(of("2a6f51da"), 4);
    assert.equal(of("15443392"), 6);
});
