import assert from "node:assert/strict";
import { test } from "node:test";
import { decodeDisplay, saturation, shares } from "./colour_balance.ts";

test("the two transfers meet at black and white and part below display 0.04", () => {
    for (const decode of ["2.2", "srgb"] as const) {
        assert.equal(decodeDisplay(0, decode), 0);
        assert.equal(decodeDisplay(1, decode), 1);
    }
    // sRGB's linear toe is brighter than the 2.2 power in the dark
    assert.ok(decodeDisplay(0.02, "srgb") > 2 * decodeDisplay(0.02, "2.2"));
    // and they agree within a few % in the middle
    const mid22 = decodeDisplay(0.5, "2.2");
    const midSrgb = decodeDisplay(0.5, "srgb");
    assert.ok(Math.abs(mid22 - midSrgb) / midSrgb < 0.05);
});

test("shares and saturation", () => {
    assert.deepEqual(shares([1, 1, 1]), [1 / 3, 1 / 3, 1 / 3]);
    assert.deepEqual(shares([0, 0, 0]), [0, 0, 0]);
    assert.equal(saturation([0.5, 0.5, 0.5]), 0);
    assert.equal(saturation([1, 0, 0]), 1);
});
