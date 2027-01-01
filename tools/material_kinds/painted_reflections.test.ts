import assert from "node:assert/strict";
import { test } from "node:test";
import { compose, isPane, meanTexel, type PassTexel } from "./painted_reflections.ts";

const pass = (mode: number, texel: PassTexel["texel"], fixedAlpha = 0): PassTexel => ({
    mode,
    colour: [1, 1, 1],
    fixedAlpha,
    texel,
});
const near = (got: readonly number[], want: readonly number[]): void => {
    assert.equal(got.length, want.length);
    for (const [i, value] of got.entries()) assert.ok(Math.abs(value - want[i]!) < 1e-6, `${got} for ${want}`);
};

test("a picture's mean is the colour of its mean light, its alpha the plain mean", () => {
    const data = new Uint8Array([255, 0, 255, 255, 0, 0, 255, 51]);
    near(meanTexel({ width: 2, height: 1, data }), [0.5 ** (1 / 2.2), 0, 1, 0.6]);
});

test("a picture lerped in where the base is clear (mode 13), or where it is opaque (12)", () => {
    const base = pass(0, [0.1, 0.1, 0.1, 0.25]);
    near(compose([base, pass(13, [0.5, 0.6, 0.7, 1])]), [0.4, 0.475, 0.55]);
    near(compose([base, pass(12, [0.5, 0.6, 0.7, 1])]), [0.2, 0.225, 0.25]);
});

test("a picture over the base by its alpha, by a fixed one, added", () => {
    const base = pass(0, [0.2, 0.2, 0.2, 1]);
    near(compose([base, pass(5, [1, 0, 0.2, 0.5])]), [0.6, 0.1, 0.2]);
    near(compose([base, pass(6, [1, 0, 0.2, 0], 0.5)]), [0.6, 0.1, 0.2]);
    near(compose([base, pass(1, [1, 0, 0.2, 0.5])]), [0.7, 0.2, 0.3]);
});

test("light passes a pane: added, or blended by an alpha that is under 1 somewhere", () => {
    const first = { transparent: true, mode: 5, fixedAlpha: 0, textureAlpha: false };
    assert.equal(isPane(first, 1, 38 / 255, false), true);
    assert.equal(isPane(first, 1, 128 / 255, false), false);
    assert.equal(isPane({ ...first, textureAlpha: true }, 1, 0, false), false);
    assert.equal(isPane(first, 0, 1, true), false); // (a blended cut-out)
    assert.equal(isPane({ ...first, mode: 1 }, 1, 1, false), true);
    assert.equal(isPane({ ...first, transparent: false }, 0, 0, false), false);
});
