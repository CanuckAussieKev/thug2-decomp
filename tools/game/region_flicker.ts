// Does the light of whole regions pulse? (round FLICK1) A captured series of displayed frames (the automation's
// `capture <frames> <folder>`, the camera held, the world running) reduced to blocks of 16 to 128 pixels, each block's
// mean display luma followed over the series in the band a viewer sees as flicker (0.2 to 10 Hz): what earlier rounds'
// speck counts missed - a region of many pixels whose light goes up and down together.
//   node tools/game/region_flicker.ts reduce <series folder> <out.json> [--skip N] [--fps 60] [--heatmap out.png]
//       [--strip out.png] [--strip-size 128] [--keep-blocks out.bin]
//   node tools/game/region_flicker.ts table <out.json>... [--size 64]
//   node tools/game/region_flicker.ts compare <base.json> <other.json>... [--size 64]   (one view, a switch thrown between)
//   node tools/game/region_flicker.ts pan <series folder> <out.json> --turn <degrees a frame> [--size 64] [--heatmap out.png]
//       a slow turn about the world's up with the view level (`camera x y z dx 0 dz 0 0 0 <turn>`): WORLD points are
//       followed, not pixels - each block of the middle frame is found in every other frame by the turn's own mapping
//       (x' = f tan(atan(x / f) + a), y' = y cos(atan(x / f)) / cos(atan(x / f) + a); f found from the series: the
//       shift of the picture's middle over 20 frames), its mean taken there, and the series of the blocks seen for 4 s
//       or more measured as a held view's.
// Per block size (16, 32, 64, 128): each block's series b(t) is smoothed over 3 frames (what is faster than 10 Hz
// taken out), a 5 s running mean taken off (what is slower than 0.2 Hz: a picture settling after a cut is not flicker),
// and what is left measured - its standard deviation ("band") and its range from the 1st to the 99th percentile
// ("swing"), in display luma levels (0-255) and as a share of the block's mean; a block PULSES when its swing is over
// kPulseLevels levels and over kPulseShare of its mean. The count of pulses: the band's crossings above half the swing.
// Independent per-pixel noise falls with the block's side (1 / side); an error shared by a region doesn't - the table's
// `shared` is the 128-pixel blocks' band over the 16-pixel blocks' (1/8 for independent noise, 1 for a region moving as
// one). The whole frame's mean is followed the same way (the exposure).
import * as fs from "node:fs";
import * as path from "node:path";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng, encodePng } from "thug2-level-converter-core/lib/frame_diff.ts";
import { parseFrames, readExr } from "./motion_error.ts";

const USAGE =
    "usage: region_flicker.ts reduce <series folder> <out.json> [--skip N] [--fps 60] [--heatmap out.png] [--strip out.png] " +
    "[--strip-size 128] | raw <pt frames ... inputs folder>... --crop x,y,w,h [--input colour | frame] | memory <series folder>... [--skip N] [--crop x,y,w,h] | table <out.json>... [--size 64] | pan <series folder> <out.json> --turn <degrees a frame> [--size 64] [--heatmap out.png]";

export const kBase = 16;
export const kSizes = [16, 32, 64, 128];
// A block pulses: its band-limited swing over this many display levels and over this share of its mean.
export const kPulseLevels = 3;
export const kPulseShare = 0.03;
const kFastFrames = 3; // (the 10 Hz side at 60 frames a second, about)
const kSlowSeconds = 5; // (the 0.2 Hz side)

export interface BlockStat {
    x: number;
    y: number;
    mean: number;
    band: number;
    swing: number;
    pulses: number;
    hz: number; // the strongest frequency of the band
}

export interface SizeStats {
    size: number;
    blocks: number;
    pulsing: number; // blocks that pulse
    bandMean: number;
    bandTop: number; // the 99th percentile of the blocks' band
    swingTop: number;
    swingMax: number;
    worst: BlockStat[];
    // every block's swing and mean, row-major (blocks across: floor(width / size)) - two series of one view compared
    across: number;
    swings: number[];
    means: number[];
}

export interface Reduced {
    series: string;
    frames: number;
    width: number;
    height: number;
    fps: number;
    // (the whole picture's mean: its statistics and - `means` - every frame's, what the exposure does to it)
    frame: { mean: number; band: number; swing: number; hz: number; means?: number[] };
    shared: number;
    sizes: SizeStats[];
    // (the fine noise: a pixel's change from one frame to the next less its 16-pixel block's, mean absolute, in levels)
    grain?: number;
}

function runningMean(values: Float32Array, window: number): Float32Array {
    const n = values.length;
    const out = new Float32Array(n);
    const half = Math.floor(window / 2);
    const prefix = new Float64Array(n + 1);
    for (let i = 0; i < n; i++) prefix[i + 1] = prefix[i]! + values[i]!;
    for (let i = 0; i < n; i++) {
        const a = Math.max(0, i - half);
        const b = Math.min(n, i + half + 1);
        out[i] = (prefix[b]! - prefix[a]!) / (b - a);
    }
    return out;
}

