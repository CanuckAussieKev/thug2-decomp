// NOT ORIGINAL - a level's lighting sample set (round REMASTER): the places and views a level's lighting is judged at,
// derived from the level itself - never from where it looks good - and kept as data (data/light_samples/<level>.json),
// so the same set is captured again after every lighting or renderer change.
//
//   node tools/game/light_samples.ts derive --col <level.col.xbx> --nodes <level.json> --level <name>
//        [--count 30] [--cell 120] [--out data/light_samples/<name>.json]
//     the reachable floor: the collision's floor faces sampled on a grid (`cell` world units), a flood fill over it
//     from the level's restarts (a step up of at most the cell's size, any drop down, no collision face between two
//     cells' eye points), then `count` places spread over it (every restart first, then the place farthest from those
//     taken - farthest-point sampling: every room, ramp, stand and back area the skater reaches gets one before any
//     area gets two). Each place gets views from the eye (90 units over the floor): along its longest sight line, the
//     opposite way, across it, and up at the roof.
//   node tools/game/light_samples.ts plan <samples.json> --tag <name> [--settle 150] [--frames 1] [--tod noon]
//        [--only id,id] --out <commands.txt>
//     the automation commands that capture the set (run_game.ps1 -Level <level> -Commands (Get-Content <file>) -join ';'):
//     the world frozen (`console measure on`), per place the skater put there (`teleport`), per view the camera held,
//     `settle` frames drawn, then `frames` frames saved as Screenshots\<tag>\<id>_<view>\frame_NNNN.png with the
//     capture's sidecar (the meter's lines).
//   node tools/game/light_samples.ts report <Screenshots\<tag> folder> <samples.json> [--sheet <out folder>] [--json <file>]
//     per place and view: the metered luminance and the camera's EV100 (the sidecar's last meter lines), the picture's
//     mean display luma, its shares of near-black (< 8) and clipped (> 250) pixels, and its specks - pixels over the
//     fourth brightest of their 5 x 5 neighbourhood by 40 (a frame; with `frames` > 1 also the flickering ones and the pixels' temporal
//     deviation) - sorted worst first, with a verdict (dark / clipped / specks / ok by the thresholds below); --sheet
//     writes contact sheets (20 pictures each, a quarter size, their ids in sheet_NN.txt).
import * as fs from "node:fs";
import * as path from "node:path";
import * as col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { helpFromHeader, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng, encodePng, type Image } from "thug2-level-converter-core/lib/frame_diff.ts";

export type Vec3 = [number, number, number];

export interface SampleView {
    name: string; // long | back | side | up
    dir: Vec3;
}
export interface SamplePlace {
    id: string;
    at: Vec3; // the floor point
    eye: Vec3;
    why: string; // restart <name> | spread <n>
    views: SampleView[];
}
export interface SampleSet {
    level: string;
    derived: { cell: number; floorCells: number; reachable: number; restarts: number; note: string };
    places: SamplePlace[];
}

export const kEyeHeight = 90; // (over the standing skater's head)
// The verdict's thresholds (display luma 0 - 255 of the saved picture; shares of its pixels).
export const kDarkMean = 28; // a picture whose mean is under this reads as too dark to skate in
export const kBlackShare = 0.6; // more than this share of near-black pixels
export const kClippedShare = 0.03; // more than this share of clipped pixels
export const kSpeckShare = 150e-6; // specks over this share of the pixels (150 a million)

const sub = (a: Vec3, b: Vec3): Vec3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const cross = (a: Vec3, b: Vec3): Vec3 => [
    a[1] * b[2] - a[2] * b[1],
    a[2] * b[0] - a[0] * b[2],
    a[0] * b[1] - a[1] * b[0],
];
const dot = (a: Vec3, b: Vec3): number => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const dist = (a: Vec3, b: Vec3): number => Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);

interface Tri {
    a: Vec3;
    b: Vec3;
    c: Vec3;
    n: Vec3; // unit
}

