// Specks in a captured series (the automation's `capture <frames> <folder>` with the camera held): isolated bright
// pixels over a surface, counted in a rectangle - what Ray Reconstruction keeps of a noisy estimator (the white specks
// on BO's kickers / ledge at night).
//   node tools/game/speck_count.ts <series folder> <x,y,w,h> [--skip N] [--threshold 30] [--heatmap out.png] [--json]
// (round FA) Also the rectangle's mean luma (what a launch-to-launch comparison needs) and, with --heatmap, each pixel's
// temporal standard deviation as a heat map (black 0 -> red -> yellow -> white at kHeatFull): where the flicker is.
// A speck: a pixel whose luma (0-255, Rec. 709 weights on the PNG's bytes) is over its 5x5 neighbourhood's median by the
// threshold. Two kinds: flickering (also over the pixel's own median over the series by the threshold - new each frame)
// and steady (over its neighbourhood but not over its own median: the same glint frame after frame). Also each pixel's
// standard deviation over the series (temporal noise), averaged over the rectangle.
import * as fs from "node:fs";
import * as path from "node:path";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng, encodePng } from "thug2-level-converter-core/lib/frame_diff.ts";

const USAGE = "usage: speck_count.ts <series folder> x,y,w,h [--skip N] [--threshold T] [--heatmap out.png] [--json]";

// A heat map's full scale: a per-pixel temporal standard deviation of 16 / 255 luma is white.
export const kHeatFull = 16;

export interface Rect {
    x: number;
    y: number;
    w: number;
    h: number;
}

export interface SpeckStats {
    frames: number;
    flickering: number; // a frame, on average
    steady: number; // a frame, on average
    std: number; // the pixels' temporal standard deviation, mean over the rectangle
    mean: number; // the rectangle's luma, mean over the pixels and the frames
    // (round NOISE) correlated flicker: the rectangle's mean frame by frame - its temporal standard deviation (the whole
    // region breathing) and its mean change from one frame to the next - and the 16 x 16 blocks' means' temporal standard
    // deviation, averaged over the blocks (patches changing together; independent per-pixel noise gives std / 16 here)
    regionStd: number;
    regionStep: number;
    blockStd: number;
    // (round SQUARES2) still-camera stability: the change from one frame to the next - each pixel's |luma(t) - luma(t-1)|
    // averaged over the pixels and frames, and its 99.9th percentile (the pops a viewer sees); each 16 x 16 block's mean's
    // change likewise (patches stepping together: a cell's light, a burst)
    pixelStep: number;
    pixelStepTop: number;
    // (round RRLAYER) the 99th percentile of the pixels' and of the 16 x 16 blocks' temporal standard deviation (the
    // worst-moving pixels and patches of a held view)
    stdTop: number;
    blockStdTop: number;
    blockStep: number;
    blockStepTop: number;
    // (round STILL) the same for 64 x 64 blocks
    broadStd: number;
    broadStep: number;
    broadStepTop: number;
    stdMap: Float32Array; // each pixel's temporal standard deviation (w x h)
}

// The value under which `share` of the values lie (0 for none).
function percentile(values: Float32Array, share: number): number {
    if (values.length === 0) return 0;
    const sorted = Float32Array.from(values).sort();
    return sorted[Math.min(sorted.length - 1, Math.floor(share * sorted.length))]!;
}

function median(values: Float32Array): number {
    values.sort();
    return values[values.length >> 1]!;
}

const kBlock = 16;
// (round STILL) the low-frequency part: 64 x 64 blocks - a denoiser's slow "boiling" patches, which 16 x 16 blocks and
// per-pixel numbers under-weigh
const kBroadBlock = 64;
function deviation(values: number[]): number {
    const mean = values.reduce((a, v) => a + v, 0) / Math.max(values.length, 1);
    return Math.sqrt(values.reduce((a, v) => a + (v - mean) * (v - mean), 0) / Math.max(values.length, 1));
}

