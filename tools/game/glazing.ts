// NOT ORIGINAL - (round GLAZING) painted windows found by rule: a level's wall textures with their panes drawn on them, and
// which of them are an interior's windows - the light file's `glazing` (src/engine/gfx/light_file.h: those texels pass
// every ray and the draws, so the sky is seen through the panes and daylight comes in; src/render_pc/rt_openings.h).
//
//   node tools/game/glazing.ts survey --game <folder> [--level <name>]...
//     every level of a game folder (its Data\levels and its thug2-decomp-data overlay's levels; or the ones named): each
//     texture the window rule takes, the materials drawing it, their area, the glass's share and panes, and the verdict:
//     an interior's window (glazed by the rule) or a facade's (listed, left painted).
//   node tools/game/glazing.ts draft --game <folder> --level <name> [--into <light file.json>]
//     the level's interior windows as glazing entries (each with the rule's note): printed, or written into a light file
//     (an entry of the same material replaced unless it is a hand edit - "by": "hand").
//
// The rule, in two parts:
//   1. A window texture: its glass texels - blue (blue at least kBlueOverRed over red and not under green: glass under the
//      sky, as the art paints it) - form panes: connected runs of glass texels whose bounding box they fill at least
//      kPaneFill (a rectangle), each at least kLeastPane of the texture, kLeastPanes or more of a size (within
//      kPaneSizeSpread of their median area), together kLeastGlass - kMostGlass of the texture. The panes' boxes are the
//      glass (`rects`): exact, and the same on a texture set's larger copy.
//   2. An interior's window: the light comes in through it only where it is a wall between a roofed room and the open
//      outside. At points over its triangles, on each side kSideStep in front of the face: roofed (a world triangle
//      straight above within kRoofReach) and enclosed (the ray along the face's normal hits a wall within kAcross);
//      the other side open (that ray hits nothing within kAcross, or nothing above it). A window whose one side is a
//      roofed room and other side the outside is an interior's; a facade's window (open sky on the street side, the
//      building behind it hollow or roofed) is listed and left painted - glazed, it would open a hollow shell to view.
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { decode } from "thug2-level-converter-core/level_port/dxt.ts";
import { depalettise, readTex } from "thug2-level-converter-core/level_port/tex.ts";
import { readScene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { writeLightFile } from "./light_merge.ts";
import { type Glazing, readLightFile } from "./lights_draft.ts";

export const kBlueOverRed = 20;
export const kPaneFill = 0.8;
export const kLeastPane = 0.005;
export const kLeastPanes = 2;
export const kPaneSizeSpread = 0.35;
export const kLeastGlass = 0.1;
export const kMostGlass = 0.8;
const kUnitsPerMetre = 39.37;
const kSideStep = 40; // (world units, ~1 m in front of the face)
const kRoofReach = 60 * kUnitsPerMetre;
const kAcross = 120 * kUnitsPerMetre;
const kMostSamples = 24;
const kLeastSamples = 4; // (fewer upright sample points decide nothing: listed as a facade)
// (the game's winding: a face's front is the side its corners turn clockwise seen from - Moller-Trumbore's determinant
// positive; set from Foundry's hall, whose ceiling faces down into it)
const kFrontFacing = process.env.GLAZING_FRONT === "0" ? false : true;

export type Rect = [number, number, number, number];

export interface WindowTexture {
    glass: number; // share of the texels
    panes: Rect[]; // u0, v0, u1, v1 (0 - 1, each texel's edges)
}

// Part 1: the panes of a texture's texels (R, G, B a texel, rows top first), or null - no window.
export function windowPanes(
    width: number,
    height: number,
    rgb: (i: number) => [number, number, number],
): WindowTexture | null {
    const n = width * height;
    const glass = new Uint8Array(n);
    let count = 0;
    for (let i = 0; i < n; i++) {
        const [r, g, b] = rgb(i);
        if (b >= r + kBlueOverRed && b >= g) {
            glass[i] = 1;
            count++;
        }
    }
    const share = count / n;
    if (share < kLeastGlass || share > kMostGlass) {
        return null;
    }
    const seen = new Uint8Array(n);
    const runs: { box: Rect; texels: number }[] = [];
    for (let start = 0; start < n; start++) {
        if (!glass[start] || seen[start]) continue;
        const stack = [start];
        seen[start] = 1;
        let x0 = width,
            y0 = height,
            x1 = -1,
            y1 = -1,
            texels = 0;
        while (stack.length > 0) {
            const i = stack.pop() as number;
            const x = i % width,
                y = Math.floor(i / width);
            texels++;
            x0 = Math.min(x0, x);
            y0 = Math.min(y0, y);
            x1 = Math.max(x1, x);
            y1 = Math.max(y1, y);
            const next = [
                x > 0 ? i - 1 : -1,
                x < width - 1 ? i + 1 : -1,
                y > 0 ? i - width : -1,
                y < height - 1 ? i + width : -1,
            ];
            for (const j of next) {
                if (j >= 0 && glass[j] && !seen[j]) {
                    seen[j] = 1;
                    stack.push(j);
                }
            }
        }
        const boxTexels = (x1 - x0 + 1) * (y1 - y0 + 1);
        if (texels / boxTexels >= kPaneFill && texels >= kLeastPane * n) {
            runs.push({ box: [x0 / width, y0 / height, (x1 + 1) / width, (y1 + 1) / height], texels });
        }
    }
    if (runs.length < kLeastPanes) {
        return null;
    }
    const sizes = runs.map((r) => r.texels).sort((a, b) => a - b);
    const median = sizes[Math.floor(sizes.length / 2)] as number;
    const panes = runs.filter((r) => Math.abs(r.texels - median) <= kPaneSizeSpread * median);
    const paneShare = panes.reduce((sum, p) => sum + p.texels, 0) / n;
    if (panes.length < kLeastPanes || paneShare < kLeastGlass) {
        return null;
    }
    const round = (v: number): number => Math.round(v * 1e4) / 1e4;
    return {
        glass: panes.reduce((s, p) => s + p.texels, 0) / n,
        panes: panes.map((p) => p.box.map(round) as Rect).sort((a, b) => a[1] - b[1] || a[0] - b[0]),
    };
}

type V3 = [number, number, number];
interface Tri {
    a: V3;
    b: V3;
    c: V3;
    material: number;
}

// The triangles of a level's scene (every sector's meshes' first strip; positions in world units).
function levelTriangles(scene: ReturnType<typeof readScene>): Tri[] {
    const out: Tri[] = [];
    for (const s of scene.sectors) {
        for (const m of s.meshes) {
            const buf = m.buffers[0]?.[1];
            if (!buf || m.stride < 12) continue;
            const p = (i: number): V3 => [
                buf.readFloatLE(i * m.stride),
                buf.readFloatLE(i * m.stride + 4),
                buf.readFloatLE(i * m.stride + 8),
            ];
            const strip = m.strips[0] ?? [];
            for (let i = 2; i < strip.length; i++) {
                const ia = strip[i - 2] as number,
                    ib = strip[i - 1] as number,
                    ic = strip[i] as number;
                if (ia === ib || ib === ic || ia === ic) continue;
                out.push(
                    i % 2 === 0
                        ? { a: p(ia), b: p(ib), c: p(ic), material: m.material }
                        : { a: p(ib), b: p(ia), c: p(ic), material: m.material },
                );
            }
        }
    }
    return out;
}

const sub = (p: V3, q: V3): V3 => [p[0] - q[0], p[1] - q[1], p[2] - q[2]];
const cross = (p: V3, q: V3): V3 => [p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]];
const dotv = (p: V3, q: V3): number => p[0] * q[0] + p[1] * q[1] + p[2] * q[2];

