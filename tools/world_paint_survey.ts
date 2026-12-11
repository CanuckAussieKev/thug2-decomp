// NOT ORIGINAL - the world's paint (round WORLDPAINT): which world meshes of a level keep their vertex colours' hue as
// their paint. The engine's rule (src/engine/gfx/rt_world_paint.h decide_world_paint - its constants are these, keep the
// two the same) over a level's scene (<level>.scn.xbx, its textures <level>.tex.xbx) and its light file's lamps
// (data/lights/<scene>.json): every region of every world mesh - its triangles joined where they share a corner, or
// meet at the same place in the same paint -, its colour, how even it is, how rare its colour is around it, whether a
// coloured lamp near explains it, and the verdict. The listing is the round's record of what the rule changes.
//
//   node tools/world_paint_survey.ts --scene <level>.scn.xbx [--lights <file>.json] [--json <out>] [--all]
//     --all: every region looked at (past the texture, even and coloured tests), not only the painted ones
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import * as scene from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain } from "thug2-level-converter-core/lib/cli.ts";
import { textureRgba } from "./pbr_maps/pbr_maps.ts";

// rt_world_paint.h
export const TEXTURE_MOST_CHROMA = 0.02;
export const SAME_COLOUR = 0.02;
export const LEAST_SATURATION = 0.03;
export const RARE_SHARE = 0.01;
export const SURROUNDINGS = 200;
export const TOUCH = 8;
export const LAMP_REACH = 400;
export const LAMP_HUE = 20; // degrees
export const LAMP_LEAST_SATURATION = 0.02;
export const LEAST_BYTE = 16;
export const WELD = 0.05;
const DISPLAY_GAMMA = 2.2; // (rt_display.h kDisplayGamma)
const WHITE = 1 / 3;

type Vec3 = [number, number, number];
type Chroma = [number, number];

const linear = (x: number): number => Math.max(x, 0) ** DISPLAY_GAMMA;
export function chromaOfLinear(c: readonly number[]): Chroma {
    const sum = c[0]! + c[1]! + c[2]!;
    return sum > 0 ? [c[0]! / sum, c[1]! / sum] : [WHITE, WHITE];
}
export function chromaOf(rgb: readonly number[]): Chroma | null {
    const most = Math.max(rgb[0]!, rgb[1]!, rgb[2]!);
    if (!(most > 0)) return null;
    return chromaOfLinear(rgb.map((c) => linear(c / most)));
}
export const distance = (a: Chroma, b: Chroma): number => Math.hypot(a[0] - b[0], a[1] - b[1]);
function hueAngle(a: Chroma, b: Chroma): number {
    const [ax, ay, bx, by] = [a[0] - WHITE, a[1] - WHITE, b[0] - WHITE, b[1] - WHITE];
    const la = Math.hypot(ax, ay);
    const lb = Math.hypot(bx, by);
    if (!(la > 0) || !(lb > 0)) return 180;
    return (Math.acos(Math.max(-1, Math.min(1, (ax * bx + ay * by) / (la * lb)))) * 180) / Math.PI;
}

export function textureChroma(texture: Texture): number | null {
    const image = textureRgba(texture);
    if (!image) return null;
    let sum = 0;
    let weights = 0;
    for (let i = 0; i < image.width * image.height; i++) {
        const c = [image.data[i * 4]!, image.data[i * 4 + 1]!, image.data[i * 4 + 2]!];
        const chroma = chromaOf(c);
        if (!chroma) continue;
        const w = 0.2126 * linear(c[0]! / 255) + 0.7152 * linear(c[1]! / 255) + 0.0722 * linear(c[2]! / 255);
        sum += distance(chroma, [WHITE, WHITE]) * w;
        weights += w;
    }
    return weights > 0 ? sum / weights : 0;
}

// The blackbody's colour as light_file.cpp blackbody_colour (Kim et al. 2002), linear sRGB.
function blackbody(kelvin: number): number[] {
    const t = Math.min(25000, Math.max(1667, kelvin));
    const x =
        t <= 4000
            ? -0.2661239e9 / t ** 3 - 0.2343589e6 / t ** 2 + 0.8776956e3 / t + 0.17991
            : -3.0258469e9 / t ** 3 + 2.1070379e6 / t ** 2 + 0.2226347e3 / t + 0.24039;
    const y =
        t <= 2222
            ? -1.1063814 * x ** 3 - 1.3481102 * x ** 2 + 2.18555832 * x - 0.20219683
            : t <= 4000
              ? -0.9549476 * x ** 3 - 1.37418593 * x ** 2 + 2.09137015 * x - 0.16748867
              : 3.081758 * x ** 3 - 5.8733867 * x ** 2 + 3.75112997 * x - 0.37001483;
    const X = x / y;
    const Z = (1 - x - y) / y;
    return [
        Math.max(0, 3.2406 * X - 1.5372 - 0.4986 * Z),
        Math.max(0, -0.9689 * X + 1.8758 + 0.0415 * Z),
        Math.max(0, 0.0557 * X - 0.204 + 1.057 * Z),
    ];
}