// What of a series lies between 0.2 and 10 Hz (about): smoothed over three frames, less its 5 s running mean.
export function bandOf(values: Float32Array, fps: number): Float32Array {
    const fast = runningMean(values, kFastFrames);
    const slow = runningMean(values, Math.max(kFastFrames + 2, Math.round(kSlowSeconds * fps) | 1));
    const out = new Float32Array(values.length);
    for (let i = 0; i < values.length; i++) out[i] = fast[i]! - slow[i]!;
    return out;
}

export function seriesStat(
    values: Float32Array,
    fps: number,
): { mean: number; band: number; swing: number; pulses: number; hz: number } {
    const n = values.length;
    let sum = 0;
    for (const v of values) sum += v;
    const mean = sum / Math.max(n, 1);
    const band = bandOf(values, fps);
    let squares = 0;
    for (const v of band) squares += v * v;
    const sorted = Float32Array.from(band).sort();
    const low = sorted[Math.floor(0.01 * (n - 1))] ?? 0;
    const high = sorted[Math.ceil(0.99 * (n - 1))] ?? 0;
    const swing = high - low;
    // (pulses: the band rising through a quarter of the swing above its middle, having been a quarter below)
    let pulses = 0;
    let below = true;
    for (const v of band) {
        if (below && v > swing / 4) {
            ++pulses;
            below = false;
        } else if (!below && v < -swing / 4) {
            below = true;
        }
    }
    // (the strongest frequency between 0.2 and 10 Hz: a plain Fourier sum at 0.1 Hz steps)
    let best = 0;
    let hz = 0;
    for (let f = 0.2; f <= 10.0001; f += 0.1) {
        let re = 0;
        let im = 0;
        for (let t = 0; t < n; t++) {
            const a = (2 * Math.PI * f * t) / fps;
            re += band[t]! * Math.cos(a);
            im += band[t]! * Math.sin(a);
        }
        const power = re * re + im * im;
        if (power > best) {
            best = power;
            hz = f;
        }
    }
    return { mean, band: Math.sqrt(squares / Math.max(n, 1)), swing, pulses, hz: Math.round(hz * 10) / 10 };
}

function percentile(values: number[], share: number): number {
    if (values.length === 0) return 0;
    const sorted = [...values].sort((a, b) => a - b);
    return sorted[Math.min(sorted.length - 1, Math.floor(share * sorted.length))]!;
}

export function pulses(stat: { mean: number; swing: number }): boolean {
    return stat.swing > kPulseLevels && stat.swing > kPulseShare * stat.mean;
}

// The 16-pixel blocks' means (frame-major: frames x (bw x bh)) into every size's statistics.
export function reduceBlocks(
    base: Float32Array[],
    bw: number,
    bh: number,
    fps: number,
): { sizes: SizeStats[]; frame: Reduced["frame"]; shared: number } {
    const n = base.length;
    const sizes: SizeStats[] = [];
    for (const size of kSizes) {
        const k = size / kBase;
        const stats: BlockStat[] = [];
        const series = new Float32Array(n);
        for (let by = 0; by + k <= bh; by += k) {
            for (let bx = 0; bx + k <= bw; bx += k) {
                for (let t = 0; t < n; t++) {
                    let sum = 0;
                    const f = base[t]!;
                    for (let y = by; y < by + k; y++) for (let x = bx; x < bx + k; x++) sum += f[y * bw + x]!;
                    series[t] = sum / (k * k);
                }
                stats.push({ x: bx * kBase, y: by * kBase, ...seriesStat(series, fps) });
            }
        }
        const worst = [...stats]
            .filter(pulses)
            .sort((a, b) => b.swing - a.swing)
            .slice(0, 8);
        sizes.push({
            size,
            blocks: stats.length,
            pulsing: stats.filter(pulses).length,
            bandMean: stats.reduce((a, s) => a + s.band, 0) / Math.max(stats.length, 1),
            bandTop: percentile(
                stats.map((s) => s.band),
                0.99,
            ),
            swingTop: percentile(
                stats.map((s) => s.swing),
                0.99,
            ),
            swingMax: stats.reduce((a, s) => Math.max(a, s.swing), 0),
            worst,
            across: Math.floor(bw / k),
            swings: stats.map((s) => Math.round(s.swing * 100) / 100),
            means: stats.map((s) => Math.round(s.mean * 10) / 10),
        });
    }
    const whole = new Float32Array(n);
    for (let t = 0; t < n; t++) {
        let sum = 0;
        for (const v of base[t]!) sum += v;
        whole[t] = sum / (bw * bh);
    }
    const w = seriesStat(whole, fps);
    const fine = sizes[0]!.bandMean;
    return {
        sizes,
        frame: {
            mean: w.mean,
            band: w.band,
            swing: w.swing,
            hz: w.hz,
            means: Array.from(whole, (v) => Math.round(v * 100) / 100),
        },
        shared: fine > 0 ? sizes[sizes.length - 1]!.bandMean / fine : 0,
    };
}