// A uniform grid over the level's triangles in x / z (a ray's cells walked by sampling: enough for a survey).
class Grid {
    readonly cell = 400;
    readonly cells = new Map<string, number[]>();
    readonly tris: Tri[];
    constructor(tris: Tri[]) {
        this.tris = tris;
        tris.forEach((t, i) => {
            const xs = [t.a[0], t.b[0], t.c[0]],
                zs = [t.a[2], t.b[2], t.c[2]];
            for (let x = Math.floor(Math.min(...xs) / this.cell); x <= Math.floor(Math.max(...xs) / this.cell); x++) {
                for (
                    let z = Math.floor(Math.min(...zs) / this.cell);
                    z <= Math.floor(Math.max(...zs) / this.cell);
                    z++
                ) {
                    const key = `${x},${z}`;
                    const list = this.cells.get(key);
                    if (list) list.push(i);
                    else this.cells.set(key, [i]);
                }
            }
        });
    }
    // The nearest hit along a ray within reach (Moller-Trumbore), or Infinity.
    // `facing`: the nearest hit's face turned towards the ray's origin (its winding's normal against the ray)
    hit(o: V3, d: V3, reach: number): { distance: number; facing: boolean } {
        const tested = new Set<number>();
        let best = Infinity;
        let facing = false;
        const step = this.cell / 2;
        const horizontal = Math.hypot(d[0], d[2]);
        const steps = horizontal < 1e-3 ? 0 : Math.ceil((reach * horizontal) / step);
        for (let k = 0; k <= steps; k++) {
            const t0 = horizontal < 1e-3 ? 0 : (k * step) / horizontal;
            if (t0 > best + this.cell) break;
            const x = Math.floor((o[0] + d[0] * t0) / this.cell),
                z = Math.floor((o[2] + d[2] * t0) / this.cell);
            for (let dx = -1; dx <= 1; dx++) {
                for (let dz = -1; dz <= 1; dz++) {
                    for (const i of this.cells.get(`${x + dx},${z + dz}`) ?? []) {
                        if (tested.has(i)) continue;
                        tested.add(i);
                        const t = this.tris[i] as Tri;
                        const e1 = sub(t.b, t.a),
                            e2 = sub(t.c, t.a),
                            p = cross(d, e2),
                            det = dotv(e1, p);
                        if (Math.abs(det) < 1e-9) continue;
                        const s = sub(o, t.a),
                            u = dotv(s, p) / det;
                        if (u < 0 || u > 1) continue;
                        const q = cross(s, e1),
                            v = dotv(d, q) / det;
                        if (v < 0 || u + v > 1) continue;
                        const dist = dotv(e2, q) / det;
                        if (dist > 1e-3 && dist <= reach && dist < best) {
                            best = dist;
                            facing = det > 0;
                        }
                    }
                }
            }
        }
        return { distance: best, facing };
    }
}

