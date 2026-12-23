// NOT ORIGINAL - (round RETHINK0) variants of the lighting compared at a spot, still and moving, against the path-traced
// reference: one game session a spot, the variants switched while it runs (`console rt dev ...` - engine/gfx/rt_dev.h -
// and `console set ...`), the world frozen (`console measure on`).
//
//   node tools/game/variant_error.ts plan <spot> --variants <file.json> [--tod noon] [--ref-samples 256] [--replays 3]
//        [--stills 12] [--samples data/light_samples/<level>.json] [--refs-only] [--out commands.txt]
//     the session's automation commands. Per variant: its settings, the camera held (settle), `--stills` frames in a
//     row, then the pan (motion_error.ts kMotions[0]) replayed `--replays` times - each replay after another wait, so
//     its random sequences and jitter phases are its own - with the frames round the pan's middle kept. Two independent
//     references at the held pose and at the pan's middle pose (once a spot; --ref-samples 0: another session's;
//     --refs-only: the references alone, for a session that has its frames).
//     The variants file: [{ "name": "raw", "set": { "denoiser": "rr" }, "dev": "di_temporal 0 di_spatial 0" }, ...];
//     the first is the one the others are compared with.
//   node tools/game/variant_error.ts analyse <Screenshots folder> <spot> --variants <file.json> [--samples ...]
//        [--json out.json] [--sheets <folder>] [--crop x,y]... [--delete]
//     per variant, in display space (ACES + sRGB at the first variant's median pre-exposure; errors x 255):
//       still: the frames' mean against the reference (light ratio = bias, RMSE less the references' noise, its fine and
//         broad parts - broad error that stays in the mean is blotches or bias), one frame's RMSE, and the flicker - each
//         pixel's deviation over the frames, per 16 x 16 tile (median and 99th percentile tile), and the same of the
//         tiles' means (light that comes and goes over an area: boiling);
//       moving: the pan's middle frame of each replay against the reference there (the replays' mean: the bias in
//         motion; one replay: the error seen), and the replays' deviation from each other per tile (noise in motion).
//       (round RR1) against the first variant: each variant's metered exposure over the first's (the frames'
//         pre-exposure - what the camera's meter made of the variant's frame), and its picture against the first's - the
//         stills' mean and the replays' mean, light ratio and the tiles' difference (what changed in the picture itself,
//         whatever the reference says).
//     --sheets: PNG sheets of 1:1 crops (reference and variants side by side: a still frame, the stills' mean, the
//     difference of two frames in a row x 8, the pan's middle frame, the difference of two replays' middle frames x 8). --delete: the session's EXR frames removed after.
//   node tools/game/variant_error.ts trim <Screenshots folder> <spot> --variants <file.json> [--samples ...]
//     (round RR1) while a session runs, the frames the analysis never reads removed: of each replay after the first, all
//     but the pan's middle frame (the first replay's are the sequence sheet's). A frame is 12 bytes a pixel - a session
//     of two variants and six replays 3 GB at 1920 x 1080 untrimmed, 1 GB trimmed. Run it every few seconds; a replay
//     still being written is left alone.
import * as fs from "node:fs";
import * as path from "node:path";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { encodePng } from "thug2-level-converter-core/lib/frame_diff.ts";
import {
    cameraPoseAt,
    compare,
    display,
    type Hold,
    holdOf,
    kMotions,
    kSpots,
    luma,
    moveFrameOf,
    type Picture,
    parseFrames,
    readExr,
    type Spot,
    sampleSpots,
    scaled,
    type Vec3,
} from "./motion_error.ts";

const USAGE =
    "usage: variant_error.ts plan <spot> --variants <file.json> [--tod noon] [--ref-samples 256] [--replays 3] [--stills 12]\n" +
    "                        [--samples <light samples.json>] [--out commands.txt]\n" +
    "       variant_error.ts analyse <Screenshots folder> <spot> --variants <file.json> [--samples <json>] [--json out.json]\n" +
    "                        [--sheets <folder>] [--crop x,y]... [--delete]\n" +
    "       variant_error.ts trim <Screenshots folder> <spot> --variants <file.json> [--samples <json>]";