function framesOf(folder: string): string[] {
    return fs
        .readdirSync(folder)
        .filter((f) => /^frame_\d+\.png$/i.test(f))
        .sort()
        .map((f) => path.join(folder, f));
}

function lumaBlocks(rgb: Uint8Array, width: number, bw: number, bh: number): Float32Array {
    const out = new Float32Array(bw * bh);
    for (let by = 0; by < bh; by++) {
        for (let bx = 0; bx < bw; bx++) {
            let sum = 0;
            for (let y = by * kBase; y < (by + 1) * kBase; y++) {
                let at = (y * width + bx * kBase) * 3;
                for (let x = 0; x < kBase; x++, at += 3)
                    sum += 0.2126 * rgb[at]! + 0.7152 * rgb[at + 1]! + 0.0722 * rgb[at + 2]!;
            }
            out[by * bw + bx] = sum / (kBase * kBase);
        }
    }
    return out;
}

function heat(v: number): [number, number, number] {
    const t = Math.max(0, Math.min(1, v));
    return [
        Math.round(255 * Math.min(1, t * 3)),
        Math.round(255 * Math.max(0, Math.min(1, t * 3 - 1))),
        Math.round(255 * Math.max(0, t * 3 - 2)),
    ];
}

function reduce(
    folder: string,
    out: string,
    skip: number,
    fps: number,
    heatmap: string,
    strip: string,
    stripSize: number,
): Reduced {
    const files = framesOf(folder).slice(skip);
    if (files.length < 30) throw new Error(`${folder}: ${files.length} frames (30 at least)`);
    let width = 0;
    let height = 0;
    let bw = 0;
    let bh = 0;
    const base: Float32Array[] = [];
    let before: Float32Array | undefined;
    let grainSum = 0;
    let grainCount = 0;
    for (const file of files) {
        const image = decodePng(fs.readFileSync(file));
        if (width === 0) {
            width = image.width;
            height = image.height;
            bw = Math.floor(width / kBase);
            bh = Math.floor(height / kBase);
        }
        const blocks = lumaBlocks(image.rgb, width, bw, bh);
        const luma = lumaOf(image.rgb, width * height);
        if (before) {
            grainSum += grainOf(before, luma, base[base.length - 1]!, blocks, width, bw, bh);
            grainCount++;
        }
        before = luma;
        base.push(blocks);
    }
    const { sizes, frame, shared } = reduceBlocks(base, bw, bh, fps);
    const grain = grainCount > 0 ? grainSum / grainCount : 0;
    const reduced: Reduced = { series: folder, frames: files.length, width, height, fps, frame, shared, sizes, grain };
    fs.writeFileSync(out, JSON.stringify(reduced, null, 1));
    if (heatmap) {
        // (the 16-pixel blocks' band-limited swing over the first frame at a third of its light: white at 12 levels)
        const first = decodePng(fs.readFileSync(files[0]!));
        const rgb = Buffer.from(first.rgb);
        const series = new Float32Array(base.length);
        for (let by = 0; by < bh; by++) {
            for (let bx = 0; bx < bw; bx++) {
                for (let t = 0; t < base.length; t++) series[t] = base[t]![by * bw + bx]!;
                const s = seriesStat(series, fps);
                const c = heat(s.swing / 12);
                for (let y = by * kBase; y < (by + 1) * kBase; y++) {
                    for (let x = bx * kBase; x < (bx + 1) * kBase; x++) {
                        const at = (y * width + x) * 3;
                        for (let k = 0; k < 3; k++)
                            rgb[at + k] = Math.min(255, Math.round(rgb[at + k]! / 3 + c[k]! * 0.8));
                    }
                }
            }
        }
        fs.writeFileSync(heatmap, encodePng({ width, height, rgb }));
    }
    const coarse = sizes.find((s) => s.size === stripSize) ?? sizes[sizes.length - 1]!;
    if (strip && coarse.worst.length > 0) {
        // (the worst block of that size with a margin of half its side, at its darkest and brightest moments in turn:
        // 12 frames spread over the series' extremes, in a row)
        const b = coarse.worst[0]!;
        const margin = stripSize / 2;
        const x0 = Math.max(0, Math.min(width - stripSize - 2 * margin, b.x - margin));
        const y0 = Math.max(0, Math.min(height - stripSize - 2 * margin, b.y - margin));
        const side = Math.min(stripSize + 2 * margin, width, height);
        const k = stripSize / kBase;
        const series = base.map((f) => {
            let sum = 0;
            for (let y = b.y / kBase; y < b.y / kBase + k; y++)
                for (let x = b.x / kBase; x < b.x / kBase + k; x++) sum += f[y * bw + x]!;
            return sum / (k * k);
        });
        // (a window of 12 consecutive frame pairs around the largest change over 6 frames)
        let at = 0;
        let most = 0;
        for (let t = 0; t + 6 < series.length; t++) {
            const d = Math.abs(series[t + 6]! - series[t]!);
            if (d > most) {
                most = d;
                at = t;
            }
        }
        const count = 12;
        const start = Math.max(0, Math.min(files.length - count, at - 3));
        const rgb = Buffer.alloc(side * count * side * 3);
        for (let i = 0; i < count; i++) {
            const image = decodePng(fs.readFileSync(files[start + i]!));
            for (let y = 0; y < side; y++) {
                const from = ((y0 + y) * width + x0) * 3;
                rgb.set(image.rgb.subarray(from, from + side * 3), (y * side * count + i * side) * 3);
            }
        }
        fs.writeFileSync(strip, encodePng({ width: side * count, height: side, rgb }));
        fs.writeFileSync(
            strip.replace(/\.png$/i, ".txt"),
            `${folder}: the ${stripSize}-pixel block at ${b.x},${b.y} (crop ${x0},${y0} ${side}x${side}), frames ${skip + start + 1} to ${skip + start + count}\n` +
                `its mean a frame: ${series.map((v) => v.toFixed(1)).join(" ")}\n`,
        );
    }
    return reduced;
}

