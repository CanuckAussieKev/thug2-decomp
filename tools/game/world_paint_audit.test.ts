import assert from "node:assert/strict";
import { test } from "node:test";
import { type Corner, chromaOf, measure, paintCone, verdictAfter, verdictBefore } from "./world_paint_audit.ts";

const corner = (r: number, g: number, b: number): Corner => ({
    chroma: Math.max(r, g, b) >= 16 ? chromaOf(r, g, b) : null,
    weight: Math.max(r, g, b),
});

test("a flat paint passes before and after", () => {
    const m = measure([corner(62, 63, 71), corner(62, 63, 71), corner(53, 53, 59), corner(53, 53, 59)]);
    assert.ok(m);
    assert.ok(verdictBefore(m, 0).candidate);
    assert.ok(verdictAfter(m, 0).candidate);
    assert.ok(!verdictAfter(m, 0.05).candidate, "a pale paint over a tinted texture stays light");
});

test("a paint shaded by its bake - a few corners in another light - is paint after, not before", () => {
    // a pipe rail's corners: its paint in the sun, in shade, a highlight, and two corners lit by the sky alone
    const m = measure([
        corner(83, 48, 30),
        corner(83, 48, 30),
        corner(83, 48, 30),
        corner(83, 44, 25),
        corner(83, 51, 25),
        corner(78, 51, 29),
        corner(63, 61, 57),
        corner(55, 61, 73),
    ]);
    assert.ok(m);
    assert.ok(m.spread > 0.02 && m.radius < paintCone(m.saturation));
    assert.ok(!verdictBefore(m, 0.04).candidate);
    assert.ok(verdictAfter(m, 0.04).candidate);
});

test("a texture may have half the paint's colour", () => {
    const teal = measure([corner(61, 90, 92), corner(61, 90, 92), corner(61, 90, 92)]);
    assert.ok(teal);
    assert.ok(verdictAfter(teal, 0.078).candidate, "Slam City Jam's teal banner on its cloth");
    assert.ok(!verdictAfter(teal, 0.12).candidate);
});

test("a gradient from a colour to grey is not one paint", () => {
    // the red lamp's spill across a quad: two red corners, two grey
    const m = measure([corner(72, 47, 47), corner(61, 61, 61), corner(61, 61, 61), corner(72, 47, 47)]);
    assert.ok(m);
    assert.ok(!verdictAfter(m, 0).candidate);
});

test("the cone is the paint's hue wedge, at least one colour's step", () => {
    assert.equal(paintCone(0), 0.02);
    assert.ok(Math.abs(paintCone(0.4) - 0.4 * Math.sin(Math.PI / 9)) < 1e-12);
});
