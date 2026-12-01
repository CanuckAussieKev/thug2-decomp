import assert from "node:assert/strict";
import { test } from "node:test";
import { blockStats, kSmall } from "./block_structure.ts";

// A 96 x 96 picture at 1: the reference even; one realtime picture with 12-pixel squares alternately 1.5 and 0.5 (the
// cache's cells), one with per-pixel noise of the same size (a checkerboard of single pixels).
const size = 96;
const even = new Float32Array(size * size).fill(1);
const squares = new Float32Array(size * size);
const noise = new Float32Array(size * size);
for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
        squares[y * size + x] = (Math.floor(x / 12) + Math.floor(y / 12)) % 2 === 0 ? 1.5 : 0.5;
        noise[y * size + x] = (x + y) % 2 === 0 ? 1.5 : 0.5;
    }
}
const all = { x: 0, y: 0, w: size, h: size };

test("squares score far above per-pixel noise of the same size", () => {
    const sq = blockStats(squares, even, size, size, all);
    const no = blockStats(noise, even, size, size, all);
    assert.ok(sq.error > 0.1, `squares ${sq.error}`);
    assert.ok(no.error < sq.error / 5, `noise ${no.error} vs squares ${sq.error}`);
    assert.ok(kSmall < 12);
});

test("the same picture on both sides scores 0", () => {
    const s = blockStats(squares, squares, size, size, all);
    assert.equal(s.error, 0);
    assert.ok(Math.abs(s.realtime - s.reference) < 1e-12);
});