export interface Variant {
    name: string;
    set?: Record<string, string>; // settings (`console set <key> <value>`)
    dev?: string; // `console rt dev <this>` after a reset
}

export const kSettle = 300; // a variant's first hold (the reservoirs, the denoisers and the exposure settled)
export const kReplaySettle = 100; // the hold before each replay of the move
export const kMidFrames = 8; // the frames kept round the move's middle
export const kTile = 16;
const kMapGain = 16; // a map's value (x 255) times this is its brightness
export const kEv100 = 0.89;

function fixed(v: Vec3, digits = 5): string {
    return `${v.x.toFixed(digits)} ${v.y.toFixed(digits)} ${v.z.toFixed(digits)}`;
}
function holdCommand(hold: Hold): string {
    return `camera ${fixed(hold.position)} ${fixed(hold.direction, 6)} ${fixed(hold.drift, 6)} ${hold.turn} ${hold.frames}`;
}

// Every setting a variant of the file sets, at the first variant's value (or "" - then it must be set by each).
export function variantCommands(variant: Variant, all: Variant[]): string[] {
    const out: string[] = ["console rt dev reset"];
    const keys = new Set(all.flatMap((v) => Object.keys(v.set ?? {})));
    for (const key of keys) {
        const value = variant.set?.[key] ?? all[0]?.set?.[key];
        if (value !== undefined) out.push(`console set ${key} ${value}`);
    }
    if (variant.dev) out.push(`console rt dev ${variant.dev}`);
    return out;
}

export function planCommands(
    spot: Spot,
    variants: Variant[],
    options: { tod: string; refSamples: number; replays: number; stills: number; refsOnly?: boolean },
): string[] {
    const motion = kMotions[0]!;
    const hold = holdOf(spot, motion);
    const mid = Math.round(motion.frames / 2);
    const start = `camera ${fixed(spot.camera)} ${fixed(spot.direction, 6)}`;
    const midPose = cameraPoseAt(hold, mid);
    const folder = `ve/${spot.name}`;
    const out: string[] = [`waitfor level ${spot.level ?? "bo"} 600`];
    if (options.tod) out.push(`console rt tod ${options.tod}`);
    out.push(
        "console seed 1",
        "wait 120",
        `teleport ${fixed(spot.skater, 1)} ${spot.heading}`,
        "wait 90",
        "console measure on",
    );
    (options.refsOnly ? [] : variants).forEach((variant, v) => {
        out.push(...variantCommands(variant, variants), start, `wait ${kSettle}`);
        out.push(`console pt frames ${options.stills} ${folder}/${variant.name}/still 1`, `wait ${options.stills + 8}`);
        for (let r = 0; r < options.replays; r++) {
            out.push(start, `wait ${kReplaySettle + 7 * r + v}`, holdCommand(hold), `wait ${mid - 4}`);
            out.push(`console pt frames ${kMidFrames} ${folder}/${variant.name}/pan_${r} 1`, `wait ${kMidFrames + 34}`);
        }
    });
    out.push(...variantCommands(variants[0]!, variants));
    if (options.refSamples > 0) {
        for (const [name, pose] of [
            ["still", start],
            ["mid", `camera ${fixed(midPose.position)} ${fixed(midPose.direction, 6)}`],
        ] as const) {
            out.push(pose, "wait 30");
            for (const half of ["a", "b"]) {
                out.push(
                    `console pt ref ${options.refSamples} ${kEv100} as ve_${spot.name}_${name}_${half}`,
                    "waitfor pt 3000",
                    "console pt off",
                    "wait 5",
                );
            }
        }
    }
    out.push("console measure off", "camera off", "wait 5");
    return out;
}

// --- the analysis ------------------------------------------------------------------------------------------------------

export function percentile(values: number[], share: number): number {
    if (!values.length) return 0;
    const sorted = [...values].sort((a, b) => a - b);
    return sorted[Math.min(sorted.length - 1, Math.max(0, Math.round(share * (sorted.length - 1))))]!;
}

// Display luma (0 - 1) a pixel.
function lumaOf(shown: Float32Array): Float32Array {
    const out = new Float32Array(shown.length / 3);
    for (let i = 0; i < out.length; i++) out[i] = luma(shown[i * 3]!, shown[i * 3 + 1]!, shown[i * 3 + 2]!);
    return out;
}