// --- a turn: world points followed -------------------------------------------------------------------------------------

function lumaOf(rgb: Uint8Array, count: number): Float32Array {
    const out = new Float32Array(count);
    for (let i = 0, at = 0; i < count; i++, at += 3)
        out[i] = 0.2126 * rgb[at]! + 0.7152 * rgb[at + 1]! + 0.0722 * rgb[at + 2]!;
    return out;
}

// The fine noise between two frames: each pixel's change less its block's change, mean absolute (levels) - what is
// left of the flicker when the regions' own pulse is taken out.
export function grainOf(
    a: Float32Array,
    b: Float32Array,
    blocksA: Float32Array,
    blocksB: Float32Array,
    width: number,
    bw: number,
    bh: number,
): number {
    let sum = 0;
    for (let by = 0; by < bh; by++) {
        for (let bx = 0; bx < bw; bx++) {
            const shift = blocksB[by * bw + bx]! - blocksA[by * bw + bx]!;
            for (let y = by * kBase; y < (by + 1) * kBase; y++) {
                const row = y * width;
                for (let x = bx * kBase; x < (bx + 1) * kBase; x++) sum += Math.abs(b[row + x]! - a[row + x]! - shift);
            }
        }
    }
    return sum / (bw * bh * kBase * kBase);
}

// The summed-area table of a frame's luma ((w + 1) x (h + 1)).
function integral(luma: Float32Array, w: number, h: number): Float64Array {
    const out = new Float64Array((w + 1) * (h + 1));
    for (let y = 0; y < h; y++) {
        let row = 0;
        for (let x = 0; x < w; x++) {
            row += luma[y * w + x]!;
            out[(y + 1) * (w + 1) + x + 1] = out[y * (w + 1) + x + 1]! + row;
        }
    }
    return out;
}

function boxMean(table: Float64Array, w: number, x0: number, y0: number, side: number): number {
    const x1 = x0 + side;
    const y1 = y0 + side;
    const s = w + 1;
    return (table[y1 * s + x1]! - table[y0 * s + x1]! - table[y1 * s + x0]! + table[y0 * s + x0]!) / (side * side);
}

// The focal length (pixels) and the turn's direction from two frames `gap` apart: the shift of the middle band that fits best.
export function focalOf(a: Float32Array, b: Float32Array, w: number, h: number, turn: number, gap: number): number {
    const bw = Math.min(512, w / 4);
    const x0 = Math.floor(w / 2 - bw / 2);
    const y0 = Math.floor(h / 4);
    const y1 = Math.floor((3 * h) / 4);
    let best = Infinity;
    let shift = 0;
    for (let d = -Math.floor(w / 5); d <= Math.floor(w / 5); d++) {
        let sum = 0;
        for (let y = y0; y < y1; y += 3)
            for (let x = x0; x < x0 + bw; x += 2) sum += Math.abs(a[y * w + x]! - b[y * w + x + d]!);
        if (sum < best) {
            best = sum;
            shift = d;
        }
    }
    // (a point at the middle goes to f tan(angle); the sign is the turn's direction on the screen)
    return shift / Math.tan((gap * turn * Math.PI) / 180);
}

