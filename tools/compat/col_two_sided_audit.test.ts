// NOT ORIGINAL - tests of col_two_sided_audit.ts's pair count on a hand-made object.

import assert from "node:assert/strict";
import { test } from "node:test";
import type * as thug2Col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { compareSides, countObjects, sourceName } from "./col_two_sided_audit.ts";

test("countObjects: a face and its reverse winding are one pair, a copy of a face adds none", () => {
    const o: thug2Col.ColObject = {
        checksum: 7,
        flags: 0,
        smallFaces: 1,
        fixedVerts: 0,
        bbox: [0, 0, 0, 1, 1, 1, 1, 1],
        verts: [
            [0, 0, 0],
            [1, 0, 0],
            [0, 1, 0],
            [0, 0, 1],
        ],
        intensities: Buffer.alloc(4),
        faces: [
            [0x1100, 0, 0, 1, 2],
            [0x1100, 0, 0, 2, 1],
            [0x1100, 0, 1, 2, 0],
            [0x1100, 0, 0, 1, 3],
        ],
        reach: Buffer.alloc(0),
        bsp: { kind: "leaf", faces: [], low: 3 },
    };
    assert.deepEqual(countObjects({ objects: [o] }).get(7), { solid: 4, pairs: 1 });
});

const object = (checksum: number, verts: number[][], faces: thug2Col.Face[]): thug2Col.ColObject => ({
    checksum,
    flags: 0,
    smallFaces: 1,
    fixedVerts: 0,
    bbox: [0, 0, 0, 1, 1, 1, 1, 1],
    verts,
    intensities: Buffer.alloc(verts.length),
    faces,
    reach: Buffer.alloc(0),
    bsp: { kind: "leaf", faces: [], low: 3 },
});

test("compareSides: a source surface two-sided across objects - kept, one side left, a side made non-collidable, both gone", () => {
    const tri = [
        [0, 0, 0],
        [1, 0, 0],
        [0, 1, 0],
    ];
    const tri2 = [
        [5, 0, 0],
        [6, 0, 0],
        [5, 1, 0],
    ];
    const tri3 = [
        [9, 0, 0],
        [9, 1, 0],
        [9, 0, 1],
    ];
    // the source: three curtains, each front in object 1 and back in object 2; a fourth surface with one side only
    const source: thug2Col.ColFile = {
        pad: 0,
        objects: [
            object(
                1,
                [...tri, ...tri2, ...tri3],
                [
                    [0x1100, 0, 0, 1, 2],
                    [0x1100, 0, 3, 4, 5],
                    [0x1100, 0, 6, 7, 8],
                ],
            ),
            object(
                2,
                [...tri, ...tri2, ...tri3],
                [
                    [0x1100, 0, 0, 2, 1],
                    [0x1100, 0, 3, 5, 4],
                    [0x1100, 0, 6, 8, 7],
                    [0x1100, 0, 1, 2, 3],
                ],
            ),
        ],
    };
    // the port: the first kept, the second's back object face non-collidable, the third's front gone; object 2's
    // one-sided face gone too (not a two-sided surface: not counted)
    const port: thug2Col.ColFile = {
        pad: 0,
        objects: [
            object(
                1,
                [...tri, ...tri2],
                [
                    [0x1100, 0, 0, 1, 2],
                    [0x1100, 0, 3, 4, 5],
                ],
            ),
            object(
                2,
                [...tri, ...tri2, ...tri3],
                [
                    [0x1100, 0, 0, 2, 1],
                    [0x1110, 0, 3, 5, 4],
                    [0x1100, 0, 6, 8, 7],
                ],
            ),
        ],
    };
    const r = compareSides(source, port);
    assert.deepEqual([r.twoSided, r.kept, r.oneSided, r.gone], [3, 1, 2, 0]);
    assert.deepEqual(r.rows.map((x) => x.left).sort(), ["back", "front"].sort());
    const none = compareSides(source, { pad: 0, objects: [] });
    assert.deepEqual([none.twoSided, none.kept, none.oneSided, none.gone], [3, 0, 0, 3]);
});

test("sourceName: a scoped variant's source is its level's main collision", () => {
    assert.equal(sourceName("levels\\sch\\sch_network.col.xbx"), "levels\\sch\\sch.col.xbx");
    assert.equal(sourceName("levels\\ap\\ap_outside_career.col.xbx"), "levels\\ap\\ap.col.xbx");
    assert.equal(sourceName("levels\\sch\\sch.col.xbx"), "levels\\sch\\sch.col.xbx");
});

test("compareSides: a port placed elsewhere (a whole-level move) and rounded a little differently still finds its faces", () => {
    const tri = [
        [0, 0, 0],
        [10, 0, 0],
        [0, 10, 0],
    ];
    const moved = tri.map(([x, y, z]) => [x! + 1000.02, y! - 0.03, z! + 500]);
    const two = (verts: number[][]): thug2Col.ColFile => ({
        pad: 0,
        objects: [
            object(9, verts, [
                [0, 0, 0, 1, 2],
                [0, 0, 0, 2, 1],
            ]),
        ],
    });
    const r = compareSides(two(tri), two(moved));
    assert.deepEqual([r.twoSided, r.kept, r.oneSided, r.gone], [1, 1, 0, 0]);
});
