// NOT ORIGINAL - tests of col_two_sided_audit.ts's pair count on a hand-made object.

import assert from "node:assert/strict";
import { test } from "node:test";
import type * as thug2Col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { countObjects } from "./col_two_sided_audit.ts";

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