function pan(folder: string, out: string, turn: number, size: number, fps: number, heatmap: string): number {
    const files = framesOf(folder);
    if (files.length < 240) throw new Error(`${folder}: ${files.length} frames (240 at least)`);
    const first = decodePng(fs.readFileSync(files[0]!));
    const { width, height } = first;
    const gap = 20;
    const f = focalOf(
        lumaOf(first.rgb, width * height),
        lumaOf(decodePng(fs.readFileSync(files[gap]!)).rgb, width * height),
        width,
        height,
        turn,
        gap,
    );
    const middle = files.length >> 1;
    const step = (turn * Math.PI) / 180;
    // (the middle frame's blocks: their centres from the picture's middle)
    const blocks: { x: number; y: number; series: Float32Array; from: number; to: number }[] = [];
    for (let y = 0; y + size <= height; y += size)
        for (let x = 0; x + size <= width; x += size)
            blocks.push({ x, y, series: new Float32Array(files.length), from: -1, to: -1 });
    for (let t = 0; t < files.length; t++) {
        const image = decodePng(fs.readFileSync(files[t]!));
        const table = integral(lumaOf(image.rgb, width * height), width, height);
        const angle = (t - middle) * step;
        for (const b of blocks) {
            const cx = b.x + size / 2 - width / 2;
            const cy = b.y + size / 2 - height / 2;
            const a0 = Math.atan(cx / f);
            const a = a0 + angle * Math.sign(f);
            if (Math.abs(a) > 1.2) continue;
            const fa = Math.abs(f);
            const x = Math.round(fa * Math.tan(a) + width / 2 - size / 2);
            const y = Math.round((cy * Math.cos(a0)) / Math.cos(a) + height / 2 - size / 2);
            if (x < 0 || y < 0 || x + size > width || y + size > height) {
                if (b.from >= 0 && b.to < 0) b.to = t;
                continue;
            }
            if (b.to >= 0) continue; // (one run of frames a block)
            if (b.from < 0) b.from = t;
            b.series[t] = boxMean(table, width, x, y, size);
        }
    }
    const stats: (BlockStat & { frames: number })[] = [];
    let change = 0;
    let changes = 0;
    for (const b of blocks) {
        const to = b.to < 0 ? files.length : b.to;
        if (b.from < 0 || to - b.from < 4 * fps) continue;
        stats.push({ x: b.x, y: b.y, frames: to - b.from, ...seriesStat(b.series.subarray(b.from, to), fps) });
        // (a world block's mean from one frame to the next: the picture's broad change a frame)
        for (let t = b.from + 1; t < to; t++) {
            change += Math.abs(b.series[t]! - b.series[t - 1]!);
            changes++;
        }
    }
    const pulsing = stats.filter(pulses);
    const worst = [...pulsing].sort((p, q) => q.swing - p.swing).slice(0, 8);
    const result = {
        series: folder,
        frames: files.length,
        focal: f,
        size,
        blocks: stats.length,
        pulsing: pulsing.length,
        bandMean: stats.reduce((p, q) => p + q.band, 0) / Math.max(stats.length, 1),
        bandTop: percentile(
            stats.map((q) => q.band),
            0.99,
        ),
        swingTop: percentile(
            stats.map((q) => q.swing),
            0.99,
        ),
        swingMax: stats.reduce((p, q) => Math.max(p, q.swing), 0),
        changeMean: change / Math.max(changes, 1),
        worst,
    };
    fs.writeFileSync(out, JSON.stringify(result, null, 1));
    if (heatmap) {
        const image = decodePng(fs.readFileSync(files[middle]!));
        const rgb = Buffer.from(image.rgb);
        for (const b of stats) {
            const c = heat(b.swing / 12);
            for (let y = b.y; y < b.y + size; y++) {
                for (let x = b.x; x < b.x + size; x++) {
                    const at = (y * width + x) * 3;
                    for (let k = 0; k < 3; k++) rgb[at + k] = Math.min(255, Math.round(rgb[at + k]! / 3 + c[k]! * 0.8));
                }
            }
        }
        fs.writeFileSync(heatmap, encodePng({ width, height, rgb }));
    }
    const w = worst[0];
    print(
        `${path.basename(folder)}: turn ${turn} deg a frame, focal ${f.toFixed(0)} px; ${size}-pixel world blocks ${result.pulsing}/${result.blocks} pulsing, band ${result.bandMean.toFixed(2)} ` +
            `(99th ${result.bandTop.toFixed(2)}), swing 99th ${result.swingTop.toFixed(1)} max ${result.swingMax.toFixed(1)}, change a frame ${result.changeMean.toFixed(3)}` +
            (w
                ? `; worst ${w.x},${w.y} mean ${w.mean.toFixed(0)} swing ${w.swing.toFixed(1)} ${w.pulses} pulses ${w.hz} Hz`
                : ""),
    );
    return 0;
}