export interface WindowSides {
    samples: number;
    roomInFront: number; // samples whose front is a roofed, enclosed room and back the open outside
    roomBehind: number;
}

// Part 2: each sample point of a material's triangles - which side is a room, which the outside.
function windowSides(grid: Grid, triangles: Tri[]): WindowSides {
    const step = Math.max(1, Math.floor(triangles.length / kMostSamples));
    const out: WindowSides = { samples: 0, roomInFront: 0, roomBehind: 0 };
    for (let i = 0; i < triangles.length; i += step) {
        const t = triangles[i] as Tri;
        const nRaw = cross(sub(t.b, t.a), sub(t.c, t.a));
        const length = Math.hypot(...nRaw);
        if (!(length > 0) || Math.abs(nRaw[1] / length) > 0.5) continue; // (a wall's window: upright)
        const n: V3 = [nRaw[0] / length, nRaw[1] / length, nRaw[2] / length];
        const centre: V3 = [
            (t.a[0] + t.b[0] + t.c[0]) / 3,
            (t.a[1] + t.b[1] + t.c[1]) / 3,
            (t.a[2] + t.b[2] + t.c[2]) / 3,
        ];
        const side = (sign: number): { room: boolean; open: boolean } => {
            const d: V3 = [n[0] * sign, n[1] * sign, n[2] * sign];
            const at: V3 = [centre[0] + d[0] * kSideStep, centre[1] + d[1] * kSideStep, centre[2] + d[2] * kSideStep];
            const roof = grid.hit(at, [0, 1, 0], kRoofReach);
            const wall = grid.hit(at, d, kAcross);
            const roofed = roof.distance < Infinity;
            const across = wall.distance < Infinity;
            // (a room's ceiling and far wall face into it; from inside a hollow shell - a facade's building - the ray
            // meets their backs)
            return {
                room: roofed && across && roof.facing === kFrontFacing && wall.facing === kFrontFacing,
                open: !roofed || !across,
            };
        };
        const front = side(1),
            back = side(-1);
        out.samples++;
        if (front.room && back.open) out.roomInFront++;
        else if (back.room && front.open) out.roomBehind++;
    }
    return out;
}

export interface LevelWindow {
    texture: number;
    materials: number[];
    m2: number;
    window: WindowTexture;
    sides: WindowSides;
    interior: boolean;
}

function texelReader(
    t: ReturnType<typeof readTex>["textures"][number],
): ((i: number) => [number, number, number]) | null {
    const d = t.levels[0];
    if (!d) return null;
    const bgra = t.dxt !== 0 ? decode(d, t.width, t.height, t.dxt) : t.texelDepth === 32 ? d : null;
    if (!bgra) return null;
    return (i) => [bgra[i * 4 + 2] as number, bgra[i * 4 + 1] as number, bgra[i * 4] as number];
}

