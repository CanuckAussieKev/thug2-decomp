// region_flicker.ts: what counts as a pulsing region, and the two measures of the denoiser's input.
import assert from "node:assert/strict";
import { test } from "node:test";
import { grainOf, kBase, memoryOf, pulses, reduceBlocks, seriesStat, tailOf } from "./region_flicker.ts";

// A deterministic noise in [-1, 1).
function noise(seed: number): () => number {
    let s = seed >>> 0;
    return () => {
        s = (Math.imul(s, 1664525) + 1013904223) >>> 0;
        return s / 2147483648 - 1;
    };
}

test("a still region doesn't pulse, a slow wave does, a frame-to-frame jitter doesn't", () => {
    const n = 600;
    const still = new Float32Array(n).fill(100);
    assert.equal(pulses(seriesStat(still, 60)), false);
    // (a third of its light, once a second)
    const wave = Float32Array.from({ length: n }, (_, t) => 100 + 15 * Math.sin((2 * Math.PI * t) / 60));
    const w = seriesStat(wave, 60);
    assert.equal(pulses(w), true);
    assert.ok(w.swing > 20 && w.swing < 33, `swing ${w.swing}`);
    // (noise new every frame: the 3-frame mean takes most of it, what is left is under the threshold's share)
    const next = noise(7);
    const jitter = Float32Array.from({ length: n }, () => 100 + next());
    assert.equal(pulses(seriesStat(jitter, 60)), false);
});

test("a dark region's small swing is no pulse (under 3 levels), a bright one's small share neither", () => {
    assert.equal(pulses({ mean: 10, swing: 2 }), false);
    assert.equal(pulses({ mean: 200, swing: 5 }), false);
    assert.equal(pulses({ mean: 100, swing: 5 }), true);
});

test("the blocks: one pulsing 32-pixel region among still ones is found at its size", () => {
    const bw = 8;
    const bh = 8;
    const frames: Float32Array[] = [];
    for (let t = 0; t < 600; t++) {
        const f = new Float32Array(bw * bh).fill(80);
        const lift = 20 * Math.sin((2 * Math.PI * t) / 90);
        for (const [x, y] of [
            [2, 2],
            [3, 2],
            [2, 3],
            [3, 3],
        ] as const)
            f[y * bw + x] = 80 + lift;
        frames.push(f);
    }
    const r = reduceBlocks(frames, bw, bh, 60);
    const at32 = r.sizes.find((s) => s.size === 2 * kBase)!;
    assert.equal(at32.pulsing, 1);
    assert.deepEqual([at32.worst[0]?.x, at32.worst[0]?.y], [2 * kBase, 2 * kBase]);
    // (the whole picture's mean moves by a sixteenth of it)
    assert.ok(r.frame.swing < 3);
    assert.equal(r.frame.means?.length, 600);
});

test("memory: noise new every frame has none, a held value has", () => {
    const next = noise(3);
    const pixels = 64;
    const fresh: Float32Array[] = [];
    const held: Float32Array[] = [];
    let keep = new Float32Array(pixels);
    for (let t = 0; t < 200; t++) {
        fresh.push(Float32Array.from({ length: pixels }, () => 50 + 10 * next()));
        // (each pixel a new value every 20 frames)
        if (t % 20 === 0) keep = Float32Array.from({ length: pixels }, () => 50 + 10 * next());
        held.push(keep);
    }
    const a = memoryOf(fresh, pixels);
    const b = memoryOf(held, pixels);
    assert.ok(Math.abs(a.lags[0]!) < 0.1, `fresh lag 1 ${a.lags[0]}`);
    assert.ok(b.lags[0]! > 0.85, `held lag 1 ${b.lags[0]}`);
    assert.ok(b.time > 5 * a.time);
});

test("tail: the share of the light in rare bright samples", () => {
    const pixels = 1000;
    // (every sample 1: no tail)
    const even = [new Float32Array(pixels).fill(1), new Float32Array(pixels).fill(1)];
    assert.equal(tailOf(even, pixels).over10, 0);
    // (one sample in a thousand carries half the light)
    const rare = [new Float32Array(pixels).fill(1), new Float32Array(pixels).fill(1)];
    rare[0]![5] = 1000;
    rare[1]![77] = 1000;
    const t = tailOf(rare, pixels);
    assert.ok(Math.abs(t.over100 - 0.5) < 0.01, `over 100 x: ${t.over100}`);
    assert.ok(Math.abs(t.quantiles[0]! - 0.5) < 0.01);
});

test("grain: a block that brightens as a whole has none, pixels that change apart have theirs", () => {
    const width = kBase * 2;
    const a = new Float32Array(width * kBase).fill(100);
    const whole = new Float32Array(width * kBase).fill(100);
    const apart = new Float32Array(width * kBase).fill(100);
    for (let y = 0; y < kBase; y++) {
        for (let x = 0; x < kBase; x++) {
            whole[y * width + x] = 130; // (the left block, all of it)
            apart[y * width + x] = (x + y) % 2 === 0 ? 104 : 96;
        }
    }
    const still = new Float32Array([100, 100]);
    assert.equal(grainOf(a, whole, still, new Float32Array([130, 100]), width, 2, 1), 0);
    assert.equal(grainOf(a, apart, still, still, width, 2, 1), 2); // (4 levels in half of the pixels)
});