// The collision's solid triangles (non-collidable and trigger faces left out).
export function solidTriangles(file: col.ColFile): Tri[] {
    const out: Tri[] = [];
    for (const o of file.objects) {
        for (const f of o.faces) {
            if (f[0] & (col.FACE_NON_COLLIDABLE | col.FACE_TRIGGER)) continue;
            const a = o.verts[f[2]]!.slice(0, 3) as Vec3;
            const b = o.verts[f[3]]!.slice(0, 3) as Vec3;
            const c = o.verts[f[4]]!.slice(0, 3) as Vec3;
            const n = cross(sub(b, a), sub(c, a));
            const length = Math.hypot(n[0], n[1], n[2]);
            if (length < 1e-6) continue;
            out.push({ a, b, c, n: [n[0] / length, n[1] / length, n[2] / length] });
        }
    }
    return out;
}

// Triangles by the (x, z) cells their boxes touch.
export class TriGrid {
    readonly cells = new Map<string, number[]>();
    readonly tris: Tri[];
    readonly size: number;
    constructor(tris: Tri[], size: number) {
        this.tris = tris;
        this.size = size;
        tris.forEach((t, i) => {
            const x0 = Math.floor(Math.min(t.a[0], t.b[0], t.c[0]) / size);
            const x1 = Math.floor(Math.max(t.a[0], t.b[0], t.c[0]) / size);
            const z0 = Math.floor(Math.min(t.a[2], t.b[2], t.c[2]) / size);
            const z1 = Math.floor(Math.max(t.a[2], t.b[2], t.c[2]) / size);
            for (let x = x0; x <= x1; ++x) {
                for (let z = z0; z <= z1; ++z) {
                    const key = `${x},${z}`;
                    let list = this.cells.get(key);
                    if (!list) {
                        list = [];
                        this.cells.set(key, list);
                    }
                    list.push(i);
                }
            }
        });
    }
    // The nearest hit of the ray from `from` along the unit `dir` within `reach`: its distance, or `reach`.
    ray(from: Vec3, dir: Vec3, reach: number): number {
        return this.hit(from, dir, reach).at;
    }
    // The same with the triangle hit (-1: none).
    hit(from: Vec3, dir: Vec3, reach: number): { at: number; tri: number } {
        let best = reach;
        let tri = -1;
        const seen = new Set<number>();
        const flat = Math.hypot(dir[0], dir[2]);
        const steps = Math.max(1, Math.ceil((flat * reach) / (this.size * 0.5)));
        for (let s = 0; s <= steps; ++s) {
            const t = (reach * s) / steps;
            if (t > best + this.size) break;
            const key = `${Math.floor((from[0] + dir[0] * t) / this.size)},${Math.floor((from[2] + dir[2] * t) / this.size)}`;
            for (const i of this.cells.get(key) ?? []) {
                if (seen.has(i)) continue;
                seen.add(i);
                const hit = rayTriangle(from, dir, this.tris[i]!);
                if (hit > 1e-3 && hit < best) {
                    best = hit;
                    tri = i;
                }
            }
        }
        return { at: best, tri };
    }
}

// Moller-Trumbore, both faces; Infinity for a miss.
export function rayTriangle(from: Vec3, dir: Vec3, t: Tri): number {
    const e1 = sub(t.b, t.a);
    const e2 = sub(t.c, t.a);
    const p = cross(dir, e2);
    const det = dot(e1, p);
    if (Math.abs(det) < 1e-9) return Infinity;
    const s = sub(from, t.a);
    const u = dot(s, p) / det;
    if (u < -1e-6 || u > 1 + 1e-6) return Infinity;
    const q = cross(s, e1);
    const v = dot(dir, q) / det;
    if (v < -1e-6 || u + v > 1 + 1e-6) return Infinity;
    return dot(e2, q) / det;
}

interface FloorNode {
    at: Vec3;
    cx: number;
    cz: number;
}

