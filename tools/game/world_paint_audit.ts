// NOT ORIGINAL - (round RAILCOLOUR) which world meshes take their colour from their vertex colours in the original and
// which of them the world-paint rule (src/engine/gfx/rt_world_paint.h) keeps as paint: read from the game's own level
// files, nothing run.
//
//   node tools/game/world_paint_audit.ts [--game <install>] [--levels sch,BO,...] [--rows] [--hist <file>]
//     (the game's Data\levels and the main overlay's levels - <game>\thug2-decomp-data\levels: THUG2's own levels and
//      every port, a level once)
//
// For each level's world (<name>.scn.xbx and its .tex.xbx) every region of a world mesh - its triangles joined where they
// share a vertex - whose first pass shows the surface (blend 0, 5, 6, 11), with a coloured mean (kPaintLeastSaturation),
// judged as the rule judges it before (round WORLDPAINT's: the texture almost colourless, every corner one colour) and
// after (the rule's now: round RAILCOLOUR's evenness against the paint's own hue - rt_world_paint.h paint_cone -, round
// LAMPAREA's texture share - paint_texture_most). Per level: the
// regions painted before and after, those the change adds and takes away, and the materials added. --rows lists each
// painted region (sector, material, texture, its measures and both verdicts); --hist writes, for every coloured region
// rare around it by the old test, its measures one a line (level, material, texture chroma, saturation, median radius,
// max spread) - the survey the round's constants were checked on.
//
// What it leaves out (the same before and after: they only take paint away): the light file's lamps, the water test,
// the see-through layers' shade test and the corners joined by place (kPaintWeld). It mirrors the rule's numbers; the
// game's own (`[debug] world_paint_regions=1`) are the implementation's.
import * as fs from "node:fs";
import * as path from "node:path";
import { decode } from "thug2-level-converter-core/level_port/dxt.ts";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import { readScene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { hex8 } from "thug2-level-converter-core/lib/text.ts";

const USAGE = `usage: world_paint_audit.ts [--game <install>] [--levels sch,BO,...] [--rows] [--hist <file>]

The world meshes coloured by their vertex colours and the world-paint rule's verdicts, before and after round
RAILCOLOUR (tools/game/README.md).`;

// rt_world_paint.h
export const PAINT = {
    textureMostChroma: 0.02,
    textureShare: 0.5,
    sameColour: 0.02,
    leastSaturation: 0.03,
    rareShare: 0.01,
    surroundings: 200,
    touch: 8,
    lampHue: 20, // degrees
    leastByte: 16,
};
const WHITE = 1 / 3;
const SHOWS_SURFACE = new Set([0, 5, 6, 11]); // rt_lights.h blend_shows_surface
const BILLBOARD = 0x00800000;

export type Chroma = [number, number];

const linear = (c: number): number => (c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);

// rt_world_paint.cpp paint_chroma: bytes scaled to their largest channel, decoded, r / sum, g / sum; null for black.
export function chromaOf(r: number, g: number, b: number): Chroma | null {
    const most = Math.max(r, g, b);
    if (!(most > 0)) return null;
    const l = [linear(r / most), linear(g / most), linear(b / most)] as const;
    const sum = l[0] + l[1] + l[2];
    return [l[0] / sum, l[1] / sum];
}
export const distance = (a: Chroma, b: Chroma): number => Math.hypot(a[0] - b[0], a[1] - b[1]);
const saturationOf = (c: Chroma): number => distance(c, [WHITE, WHITE]);

// rt_world_paint.h paint_cone: how far from a paint's chromaticity a colour may lie and still be that paint - its hue
// within kPaintLampHue (a circle of that radius about it stays inside the hue's wedge), at least kPaintSameColour.
export function paintCone(saturation: number): number {
    return Math.max(PAINT.sameColour, saturation * Math.sin((PAINT.lampHue * Math.PI) / 180));
}

// rt_world_paint.cpp paint_texture_chroma
export function textureChroma(t: Texture | undefined): number | null {
    const data = t?.levels[0];
    if (!t || !data) return null;
    let bgra: Uint8Array;
    if (t.dxt !== 0) bgra = decode(data, t.width, t.height, t.dxt);
    else if (t.texelDepth === 32) bgra = data;
    else return null;
    let sum = 0;
    let weights = 0;
    for (let i = 0; i + 3 < bgra.length; i += 4) {
        const [r, g, b] = [bgra[i + 2] ?? 0, bgra[i + 1] ?? 0, bgra[i] ?? 0];
        const c = chromaOf(r, g, b);
        if (!c) continue;
        const w = 0.2126 * linear(r / 255) + 0.7152 * linear(g / 255) + 0.0722 * linear(b / 255);
        sum += saturationOf(c) * w;
        weights += w;
    }
    return weights > 0 ? sum / weights : 0;
}

// A region's corners: their chromaticity (null: darker than kPaintLeastByte) and weight (their largest byte).
export interface Corner {
    chroma: Chroma | null;
    weight: number;
}
export interface RegionMeasures {
    mean: Chroma;
    saturation: number;
    spread: number; // the farthest corner from the mean
    radius: number; // the weighted median corner's distance from the mean
}

export function measure(corners: readonly Corner[]): RegionMeasures | null {
    let r = 0;
    let g = 0;
    let weights = 0;
    for (const c of corners) {
        if (!c.chroma) continue;
        r += c.chroma[0] * c.weight;
        g += c.chroma[1] * c.weight;
        weights += c.weight;
    }
    if (!(weights > 0)) return null;
    const mean: Chroma = [r / weights, g / weights];
    const away: [number, number][] = [];
    for (const c of corners) if (c.chroma) away.push([distance(c.chroma, mean), c.weight]);
    away.sort((a, b) => a[0] - b[0]);
    let spread = 0;
    let radius = 0;
    let sum = 0;
    let found = false;
    for (const [d, w] of away) {
        spread = Math.max(spread, d);
        sum += w;
        if (!found && 2 * sum >= weights) {
            radius = d;
            found = true;
        }
    }
    return { mean, saturation: saturationOf(mean), spread, radius };
}

// The rule's cheap tests and how close a neighbour's colour must be to be the region's, before and after RAILCOLOUR.
export interface Verdict {
    candidate: boolean; // coloured, even, on a plain enough texture
    alike: number; // a surrounding vertex this close to the mean has the region's colour
}
export function verdictBefore(m: RegionMeasures, texture: number): Verdict {
    return {
        candidate:
            texture <= PAINT.textureMostChroma && m.spread <= PAINT.sameColour && m.saturation >= PAINT.leastSaturation,
        alike: PAINT.sameColour,
    };
}
export function verdictAfter(m: RegionMeasures, texture: number): Verdict {
    const cone = paintCone(m.saturation);
    return {
        candidate:
            texture <= Math.max(PAINT.textureMostChroma, PAINT.textureShare * m.saturation) &&
            m.radius <= cone &&
            m.saturation >= PAINT.leastSaturation,
        alike: Math.max(PAINT.sameColour, m.radius),
    };
}

interface Vertex {
    at: readonly number[];
    chroma: Chroma | null;
    material: number;
}
interface WorldMesh {
    sector: number;
    material: number;
    texture: number;
    blend: number;
    positions: number[][];
    colours: number[][]; // R, G, B bytes
    triangles: number[][];
}
export interface LevelTally {
    before: number;
    after: number;
    added: number;
    removed: number;
    addedMaterials: Set<number>;
    rows: string[];
    hist: string[];
}

function readWorld(folder: string, level: string): { meshes: WorldMesh[]; textures: Map<number, Texture> } | null {
    const scn = path.join(folder, `${level}.scn.xbx`);
    if (!fs.existsSync(scn)) return null;
    const scene = readScene(fs.readFileSync(scn), scn);
    const textures = new Map<number, Texture>();
    const texPath = path.join(folder, `${level}.tex.xbx`);
    if (fs.existsSync(texPath))
        for (const t of readTex(fs.readFileSync(texPath), texPath).textures) textures.set(t.checksum, t);
    const materials = new Map(scene.materials.map((m) => [m.checksum, m]));
    const meshes: WorldMesh[] = [];
    for (const sector of scene.sectors) {
        if (sector.flags & BILLBOARD) continue;
        for (const mesh of sector.meshes) {
            const data = mesh.buffers[0]?.[1];
            const material = materials.get(mesh.material);
            const at = mesh.offsets[1] ?? 0;
            if (!data || !material || mesh.stride < 16 || at + 4 > mesh.stride) continue;
            const positions: number[][] = [];
            const colours: number[][] = [];
            for (let i = 0; i < mesh.vertexCount && (i + 1) * mesh.stride <= data.length; i++) {
                const o = i * mesh.stride;
                positions.push([data.readFloatLE(o), data.readFloatLE(o + 4), data.readFloatLE(o + 8)]);
                colours.push([data[o + at + 2] ?? 0, data[o + at + 1] ?? 0, data[o + at] ?? 0]);
            }
            const triangles: number[][] = [];
            const strip = mesh.lods[0] ?? [];
            for (let i = 2; i < strip.length; i++) {
                const [a, b, c] = [strip[i - 2] ?? 0, strip[i - 1] ?? 0, strip[i] ?? 0];
                if (a === b || b === c || a === c || Math.max(a, b, c) >= positions.length) continue;
                triangles.push([a, b, c]);
            }
            meshes.push({
                sector: sector.checksum,
                material: mesh.material,
                texture: material.passes[0]?.texture ?? 0,
                blend: (material.passes[0]?.blendMode ?? 0) & 0xffffff,
                positions,
                colours,
                triangles,
            });
        }
    }
    return { meshes, textures };
}

// A mesh's regions: its vertices joined by its triangles (vertices no triangle uses left out).
function regionsOf(count: number, triangles: readonly number[][]): number[][] {
    const parent = Array.from({ length: count }, (_, i) => i);
    const find = (x: number): number => {
        let at = x;
        while (parent[at] !== at) {
            const up = parent[at] ?? at;
            parent[at] = parent[up] ?? up;
            at = parent[at] ?? at;
        }
        return at;
    };
    const used = new Uint8Array(count);
    for (const [a = 0, b = 0, c = 0] of triangles) {
        parent[find(a)] = find(b);
        parent[find(b)] = find(c);
        used[a] = used[b] = used[c] = 1;
    }
    const regions = new Map<number, number[]>();
    for (let v = 0; v < count; v++) {
        if (!used[v]) continue;
        const root = find(v);
        let list = regions.get(root);
        if (!list) {
            list = [];
            regions.set(root, list);
        }
        list.push(v);
    }
    return [...regions.values()];
}

export function auditLevel(folder: string, level: string, wantRows: boolean, wantHist: boolean): LevelTally | null {
    const world = readWorld(folder, level);
    if (!world) return null;
    const size = PAINT.surroundings;
    const cellOf = (p: readonly number[]): number[] => [0, 1, 2].map((k) => Math.floor((p[k] ?? 0) / size));
    const cells = new Map<string, Vertex[]>();
    for (const mesh of world.meshes) {
        mesh.positions.forEach((at, i) => {
            const [r = 0, g = 0, b = 0] = mesh.colours[i] ?? [];
            const chroma = Math.max(r, g, b) >= PAINT.leastByte ? chromaOf(r, g, b) : null;
            const key = cellOf(at).join(",");
            let list = cells.get(key);
            if (!list) {
                list = [];
                cells.set(key, list);
            }
            list.push({ at, chroma, material: mesh.material });
        });
    }
    const tally: LevelTally = {
        before: 0,
        after: 0,
        added: 0,
        removed: 0,
        addedMaterials: new Set(),
        rows: [],
        hist: [],
    };
    const textureChromas = new Map<number, number | null>();
    for (const mesh of world.meshes) {
        if (!SHOWS_SURFACE.has(mesh.blend)) continue;
        if (!textureChromas.has(mesh.texture))
            textureChromas.set(mesh.texture, mesh.texture === 0 ? 0 : textureChroma(world.textures.get(mesh.texture)));
        const texture = textureChromas.get(mesh.texture);
        if (texture === null || texture === undefined) continue; // (unreadable: not paint)
        for (const vertices of regionsOf(mesh.positions.length, mesh.triangles)) {
            const corners: Corner[] = vertices.map((v) => {
                const [r = 0, g = 0, b = 0] = mesh.colours[v] ?? [];
                const most = Math.max(r, g, b);
                return { chroma: most >= PAINT.leastByte ? chromaOf(r, g, b) : null, weight: most };
            });
            const m = measure(corners);
            if (!m || m.saturation < PAINT.leastSaturation) continue;
            const before = verdictBefore(m, texture);
            const after = verdictAfter(m, texture);
            if (!before.candidate && !after.candidate && !wantHist) continue;
            const least = [Infinity, Infinity, Infinity];
            const most = [-Infinity, -Infinity, -Infinity];
            for (const v of vertices)
                for (let k = 0; k < 3; k++) {
                    least[k] = Math.min(least[k] ?? 0, mesh.positions[v]?.[k] ?? 0);
                    most[k] = Math.max(most[k] ?? 0, mesh.positions[v]?.[k] ?? 0);
                }
            const within = (p: readonly number[], margin: number): boolean =>
                [0, 1, 2].every(
                    (k) => (p[k] ?? 0) >= (least[k] ?? 0) - margin && (p[k] ?? 0) <= (most[k] ?? 0) + margin,
                );
            let around = 0;
            let alikeBefore = 0;
            let alikeAfter = 0;
            const from = cellOf(least);
            const to = cellOf(most);
            for (let x = (from[0] ?? 0) - 1; x <= (to[0] ?? 0) + 1; x++)
                for (let y = (from[1] ?? 0) - 1; y <= (to[1] ?? 0) + 1; y++)
                    for (let z = (from[2] ?? 0) - 1; z <= (to[2] ?? 0) + 1; z++)
                        for (const v of cells.get(`${x},${y},${z}`) ?? []) {
                            if (v.material === mesh.material || !v.chroma) continue;
                            if (!within(v.at, PAINT.surroundings) || within(v.at, PAINT.touch)) continue;
                            around++;
                            const d = distance(v.chroma, m.mean);
                            if (d <= before.alike) alikeBefore++;
                            if (d <= after.alike) alikeAfter++;
                        }
            const shareBefore = around ? alikeBefore / around : 0;
            const shareAfter = around ? alikeAfter / around : 0;
            if (wantHist && shareBefore < PAINT.rareShare)
                tally.hist.push(
                    `${level} ${hex8(mesh.material)} ${texture.toFixed(4)} ${m.saturation.toFixed(4)} ${m.radius.toFixed(4)} ${m.spread.toFixed(4)}`,
                );
            const paintBefore = before.candidate && shareBefore < PAINT.rareShare;
            const paintAfter = after.candidate && shareAfter < PAINT.rareShare;
            if (paintBefore) tally.before++;
            if (paintAfter) tally.after++;
            if (paintAfter && !paintBefore) {
                tally.added++;
                tally.addedMaterials.add(mesh.material);
            }
            if (paintBefore && !paintAfter) tally.removed++;
            if (wantRows && (paintBefore || paintAfter))
                tally.rows.push(
                    `  sector ${hex8(mesh.sector)} material ${hex8(mesh.material)} texture ${hex8(mesh.texture)} texC ${texture.toFixed(3)} verts ${vertices.length} sat ${m.saturation.toFixed(3)} radius ${m.radius.toFixed(3)} spread ${m.spread.toFixed(3)} cone ${paintCone(m.saturation).toFixed(3)} share ${shareBefore.toFixed(3)}/${shareAfter.toFixed(3)} before ${+paintBefore} after ${+paintAfter} at ${least.map((c) => c.toFixed(0)).join(",")}`,
                );
        }
    }
    return tally;
}

async function main(): Promise<number> {
    const { values } = parseCli(USAGE, {
        options: {
            game: { type: "string", default: "C:\\Games\\THUG2\\Game" },
            levels: { type: "string" },
            rows: { type: "boolean", default: false },
            hist: { type: "string" },
        },
    });
    const wanted = values.levels ? new Set(values.levels.split(",").map((l) => l.toLowerCase())) : null;
    const seen = new Set<string>();
    const hist: string[] = [];
    const total = { levels: 0, before: 0, after: 0, added: 0, removed: 0, materials: 0 };
    for (const root of [
        path.join(values.game, "Data", "levels"),
        path.join(values.game, "thug2-decomp-data", "levels"),
    ]) {
        if (!fs.existsSync(root)) continue;
        for (const level of fs.readdirSync(root)) {
            const key = level.toLowerCase();
            if (seen.has(key) || key.endsWith("_sky") || (wanted && !wanted.has(key))) continue;
            const tally = auditLevel(path.join(root, level), level, values.rows, values.hist !== undefined);
            if (!tally) continue;
            seen.add(key);
            hist.push(...tally.hist);
            if (tally.before + tally.after === 0) continue;
            total.levels++;
            total.before += tally.before;
            total.after += tally.after;
            total.added += tally.added;
            total.removed += tally.removed;
            total.materials += tally.addedMaterials.size;
            print(
                `${level}: painted regions ${tally.before} before, ${tally.after} after (+${tally.added} on ${tally.addedMaterials.size} materials, -${tally.removed})`,
            );
            for (const row of tally.rows) print(row);
        }
    }
    print(
        `${total.levels} levels: painted regions ${total.before} before, ${total.after} after (+${total.added} on ${total.materials} level materials, -${total.removed})`,
    );
    if (values.hist !== undefined) fs.writeFileSync(values.hist, `${hist.join("\n")}\n`);
    return 0;
}

if (isMain(import.meta.url)) runMain(main);