export interface Region {
    sector: string;
    material: string;
    texture: string;
    textureChroma: number;
    vertices: number;
    meanBytes: Vec3;
    mean: Chroma;
    spread: number;
    saturation: number;
    share: number;
    lamp: string; // the lamp whose light it is ("" none)
    paint: boolean;
    least: Vec3;
    most: Vec3;
}

interface Mesh {
    sector: string;
    material: number;
    texture: number;
    textureChroma: number | null;
    positions: Vec3[];
    colours: Vec3[]; // R, G, B bytes
    triangles: [number, number, number][];
}

const hex8 = (n: number): string => (n >>> 0).toString(16).padStart(8, "0");
const cellOf = (p: Vec3, size: number): string =>
    `${Math.floor(p[0] / size)},${Math.floor(p[1] / size)},${Math.floor(p[2] / size)}`;
const within = (least: Vec3, most: Vec3, p: Vec3, margin: number): boolean =>
    [0, 1, 2].every((k) => p[k]! >= least[k]! - margin && p[k]! <= most[k]! + margin);
const boxDistance = (least: Vec3, most: Vec3, p: Vec3): number =>
    Math.hypot(...[0, 1, 2].map((k) => Math.max(least[k]! - p[k]!, 0, p[k]! - most[k]!)));

function readMeshes(path: string): Mesh[] {
    const s = scene.readScene(readFileSync(path), path);
    const texFile = path.replace(/\.scn\.xbx$/i, ".tex.xbx");
    const textures = new Map<number, Texture>();
    if (existsSync(texFile))
        for (const t of readTex(readFileSync(texFile), texFile).textures) textures.set(t.checksum >>> 0, t);
    const chromaOfTexture = new Map<number, number | null>();
    const materials = new Map(s.materials.map((m) => [m.checksum >>> 0, m]));
    const out: Mesh[] = [];
    for (const sector of s.sectors) {
        for (const mesh of sector.meshes) {
            const shader = mesh.vertexShader[0] ?? 0;
            const at =
                shader > 6
                    ? shader & scene.FVF_DIFFUSE
                        ? 12 + (shader & scene.FVF_NORMAL ? 12 : 0)
                        : -1
                    : (mesh.offsets[1] ?? -1);
            const data = mesh.buffers[0]?.[1];
            if (at < 0 || !data) continue;
            const material = materials.get(mesh.material >>> 0);
            const texture = (material?.passes[0]?.texture ?? 0) >>> 0;
            if (!chromaOfTexture.has(texture))
                chromaOfTexture.set(
                    texture,
                    texture === 0 ? 0 : textures.has(texture) ? textureChroma(textures.get(texture)!) : null,
                );
            const positions: Vec3[] = [];
            const colours: Vec3[] = [];
            for (let v = 0; v < mesh.vertexCount; v++) {
                const o = v * mesh.stride;
                if (o + mesh.stride > data.length) break;
                positions.push([data.readFloatLE(o), data.readFloatLE(o + 4), data.readFloatLE(o + 8)]);
                colours.push([data[o + at + 2]!, data[o + at + 1]!, data[o + at]!]);
            }
            const strip = mesh.strips[0] ?? [];
            const triangles: [number, number, number][] = [];
            for (let i = 0; i + 2 < strip.length; i++) triangles.push([strip[i]!, strip[i + 1]!, strip[i + 2]!]);
            out.push({
                sector: hex8(sector.checksum),
                material: mesh.material >>> 0,
                texture,
                textureChroma: chromaOfTexture.get(texture) ?? null,
                positions,
                colours,
                triangles,
            });
        }
    }
    return out;
}

interface Lamp {
    id: string;
    points: Vec3[];
    chroma: Chroma;
}