// The floor under each grid point: every height where a ray down meets an upward face with head room over it.
export function floorNodes(grid: TriGrid, cell: number): FloorNode[] {
    const out: FloorNode[] = [];
    let x0 = Infinity;
    let x1 = -Infinity;
    let z0 = Infinity;
    let z1 = -Infinity;
    for (const t of grid.tris) {
        for (const p of [t.a, t.b, t.c]) {
            x0 = Math.min(x0, p[0]);
            x1 = Math.max(x1, p[0]);
            z0 = Math.min(z0, p[2]);
            z1 = Math.max(z1, p[2]);
        }
    }
    for (let cx = Math.ceil(x0 / cell); cx <= Math.floor(x1 / cell); ++cx) {
        for (let cz = Math.ceil(z0 / cell); cz <= Math.floor(z1 / cell); ++cz) {
            const x = cx * cell + 0.37; // (off the grid lines the level's own edges lie on)
            const z = cz * cell + 0.23;
            const heights: number[] = [];
            for (const i of grid.cells.get(`${Math.floor(x / grid.size)},${Math.floor(z / grid.size)}`) ?? []) {
                const t = grid.tris[i]!;
                if (Math.abs(t.n[1]) < 0.5) continue;
                const hit = rayTriangle([x, 1e6, z], [0, -1, 0], t);
                if (Number.isFinite(hit)) heights.push(1e6 - hit);
            }
            heights.sort((a, b) => a - b);
            let last = -Infinity;
            for (const y of heights) {
                if (y - last < 20) continue;
                last = y;
                // head room: nothing within a standing skater's height over it
                if (grid.ray([x, y + 4, z], [0, 1, 0], 90) < 90) continue;
                out.push({ at: [x, y, z], cx, cz });
            }
        }
    }
    return out;
}

// The nodes reached from the starts: a neighbour cell's node at most `cell` higher (any drop), nothing solid on the way
// up to the higher one's level and across.
export function reachable(nodes: FloorNode[], grid: TriGrid, cell: number, starts: number[]): boolean[] {
    const by = new Map<string, number[]>();
    nodes.forEach((n, i) => {
        const key = `${n.cx},${n.cz}`;
        let list = by.get(key);
        if (!list) {
            list = [];
            by.set(key, list);
        }
        list.push(i);
    });
    const seen = nodes.map(() => false);
    const queue = [...starts];
    for (const s of starts) seen[s] = true;
    while (queue.length) {
        const i = queue.pop()!;
        const n = nodes[i]!;
        for (const [dx, dz] of [
            [1, 0],
            [-1, 0],
            [0, 1],
            [0, -1],
        ] as const) {
            for (const j of by.get(`${n.cx + dx},${n.cz + dz}`) ?? []) {
                if (seen[j]) continue;
                const m = nodes[j]!;
                if (m.at[1] - n.at[1] > cell) continue;
                // the way there: up to the higher of the two (a step, a ledge), then level across
                const top = Math.max(m.at[1], n.at[1]) + 40;
                const rise = top - (n.at[1] + 40);
                if (rise > 0 && grid.ray([n.at[0], n.at[1] + 40, n.at[2]], [0, 1, 0], rise) < rise) continue;
                const from: Vec3 = [n.at[0], top, n.at[2]];
                const d = sub([m.at[0], top, m.at[2]], from);
                const length = Math.hypot(d[0], d[1], d[2]);
                if (grid.ray(from, [d[0] / length, d[1] / length, d[2] / length], length) < length) continue;
                seen[j] = true;
                queue.push(j);
            }
        }
    }
    return seen;
}

function unit(v: Vec3): Vec3 {
    const length = Math.hypot(v[0], v[1], v[2]);
    return [v[0] / length, v[1] / length, v[2] / length];
}
const round3 = (v: Vec3, digits = 1): Vec3 => v.map((x) => Number(x.toFixed(digits))) as Vec3;

