import assert from "node:assert/strict";
import { test } from "node:test";
import { kSpots } from "./motion_error.ts";
import {
    against,
    kTile,
    meanPicture,
    percentile,
    planCommands,
    spread,
    trimmable,
    type Variant,
    variantCommands,
} from "./variant_error.ts";

const kVariants: Variant[] = [
    { name: "base", set: { denoiser: "auto" } },
    { name: "raw", set: { denoiser: "rr" }, dev: "di_temporal 0 gi_temporal 0" },
    { name: "short", dev: "gi_history 4" },
];

test("a variant's commands: the switches reset, every setting any variant sets, then its own switches", () => {
    assert.deepEqual(variantCommands(kVariants[1]!, kVariants), [
        "console rt dev reset",
        "console set denoiser rr",
        "console rt dev di_temporal 0 gi_temporal 0",
    ]);
    // (a variant that doesn't name a setting another does takes the first variant's)
    assert.deepEqual(variantCommands(kVariants[2]!, kVariants), [
        "console rt dev reset",
        "console set denoiser auto",
        "console rt dev gi_history 4",
    ]);
});

test("the plan: each variant's stills and replays, the references once, the first variant put back", () => {
    const lines = planCommands(kSpots[0]!, kVariants, { tod: "night", refSamples: 64, replays: 2, stills: 4 });
    assert.equal(lines[0], "waitfor level bo 600");
    assert.ok(lines.includes("console rt tod night"));
    assert.equal(lines.filter((l) => l.startsWith("console pt frames 4 ve/p1/")).length, 3);
    assert.equal(lines.filter((l) => /^console pt frames 8 ve\/p1\/raw\/pan_\d 1$/.test(l)).length, 2);
    assert.equal(lines.filter((l) => l.startsWith("console pt ref 64 ")).length, 4);
    // (each replay waits another number of frames: its random sequences its own)
    const waits = lines.filter(
        (l, i) => l.startsWith("wait 1") && lines[i + 1]?.startsWith("camera") && lines[i + 1]!.split(" ").length > 8,
    );
    assert.equal(new Set(waits).size, waits.length);
    const last = lines.lastIndexOf("console rt dev reset");
    assert.equal(lines[last + 1], "console set denoiser auto");
    assert.equal(
        planCommands(kSpots[0]!, kVariants, { tod: "", refSamples: 0, replays: 1, stills: 2 }).some((l) =>
            l.startsWith("console pt ref"),
        ),
        false,
    );
});

test("spread: pictures that differ a pixel at a time against tiles that differ whole", () => {
    const width = kTile * 2;
    const height = kTile;
    const flat = (left: number, right: number): Float32Array => {
        const out = new Float32Array(width * height);
        for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) out[y * width + x] = x < kTile ? left : right;
        return out;
    };
    // the right tile's light goes up and down whole; the left one's stays
    const whole = spread(width, height, [flat(0.5, 0.4), flat(0.5, 0.6)]);
    assert.ok(Math.abs(whole.tile99 - 255 * Math.sqrt(0.02)) < 1e-3);
    assert.ok(Math.abs(whole.pixel99 - whole.tile99) < 1e-3);
    // a checkerboard that swaps: every pixel changes, no tile's mean does
    const board = (phase: number): Float32Array => {
        const out = new Float32Array(width * height);
        for (let y = 0; y < height; y++)
            for (let x = 0; x < width; x++) out[y * width + x] = (x + y + phase) % 2 ? 0.6 : 0.4;
        return out;
    };
    const fine = spread(width, height, [board(0), board(1)]);
    assert.ok(fine.pixel50 > 30 && fine.tile99 < 1e-3);
    assert.deepEqual(spread(width, height, [flat(0, 0)]), { pixel50: 0, pixel99: 0, tile50: 0, tile99: 0 });
});

test("against the first variant: the light's ratio and how far the tiles are apart", () => {
    const first = [10, 20, 30, 40];
    assert.deepEqual(against(first, first), { ratio: 1, tile50: 0, tile99: 0 });
    // (one tile 8 brighter: the light up by 8 of 100, the worst tile 8 apart, the median tile none)
    const one = against([10, 20, 30, 48], first);
    assert.ok(Math.abs(one.ratio - 1.08) < 1e-9);
    assert.equal(one.tile99, 8);
    assert.equal(one.tile50, 0);
    assert.equal(against([1, 2], [0, 0]).ratio, 0);
});

test("trim: a finished later replay keeps its middle frame alone; the first replay and an unfinished one keep all", () => {
    const frames = [26, 27, 28, 29, 30, 31, 32, 33];
    assert.deepEqual(trimmable(1, frames, 30), [1, 2, 3, 4, 6, 7, 8]);
    assert.deepEqual(trimmable(0, frames, 30), []);
    assert.deepEqual(trimmable(2, frames.slice(0, 5), 30), []);
    // (a replay that missed the middle: left for the analysis to report)
    assert.deepEqual(trimmable(1, frames, 40), []);
});

test("percentile and the mean picture", () => {
    assert.equal(percentile([5, 1, 3], 0.5), 3);
    assert.equal(percentile([], 0.99), 0);
    const mean = meanPicture([
        { width: 1, height: 1, rgb: new Float32Array([1, 2, 3]) },
        { width: 1, height: 1, rgb: new Float32Array([3, 4, 5]) },
    ]);
    assert.deepEqual([...mean.rgb], [2, 3, 4]);
});
