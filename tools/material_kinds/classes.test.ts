import assert from "node:assert/strict";
import { test } from "node:test";
import { classify, type Stats, type Usage } from "./classes.ts";

const STATS: Stats = {
    width: 128,
    height: 128,
    cutout: 0,
    translucent: 0,
    meanLuma: 0.5,
    saturation: 0.05,
    hue: -1,
    detail: 0.02,
    colours: 500,
    streaks: 0.1,
};
const BASE: Usage = { base: true, overlay: false, environment: false, shiny: false, decal: false, transparent: false };

test("classes: the skips and the usage rules", () => {
    assert.equal(classify({ ...STATS, width: 8 }, BASE).skip, "smaller than 16 texels");
    assert.ok(classify(STATS, { ...BASE, base: false, environment: true }).skip);
    assert.ok(classify(STATS, { ...BASE, base: false, overlay: true }).skip);
    assert.ok(classify(STATS, { ...BASE, decal: true }).skip);
    assert.ok(classify({ ...STATS, translucent: 0.5 }, { ...BASE, transparent: true }).skip);
    assert.equal(classify({ ...STATS, translucent: 0.02 }, { ...BASE, transparent: true }).name, "concrete");
    assert.ok(classify({ ...STATS, colours: 10 }, BASE).skip, "flat art or text");
    assert.equal(classify({ ...STATS, cutout: 0.5, hue: 110, saturation: 0.5 }, BASE).name, "foliage");
    assert.equal(classify(STATS, { ...BASE, shiny: true }).name, "metal");
    assert.equal(classify({ ...STATS, meanLuma: 0.2, detail: 0.05 }, BASE).name, "asphalt");
    assert.equal(classify(STATS, BASE).name, "concrete");
    assert.equal(classify({ ...STATS, hue: 30, saturation: 0.5, streaks: 0.8 }, BASE).name, "wood");
    assert.equal(classify({ ...STATS, hue: 300, saturation: 0.6 }, BASE).name, "default");
    // (round MATALB) water is blue - a bluish grey (New Orleans' street: hue 194, saturation 0.04) is not
    const blended = { ...BASE, transparent: true };
    assert.equal(classify({ ...STATS, hue: 200, saturation: 0.3, detail: 0.01 }, blended).name, "water");
    assert.equal(
        classify({ ...STATS, hue: 194, saturation: 0.04, meanLuma: 0.58, detail: 0.015 }, blended).name,
        "concrete",
    );
});
