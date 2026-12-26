import assert from "node:assert/strict";
import { test } from "node:test";
import { motionNoise } from "./motion_noise.ts";

test("a change both captures have is no flicker; one that only one of them has is", () => {
    const moving = [10, 40, 90].map((v) => Float64Array.from([v, v + 5]));
    assert.equal(motionNoise(moving, moving, 2, 32).mean, 0);
    const other = moving.map((f, i) => Float64Array.from([f[0]!, f[1]! + (i === 1 ? 8 : 0)]));
    const n = motionNoise(moving, other, 2, 32);
    assert.deepEqual([n.steps, n.most, n.frame, n.x, n.y], [2, 8, 1, 32, 0]);
});