export interface Spread {
    pixel50: number; // each pixel's deviation over the pictures, RMS a tile: the median tile, x 255
    pixel99: number;
    tile50: number; // the tiles' means' deviation over the pictures, x 255
    tile99: number;
}
// How much `pictures` (display luma, the same size) differ from each other, per kTile x kTile tile.
export function spread(width: number, height: number, pictures: Float32Array[], tiles?: number[]): Spread {
    const n = pictures.length;
    const cols = Math.floor(width / kTile);
    const rows = Math.floor(height / kTile);
    const pixel: number[] = [];
    const tile: number[] = [];
    if (n < 2) return { pixel50: 0, pixel99: 0, tile50: 0, tile99: 0 };
    const means = new Float64Array(n);
    for (let ty = 0; ty < rows; ty++) {
        for (let tx = 0; tx < cols; tx++) {
            means.fill(0);
            let variance = 0;
            for (let y = ty * kTile; y < (ty + 1) * kTile; y++) {
                for (let x = tx * kTile; x < (tx + 1) * kTile; x++) {
                    const i = y * width + x;
                    let s = 0;
                    let s2 = 0;
                    for (let k = 0; k < n; k++) {
                        const v = pictures[k]![i]!;
                        s += v;
                        s2 += v * v;
                        means[k] = means[k]! + v;
                    }
                    variance += Math.max(0, (s2 - (s * s) / n) / (n - 1));
                }
            }
            const count = kTile * kTile;
            pixel.push(255 * Math.sqrt(variance / count));
            let s = 0;
            let s2 = 0;
            for (let k = 0; k < n; k++) {
                const m = means[k]! / count;
                s += m;
                s2 += m * m;
            }
            tile.push(255 * Math.sqrt(Math.max(0, (s2 - (s * s) / n) / (n - 1))));
            tiles?.push(tile[tile.length - 1]!);
        }
    }
    return {
        pixel50: percentile(pixel, 0.5),
        pixel99: percentile(pixel, 0.99),
        tile50: percentile(tile, 0.5),
        tile99: percentile(tile, 0.99),
    };
}

// Each kTile x kTile tile's mean of a display luma picture, x 255.
function tileMeans(width: number, height: number, picture: Float32Array): number[] {
    const out: number[] = [];
    for (let ty = 0; ty < Math.floor(height / kTile); ty++) {
        for (let tx = 0; tx < Math.floor(width / kTile); tx++) {
            let s = 0;
            for (let y = ty * kTile; y < (ty + 1) * kTile; y++)
                for (let x = tx * kTile; x < (tx + 1) * kTile; x++) s += picture[y * width + x]!;
            out.push((255 * s) / (kTile * kTile));
        }
    }
    return out;
}

export function meanPicture(pictures: Picture[]): Picture {
    const first = pictures[0]!;
    const rgb = new Float32Array(first.rgb.length);
    for (const p of pictures) for (let i = 0; i < rgb.length; i++) rgb[i] = rgb[i]! + p.rgb[i]!;
    for (let i = 0; i < rgb.length; i++) rgb[i] = rgb[i]! / pictures.length;
    return { width: first.width, height: first.height, rgb };
}

interface Loaded {
    pictures: Picture[];
    exposures: number[];
    moveFrames: number[];
}
function loadSeries(folder: string, hold: Hold | undefined): Loaded | undefined {
    const list = path.join(folder, "frames.txt");
    if (!fs.existsSync(list)) return undefined;
    const frames = parseFrames(fs.readFileSync(list, "utf8"));
    const out: Loaded = { pictures: [], exposures: [], moveFrames: [] };
    frames.forEach((frame, i) => {
        const file = path.join(folder, `frame_${String(i + 1).padStart(4, "0")}.exr`);
        if (!fs.existsSync(file)) return;
        out.pictures.push(scaled(readExr(fs.readFileSync(file)), 1 / frame.preExposure));
        out.exposures.push(frame.preExposure);
        out.moveFrames.push(hold ? moveFrameOf(frame, hold) : 0);
    });
    return out.pictures.length ? out : undefined;
}

