import assert from "node:assert/strict";
import { test } from "node:test";
import { distanceTo, type Segment, shareOnRails } from "./lamp_rail_audit.ts";

const rail: Segment = [
    [0, 40, 0],
    [300, 40, 0],
];

test("the distance to a rail's line, and past its end", () => {
    assert.equal(distanceTo(rail, [150, 43, 4]), 5);
    assert.equal(distanceTo(rail, [303, 44, 0]), 5);
});

test("a strip along a rail is the rail's, one over it isn't", () => {
    const strip = (y: number): Parameters<typeof shareOnRails>[0] => [
        {
            p: [
                [0, y, 0],
                [300, y, 0],
                [300, y + 3, 0],
            ],
            uv: [],
        },
        {
            p: [
                [0, y, 0],
                [300, y + 3, 0],
                [0, y + 3, 0],
            ],
            uv: [],
        },
    ];
    assert.equal(shareOnRails(strip(38), [rail]), 1);
    assert.equal(shareOnRails(strip(60), [rail]), 0);
    assert.equal(shareOnRails(strip(38), []), 0);
});