// How long a pixel's error lives. Over a crop of the series each pixel's luma against its own mean: the correlation of
// its deviation `lag` frames apart, pooled over the pixels (the covariances' sum over the variances' sum - 0 for noise
// drawn anew every frame, whatever its size), and the correlation time 1 + 2 x the lags' sum (frames: how many frames
// a temporal filter must span to get ONE independent sample). `outlived`: of the frames a pixel spends over twice its
// mean + 4 levels, the share that lie in a run of 8 frames or more.
export const kLags = [1, 2, 4, 8, 16, 32, 64];
export function memoryOf(
    series: Float32Array[],
    pixels: number,
): { noise: number; lags: number[]; time: number; outlived: number } {
    const n = series.length;
    const mean = new Float64Array(pixels);
    for (const frame of series) for (let i = 0; i < pixels; i++) mean[i]! += frame[i]! / n;
    let variance = 0;
    for (const frame of series) for (let i = 0; i < pixels; i++) variance += (frame[i]! - mean[i]!) ** 2;
    const most = Math.min(kLags.at(-1)!, n - 2);
    const all = new Float64Array(most + 1);
    for (let lag = 1; lag <= most; lag++) {
        let sum = 0;
        for (let f = lag; f < n; f++) {
            const a = series[f]!;
            const b = series[f - lag]!;
            for (let i = 0; i < pixels; i++) sum += (a[i]! - mean[i]!) * (b[i]! - mean[i]!);
        }
        all[lag] = variance > 0 ? sum / (n - lag) / (variance / n) : 0;
    }
    let time = 1;
    for (let lag = 1; lag <= most; lag++) time += 2 * all[lag]!;
    let high = 0;
    let lasting = 0;
    for (let i = 0; i < pixels; i++) {
        const limit = 2 * mean[i]! + 4;
        let run = 0;
        for (let f = 0; f <= n; f++) {
            if (f < n && series[f]![i]! > limit) {
                run++;
                continue;
            }
            high += run;
            if (run >= 8) lasting += run;
            run = 0;
        }
    }
    return {
        noise: Math.sqrt(variance / n / pixels),
        lags: kLags.filter((lag) => lag <= most).map((lag) => all[lag]!),
        time,
        outlived: high > 0 ? lasting / high : 0,
    };
}

function memory(folder: string, skip: number, crop: string): number {
    const files = framesOf(folder).slice(skip);
    if (files.length < 30) throw new Error(`${folder}: ${files.length} frames (30 at least)`);
    const series: Float32Array[] = [];
    let x0 = 0;
    let y0 = 0;
    let cw = 0;
    let ch = 0;
    for (const file of files) {
        const image = decodePng(fs.readFileSync(file));
        if (cw === 0) {
            const box = crop === "" ? [0, 0, image.width, image.height] : crop.split(",").map(Number);
            if (box.length !== 4 || box.some((v) => !Number.isInteger(v)))
                throw new Error(`--crop x,y,w,h, not ${crop}`);
            [x0, y0, cw, ch] = box as [number, number, number, number];
            cw = Math.min(cw, image.width - x0);
            ch = Math.min(ch, image.height - y0);
        }
        const luma = new Float32Array(cw * ch);
        for (let y = 0; y < ch; y++) {
            for (let x = 0; x < cw; x++) {
                const at = ((y0 + y) * image.width + x0 + x) * 3;
                luma[y * cw + x] = 0.2126 * image.rgb[at]! + 0.7152 * image.rgb[at + 1]! + 0.0722 * image.rgb[at + 2]!;
            }
        }
        series.push(luma);
    }
    const m = memoryOf(series, cw * ch);
    print(
        `${path.basename(folder).padEnd(22)} ${series.length} frames, ${cw}x${ch} at ${x0},${y0}: a pixel's noise ${m.noise.toFixed(2)} levels; ` +
            `correlation ${kLags
                .slice(0, m.lags.length)
                .map((lag, k) => `${lag}: ${m.lags[k]!.toFixed(2)}`)
                .join("  ")}; ` +
            `correlation time ${m.time.toFixed(1)} frames; ${(100 * m.outlived).toFixed(0)} % of the bright outliers' frames in runs of 8+`,
    );
    return 0;
}