// (round RR1) A variant's picture against the first variant's: its light over the first's, and how far the kTile x kTile
// tiles' means are apart (x 255: the median tile and the 99th percentile).
export interface Against {
    ratio: number;
    tile50: number;
    tile99: number;
}
export function against(tiles: number[], first: number[]): Against {
    const sum = (list: number[]): number => list.reduce((s, v) => s + v, 0);
    const apart = tiles.map((v, k) => Math.abs(v - first[k]!));
    const base = sum(first);
    return { ratio: base > 0 ? sum(tiles) / base : 0, tile50: percentile(apart, 0.5), tile99: percentile(apart, 0.99) };
}

export interface VariantRow {
    variant: string;
    exposure?: number; // (round RR1) its stills' median pre-exposure over the first variant's
    stillAgainst?: Against;
    movingAgainst?: Against;
    still?: {
        frames: number;
        ratio: number;
        meanRmse: number;
        meanFine: number;
        meanBroad: number;
        frameRmse: number;
        frameFine: number;
        frameBroad: number;
        flicker: Spread;
    };
    moving?: {
        replays: number;
        ratio: number;
        meanBroad: number;
        frameRmse: number;
        frameFine: number;
        frameBroad: number;
        noise: Spread;
    };
}

function cropInto(
    sheet: Uint8Array,
    sheetWidth: number,
    at: [number, number],
    shown: Float32Array,
    width: number,
    from: [number, number],
    size: [number, number],
    gain = 1,
): void {
    for (let y = 0; y < size[1]; y++) {
        for (let x = 0; x < size[0]; x++) {
            const i = ((from[1] + y) * width + from[0] + x) * 3;
            const o = ((at[1] + y) * sheetWidth + at[0] + x) * 3;
            for (let c = 0; c < 3; c++)
                sheet[o + c] = Math.max(0, Math.min(255, Math.round(255 * gain * shown[i + c]!)));
        }
    }
}
function difference(a: Float32Array, b: Float32Array): Float32Array {
    const out = new Float32Array(a.length);
    for (let i = 0; i < out.length; i++) out[i] = Math.abs(a[i]! - b[i]!);
    return out;
}