// A place's views: its longest sight line of 24 headings (a little down, as a player's camera looks), the opposite
// way, across, and up at the roof along the long line.
export function placeViews(grid: TriGrid, eye: Vec3): SampleView[] {
    let best = 0;
    let bestHeading = 0;
    for (let k = 0; k < 24; ++k) {
        const h = (k * Math.PI) / 12;
        const reach = grid.ray(eye, [Math.sin(h), 0, Math.cos(h)], 20000);
        if (reach > best) {
            best = reach;
            bestHeading = h;
        }
    }
    const flat = (h: number, pitch: number): Vec3 =>
        round3(unit([Math.sin(h) * Math.cos(pitch), Math.sin(pitch), Math.cos(h) * Math.cos(pitch)]), 3);
    return [
        { name: "long", dir: flat(bestHeading, -0.1) },
        { name: "back", dir: flat(bestHeading + Math.PI, -0.1) },
        { name: "side", dir: flat(bestHeading + Math.PI / 2, -0.1) },
        { name: "up", dir: flat(bestHeading, 1.05) },
    ];
}

interface Restart {
    name: string;
    at: Vec3;
}
export function restartsOf(nodesJson: unknown): Restart[] {
    const globals = (nodesJson as { globals: Record<string, unknown> }).globals;
    const out: Restart[] = [];
    for (const [key, value] of Object.entries(globals)) {
        if (!/nodearray$/i.test(key) || !Array.isArray(value)) continue;
        for (const node of value as Record<string, unknown>[]) {
            if (node?.Class !== "Restart") continue;
            const pos = (node.Pos as { $vec: Vec3 } | undefined)?.$vec;
            if (pos) out.push({ name: String(node.name ?? node.Name ?? "restart"), at: pos });
        }
    }
    return out;
}

export function derive(file: col.ColFile, nodesJson: unknown, level: string, count: number, cell: number): SampleSet {
    const grid = new TriGrid(solidTriangles(file), cell);
    const nodes = floorNodes(grid, cell);
    const restarts = restartsOf(nodesJson);
    const starts: number[] = [];
    const startNames = new Map<number, string>();
    for (const r of restarts) {
        let best = -1;
        let bestDistance = 3 * cell;
        nodes.forEach((n, i) => {
            const d =
                dist(n.at, [r.at[0], Math.min(r.at[1], n.at[1] + cell), r.at[2]]) + Math.abs(n.at[1] - r.at[1]) * 0.5;
            if (d < bestDistance) {
                bestDistance = d;
                best = i;
            }
        });
        if (best >= 0 && !startNames.has(best)) {
            starts.push(best);
            startNames.set(best, r.name);
        }
    }
    const seen = reachable(nodes, grid, cell, starts);
    // a place is over the level's floors, not under them: straight up from its eye the first face met doesn't face away
    // as the floor under it does (a floor's top seen from below - the void under the level, reached by a drop through a
    // gap; this also leaves out a place under a platform that is a single sheet of collision)
    const inside = (i: number): boolean => {
        const at = nodes[i]!.at;
        const under = grid.hit([at[0], at[1] + 4, at[2]], [0, -1, 0], 40).tri;
        const over = grid.hit([at[0], at[1] + kEyeHeight, at[2]], [0, 1, 0], 50000).tri;
        if (under < 0 || over < 0) return true;
        return grid.tris[under]!.n[1] * grid.tris[over]!.n[1] < 0.25;
    };
    const pool = nodes.map((_, i) => i).filter((i) => seen[i] && inside(i));
    // farthest-point sampling, the restarts first (two restarts within three cells of each other count once)
    const taken: number[] = [];
    for (const s of starts) {
        if (taken.every((t) => dist(nodes[t]!.at, nodes[s]!.at) > 3 * cell)) taken.push(s);
    }
    const nearest = pool.map((i) => Math.min(...taken.map((t) => dist(nodes[i]!.at, nodes[t]!.at)), Infinity));
    while (taken.length < count && pool.length) {
        let pick = 0;
        for (let k = 1; k < pool.length; ++k) if (nearest[k]! > nearest[pick]!) pick = k;
        if (nearest[pick]! <= cell) break;
        taken.push(pool[pick]!);
        pool.forEach((i, k) => {
            nearest[k] = Math.min(nearest[k]!, dist(nodes[i]!.at, nodes[pool[pick]!]!.at));
        });
    }
    const places = taken.map((i, k): SamplePlace => {
        const at = nodes[i]!.at;
        const eye: Vec3 = [at[0], at[1] + kEyeHeight, at[2]];
        return {
            id: `${level}${String(k + 1).padStart(2, "0")}`,
            at: round3(at),
            eye: round3(eye),
            why: startNames.has(i) ? `restart ${startNames.get(i)}` : `spread ${k + 1}`,
            views: placeViews(grid, eye),
        };
    });
    return {
        level,
        derived: {
            cell,
            floorCells: nodes.length,
            reachable: pool.length,
            restarts: restarts.length,
            note: "collision floor on a grid, flood-filled from the restarts (a step up of at most a cell, any drop, no face between), farthest-point sampled",
        },
        places,
    };
}