// Each `size` x `size` block's mean frame by frame: its temporal standard deviation (averaged over the blocks), its change
// from one frame to the next (mean, 99.9th percentile).
function blockMetrics(
    frames: Float32Array[],
    w: number,
    h: number,
    size: number,
): { std: number; stdTop: number; step: number; stepTop: number } {
    const n = frames.length;
    let sum = 0;
    let blocks = 0;
    const steps: number[] = [];
    const stds: number[] = [];
    for (let by = 0; by + size <= h; by += size) {
        for (let bx = 0; bx + size <= w; bx += size) {
            const means = frames.map((f) => {
                let total = 0;
                for (let y = by; y < by + size; y++) for (let x = bx; x < bx + size; x++) total += f[y * w + x]!;
                return total / (size * size);
            });
            const d = deviation(means);
            sum += d;
            stds.push(d);
            ++blocks;
            for (let k = 1; k < n; k++) steps.push(Math.abs(means[k]! - means[k - 1]!));
        }
    }
    const step = steps.length > 0 ? steps.reduce((a, v) => a + v, 0) / steps.length : 0;
    return {
        std: blocks > 0 ? sum / blocks : 0,
        stdTop: percentile(Float32Array.from(stds), 0.99),
        step,
        stepTop: percentile(Float32Array.from(steps), 0.999),
    };
}

// The frames' luma over the rectangle, frame-major.
export function speckStats(frames: Float32Array[], rect: Rect, threshold: number): SpeckStats {
    const { w, h } = rect;
    const n = frames.length;
    const own = new Float32Array(w * h);
    const stdMap = new Float32Array(w * h);
    let stdSum = 0;
    let meanSum = 0;
    const series = new Float32Array(n);
    for (let i = 0; i < w * h; i++) {
        let sum = 0;
        for (let k = 0; k < n; k++) {
            series[k] = frames[k]![i]!;
            sum += series[k]!;
        }
        const mean = sum / n;
        let squares = 0;
        for (let k = 0; k < n; k++) {
            squares += (series[k]! - mean) * (series[k]! - mean);
        }
        stdMap[i] = Math.sqrt(squares / n);
        stdSum += stdMap[i]!;
        meanSum += mean;
        own[i] = median(series);
    }
    let flickering = 0;
    let steady = 0;
    const around = new Float32Array(25);
    for (const f of frames) {
        for (let y = 2; y < h - 2; y++) {
            for (let x = 2; x < w - 2; x++) {
                const v = f[y * w + x]!;
                if (v <= threshold) {
                    continue; // (quick out: no neighbourhood median is under 0)
                }
                let k = 0;
                for (let j = -2; j <= 2; j++) {
                    for (let i = -2; i <= 2; i++) {
                        around[k++] = f[(y + j) * w + x + i]!;
                    }
                }
                if (v - median(around) <= threshold) {
                    continue;
                }
                if (v - own[y * w + x]! > threshold) {
                    ++flickering;
                } else {
                    ++steady;
                }
            }
        }
    }
    const regionMeans = frames.map((f) => f.reduce((a, v) => a + v, 0) / (w * h));
    const regionStd = deviation(regionMeans);
    let regionStep = 0;
    for (let k = 1; k < n; k++) regionStep += Math.abs(regionMeans[k]! - regionMeans[k - 1]!);
    regionStep = n > 1 ? regionStep / (n - 1) : 0;
    const fine = blockMetrics(frames, w, h, kBlock);
    const broad = blockMetrics(frames, w, h, kBroadBlock);
    const pixelSteps = new Float32Array(Math.max(n - 1, 0) * w * h);
    for (let k = 1; k < n; k++) {
        const a = frames[k - 1]!;
        const b = frames[k]!;
        for (let i = 0; i < w * h; i++) pixelSteps[(k - 1) * w * h + i] = Math.abs(b[i]! - a[i]!);
    }
    const meanOf = (values: ArrayLike<number>) => {
        let sum = 0;
        for (let i = 0; i < values.length; i++) sum += values[i]!;
        return values.length > 0 ? sum / values.length : 0;
    };
    return {
        frames: n,
        regionStd,
        regionStep,
        blockStd: fine.std,
        pixelStep: meanOf(pixelSteps),
        pixelStepTop: percentile(pixelSteps, 0.999),
        stdTop: percentile(stdMap, 0.99),
        blockStdTop: fine.stdTop,
        blockStep: fine.step,
        blockStepTop: fine.stepTop,
        broadStd: broad.std,
        broadStep: broad.step,
        broadStepTop: broad.stepTop,
        flickering: flickering / n,
        steady: steady / n,
        std: stdSum / (w * h),
        mean: meanSum / (w * h),
        stdMap,
    };
}