function analyse(
    root: string,
    spot: Spot,
    variants: Variant[],
    options: { json: string | undefined; sheets: string | undefined; crops: [number, number][]; remove: boolean },
): number {
    const motion = kMotions[0]!;
    const hold = holdOf(spot, motion);
    const mid = Math.round(motion.frames / 2);
    const folder = path.join(root, "ve", spot.name);
    const reference = (name: string): { a: Picture; b: Picture } | undefined => {
        const fa = path.join(root, `ve_${spot.name}_${name}_a_reference.exr`);
        const fb = path.join(root, `ve_${spot.name}_${name}_b_reference.exr`);
        if (!fs.existsSync(fa) || !fs.existsSync(fb)) return undefined;
        return { a: readExr(fs.readFileSync(fa)), b: readExr(fs.readFileSync(fb)) };
    };
    const refStill = reference("still");
    const refMid = reference("mid");
    if (!refStill || !refMid)
        exitWith(`no references for ${spot.name} in ${root} (ve_${spot.name}_still_a_reference.exr ...)`);
    let exposure = 0;
    const rows: VariantRow[] = [];
    const cropSize: [number, number] = [384, 288];
    // the sheets' pictures: per kind and crop, the reference then each variant's
    // the first replay's frames in a row, a variant a line: what the eye sees of a variant's motion
    const sequences: { variant: string; frames: Float32Array[][] }[] = [];
    // the whole frame a tile a pixel: where a variant differs (its replays from each other, its mean from the reference)
    const maps = new Map<string, { variant: string; tiles: number[]; signed: boolean }[]>();
    let referenceTiles: number[] | undefined;
    let firstStill: number[] | undefined; // (round RR1) the first variant's tiles: its stills' mean, its replays' mean
    let firstMoving: number[] | undefined;
    const mapped = (kind: string, variant: string, tiles: number[], signed = false): void => {
        maps.set(kind, [...(maps.get(kind) ?? []), { variant, tiles, signed }]);
    };
    const kinds = ["still", "mean", "diff", "mid", "replays"] as const;
    // (only the crops of each picture are kept: a session of twenty variants' whole frames does not fit in memory)
    const shownOf = new Map<string, Float32Array[][]>(kinds.map((k) => [k, []]));
    let width = 0;
    let height = 0;
    const cropsOf = (): [number, number][] =>
        options.crops.length
            ? options.crops
            : [[Math.floor((width - cropSize[0]) / 2), Math.floor((height - cropSize[1]) / 2)]];
    const cut = (shown: Float32Array): Float32Array[] =>
        options.sheets
            ? cropsOf().map(([left, top]) => {
                  const out = new Float32Array(cropSize[0] * cropSize[1] * 3);
                  for (let y = 0; y < cropSize[1]; y++) {
                      const from = ((top + y) * width + left) * 3;
                      out.set(shown.subarray(from, from + cropSize[0] * 3), y * cropSize[0] * 3);
                  }
                  return out;
              })
            : [];
    for (const variant of variants) {
        const row: VariantRow = { variant: variant.name };
        const still = loadSeries(path.join(folder, variant.name, "still"), undefined);
        if (still && exposure === 0) {
            exposure = percentile(still.exposures, 0.5);
            print(`${spot.name}: display exposure ${exposure.toPrecision(5)} (${variant.name}'s median pre-exposure)`);
            width = still.pictures[0]!.width;
            height = still.pictures[0]!.height;
            const refMean = meanPicture([refStill.a, refStill.b]);
            const refMidMean = meanPicture([refMid.a, refMid.b]);
            shownOf.get("still")!.push(cut(display(refMean, exposure)));
            shownOf.get("mean")!.push(cut(display(refMean, exposure)));
            shownOf.get("diff")!.push(cut(difference(display(refStill.a, exposure), display(refStill.b, exposure))));
            shownOf.get("mid")!.push(cut(display(refMidMean, exposure)));
            shownOf.get("replays")!.push(cut(difference(display(refMid.a, exposure), display(refMid.b, exposure))));
        }
        if (still) {
            const da = display(refStill.a, exposure);
            const db = display(refStill.b, exposure);
            const mean = meanPicture(still.pictures);
            const meanShown = display(mean, exposure);
            const ofMean = compare(mean, meanShown, refStill.a, da, undefined, refStill.b, db);
            // (the frames' lumas alone are kept for the flicker: sixteen whole display frames a variant are 0.7 GB)
            const lumas = still.pictures.map((p) => lumaOf(display(p, exposure)));
            const shown = still.pictures.slice(0, 2).map((p) => display(p, exposure));
            const flickerTiles: number[] = [];
            const one = compare(still.pictures[0]!, shown[0]!, refStill.a, da, undefined, refStill.b, db);
            row.still = {
                frames: still.pictures.length,
                ratio: ofMean.ratio,
                meanRmse: ofMean.excess,
                meanFine: ofMean.fine,
                meanBroad: ofMean.broad,
                frameRmse: one.excess,
                frameFine: one.fine,
                frameBroad: one.broad,
                flicker: spread(mean.width, mean.height, lumas, flickerTiles),
            };
            mapped("flicker", variant.name, flickerTiles);
            referenceTiles ??= tileMeans(
                mean.width,
                mean.height,
                lumaOf(display(meanPicture([refStill.a, refStill.b]), exposure)),
            );
            const ofReference = referenceTiles;
            const ofVariant = tileMeans(mean.width, mean.height, lumaOf(meanShown));
            row.exposure = percentile(still.exposures, 0.5) / exposure;
            firstStill ??= ofVariant;
            row.stillAgainst = against(ofVariant, firstStill);
            mapped(
                "bias",
                variant.name,
                ofVariant.map((v, k) => v - ofReference[k]!),
                true,
            );
            shownOf.get("still")!.push(cut(shown[0]!));
            shownOf.get("mean")!.push(cut(meanShown));
            shownOf.get("diff")!.push(cut(difference(shown[0]!, shown[1] ?? shown[0]!)));
        }
        const mids: Picture[] = [];
        for (let r = 0; ; r++) {
            const series = loadSeries(path.join(folder, variant.name, `pan_${r}`), hold);
            if (!series) break;
            if (r === 0 && options.sheets && exposure > 0)
                sequences.push({
                    variant: variant.name,
                    frames: series.pictures.map((p) => cut(display(p, exposure))),
                });
            const at = series.moveFrames.indexOf(mid);
            if (at < 0) {
                print(
                    `${spot.name} ${variant.name}: replay ${r} has no frame at the pan's middle (frames ${series.moveFrames.join(" ")})`,
                );
                continue;
            }
            mids.push(series.pictures[at]!);
        }
        if (mids.length && exposure > 0) {
            const da = display(refMid.a, exposure);
            const db = display(refMid.b, exposure);
            const mean = meanPicture(mids);
            const ofMean = compare(mean, display(mean, exposure), refMid.a, da, undefined, refMid.b, db);
            const shown = mids.map((p) => display(p, exposure));
            const each = mids.map((p, k) => compare(p, shown[k]!, refMid.a, da, undefined, refMid.b, db));
            const noiseTiles: number[] = [];
            const average = (pick: (e: (typeof each)[number]) => number): number =>
                each.reduce((s, e) => s + pick(e), 0) / each.length;
            row.moving = {
                replays: mids.length,
                ratio: ofMean.ratio,
                meanBroad: ofMean.broad,
                frameRmse: average((e) => e.excess),
                frameFine: average((e) => e.fine),
                frameBroad: average((e) => e.broad),
                noise: spread(mean.width, mean.height, shown.map(lumaOf), noiseTiles),
            };
            mapped("noise", variant.name, noiseTiles);
            const ofVariant = tileMeans(mean.width, mean.height, lumaOf(display(mean, exposure)));
            firstMoving ??= ofVariant;
            row.movingAgainst = against(ofVariant, firstMoving);
            shownOf.get("mid")!.push(cut(shown[0]!));
            shownOf.get("replays")!.push(cut(difference(shown[0]!, shown[1] ?? shown[0]!)));
        }
        rows.push(row);
    }
    const f = (v: number, digits = 2): string => v.toFixed(digits);
    print(`${spot.name}: still - the frames' mean against the reference; one frame; flicker a 16 x 16 tile (x 255)`);
    print(
        "  variant      frames  light   mean: rmse  fine  broad | frame: rmse  fine  broad | flicker px p50  p99 | tiles p50  p99",
    );
    for (const row of rows) {
        const s = row.still;
        if (!s) continue;
        print(
            `  ${row.variant.padEnd(12)} ${String(s.frames).padStart(4)}   ${f(s.ratio, 3)}      ${f(s.meanRmse).padStart(6)} ${f(s.meanFine).padStart(5)} ${f(s.meanBroad).padStart(6)} |` +
                `      ${f(s.frameRmse).padStart(6)} ${f(s.frameFine).padStart(5)} ${f(s.frameBroad).padStart(6)} |       ${f(s.flicker.pixel50).padStart(5)} ${f(s.flicker.pixel99).padStart(5)} |  ${f(s.flicker.tile50, 3).padStart(6)} ${f(s.flicker.tile99, 3).padStart(6)}`,
        );
    }
    print(`${spot.name}: moving - the pan's middle frame against the reference there; the replays against each other`);
    print("  variant      replays light   mean broad | frame: rmse  fine  broad | noise px p50  p99 | tiles p50  p99");
    for (const row of rows) {
        const m = row.moving;
        if (!m) continue;
        print(
            `  ${row.variant.padEnd(12)} ${String(m.replays).padStart(4)}   ${f(m.ratio, 3)}     ${f(m.meanBroad).padStart(6)} |` +
                `      ${f(m.frameRmse).padStart(6)} ${f(m.frameFine).padStart(5)} ${f(m.frameBroad).padStart(6)} |     ${f(m.noise.pixel50).padStart(5)} ${f(m.noise.pixel99).padStart(5)} |  ${f(m.noise.tile50, 3).padStart(6)} ${f(m.noise.tile99, 3).padStart(6)}`,
        );
    }
    print(
        `${spot.name}: against ${rows[0]?.variant ?? "the first"} - the metered exposure; the stills' mean and the replays' mean, a 16 x 16 tile (x 255)`,
    );
    print("  variant      exposure | still: light  tiles p50  p99 | moving: light  tiles p50  p99");
    for (const row of rows) {
        const s = row.stillAgainst;
        const m = row.movingAgainst;
        if (!s) continue;
        print(
            `  ${row.variant.padEnd(12)} ${f(row.exposure ?? 0, 4).padStart(7)} |        ${f(s.ratio, 4)}     ${f(s.tile50, 3).padStart(6)} ${f(s.tile99, 3).padStart(6)} |` +
                (m ? `         ${f(m.ratio, 4)}     ${f(m.tile50, 3).padStart(6)} ${f(m.tile99, 3).padStart(6)}` : ""),
        );
    }
    if (options.json) fs.writeFileSync(options.json, JSON.stringify({ spot: spot.name, exposure, rows }, null, 1));
    if (options.sheets && width > 0) {
        fs.mkdirSync(options.sheets, { recursive: true });
        const crops = cropsOf();
        const columns = 4;
        const across = Math.floor(width / kTile);
        const down = Math.floor(height / kTile);
        const zoom = 3;
        for (const [kind, list] of maps) {
            const lines = Math.ceil(list.length / columns);
            const sheet = new Uint8Array(columns * across * zoom * lines * down * zoom * 3);
            list.forEach((map, k) => {
                const left = (k % columns) * across * zoom;
                const top = Math.floor(k / columns) * down * zoom;
                for (let y = 0; y < down * zoom; y++) {
                    for (let x = 0; x < across * zoom; x++) {
                        const v = map.tiles[Math.floor(y / zoom) * across + Math.floor(x / zoom)]! * kMapGain;
                        const o = ((top + y) * columns * across * zoom + left + x) * 3;
                        const level = Math.min(255, Math.round(Math.abs(v)));
                        // (signed: brighter than the reference red, darker blue)
                        sheet[o] = map.signed && v < 0 ? 0 : level;
                        sheet[o + 1] = map.signed ? 0 : level;
                        sheet[o + 2] = map.signed && v > 0 ? 0 : level;
                    }
                }
            });
            const file = path.join(options.sheets, `${spot.name}_map_${kind}.png`);
            fs.writeFileSync(
                file,
                encodePng({ width: columns * across * zoom, height: lines * down * zoom, rgb: sheet }),
            );
            print(
                `wrote ${file} (the whole frame, a tile a point, x ${kMapGain}: ${list.map((m) => m.variant).join(", ")})`,
            );
        }
        crops.forEach((crop, c) => {
            const across = Math.max(0, ...sequences.map((q) => q.frames.length));
            if (across > 0) {
                const sheet = new Uint8Array(across * cropSize[0] * sequences.length * cropSize[1] * 3);
                sequences.forEach((q, line) => {
                    q.frames.forEach((shown, k) => {
                        cropInto(
                            sheet,
                            across * cropSize[0],
                            [k * cropSize[0], line * cropSize[1]],
                            shown[c]!,
                            cropSize[0],
                            [0, 0],
                            cropSize,
                        );
                    });
                });
                const file = path.join(options.sheets!, `${spot.name}_sequence_${c}.png`);
                fs.writeFileSync(
                    file,
                    encodePng({ width: across * cropSize[0], height: sequences.length * cropSize[1], rgb: sheet }),
                );
                print(
                    `wrote ${file} (crop ${crop[0]},${crop[1]}: a line a variant - ${sequences.map((q) => q.variant).join(", ")})`,
                );
            }
            for (const kind of kinds) {
                const pictures = shownOf.get(kind)!;
                if (pictures.length < 2) continue;
                const sheetRows = Math.ceil(pictures.length / columns);
                const sheet = new Uint8Array(columns * cropSize[0] * sheetRows * cropSize[1] * 3);
                pictures.forEach((shown, k) => {
                    cropInto(
                        sheet,
                        columns * cropSize[0],
                        [(k % columns) * cropSize[0], Math.floor(k / columns) * cropSize[1]],
                        shown[c]!,
                        cropSize[0],
                        [0, 0],
                        cropSize,
                        kind === "diff" || kind === "replays" ? 8 : 1,
                    );
                });
                const file = path.join(options.sheets!, `${spot.name}_${kind}_${c}.png`);
                fs.writeFileSync(
                    file,
                    encodePng({ width: columns * cropSize[0], height: sheetRows * cropSize[1], rgb: sheet }),
                );
                print(
                    `wrote ${file} (crop ${crop[0]},${crop[1]}: reference, ${variants.map((v) => v.name).join(", ")})`,
                );
            }
        });
    }
    if (options.remove) {
        fs.rmSync(folder, { recursive: true, force: true });
        print(`removed ${folder}`);
    }
    return 0;
}