export interface PlanOptions {
    tag: string;
    settle: number;
    frames: number;
    only: string[] | undefined;
}
export function plan(set: SampleSet, options: PlanOptions): string[] {
    const out = [`waitfor level ${set.level} 300`, "wait 120", "console measure on"];
    for (const place of set.places) {
        if (options.only && !options.only.includes(place.id)) continue;
        out.push(`teleport ${place.at[0]} ${place.at[1] + 2} ${place.at[2]} 0`);
        for (const view of place.views) {
            out.push(`camera ${place.eye.join(" ")} ${view.dir.join(" ")}`);
            out.push(`wait ${options.settle}`);
            out.push(`capture ${options.frames} ${options.tag}/${place.id}_${view.name}`);
            out.push(`wait ${options.frames + 2}`);
        }
    }
    out.push("camera off", "console measure off");
    return out;
}

export interface ViewStats {
    id: string;
    view: string;
    mean: number;
    black: number;
    clipped: number;
    specks: number; // share of pixels, a frame
    flicker: number; // mean temporal deviation (0 with one frame)
    metered: number | undefined; // cd/m^2
    ev100: number | undefined;
    verdict: string;
}

function lumaOf(png: Image): Float32Array {
    const n = png.width * png.height;
    const out = new Float32Array(n);
    for (let i = 0; i < n; ++i) {
        out[i] = 0.2126 * png.rgb[i * 3]! + 0.7152 * png.rgb[i * 3 + 1]! + 0.0722 * png.rgb[i * 3 + 2]!;
    }
    return out;
}

// The share of pixels over the fourth brightest of their 5 x 5 neighbourhood by `threshold` - a speck of one to three
// pixels, not a line or an edge of the picture's own (every other pixel each way: a share).
export function speckShare(luma: Float32Array, width: number, height: number, threshold: number): number {
    let specks = 0;
    let counted = 0;
    const window = new Float32Array(25);
    for (let y = 2; y < height - 2; y += 2) {
        for (let x = 2; x < width - 2; x += 2) {
            const v = luma[y * width + x]!;
            ++counted;
            if (v < threshold) continue;
            let k = 0;
            for (let dy = -2; dy <= 2; ++dy)
                for (let dx = -2; dx <= 2; ++dx) window[k++] = luma[(y + dy) * width + x + dx]!;
            window.sort();
            if (v - window[21]! > threshold) ++specks;
        }
    }
    return counted ? specks / counted : 0;
}

export function verdictOf(s: Pick<ViewStats, "mean" | "black" | "clipped" | "specks">): string {
    const say: string[] = [];
    if (s.mean < kDarkMean || s.black > kBlackShare) say.push("dark");
    if (s.clipped > kClippedShare) say.push("clipped");
    if (s.specks > kSpeckShare) say.push("specks");
    return say.length ? say.join("+") : "ok";
}

