// NOT ORIGINAL - the flicker of a MOVING camera, from two captures of the same camera path (tools/game README): the
// picture's own change is in both, so what is left between them, block by block, is the renderer's chance.
//   node tools/game/motion_noise.ts <captureA> <captureB> [--block 32] [--skip 0]
// (each a folder of frame_0001.png ... of `capture`, the camera's command given just before it)
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { decodePng } from "thug2-level-converter-core/lib/frame_diff.ts";

export type Noise = { mean: number; p95: number; steps: number; most: number; frame: number; x: number; y: number };

// a and b: each frame's block means. The difference's rms over all blocks, its 95th percentile, how many times a
// block's difference moved by more than `step` from one frame to the next, and the largest such move and where.
export function motionNoise(
    a: readonly Float64Array[],
    b: readonly Float64Array[],
    columns: number,
    block: number,
    step = 2,
): Noise {
    const all: number[] = [];
    let squares = 0;
    let steps = 0;
    let most = 0;
    let frame = 0;
    let at = 0;
    const frames = Math.min(a.length, b.length);
    for (let f = 0; f < frames; f++) {
        for (let i = 0; i < a[0]!.length; i++) {
            const d = a[f]![i]! - b[f]![i]!;
            all.push(Math.abs(d));
            squares += d * d;
            if (f === 0) continue;
            const moved = Math.abs(d - (a[f - 1]![i]! - b[f - 1]![i]!));
            if (moved > step) steps++;
            if (moved > most) [most, frame, at] = [moved, f, i];
        }
    }
    all.sort((p, q) => p - q);
    return {
        mean: Math.sqrt(squares / Math.max(all.length, 1)),
        p95: all[Math.floor(all.length * 0.95)] ?? 0,
        steps,
        most,
        frame,
        x: (at % columns) * block,
        y: Math.floor(at / columns) * block,
    };
}

function blocks(folder: string, block: number, skip: number): { frames: Float64Array[]; columns: number } {
    const names = readdirSync(folder)
        .filter((n) => n.endsWith(".png"))
        .sort()
        .slice(skip);
    let columns = 0;
    const frames = names.map((name) => {
        const image = decodePng(readFileSync(join(folder, name)));
        columns = Math.floor(image.width / block);
        const rows = Math.floor(image.height / block);
        const sums = new Float64Array(columns * rows);
        for (let y = 0; y < rows * block; y++)
            for (let x = 0; x < columns * block; x++) {
                const at = (y * image.width + x) * 3;
                const luma = 0.2126 * image.rgb[at]! + 0.7152 * image.rgb[at + 1]! + 0.0722 * image.rgb[at + 2]!;
                sums[Math.floor(y / block) * columns + Math.floor(x / block)]! += luma / (block * block);
            }
        return sums;
    });
    return { frames, columns };
}

if (import.meta.main) {
    const args = process.argv.slice(2);
    const value = (name: string, fallback: number): number =>
        args.includes(name) ? Number(args[args.indexOf(name) + 1]) : fallback;
    const block = value("--block", 32);
    const [first, second] = args;
    if (first === undefined || second === undefined)
        throw new Error("motion_noise.ts <captureA> <captureB> [--block 32] [--skip 0]");
    const a = blocks(first, block, value("--skip", 0));
    const b = blocks(second, block, value("--skip", 0));
    const n = motionNoise(a.frames, b.frames, a.columns, block);
    console.log(
        `${first.split(/[\\/]/).slice(-2).join("/")} against ${second.split(/[\\/]/).pop()}: ${Math.min(a.frames.length, b.frames.length)} frames, ` +
            `rms ${n.mean.toFixed(3)}, p95 ${n.p95.toFixed(2)}, steps>2 ${n.steps}, largest ${n.most.toFixed(1)} at (${n.x},${n.y}) f${n.frame}`,
    );
}