// What the denoiser is GIVEN: a `pt frames <n> <folder> 1 inputs` series' noisy colour (inputs_NNNN_colour.exr, linear,
// the drawn size) over a crop, each frame over its pre-exposure. Per sample (a pixel of a frame) its luminance against
// the crop's mean: the quantiles, the share of the crop's light that comes in samples over 10 x and over 100 x the mean
// (the tail a denoiser can't average away), and the pixels' memory (memoryOf: a spike that lasts one frame or twenty).
export function tailOf(
    series: Float32Array[],
    pixels: number,
): { mean: number; quantiles: number[]; over10: number; over100: number } {
    let sum = 0;
    const all: number[] = [];
    for (const frame of series) {
        for (let i = 0; i < pixels; i++) {
            sum += frame[i]!;
            all.push(frame[i]!);
        }
    }
    const mean = sum / Math.max(all.length, 1);
    all.sort((x, y) => x - y);
    let over10 = 0;
    let over100 = 0;
    for (const v of all) {
        if (v > 10 * mean) over10 += v;
        if (v > 100 * mean) over100 += v;
    }
    const q = (share: number): number =>
        all[Math.min(all.length - 1, Math.floor(share * all.length))]! / Math.max(mean, 1e-30);
    return {
        mean,
        quantiles: [q(0.5), q(0.9), q(0.99), q(0.999), q(0.9999), q(1)],
        over10: over10 / Math.max(sum, 1e-30),
        over100: over100 / Math.max(sum, 1e-30),
    };
}

function raw(folder: string, crop: string, name: string): number {
    // (frames.txt is written when the series ends: a series cut short has none - its pictures then as they are)
    const list = path.join(folder, "frames.txt");
    const frames = fs.existsSync(list) ? parseFrames(fs.readFileSync(list, "utf8")) : [];
    const count =
        frames.length > 0 ? frames.length : fs.readdirSync(folder).filter((f) => /^frame_\d+\.exr$/.test(f)).length + 1;
    const box = crop.split(",").map(Number);
    if (box.length !== 4 || box.some((v) => !Number.isInteger(v)))
        throw new Error(`--crop x,y,w,h (the drawn size's pixels), not ${crop}`);
    const [x0, y0, cw, ch] = box as [number, number, number, number];
    const series: Float32Array[] = [];
    for (let k = 1; k <= count; k++) {
        const file = path.join(
            folder,
            name === "frame"
                ? `frame_${String(k).padStart(4, "0")}.exr`
                : `inputs_${String(k).padStart(4, "0")}_${name}.exr`,
        );
        if (!fs.existsSync(file)) continue;
        const image = readExr(fs.readFileSync(file));
        const scale = name === "frame" ? image.width / (frames[k - 1]?.width || image.width) : 1;
        const luma = new Float32Array(cw * ch);
        for (let y = 0; y < ch; y++) {
            for (let x = 0; x < cw; x++) {
                const at = (Math.floor((y0 + y) * scale) * image.width + Math.floor((x0 + x) * scale)) * 3;
                const v =
                    (0.2126 * image.rgb[at]! + 0.7152 * image.rgb[at + 1]! + 0.0722 * image.rgb[at + 2]!) /
                    (frames[k - 1]?.preExposure ?? 1);
                luma[y * cw + x] = Number.isFinite(v) ? v : 0;
            }
        }
        series.push(luma);
    }
    if (series.length < 4) throw new Error(`${folder}: ${series.length} ${name} pictures`);
    const t = tailOf(series, cw * ch);
    const m = memoryOf(series, cw * ch);
    print(
        `${path.basename(folder).padEnd(18)} ${name}: ${series.length} frames, ${cw}x${ch} at ${x0},${y0}: mean ${t.mean.toPrecision(4)}; a sample over the mean - ` +
            `median ${t.quantiles[0]!.toFixed(2)}, 90 % ${t.quantiles[1]!.toFixed(2)}, 99 % ${t.quantiles[2]!.toFixed(1)}, 99.9 % ${t.quantiles[3]!.toFixed(1)}, ` +
            `99.99 % ${t.quantiles[4]!.toFixed(0)}, most ${t.quantiles[5]!.toFixed(0)}; ${(100 * t.over10).toFixed(1)} % of the light in samples over 10 x the mean, ` +
            `${(100 * t.over100).toFixed(1)} % over 100 x; correlation ${kLags
                .slice(0, m.lags.length)
                .map((lag, k) => `${lag}: ${m.lags[k]!.toFixed(2)}`)
                .join("  ")}; ` +
            `${(100 * m.outlived).toFixed(0)} % of the bright outliers' frames in runs of 8+`,
    );
    return 0;
}

