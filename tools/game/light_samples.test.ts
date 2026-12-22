import assert from "node:assert/strict";
import { test } from "node:test";
import type * as col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { derive, kSpeckShare, plan, rayTriangle, speckShare, type Vec3, verdictOf } from "./light_samples.ts";
import { sampleSpots } from "./motion_error.ts";

// A collision object of quads (each two faces, wound to face +y for a floor given x then z order).
function object(quads: Vec3[][]): col.ColObject {
    const verts: number[][] = [];
    const faces: number[][] = [];
    for (const q of quads) {
        const base = verts.length;
        for (const v of q) verts.push([...v]);
        faces.push([0, 0, base, base + 1, base + 2], [0, 0, base, base + 2, base + 3]);
    }
    return { verts, faces } as unknown as col.ColObject;
}
const floor = (x0: number, x1: number, z0: number, z1: number, y: number): Vec3[] => [
    [x0, y, z0],
    [x0, y, z1],
    [x1, y, z1],
    [x1, y, z0],
];
// Two rooms' floors (a hall and a yard) with a wall between them that has no door, and a platform a cell above the
// hall's floor reached by a step; the yard has no restart.
const level: col.ColFile = {
    objects: [
        object([
            floor(0, 2400, 0, 1200, 0),
            floor(3000, 4200, 0, 1200, 0),
            floor(0, 600, 0, 1200, 100), // (the platform: a step of 100 over the hall's floor)
            [
                [2700, -200, -200],
                [2700, 2000, -200],
                [2700, 2000, 1400],
                [2700, -200, 1400],
            ],
        ]),
    ],
};
const nodes = {
    globals: {
        LevelNodeArray: [{ Class: "Restart", name: "TRG_Start", Pos: { $vec: [1200, 0, 600] } }, { Class: "Other" }],
    },
};

test("a ray meets a triangle from either side and misses beside it", () => {
    const t = { a: [0, 0, 0] as Vec3, b: [10, 0, 0] as Vec3, c: [0, 0, 10] as Vec3, n: [0, 1, 0] as Vec3 };
    assert.equal(rayTriangle([2, 5, 2], [0, -1, 0], t), 5);
    assert.equal(rayTriangle([2, -5, 2], [0, 1, 0], t), 5);
    assert.equal(rayTriangle([20, 5, 2], [0, -1, 0], t), Infinity);
});

test("the places are spread over what the restarts reach and nowhere else", () => {
    const set = derive(level, nodes, "tst", 12, 120);
    assert.equal(set.places.length, 12);
    assert.match(set.places[0]!.why, /^restart TRG_Start/);
    // the yard behind the wall has floor cells but no way in: no place there
    assert.ok(set.derived.floorCells > set.derived.reachable);
    assert.ok(set.places.every((p) => p.at[0] < 2700));
    // the platform a step up is reached
    assert.ok(set.places.some((p) => Math.abs(p.at[1] - 100) < 0.01));
    // every place: the eye over the floor, a view up and three level ones, unit directions
    for (const place of set.places) {
        assert.ok(Math.abs(place.eye[1] - place.at[1] - 90) < 0.01);
        assert.deepEqual(
            place.views.map((v) => v.name),
            ["long", "back", "side", "up"],
        );
        for (const view of place.views) assert.ok(Math.abs(Math.hypot(...view.dir) - 1) < 0.01);
        assert.ok(place.views[3]!.dir[1] > 0.8);
    }
    // spread: no two places in the same or neighbouring cells
    for (const a of set.places)
        for (const b of set.places) if (a !== b) assert.ok(Math.hypot(a.at[0] - b.at[0], a.at[2] - b.at[2]) > 240);
});

test("a floor under the level's floor is not a place", () => {
    // the hall's floor with a hole's worth of drop beside it onto a plane 600 below that runs under the hall
    const pit: col.ColFile = { objects: [object([floor(0, 1200, 0, 1200, 0), floor(-1200, 2400, -1200, 2400, -600)])] };
    const start = { globals: { NodeArray: [{ Class: "Restart", name: "r", Pos: { $vec: [600, 0, 600] } }] } };
    const set = derive(pit, start, "pit", 20, 120);
    const under = set.places.filter(
        (p) => Math.abs(p.at[1] + 600) < 0.01 && p.at[0] > 0 && p.at[0] < 1200 && p.at[2] > 0 && p.at[2] < 1200,
    );
    assert.deepEqual(under, []);
    assert.ok(set.places.some((p) => Math.abs(p.at[1] + 600) < 0.01)); // (beside the hall, under the open sky: reached by the drop)
});

test("the plan freezes the world and captures every view of every place wanted", () => {
    const set = derive(level, nodes, "tst", 3, 120);
    const all = plan(set, { tag: "t", settle: 50, frames: 2, only: undefined });
    assert.equal(all[0], "waitfor level tst 300");
    assert.ok(all.includes("console measure on"));
    assert.equal(all.filter((c) => c.startsWith("capture 2 t/")).length, 12);
    assert.equal(all.filter((c) => c.startsWith("teleport ")).length, 3);
    const one = plan(set, { tag: "t", settle: 50, frames: 1, only: [set.places[1]!.id] });
    assert.equal(one.filter((c) => c.startsWith("capture ")).length, 4);
    assert.deepEqual(all.slice(-2), ["camera off", "console measure off"]);
});

test("specks are lone bright pixels, not edges or bright areas", () => {
    const w = 64;
    const h = 64;
    const flat = new Float32Array(w * h).fill(30);
    assert.equal(speckShare(flat, w, h, 40), 0);
    // a bright half (an edge) and a lamp's disc of 3 x 3: no specks
    const edge = Float32Array.from(flat, (_, i) => (i % w < 32 ? 30 : 220));
    for (let y = 10; y < 13; ++y) for (let x = 10; x < 13; ++x) edge[y * w + x] = 250;
    assert.equal(speckShare(edge, w, h, 40), 0);
    // lone pixels on the sampled lattice (even x, y)
    const specked = Float32Array.from(flat);
    specked[20 * w + 20] = 200;
    specked[40 * w + 30] = 120;
    assert.equal(speckShare(specked, w, h, 40), 2 / (30 * 30));
    assert.equal(verdictOf({ mean: 100, black: 0, clipped: 0, specks: kSpeckShare * 2 }), "specks");
    assert.equal(verdictOf({ mean: 10, black: 0.9, clipped: 0.1, specks: 0 }), "dark+clipped");
    assert.equal(verdictOf({ mean: 100, black: 0.1, clipped: 0, specks: 0 }), "ok");
});

test("a sample set's views are motion_error spots", () => {
    const set = derive(level, nodes, "TST", 2, 120);
    const spots = sampleSpots(set);
    assert.equal(spots.length, 8);
    const first = spots[0]!;
    assert.equal(first.name, `${set.places[0]!.id}_long`);
    assert.equal(first.level, "tst");
    assert.deepEqual(first.camera, { x: set.places[0]!.eye[0], y: set.places[0]!.eye[1], z: set.places[0]!.eye[2] });
});