// The light file's lamps: their listed triangles' centroids, or every vertex of their surfaces' meshes.
function readLamps(path: string, meshes: Mesh[]): Lamp[] {
    if (!path || !existsSync(path)) return [];
    const file = JSON.parse(readFileSync(path, "utf-8")) as {
        lights?: {
            id: string;
            colour?: { kelvin?: number; rgb?: number[] };
            surface?: { sector?: string; material?: string; triangles?: Vec3[] };
            surfaces?: { sector?: string; material?: string; triangles?: Vec3[] }[];
        }[];
    };
    const lamps: Lamp[] = [];
    for (const light of file.lights ?? []) {
        const colour =
            light.colour?.kelvin !== undefined ? blackbody(light.colour.kelvin) : (light.colour?.rgb ?? [1, 1, 1]);
        const points: Vec3[] = [];
        for (const surface of light.surfaces ?? (light.surface ? [light.surface] : [])) {
            if (surface.triangles?.length) points.push(...surface.triangles);
            else
                for (const mesh of meshes)
                    if (mesh.sector === surface.sector && hex8(mesh.material) === surface.material)
                        points.push(...mesh.positions);
        }
        lamps.push({ id: light.id, points, chroma: chromaOfLinear(colour) });
    }
    return lamps;
}

export function survey(meshes: Mesh[], lamps: Lamp[]): Region[] {
    const known = meshes.map((m) => m.colours.map((c) => (Math.max(...c) >= LEAST_BYTE ? chromaOf(c) : null)));
    const cells = new Map<string, { at: Vec3; chroma: Chroma; material: number }[]>();
    meshes.forEach((mesh, mi) => {
        known[mi]!.forEach((chroma, vi) => {
            if (!chroma) return;
            const key = cellOf(mesh.positions[vi]!, SURROUNDINGS);
            const list = cells.get(key) ?? [];
            list.push({ at: mesh.positions[vi]!, chroma, material: mesh.material });
            cells.set(key, list);
        });
    });
    const regions: Region[] = [];
    meshes.forEach((mesh, mi) => {
        const count = known[mi]!.length;
        if (!count || mesh.textureChroma === null || mesh.textureChroma > TEXTURE_MOST_CHROMA) return;
        const colour = known[mi]!;
        const parent = Array.from({ length: count }, (_, i) => i);
        const find = (x: number): number => {
            while (parent[x] !== x) {
                parent[x] = parent[parent[x]!]!;
                x = parent[x]!;
            }
            return x;
        };
        const join = (a: number, b: number): void => {
            parent[find(a)] = find(b);
        };
        const used = new Uint8Array(count);
        for (const [a, b, c] of mesh.triangles) {
            if (a >= count || b >= count || c >= count || a === b || b === c || a === c) continue;
            join(a, b);
            join(b, c);
            used[a] = used[b] = used[c] = 1;
        }
        const places = new Map<string, number[]>();
        for (let vi = 0; vi < count; vi++) {
            if (!used[vi]) continue;
            const key = cellOf(mesh.positions[vi]!, WELD);
            const same = places.get(key) ?? [];
            for (const other of same) {
                const a = colour[vi];
                const b = colour[other];
                if (!a || !b || distance(a, b) <= SAME_COLOUR) join(vi, other);
            }
            same.push(vi);
            places.set(key, same);
        }
        const groups = new Map<number, number[]>();
        for (let vi = 0; vi < count; vi++) {
            if (!used[vi]) continue;
            const root = find(vi);
            const list = groups.get(root) ?? [];
            list.push(vi);
            groups.set(root, list);
        }
        for (const vertices of groups.values()) {
            const least: Vec3 = [...mesh.positions[vertices[0]!]!];
            const most: Vec3 = [...mesh.positions[vertices[0]!]!];
            let r = 0;
            let g = 0;
            let weights = 0;
            const bytes: Vec3 = [0, 0, 0];
            for (const vi of vertices) {
                const p = mesh.positions[vi]!;
                for (let k = 0; k < 3; k++) {
                    least[k] = Math.min(least[k]!, p[k]!);
                    most[k] = Math.max(most[k]!, p[k]!);
                    bytes[k] = bytes[k]! + mesh.colours[vi]![k]!;
                }
                const c = colour[vi];
                if (c) {
                    const w = Math.max(...mesh.colours[vi]!);
                    r += c[0] * w;
                    g += c[1] * w;
                    weights += w;
                }
            }
            if (!(weights > 0)) continue;
            const mean: Chroma = [r / weights, g / weights];
            let spread = 0;
            for (const vi of vertices) if (colour[vi]) spread = Math.max(spread, distance(colour[vi]!, mean));
            const saturation = distance(mean, [WHITE, WHITE]);
            if (spread > SAME_COLOUR || saturation < LEAST_SATURATION) continue;
            let around = 0;
            let alike = 0;
            const from = cellOf(least, SURROUNDINGS).split(",").map(Number);
            const to = cellOf(most, SURROUNDINGS).split(",").map(Number);
            for (let x = from[0]! - 1; x <= to[0]! + 1; x++)
                for (let y = from[1]! - 1; y <= to[1]! + 1; y++)
                    for (let z = from[2]! - 1; z <= to[2]! + 1; z++)
                        for (const v of cells.get(`${x},${y},${z}`) ?? []) {
                            if (
                                v.material === mesh.material ||
                                !within(least, most, v.at, SURROUNDINGS) ||
                                within(least, most, v.at, TOUCH)
                            )
                                continue;
                            around++;
                            if (distance(v.chroma, mean) <= SAME_COLOUR) alike++;
                        }
            const share = around > 0 ? alike / around : 0;
            let lamp = "";
            for (const l of lamps) {
                if (lamp) break;
                if (distance(l.chroma, [WHITE, WHITE]) < LAMP_LEAST_SATURATION || hueAngle(l.chroma, mean) > LAMP_HUE)
                    continue;
                let nearest = Infinity;
                let fixture = false;
                for (const p of l.points) {
                    fixture = fixture || within(least, most, p, TOUCH);
                    nearest = Math.min(nearest, boxDistance(least, most, p));
                }
                if (!fixture && nearest <= LAMP_REACH) lamp = l.id;
            }
            regions.push({
                sector: mesh.sector,
                material: hex8(mesh.material),
                texture: hex8(mesh.texture),
                textureChroma: mesh.textureChroma,
                vertices: vertices.length,
                meanBytes: bytes.map((b) => b / vertices.length) as Vec3,
                mean,
                spread,
                saturation,
                share,
                lamp,
                paint: share < RARE_SHARE && !lamp,
                least,
                most,
            });
        }
    });
    return regions;
}