// A level folder's windows by the rule (its <name>.scn.xbx and <name>.tex.xbx).
export function levelWindows(folder: string): LevelWindow[] {
    const name = path.basename(folder);
    const scnPath = path.join(folder, `${name}.scn.xbx`);
    const texPath = path.join(folder, `${name}.tex.xbx`);
    if (!fs.existsSync(scnPath) || !fs.existsSync(texPath)) return [];
    const scene = readScene(fs.readFileSync(scnPath), name);
    const windows = new Map<number, WindowTexture>();
    const texFile = readTex(fs.readFileSync(texPath), name);
    try {
        depalettise(texFile); // (a paletted texture as 32-bit texels)
    } catch {
        // (a palette the reader doesn't take: those textures are left out)
    }
    for (const t of texFile.textures) {
        const read = texelReader(t);
        const found = read ? windowPanes(t.width, t.height, read) : null;
        if (found) windows.set(t.checksum, found);
    }
    if (windows.size === 0) return [];
    const byTexture = new Map<number, number[]>();
    for (const m of scene.materials) {
        const texture = m.passes[0]?.texture ?? 0;
        const blend = (m.passes[0]?.blendMode ?? 0) & 0xffffff;
        if (windows.has(texture) && blend === 0)
            byTexture.set(texture, [...(byTexture.get(texture) ?? []), m.checksum]);
    }
    if (byTexture.size === 0) return [];
    const tris = levelTriangles(scene);
    const grid = new Grid(tris);
    const out: LevelWindow[] = [];
    for (const [texture, materials] of byTexture) {
        const own = tris.filter((t) => materials.includes(t.material));
        if (own.length === 0) continue;
        const m2 =
            own.reduce((s, t) => s + Math.hypot(...cross(sub(t.b, t.a), sub(t.c, t.a))) / 2, 0) /
            (kUnitsPerMetre * kUnitsPerMetre);
        const sides = windowSides(grid, own);
        const interior =
            sides.samples >= kLeastSamples && (sides.roomInFront + sides.roomBehind) / sides.samples >= 0.5;
        out.push({ texture, materials, m2, window: windows.get(texture) as WindowTexture, sides, interior });
    }
    return out.sort((a, b) => b.m2 - a.m2);
}

const hex = (n: number): string => (n >>> 0).toString(16).padStart(8, "0");

function levelFolders(game: string, wanted: string[]): string[] {
    const roots = [path.join(game, "Data", "levels"), path.join(game, "thug2-decomp-data", "levels")];
    const out: string[] = [];
    for (const root of roots) {
        if (!fs.existsSync(root)) continue;
        for (const name of fs.readdirSync(root)) {
            if (/_sky$/i.test(name)) continue;
            if (wanted.length > 0 && !wanted.some((w) => w.toLowerCase() === name.toLowerCase())) continue;
            out.push(path.join(root, name));
        }
    }
    return out;
}

export function glazingEntry(w: LevelWindow, material: number): Glazing {
    return {
        id: `window-${hex(w.texture)}`,
        material: hex(material),
        texture: hex(w.texture),
        glass: { rects: w.window.panes },
        draft: {
            rule: "painted window: blue panes, an interior's",
            glass: Math.round(w.window.glass * 1000) / 1000,
            panes: w.window.panes.length,
            m2: Math.round(w.m2),
            sides: `${w.sides.roomInFront + w.sides.roomBehind} of ${w.sides.samples} samples a room inside, the outside out`,
        },
    };
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        allowPositionals: true,
        options: { game: { type: "string" }, level: { type: "string", multiple: true }, into: { type: "string" } },
    });
    const command = positionals[0];
    if (!values.game || (command !== "survey" && command !== "draft")) {
        console.log(helpFromHeader(import.meta.url));
        return 2;
    }
    const folders = levelFolders(values.game, values.level ?? []);
    if (command === "survey") {
        for (const folder of folders) {
            const found = levelWindows(folder);
            for (const w of found) {
                console.log(
                    `${path.basename(folder).padEnd(10)} ${hex(w.texture)} ${String(w.materials.length).padStart(2)} material(s) ` +
                        `${w.m2.toFixed(0).padStart(6)} m2  glass ${(w.window.glass * 100).toFixed(1).padStart(5)} %  ${String(w.window.panes.length).padStart(2)} panes  ` +
                        `room in front ${w.sides.roomInFront} / behind ${w.sides.roomBehind} of ${w.sides.samples}  -> ${w.interior ? "INTERIOR WINDOW (glazed)" : "facade (painted)"}`,
                );
            }
        }
        return 0;
    }
    if (folders.length !== 1) {
        console.error("draft: name one level (--level)");
        return 2;
    }
    const entries = levelWindows(folders[0] as string)
        .filter((w) => w.interior)
        .flatMap((w) => w.materials.map((m) => glazingEntry(w, m)));
    if (!values.into) {
        console.log(JSON.stringify(entries, null, 2));
        return 0;
    }
    const file = readLightFile(fs.readFileSync(values.into, "utf8"));
    // (a hand entry stays; the rule's replace the rule's of the same material)
    const hand = (file.glazing ?? []).filter((g) => g.by === "hand");
    const others = (file.glazing ?? []).filter(
        (g) => g.by !== "hand" && !entries.some((e) => e.material === g.material),
    );
    file.glazing = [...hand, ...others, ...entries.filter((e) => !hand.some((h) => h.material === e.material))];
    console.log(`${values.into}: ${file.glazing.length} glazing entries (${entries.length} by the rule)`);
    fs.writeFileSync(values.into, writeLightFile(file));
    return 0;
}

if (isMain(import.meta.url)) runMain(() => main(process.argv.slice(2)));