function meterOf(folder: string): { metered: number | undefined; ev100: number | undefined } {
    const file = path.join(folder, "series.txt");
    if (!fs.existsSync(file)) return { metered: undefined, ev100: undefined };
    const text = fs.readFileSync(file, "utf8");
    const metered = [...text.matchAll(/metered ([0-9.e+-]+) cd\/m\^2/g)].at(-1)?.[1];
    const ev = [...text.matchAll(/the camera at EV100 (-?[0-9.]+)/g)].at(-1)?.[1];
    return { metered: metered ? Number(metered) : undefined, ev100: ev ? Number(ev) : undefined };
}

export function report(folder: string, set: SampleSet, sheet?: string): ViewStats[] {
    const out: ViewStats[] = [];
    const thumbs: { label: string; width: number; height: number; data: Uint8Array }[] = [];
    for (const place of set.places) {
        for (const view of place.views) {
            const at = path.join(folder, `${place.id}_${view.name}`);
            if (!fs.existsSync(at)) continue;
            const frames = fs
                .readdirSync(at)
                .filter((f) => /^frame_\d+\.png$/.test(f))
                .sort();
            if (!frames.length) continue;
            const pngs = frames.map((f) => decodePng(fs.readFileSync(path.join(at, f))));
            const first = pngs[0]!;
            const lumas = pngs.map((p) => lumaOf(p));
            const n = first.width * first.height;
            let mean = 0;
            let black = 0;
            let clipped = 0;
            let specks = 0;
            for (const l of lumas) {
                for (let i = 0; i < n; ++i) {
                    mean += l[i]!;
                    if (l[i]! < 8) ++black;
                    if (l[i]! > 250) ++clipped;
                }
                specks += speckShare(l, first.width, first.height, 40);
            }
            let flicker = 0;
            if (lumas.length > 1) {
                for (let i = 0; i < n; i += 3) {
                    let s = 0;
                    let s2 = 0;
                    for (const l of lumas) {
                        s += l[i]!;
                        s2 += l[i]! * l[i]!;
                    }
                    const m = s / lumas.length;
                    flicker += Math.sqrt(Math.max(0, s2 / lumas.length - m * m));
                }
                flicker /= Math.ceil(n / 3);
            }
            const stats = {
                id: place.id,
                view: view.name,
                mean: mean / (n * lumas.length),
                black: black / (n * lumas.length),
                clipped: clipped / (n * lumas.length),
                specks: specks / lumas.length,
                flicker,
                ...meterOf(at),
            };
            out.push({ ...stats, verdict: verdictOf(stats) });
            if (sheet) {
                const w = Math.floor(first.width / 4);
                const h = Math.floor(first.height / 4);
                const data = new Uint8Array(w * h * 3);
                for (let y = 0; y < h; ++y) {
                    for (let x = 0; x < w; ++x) {
                        for (let c = 0; c < 3; ++c) {
                            let sum = 0;
                            for (let dy = 0; dy < 4; ++dy)
                                for (let dx = 0; dx < 4; ++dx)
                                    sum += first.rgb[((y * 4 + dy) * first.width + x * 4 + dx) * 3 + c]!;
                            data[(y * w + x) * 3 + c] = sum / 16;
                        }
                    }
                }
                thumbs.push({ label: `${place.id}_${view.name}`, width: w, height: h, data });
            }
        }
    }
    if (sheet && thumbs.length) {
        fs.mkdirSync(sheet, { recursive: true });
        const per = 20;
        const columns = 4;
        for (let s = 0; s * per < thumbs.length; ++s) {
            const part = thumbs.slice(s * per, (s + 1) * per);
            const w = part[0]!.width;
            const h = part[0]!.height;
            const rows = Math.ceil(part.length / columns);
            const data = new Uint8Array(columns * w * rows * h * 3);
            part.forEach((t, k) => {
                const ox = (k % columns) * w;
                const oy = Math.floor(k / columns) * h;
                for (let y = 0; y < h; ++y)
                    data.set(t.data.subarray(y * w * 3, (y + 1) * w * 3), ((oy + y) * columns * w + ox) * 3);
            });
            const name = `sheet_${String(s + 1).padStart(2, "0")}`;
            fs.writeFileSync(
                path.join(sheet, `${name}.png`),
                encodePng({ width: columns * w, height: rows * h, rgb: data }),
            );
            fs.writeFileSync(
                path.join(sheet, `${name}.txt`),
                `${Array.from({ length: rows }, (_, r) =>
                    part
                        .slice(r * columns, (r + 1) * columns)
                        .map((t) => t.label)
                        .join("  "),
                ).join("\n")}\n`,
            );
        }
    }
    const badness = (s: ViewStats): number =>
        (s.verdict === "ok" ? 0 : 1000) + s.specks * 1e6 + s.clipped * 1e4 + Math.max(0, kDarkMean - s.mean) * 20;
    return out.sort((a, b) => badness(b) - badness(a));
}