// (round RR1) The frames of a replay's folder the analysis doesn't read: of a finished replay after the first (its
// frames.txt lists all kMidFrames), every frame not drawn at the pan's middle.
export function trimmable(replay: number, frames: number[], mid: number): number[] {
    if (replay < 1 || frames.length < kMidFrames || !frames.includes(mid)) return [];
    return frames.flatMap((frame, i) => (frame === mid ? [] : [i + 1]));
}

function trim(root: string, spot: Spot, variants: Variant[]): number {
    const motion = kMotions[0]!;
    const hold = holdOf(spot, motion);
    const mid = Math.round(motion.frames / 2);
    let removed = 0;
    for (const variant of variants) {
        for (let r = 1; ; r++) {
            const folder = path.join(root, "ve", spot.name, variant.name, `pan_${r}`);
            const list = path.join(folder, "frames.txt");
            if (!fs.existsSync(folder)) break;
            if (!fs.existsSync(list)) continue;
            const frames = parseFrames(fs.readFileSync(list, "utf8")).map((frame) => moveFrameOf(frame, hold));
            for (const index of trimmable(r, frames, mid)) {
                const file = path.join(folder, `frame_${String(index).padStart(4, "0")}.exr`);
                // (a file the game may still be writing is left for the next run)
                if (!fs.existsSync(file) || Date.now() - fs.statSync(file).mtimeMs < 3000) continue;
                fs.rmSync(file);
                removed++;
            }
        }
    }
    if (removed) print(`${spot.name}: ${removed} frames the analysis doesn't read removed`);
    return 0;
}

