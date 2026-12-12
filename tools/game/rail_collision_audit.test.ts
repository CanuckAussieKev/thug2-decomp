// NOT ORIGINAL - tests of tools/game/rail_collision_audit.ts.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { readRails, segmentTriangle, type Tri, TriGrid, type Vec3 } from "./rail_collision_audit.ts";

// A curtain under a rail along z at x = 0, its normal (v1 - v0) x (v2 - v0) pointing to -x.
const CURTAIN: [Vec3, Vec3, Vec3] = [
    [0, 0, 0],
    [0, 0, 100],
    [0, 45, 100],
];

test("faces are hit from their front only, as the game's line test", () => {
    // (0, 0, 0) -> (0, 0, 100) -> (0, 45, 100): (0,0,100) x (0,45,100) = (-4500, 0, 0)
    assert.notEqual(segmentTriangle([-14, 8, 50], [14, 8, 50], CURTAIN), null, "from -x: its front");
    assert.equal(segmentTriangle([14, 8, 50], [-14, 8, 50], CURTAIN), null, "from +x: its back");
    assert.notEqual(segmentTriangle([14, 8, 50], [-14, 8, 50], CURTAIN, false), null, "either side");
    assert.equal(segmentTriangle([-14, 50, 50], [14, 50, 50], CURTAIN), null, "over it");
});

test("the grid skips non-collidable faces and finds the nearest", () => {
    const tris: Tri[] = [
        { v: CURTAIN, flags: 0x10 },
        { v: CURTAIN.map(([x, y, z]) => [x + 5, y, z]) as [Vec3, Vec3, Vec3], flags: 0x1100 },
    ];
    const hit = new TriGrid(tris).cast([-14, 8, 50], [14, 8, 50]);
    assert.equal(hit?.[1].flags, 0x1100);
    assert.equal(new TriGrid(tris).cast([-14, 8, 50], [14, 8, 50], 0)?.[1].flags, 0x10);
});

test("rail nodes: THUG2's Pos as it is, the legacy Position with z negated, shared fields included", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "rail-audit-"));
    const file = path.join(dir, "x.json");
    fs.writeFileSync(
        file,
        JSON.stringify({
            globals: {
                ncomp_RailNode_1: { Class: "RailNode" },
                x_NodeArray: [
                    { Pos: { $vec: [1, 2, 3] }, Name: "A", ncomp_RailNode_1: true, Links: [1] },
                    { Position: { $vec: [4, 5, 6] }, name: "B", class: "RailNode" },
                    { Position: { $vec: [0, 0, 0] }, name: "C", class: "Restart" },
                ],
            },
        }),
    );
    const rails = readRails(file);
    assert.deepEqual(
        rails.map((r) => [r.name, r.pos, r.links]),
        [
            ["A", [1, 2, 3], [1]],
            ["B", [4, 5, -6], []],
        ],
    );
    fs.rmSync(dir, { recursive: true });
});