function main(): number {
    helpFromHeader(import.meta.url);
    const { values, positionals } = parseCli("usage: light_samples.ts derive | plan | report ... (--help)", {
        allowPositionals: true,
        options: {
            col: { type: "string" },
            nodes: { type: "string" },
            level: { type: "string" },
            count: { type: "string", default: "30" },
            cell: { type: "string", default: "120" },
            out: { type: "string" },
            tag: { type: "string", default: "samples" },
            settle: { type: "string", default: "150" },
            frames: { type: "string", default: "1" },
            only: { type: "string" },
            sheet: { type: "string" },
            json: { type: "string" },
        },
    });
    const [verb, ...rest] = positionals;
    if (verb === "derive" && values.col && values.nodes && values.level) {
        const file = col.readCol(fs.readFileSync(values.col), values.col);
        const set = derive(
            file,
            JSON.parse(fs.readFileSync(values.nodes, "utf8")),
            values.level,
            Number(values.count),
            Number(values.cell),
        );
        const out = values.out ?? `data/light_samples/${values.level}.json`;
        fs.mkdirSync(path.dirname(out), { recursive: true });
        fs.writeFileSync(out, `${JSON.stringify(set, null, 1)}\n`);
        print(
            `${out}: ${set.places.length} places (${set.derived.reachable} of ${set.derived.floorCells} floor cells reached from ${set.derived.restarts} restarts)`,
        );
        return 0;
    }
    if (verb === "plan" && rest[0] && values.out) {
        const set = JSON.parse(fs.readFileSync(rest[0], "utf8")) as SampleSet;
        const lines = plan(set, {
            tag: values.tag,
            settle: Number(values.settle),
            frames: Number(values.frames),
            only: values.only?.split(","),
        });
        fs.writeFileSync(values.out, `${lines.join("\n")}\n`);
        print(`${values.out}: ${lines.length} commands`);
        return 0;
    }
    if (verb === "report" && rest[0] && rest[1]) {
        const set = JSON.parse(fs.readFileSync(rest[1], "utf8")) as SampleSet;
        const stats = report(rest[0], set, values.sheet);
        if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(stats, null, 1)}\n`);
        print("| place | view | verdict | mean | black % | clipped % | specks ppm | flicker | metered cd/m2 | EV100 |");
        print("|---|---|---|---|---|---|---|---|---|---|");
        for (const s of stats) {
            print(
                `| ${s.id} | ${s.view} | ${s.verdict} | ${s.mean.toFixed(1)} | ${(s.black * 100).toFixed(1)} | ${(s.clipped * 100).toFixed(2)} | ${(s.specks * 1e6).toFixed(0)} | ${s.flicker.toFixed(2)} | ${s.metered ?? "-"} | ${s.ev100 ?? "-"} |`,
            );
        }
        const bad = stats.filter((s) => s.verdict !== "ok").length;
        print(`${stats.length} views, ${bad} not ok`);
        return 0;
    }
    print("usage: light_samples.ts derive | plan | report ... (--help)");
    return 1;
}

if (isMain(import.meta.url)) await runMain(main);