function spotNamed(name: string, samples: string | undefined): Spot {
    const extra = samples ? sampleSpots(JSON.parse(fs.readFileSync(samples, "utf8"))) : [];
    const spot = kSpots.find((s) => s.name === name) ?? extra.find((s) => s.name.toLowerCase() === name.toLowerCase());
    if (!spot) exitWith(`no spot ${name} (${[...kSpots, ...extra].map((s) => s.name).join(", ")})`);
    return spot;
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            variants: { type: "string" },
            tod: { type: "string", default: "" },
            "ref-samples": { type: "string", default: "256" },
            replays: { type: "string", default: "3" },
            stills: { type: "string", default: "12" },
            samples: { type: "string" },
            out: { type: "string" },
            json: { type: "string" },
            sheets: { type: "string" },
            crop: { type: "string", multiple: true },
            delete: { type: "boolean", default: false },
            "refs-only": { type: "boolean", default: false },
        },
        allowPositionals: true,
    });
    const command = positionals[0];
    if (!values.variants) exitWith(USAGE);
    const variants = JSON.parse(fs.readFileSync(values.variants, "utf8")) as Variant[];
    if (command === "plan" && positionals[1]) {
        const spot = spotNamed(positionals[1], values.samples);
        const lines = planCommands(spot, variants, {
            tod: values.tod,
            refSamples: Number(values["ref-samples"]),
            replays: Number(values.replays),
            stills: Number(values.stills),
            refsOnly: values["refs-only"],
        });
        if (values.out) fs.writeFileSync(values.out, `${lines.join("\n")}\n`);
        else print(lines.join("\n"));
        return 0;
    }
    if (command === "trim" && positionals[1] && positionals[2]) {
        return trim(positionals[1], spotNamed(positionals[2], values.samples), variants);
    }
    if (command === "analyse" && positionals[1] && positionals[2]) {
        const spot = spotNamed(positionals[2], values.samples);
        const crops = (values.crop ?? []).map((text) => text.split(",").map(Number) as [number, number]);
        return analyse(positionals[1], spot, variants, {
            json: values.json,
            sheets: values.sheets,
            crops,
            remove: values.delete,
        });
    }
    exitWith(USAGE);
}

if (isMain(import.meta.url)) await runMain(() => main());
