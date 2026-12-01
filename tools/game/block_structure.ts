// NOT ORIGINAL - (round SQUARES) how much of the realtime picture's error against the path-traced reference is flat
// patches a few pixels across: the radiance cache's cells read where the camera sees them (~12 render pixels, powers of
// 2 with distance) showed as squares, each one light. Noise per pixel mostly averages out over a patch; a square doesn't.
//
//   node tools/game/block_structure.ts <Screenshots folder> --tag t [--spots bas_night,trg_night] [--rect x,y,w,h]
//        [--json file]
//     scene_bias.ts plan's pictures (scene_<tag>_<spot>_<tod>_realtime.exr / _reference.exr): per picture the error
//     e = log(1 + rt / m) - log(1 + ref / m) (m: the reference's median luma - relative steps, dark noise not deciding),
//     band-passed at the squares' scale: its mean over a kSmall-pixel box less its mean over a kLarge-pixel box (the
//     whole-scene bias and the picture's broad shapes out), RMS over the picture (or the rectangle, fractions of the
//     picture: 0.1,0.2,0.5,0.4). Per-pixel noise of variance s^2 leaves s^2 / kSmall^2 of it; a flat square of the
//     patches' size all of its step. Also the realtime picture's own band energy and the reference's (where the
//     reference has edges of its own at that scale - a grille - the two are compared against each other).
import * as fs from "node:fs";
import * as path from "node:path";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { luma, type Picture, readExr } from "./motion_error.ts";

const USAGE =
    "usage: block_structure.ts <Screenshots folder> --tag t [--spots a_night,b_night] [--rect x,y,w,h] [--json file]";

export const kSmall = 6; // pixels: the patch (at 1280 x 720 a cell is ~12 render pixels - half a cell's side)
export const kLarge = 36; // pixels: the broad shapes taken out

export interface Rect {
    x: number;
    y: number;
    w: number;
    h: number;
}

// A picture's lumas.
export function lumas(p: Picture): Float32Array {
    const out = new Float32Array(p.width * p.height);
    for (let i = 0; i < out.length; i++) out[i] = luma(p.rgb[i * 3]!, p.rgb[i * 3 + 1]!, p.rgb[i * 3 + 2]!);
    return out;
}

export function median(values: Float32Array): number {
    const sorted = Float64Array.from(values).sort();
    return sorted.length > 0 ? sorted[Math.floor(sorted.length / 2)]! : 0;
}

// Each pixel's mean over a size x size box centred on it (clipped at the picture's edges), by a summed-area table.
export function boxMean(values: Float64Array, width: number, height: number, size: number): Float64Array {
    const w1 = width + 1;
    const table = new Float64Array(w1 * (height + 1));
    for (let y = 0; y < height; y++) {
        let row = 0;
        for (let x = 0; x < width; x++) {
            row += values[y * width + x]!;
            table[(y + 1) * w1 + x + 1] = table[y * w1 + x + 1]! + row;
        }
    }
    const half = Math.floor(size / 2);
    const out = new Float64Array(width * height);
    for (let y = 0; y < height; y++) {
        const y0 = Math.max(0, y - half);
        const y1 = Math.min(height, y - half + size);
        for (let x = 0; x < width; x++) {
            const x0 = Math.max(0, x - half);
            const x1 = Math.min(width, x - half + size);
            const sum = table[y1 * w1 + x1]! - table[y0 * w1 + x1]! - table[y1 * w1 + x0]! + table[y0 * w1 + x0]!;
            out[y * width + x] = sum / ((y1 - y0) * (x1 - x0));
        }
    }
    return out;
}

// The band-passed values' RMS over the rectangle (pixels).
export function bandRms(values: Float64Array, width: number, height: number, r: Rect): number {
    const small = boxMean(values, width, height, kSmall);
    const large = boxMean(values, width, height, kLarge);
    let sum = 0;
    let n = 0;
    for (let y = r.y; y < r.y + r.h; y++) {
        for (let x = r.x; x < r.x + r.w; x++) {
            const d = small[y * width + x]! - large[y * width + x]!;
            sum += d * d;
            n++;
        }
    }
    return n > 0 ? Math.sqrt(sum / n) : 0;
}

export interface BlockStats {
    error: number; // the error's band RMS
    realtime: number; // the realtime picture's own
    reference: number; // the reference's own
}

export function blockStats(rt: Float32Array, ref: Float32Array, width: number, height: number, r: Rect): BlockStats {
    const m = Math.max(median(ref), 1.0e-6);
    const a = new Float64Array(rt.length);
    const b = new Float64Array(rt.length);
    const e = new Float64Array(rt.length);
    for (let i = 0; i < rt.length; i++) {
        a[i] = Math.log1p(Math.max(rt[i]!, 0) / m);
        b[i] = Math.log1p(Math.max(ref[i]!, 0) / m);
        e[i] = a[i]! - b[i]!;
    }
    return {
        error: bandRms(e, width, height, r),
        realtime: bandRms(a, width, height, r),
        reference: bandRms(b, width, height, r),
    };
}

export function parseRect(text: string | undefined, width: number, height: number): Rect {
    if (!text) return { x: 0, y: 0, w: width, h: height };
    const [fx, fy, fw, fh] = text.split(",").map(Number) as [number, number, number, number];
    const x = Math.round(fx * width);
    const y = Math.round(fy * height);
    return { x, y, w: Math.min(width - x, Math.round(fw * width)), h: Math.min(height - y, Math.round(fh * height)) };
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            tag: { type: "string", default: "" },
            spots: { type: "string" },
            rect: { type: "string" },
            json: { type: "string" },
        },
        allowPositionals: true,
    });
    const folder = positionals[0];
    if (!folder) {
        print(USAGE);
        return 2;
    }
    const tag = values.tag as string;
    const prefix = `scene_${tag ? tag + "_" : ""}`;
    const wanted = values.spots ? (values.spots as string).split(",") : undefined;
    const keys = fs
        .readdirSync(folder)
        .filter((f) => f.startsWith(prefix) && f.endsWith("_reference.exr"))
        .map((f) => f.slice(prefix.length, -"_reference.exr".length))
        .filter((k) => !wanted || wanted.includes(k))
        .filter((k) => fs.existsSync(path.join(folder, `${prefix}${k}_realtime.exr`)));
    const rows: Record<string, unknown>[] = [];
    print("spot / tod        error band   realtime band   reference band");
    for (const key of keys) {
        const rt = readExr(fs.readFileSync(path.join(folder, `${prefix}${key}_realtime.exr`)));
        const ref = readExr(fs.readFileSync(path.join(folder, `${prefix}${key}_reference.exr`)));
        const r = parseRect(values.rect as string | undefined, rt.width, rt.height);
        const s = blockStats(lumas(rt), lumas(ref), rt.width, rt.height, r);
        print(
            `${key.padEnd(16)} ${s.error.toFixed(4).padStart(10)} ${s.realtime.toFixed(4).padStart(14)}` +
                ` ${s.reference.toFixed(4).padStart(16)}`,
        );
        rows.push({ spot: key, ...s });
    }
    if (values.json) fs.writeFileSync(values.json as string, JSON.stringify(rows, null, 1));
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
