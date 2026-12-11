// NOT ORIGINAL - tests of tools/game/world_paint_check.ts (round WORLDPAINT2): the game's region lines read, a camera put
// in front of a region, and the verdicts from three patches.

import assert from "node:assert/strict";
import { test } from "node:test";
import { cameraFor, judge, parseRegions, plan, targets } from "./world_paint_check.ts";

const line = (sector: string, paint: number, water: number, radius: number): string =>
    `rt: world paint region - sector ${sector} material 4b9392f1 texture 9c046496 texC 0.000 verts 16 colour 43,43,49 ` +
    `sat 0.044 spread 0.000 share 0.000 lamp 0 water ${water} paint ${paint} aim -4140.22,-104.95,-1508.51 ` +
    `normal 0.000,0.000,1.000 radius ${radius} least -4149,-114,-1515 most -4122,-101,-1509`;

test("the game's lines read by level, one target a surface", () => {
    const log = [
        "start level: Load_foun (free skate)",
        line("3a68bbe2", 1, 0, 5.03),
        line("3a68bbe2", 1, 0, 7.5),
        line("ebb5b92e", 0, 0, 5),
        "automation: level TR",
        line("0b176f7e", 0, 1, 3),
    ].join("\n");
    const regions = parseRegions(log);
    assert.equal(regions.length, 4);
    assert.equal(regions[0]!.level, "foun");
    assert.equal(regions[3]!.level, "TR");
    const t = targets(regions);
    assert.equal(t.length, 2); // (the painted surface once, its largest region; the region in water)
    assert.equal(t[0]!.regions, 2);
    assert.equal(t[0]!.region.radius, 7.5);
    assert.equal(t[1]!.kind, "water");
    const lines = plan(regions, "on", [], true);
    assert.ok(lines.includes("capture 1 wp_on_foun_1") && lines.includes("capture 1 wp_on_TR_1"));
    assert.equal(lines.at(-1), "quit");
});

test("the camera along the triangle's normal, looking back at it", () => {
    const [r] = parseRegions(line("3a68bbe2", 1, 0, 5.03));
    const c = cameraFor(r!);
    assert.ok(c.at[2] > r!.aim[2] && c.look[2] < 0);
    assert.ok(c.distance >= 12 && c.distance <= 500);
});

test("the verdicts", () => {
    const [r] = parseRegions(`automation: level foun\n${line("3a68bbe2", 1, 0, 5.03)}`); // (pale blue paint)
    const t = targets([r!])[0]!;
    const p = (r0: number, g0: number) => ({ chroma: [r0, g0] as [number, number], luma: 0.2 });
    // ours warm without the paint, the original blue; the paint moves ours toward it
    assert.equal(judge(t, { orig: p(0.28, 0.3), off: p(0.36, 0.34), on: p(0.31, 0.315) }).verdict, "toward");
    // the paint changes nothing there
    assert.equal(judge(t, { orig: p(0.3, 0.32), off: p(0.36, 0.34), on: p(0.3601, 0.34) }).verdict, "unseen");
    // ours already as blue as the original, the paint past it: doubled
    assert.equal(judge(t, { orig: p(0.3, 0.32), off: p(0.3, 0.32), on: p(0.26, 0.29) }).verdict, "doubled");
    assert.equal(judge(t, { orig: null, off: p(0.3, 0.32), on: p(0.28, 0.31) }).verdict, "missing");
});

test("(round WORLDPAINT3) a shade's fields read; a shade that would be paint is a target of its own", () => {
    const shade =
        "rt: world paint region - sector e09ce767 material 83907db6 texture cb4279a0 texC 0.010 verts 23 colour 16,26,45 " +
        "sat 0.286 spread 0.000 share 0.000 lamp 0 water 0 paint 0 aim -3264.06,170.88,7459.21 normal 0.000,1.000,0.000 " +
        "radius 6.17 least -3340,171,7434 most -3146,171,7506 layer 1 beneath 117,116,100 on 1.00 over 0.012,0.036,0.180 " +
        "shade 1 bright 1.000 around 0.0000";
    const regions = parseRegions(`automation: level AU\n${shade}\n${line("3a68bbe2", 1, 0, 5.03)}`);
    assert.equal(regions[0]!.shade, true);
    assert.equal(regions[1]!.shade, false);
    assert.equal(regions[1]!.brightness, 1);
    const t = targets(regions);
    assert.deepEqual(
        t.map((x) => x.kind),
        ["shade", "paint"],
    );
});
