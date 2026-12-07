import assert from "node:assert/strict";
import { test } from "node:test";
import { checksum } from "thug2-level-converter-core/level_port/qb.ts";
import type * as thug2Col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { colEditsOf } from "./extract_col_edits.ts";

const verts = [
    [0, 0, 0],
    [1, 0, 0],
    [0, 1, 0],
    [1, 1, 0],
];

function object(faces: thug2Col.Face[], v = verts): thug2Col.ColObject {
    return { checksum: checksum("Obj"), verts: v.map((x) => [...x]), faces } as unknown as thug2Col.ColObject;
}

test("colEditsOf: flag bits and terrain by face, vertices moved; as data", () => {
    const ours = {
        objects: [
            object([
                [0x1, 3, 0, 1, 2],
                [0x1, 3, 1, 2, 3],
            ]),
        ],
    } as unknown as thug2Col.ColFile;
    const theirs = new Map([
        [
            checksum("Obj"),
            {
                faceList: [
                    [0x5, 0, 0, 1, 2],
                    [0x1, 3, 1, 2, 3],
                ],
                vertices: [...verts.slice(0, 3), [1, 1, 0.5]],
            },
        ],
    ]);
    const notes: string[] = [];
    const edits = colEditsOf(ours, theirs, new Map([[checksum("Obj"), "Obj"]]), 0.001, notes);
    assert.deepEqual(edits.face_values?.Obj?.set, { "0x0004": [0] });
    assert.deepEqual(edits.face_values?.Obj?.terrain, [[0, 0]]);
    assert.deepEqual(edits.collision_reshaped?.Obj?.verts, [[3, 1, 1, 0.5]]);
    assert.equal(notes.length, 0);
});
