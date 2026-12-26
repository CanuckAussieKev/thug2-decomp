// NOT ORIGINAL - tests of tools/game/lamp_face_audit.ts.

import assert from "node:assert/strict";
import { test } from "node:test";
import type { Triangle } from "./gltf_scene.ts";
import { faceOf, isPartial } from "./lamp_face_audit.ts";

type V3 = [number, number, number];
const tri = (...p: [V3, V3, V3]): Triangle => ({ p }) as unknown as Triangle;
// a 10 x 10 panel of two triangles, and a wall standing on its edge
const panel = [tri([0, 0, 0], [10, 0, 0], [10, 0, 10]), tri([0, 0, 0], [10, 0, 10], [0, 0, 10])];
const wall = tri([0, 0, 0], [10, 0, 0], [10, 10, 0]);
const first: V3 = [20 / 3, 0, 10 / 3];
const second: V3 = [10 / 3, 0, 20 / 3];

test("half a panel listed is a partial face, the wall beside it isn't its face", () => {
    const face = faceOf([...panel, wall], [first]);
    assert.equal(face.listed, 1);
    assert.equal(face.whole, 2);
    assert.ok(isPartial(face));
});

test("a whole panel listed isn't partial", () => {
    assert.ok(!isPartial(faceOf([...panel, wall], [first, second])));
});