// The heat map's colour for a standard deviation: black -> red -> yellow -> white over 0 - kHeatFull.
export function heatColour(std: number): [number, number, number] {
    const t = Math.min(Math.max(std / kHeatFull, 0), 1) * 3;
    const part = (v: number) => Math.round(Math.min(Math.max(v, 0), 1) * 255);
    return [part(t), part(t - 1), part(t - 2)];
}

export function heatmapPng(map: Float32Array, w: number, h: number): Buffer {
    const rgb = new Uint8Array(w * h * 3);
    for (let i = 0; i < w * h; i++) {
        rgb.set(heatColour(map[i]!), i * 3);
    }
    return encodePng({ width: w, height: h, rgb });
}

function lumaOf(file: string, rect: Rect): Float32Array {
    const img = decodePng(fs.readFileSync(file));
    const out = new Float32Array(rect.w * rect.h);
    for (let y = 0; y < rect.h; y++) {
        for (let x = 0; x < rect.w; x++) {
            const s = ((rect.y + y) * img.width + rect.x + x) * 3;
            out[y * rect.w + x] = 0.2126 * img.rgb[s]! + 0.7152 * img.rgb[s + 1]! + 0.0722 * img.rgb[s + 2]!;
        }
    }
    return out;
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            skip: { type: "string", default: "0" },
            threshold: { type: "string", default: "30" },
            heatmap: { type: "string" },
            json: { type: "boolean", default: false },
        },
        allowPositionals: true,
    });
    if (positionals.length !== 2) {
        print(USAGE);
        return 2;
    }
    const [folder, rectText] = positionals as [string, string];
    const [x, y, w, h] = rectText.split(",").map(Number) as [number, number, number, number];
    const rect = { x, y, w, h };
    const files = fs
        .readdirSync(folder)
        .filter((f) => /^frame_\d+\.png$/.test(f))
        .sort()
        .slice(Number(values.skip));
    const frames = files.map((f) => lumaOf(path.join(folder, f), rect));
    const s = speckStats(frames, rect, Number(values.threshold));
    if (values.heatmap !== undefined) {
        fs.writeFileSync(values.heatmap, heatmapPng(s.stdMap, w, h));
    }
    if (values.json) {
        const { stdMap: _map, ...numbers } = s;
        print(JSON.stringify({ folder, rect, ...numbers }));
        return 0;
    }
    print(
        `${folder}: ${s.frames} frames, specks a frame ${s.flickering.toFixed(1)} flickering + ${s.steady.toFixed(1)} steady, ` +
            `per-pixel std ${s.std.toFixed(2)}, mean ${s.mean.toFixed(2)}, region std ${s.regionStd.toFixed(2)} ` +
            `(step ${s.regionStep.toFixed(2)}), 16x16 blocks' std ${s.blockStd.toFixed(2)}; frame to frame: pixel ` +
            `${s.pixelStep.toFixed(2)} (99.9 % ${s.pixelStepTop.toFixed(1)}), block ${s.blockStep.toFixed(3)} ` +
            `(99.9 % ${s.blockStepTop.toFixed(2)}); 64x64 blocks' std ${s.broadStd.toFixed(3)}, step ` +
            `${s.broadStep.toFixed(3)} (99.9 % ${s.broadStepTop.toFixed(2)}); std 99 %: pixel ${s.stdTop.toFixed(2)}, ` +
            `16x16 block ${s.blockStdTop.toFixed(2)}`,
    );
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