export function line(r: Reduced, size: number): string {
    const s = r.sizes.find((x) => x.size === size) ?? r.sizes[0]!;
    const w = s.worst[0];
    return [
        path.basename(r.series).padEnd(22),
        String(r.frames).padStart(4),
        r.frame.mean.toFixed(1).padStart(6),
        `${r.frame.swing.toFixed(2)}`.padStart(6),
        `${s.pulsing}/${s.blocks}`.padStart(9),
        s.bandMean.toFixed(2).padStart(6),
        s.bandTop.toFixed(2).padStart(6),
        s.swingTop.toFixed(1).padStart(6),
        s.swingMax.toFixed(1).padStart(6),
        r.shared.toFixed(2).padStart(6),
        w
            ? `  worst ${w.x},${w.y} mean ${w.mean.toFixed(0)} swing ${w.swing.toFixed(1)} (${((100 * w.swing) / Math.max(w.mean, 1)).toFixed(0)} %) ${w.pulses} pulses ${w.hz} Hz`
            : "  none pulsing",
    ].join(" ");
}

export const kHeader = `${"series".padEnd(22)} ${"n".padStart(4)} ${"frame".padStart(6)} ${"fswing".padStart(6)} ${"pulsing".padStart(9)} ${"band".padStart(6)} ${"band99".padStart(6)} ${"swng99".padStart(6)} ${"swgmax".padStart(6)} ${"shared".padStart(6)}`;

// Two series of one held view: over the blocks that pulse in the first, the second's swing against the first's - what
// a switch thrown between them took away (1: nothing; 0: all of it) - and the blocks that pulse in each.
export function compare(base: Reduced, other: Reduced, size: number): string {
    const a = base.sizes.find((s) => s.size === size)!;
    const b = other.sizes.find((s) => s.size === size)!;
    let sumA = 0;
    let sumB = 0;
    let count = 0;
    for (let i = 0; i < a.swings.length; i++) {
        if (!pulses({ mean: a.means[i]!, swing: a.swings[i]! })) continue;
        sumA += a.swings[i]!;
        sumB += b.swings[i] ?? 0;
        ++count;
    }
    const mean = (s: SizeStats): number => s.means.reduce((p, q) => p + q, 0) / Math.max(s.means.length, 1);
    return (
        `${path.basename(other.series).padEnd(22)} pulsing ${String(b.pulsing).padStart(4)} (base ${a.pulsing}); over the base's ${count} pulsing blocks its swing ` +
        `${(sumB / Math.max(count, 1)).toFixed(2)} against ${(sumA / Math.max(count, 1)).toFixed(2)} = ${(sumB / Math.max(sumA, 1e-9)).toFixed(2)}; ` +
        `swing 99th ${b.swingTop.toFixed(1)} (${a.swingTop.toFixed(1)}), max ${b.swingMax.toFixed(1)} (${a.swingMax.toFixed(1)}); picture mean ${mean(b).toFixed(1)} (${mean(a).toFixed(1)})`
    );
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            skip: { type: "string", default: "0" },
            fps: { type: "string", default: "60" },
            heatmap: { type: "string", default: "" },
            strip: { type: "string", default: "" },
            "strip-size": { type: "string", default: "128" },
            size: { type: "string", default: "64" },
            turn: { type: "string", default: "0" },
            crop: { type: "string", default: "" },
            input: { type: "string", default: "colour" },
        },
        allowPositionals: true,
    });
    const command = positionals[0];
    if (command === "reduce" && positionals.length === 3) {
        const r = reduce(
            positionals[1]!,
            positionals[2]!,
            Number(values.skip),
            Number(values.fps),
            values.heatmap,
            values.strip,
            Number(values["strip-size"]),
        );
        print(kHeader);
        for (const size of kSizes) print(`${line(r, size)}  [${size} px]`);
        print(`grain ${(r.grain ?? 0).toFixed(3)} levels (a pixel's change a frame less its 16-pixel block's)`);
        return 0;
    }
    if (command === "pan" && positionals.length === 3 && Number(values.turn) !== 0) {
        return pan(
            positionals[1]!,
            positionals[2]!,
            Number(values.turn),
            Number(values.size),
            Number(values.fps),
            values.heatmap,
        );
    }
    if (command === "compare" && positionals.length >= 3) {
        const base = JSON.parse(fs.readFileSync(positionals[1]!, "utf8")) as Reduced;
        for (const file of positionals.slice(2))
            print(compare(base, JSON.parse(fs.readFileSync(file, "utf8")) as Reduced, Number(values.size)));
        return 0;
    }
    if (command === "memory" && positionals.length >= 2) {
        for (const folder of positionals.slice(1)) memory(folder, Number(values.skip), values.crop);
        return 0;
    }
    if (command === "raw" && positionals.length >= 2 && values.crop !== "") {
        for (const folder of positionals.slice(1)) raw(folder, values.crop, values.input);
        return 0;
    }
    if (command === "table" && positionals.length >= 2) {
        const size = Number(values.size);
        print(`${kHeader}  [${size} px blocks]`);
        for (const file of positionals.slice(1))
            print(line(JSON.parse(fs.readFileSync(file, "utf8")) as Reduced, size));
        return 0;
    }
    throw new Error(USAGE);
}

if (isMain(import.meta.url)) await runMain(() => main());