const f3 = (n: number): string => n.toFixed(3);
const bytesText = (b: Vec3): string => b.map((x) => Math.round(x)).join(",");

export function main(args: string[]): void {
    let scenePath = "";
    let lights = "";
    let json = "";
    let all = false;
    for (let i = 0; i < args.length; i++) {
        const a = args[i];
        if (a === "--scene") scenePath = args[++i] ?? "";
        else if (a === "--lights") lights = args[++i] ?? "";
        else if (a === "--json") json = args[++i] ?? "";
        else if (a === "--all") all = true;
        else exitWith(`unknown argument ${a}`);
    }
    if (!scenePath)
        exitWith(
            "usage: node tools/world_paint_survey.ts --scene <level>.scn.xbx [--lights <file>.json] [--json <out>] [--all]",
        );
    const meshes = readMeshes(scenePath);
    const lamps = readLamps(lights, meshes);
    const regions = survey(meshes, lamps);
    const painted = regions.filter((r) => r.paint);
    // one line a surface: its sector and material, the regions painted, their colours
    const bySurface = new Map<string, Region[]>();
    for (const r of all ? regions : painted) {
        const key = `${r.sector} ${r.material} ${r.texture}`;
        bySurface.set(key, [...(bySurface.get(key) ?? []), r]);
    }
    const materials = new Set(painted.map((r) => r.material));
    console.log(
        `${scenePath}: ${meshes.length} meshes, ${lamps.length} lamps; ${regions.length} regions even and coloured on a plain texture; painted ${painted.length} regions in ${materials.size} materials, ${new Set(painted.map((r) => `${r.sector} ${r.material}`)).size} surfaces`,
    );
    for (const [key, list] of [...bySurface].sort((a, b) => b[1].length - a[1].length)) {
        const colours = new Map<string, number>();
        for (const r of list) colours.set(bytesText(r.meanBytes), (colours.get(bytesText(r.meanBytes)) ?? 0) + 1);
        const first = list[0]!;
        console.log(
            `${list.some((r) => r.paint) ? "PAINT" : "     "} ${key} texC ${f3(first.textureChroma)} regions ${list.length} colours ${[
                ...colours,
            ]
                .slice(0, 4)
                .map(([c, n]) => `${c}x${n}`)
                .join(
                    " ",
                )} sat ${f3(Math.max(...list.map((r) => r.saturation)))} spread ${f3(Math.max(...list.map((r) => r.spread)))} share ${f3(Math.max(...list.map((r) => r.share)))}${first.lamp ? ` lamp ${first.lamp}` : ""} at ${first.least.map((x) => x.toFixed(0)).join(",")}`,
        );
    }
    if (json) writeFileSync(json, `${JSON.stringify(regions, null, 1)}\n`);
}

if (isMain(import.meta.url)) main(process.argv.slice(2));
