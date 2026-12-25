// A level as glTF 2.0 with its light file's lights as emissive triangles - to draw the same scene in another renderer
// (the comparison with a known-good path tracer: notes HANDOFF-lighting.md) and measure both with region_flicker.ts.
//
//   node tools/game/gltf_scene.ts <level.scn.xbx> <level.tex.xbx> <lights.json> <out folder> [--unit-nits 1000]
//
// Writes scene.gltf, scene.bin and the textures (PNG, alpha kept) into the folder. World units (inches) become metres.
// What it leaves out, counted in its report: billboards, shadow volumes, blended materials that aren't solid or cut-outs (decals,
// glows), light cards the light file hides, vertex colours (the original's baked light), passes after the first.
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as zlib from "node:zlib";
import { decode } from "thug2-level-converter-core/level_port/dxt.ts";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import {
    type Mesh,
    readScene,
    SEC_BILLBOARD,
    SEC_SHADOW_VOLUME,
    type Sector,
} from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";
import { hex8 as upperHex8 } from "thug2-level-converter-core/lib/text.ts";

const hex8 = (n: number): string => upperHex8(n).toLowerCase(); // (as the light files write them)
const CUT_OUT = 20; // (an alpha cutoff from here up: a cut-out, exported as MASK)
// A blended mesh counts as solid from this least vertex alpha up (of 128): between the hall floor (109 and up) and
// the dark sheets over Training (102 and down). An approximation for the comparison, not the game's blending.
const SOLID_ALPHA = 105;
const METRES = 0.0254;
const MATCH = 2.0; // (light_file.h kLightTriangleMatch)

type V3 = [number, number, number];
interface Surface {
    sector?: string;
    fixture?: string;
    material: string;
    part?: number;
    triangles?: V3[];
}
interface Light {
    id: string;
    surface?: Surface; // (a light of one surface)
    surfaces?: Surface[]; // (of several)
    colour: { kelvin?: number; rgb?: V3 };
    flux_lm?: number;
    luminance_nits?: number;
    faces: string;
}
interface Fixture {
    id: string;
    of: string[];
    at: V3;
    turn?: number;
}
interface LightFile {
    lights: Light[];
    fixtures?: Fixture[];
    cards?: { hide: string[]; show: string[] };
}

export interface Triangle {
    p: [V3, V3, V3];
    uv: [number, number][];
}

// A mesh's triangles, in the winding the strip gives them (degenerate ones left out).
export function trianglesOf(mesh: Mesh): Triangle[] {
    const buffer = mesh.buffers[0]?.[1];
    // (the strips the game draws, numbered within the mesh; `lods` numbers THUG2's own levels' by the sector's vertices)
    const strip = mesh.strips[0] ?? [];
    if (!buffer) return [];
    const uvAt = mesh.offsets[2] ?? 0;
    const position = (i: number): V3 => {
        const o = i * mesh.stride;
        return [buffer.readFloatLE(o), buffer.readFloatLE(o + 4), buffer.readFloatLE(o + 8)];
    };
    const uv = (i: number): [number, number] => {
        const o = i * mesh.stride + uvAt;
        return uvAt > 0 && uvAt + 8 <= mesh.stride ? [buffer.readFloatLE(o), buffer.readFloatLE(o + 4)] : [0, 0];
    };
    const out: Triangle[] = [];
    for (let k = 0; k + 2 < strip.length; k++) {
        const [a, b, c] = [strip[k]!, strip[k + 1]!, strip[k + 2]!];
        if (a === b || b === c || a === c) continue;
        const t = k % 2 === 0 ? [a, b, c] : [a, c, b];
        out.push({ p: t.map(position) as [V3, V3, V3], uv: t.map(uv) });
    }
    return out;
}

const minus = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
export function cross(a: V3, b: V3): V3 {
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
}
const normalOf = (t: Triangle): V3 => cross(minus(t.p[1], t.p[0]), minus(t.p[2], t.p[0]));
export const areaOf = (t: Triangle): number => Math.hypot(...normalOf(t)) / 2;
const centreOf = (t: Triangle): V3 => [0, 1, 2].map((k) => (t.p[0][k]! + t.p[1][k]! + t.p[2][k]!) / 3) as V3;

// A colour temperature's linear sRGB at luminance 1 (Planckian locus, Krystek / CIE 1960 to xy).
export function kelvinRgb(kelvin: number): V3 {
    const T = kelvin;
    const u =
        (0.860117757 + 1.54118254e-4 * T + 1.28641212e-7 * T * T) / (1 + 8.42420235e-4 * T + 7.08145163e-7 * T * T);
    const v =
        (0.317398726 + 4.22806245e-5 * T + 4.20481691e-8 * T * T) / (1 - 2.89741816e-5 * T + 1.61456053e-7 * T * T);
    const x = (3 * u) / (2 * u - 8 * v + 4);
    const y = (2 * v) / (2 * u - 8 * v + 4);
    const [X, Y, Z] = [x / y, 1, (1 - x - y) / y];
    return [
        Math.max(0, 3.2406 * X - 1.5372 * Y - 0.4986 * Z),
        Math.max(0, -0.9689 * X + 1.8758 * Y + 0.0415 * Z),
        Math.max(0, 0.0557 * X - 0.204 * Y + 1.057 * Z),
    ];
}

function crc32(data: Buffer): Buffer {
    const out = Buffer.alloc(4);
    out.writeUInt32BE(zlib.crc32(data));
    return out;
}
function pngRgba(width: number, height: number, bgra: Uint8Array, opaque: boolean): Buffer {
    const raw = Buffer.alloc((width * 4 + 1) * height);
    for (let y = 0; y < height; y++) {
        for (let x = 0; x < width; x++) {
            const s = (y * width + x) * 4;
            const d = y * (width * 4 + 1) + 1 + x * 4;
            raw[d] = bgra[s + 2]!;
            raw[d + 1] = bgra[s + 1]!;
            raw[d + 2] = bgra[s]!;
            raw[d + 3] = opaque ? 255 : bgra[s + 3]!;
        }
    }
    const chunk = (type: string, body: Buffer): Buffer => {
        const length = Buffer.alloc(4);
        length.writeUInt32BE(body.length);
        const named = Buffer.concat([Buffer.from(type, "latin1"), body]);
        return Buffer.concat([length, named, crc32(named)]);
    };
    const head = Buffer.alloc(13);
    head.writeUInt32BE(width, 0);
    head.writeUInt32BE(height, 4);
    head.set([8, 6, 0, 0, 0], 8);
    return Buffer.concat([
        Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
        chunk("IHDR", head),
        chunk("IDAT", zlib.deflateSync(raw, { level: 3 })),
        chunk("IEND", Buffer.alloc(0)),
    ]);
}

function bgraOf(t: Texture): Uint8Array | null {
    const data = t.levels[0];
    if (!data) return null;
    if (t.dxt !== 0) return decode(data, t.width, t.height, t.dxt);
    return t.texelDepth === 32 ? data : null;
}

interface Group {
    material: string;
    emission: V3 | null; // (radiance in units of --unit-nits)
    lightId: string;
    triangles: Triangle[];
}

export function exportScene(scn: string, tex: string, lightsPath: string, out: string, unitNits: number): string {
    const scene = readScene(fs.readFileSync(scn), scn);
    const textures = new Map(readTex(fs.readFileSync(tex), tex).textures.map((t) => [t.checksum, t]));
    const file = JSON.parse(fs.readFileSync(lightsPath, "utf-8")) as LightFile;
    const materials = new Map(scene.materials.map((m) => [m.checksum, m]));
    const hide = new Set(file.cards?.hide ?? []);
    const show = new Set(file.cards?.show ?? []);
    // A blended pass (normal alpha) whose texture has no see-through texel is a solid surface: the hall's concrete floor.
    const solidity = new Map<number, boolean>();
    const solid = (checksum: number): boolean => {
        const known = solidity.get(checksum);
        if (known !== undefined) return known;
        const texture = textures.get(checksum);
        const bgra = texture ? bgraOf(texture) : null;
        let all = bgra !== null;
        for (let i = 3; bgra && all && i < bgra.length; i += 4) all = (bgra[i] ?? 0) >= 250;
        solidity.set(checksum, all);
        return all;
    };
    // A mesh's least vertex alpha (128: whole) - a sheet's transparency can be in its corners alone.
    const leastAlpha = (mesh: Mesh): number => {
        const buffer = mesh.buffers[0]?.[1];
        const at = mesh.offsets[1] ?? 0;
        if (!buffer || at === 0) return 128;
        let least = 255;
        for (let i = 0; i < mesh.vertexCount; i++) least = Math.min(least, buffer[i * mesh.stride + at + 3] ?? 255);
        return least;
    };
    const count = { billboards: 0, blended: 0, cards: 0, meshes: 0 };
    interface Placed {
        name: string;
        sector: Sector;
        move: (p: V3) => V3;
    }
    const byName = new Map(scene.sectors.map((s) => [hex8(s.checksum), s]));
    const placed: Placed[] = scene.sectors.map((s) => ({ name: hex8(s.checksum), sector: s, move: (p) => p }));
    for (const f of file.fixtures ?? []) {
        const sources = f.of.map((n) => byName.get(n)).filter((s): s is Sector => s !== undefined);
        const points = sources.flatMap((s) => s.meshes.flatMap((m) => trianglesOf(m).flatMap((t) => t.p)));
        if (points.length === 0) continue;
        const middle = [0, 1, 2].map((k) => {
            const v = points.map((p) => p[k]!);
            return (v.reduce((a, b) => Math.min(a, b)) + v.reduce((a, b) => Math.max(a, b))) / 2;
        }) as V3;
        const turn = ((f.turn ?? 0) * Math.PI) / 180;
        const [cos, sin] = [Math.cos(turn), Math.sin(turn)];
        sources.forEach((sector, part) => {
            const move = (p: V3): V3 => {
                const d = minus(p, middle);
                return [f.at[0] + d[0] * cos + d[2] * sin, f.at[1] + d[1], f.at[2] - d[0] * sin + d[2] * cos];
            };
            placed.push({ name: `fixture:${f.id}:${part}`, sector, move });
        });
    }
    const lightsOf = new Map<string, { light: Light; surface: Surface }[]>();
    for (const light of file.lights) {
        for (const surface of light.surfaces ?? (light.surface ? [light.surface] : [])) {
            const place =
                surface.fixture !== undefined ? `fixture:${surface.fixture}:${surface.part ?? 0}` : surface.sector;
            const key = `${place}|${surface.material}`;
            lightsOf.set(key, [...(lightsOf.get(key) ?? []), { light, surface }]);
        }
    }
    const plain = new Map<string, Group>();
    const lit = new Map<string, Group>();
    for (const { name, sector, move } of placed) {
        if (sector.flags & (SEC_BILLBOARD | SEC_SHADOW_VOLUME)) {
            count.billboards++;
            continue;
        }
        for (const mesh of sector.meshes) {
            const id = hex8(mesh.material);
            const material = materials.get(mesh.material);
            const lights = lightsOf.get(`${name}|${id}`) ?? [];
            const card = (hide.has(id) || hide.has(`${name}:${id}`)) && !show.has(id);
            if (card && lights.length === 0) {
                count.cards++;
                continue;
            }
            const blend = material?.passes[0]?.blendMode ?? 0;
            const seeThrough =
                blend !== 0 &&
                !(blend === 5 && solid(material?.passes[0]?.texture ?? 0) && leastAlpha(mesh) >= SOLID_ALPHA);
            if (seeThrough && (material?.alphaCutoff ?? 0) < CUT_OUT && lights.length === 0) {
                count.blended++;
                continue;
            }
            count.meshes++;
            for (const source of trianglesOf(mesh)) {
                const t: Triangle = { p: source.p.map(move) as [V3, V3, V3], uv: source.uv };
                const c = centreOf(t);
                const light = lights.find(
                    (l) =>
                        l.surface.triangles === undefined ||
                        l.surface.triangles.some((q) => Math.hypot(...minus(q, c)) <= MATCH),
                )?.light;
                const key = light ? light.id : id;
                const into = light ? lit : plain;
                let group = into.get(key);
                if (!group) {
                    group = { material: id, emission: null, lightId: light?.id ?? "", triangles: [] };
                    into.set(key, group);
                }
                group.triangles.push(t);
            }
        }
    }
    let flux = 0;
    for (const l of file.lights) {
        const group = lit.get(l.id);
        if (!group) continue;
        const area =
            group.triangles.reduce((a, t) => a + areaOf(t), 0) * METRES * METRES * (l.faces === "both" ? 2 : 1);
        const nits = l.luminance_nits ?? (l.flux_lm ?? 0) / (Math.PI * area);
        const rgb = l.colour.rgb ?? kelvinRgb(l.colour.kelvin ?? 6500);
        const y = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
        group.emission = rgb.map((c) => (c / y) * (nits / unitNits)) as V3;
        flux += l.flux_lm ?? 0;
    }

    fs.mkdirSync(out, { recursive: true });
    const chunks: Buffer[] = [];
    let length = 0;
    const views: object[] = [];
    const accessors: object[] = [];
    const add = (data: Float32Array | Uint32Array, type: string, bounds?: { min: number[]; max: number[] }): number => {
        const bytes = Buffer.from(data.buffer, data.byteOffset, data.byteLength);
        views.push({ buffer: 0, byteOffset: length, byteLength: bytes.length });
        accessors.push({
            bufferView: views.length - 1,
            componentType: data instanceof Float32Array ? 5126 : 5125,
            count: data.length / ({ SCALAR: 1, VEC2: 2, VEC3: 3 }[type] ?? 1),
            type,
            ...bounds,
        });
        chunks.push(bytes);
        length += bytes.length;
        return accessors.length - 1;
    };
    const images: object[] = [];
    const imageOf = new Map<number, number>();
    const gltfMaterials: object[] = [];
    const meshes: object[] = [];
    let triangles = 0;
    const groups = [...plain.values(), ...lit.values()];
    for (const g of groups) {
        const material = materials.get(Number.parseInt(g.material, 16));
        const pass = material?.passes[0];
        const cut = !g.emission && (material?.alphaCutoff ?? 0) >= CUT_OUT;
        const texture = pass ? textures.get(pass.texture) : undefined;
        if (texture && !imageOf.has(texture.checksum)) {
            const bgra = bgraOf(texture);
            if (bgra) {
                const file = `${hex8(texture.checksum)}.png`;
                fs.writeFileSync(path.join(out, file), pngRgba(texture.width, texture.height, bgra, !cut));
                images.push({ uri: file, mimeType: "image/png" });
                imageOf.set(texture.checksum, images.length - 1);
            }
        }
        const image = texture ? imageOf.get(texture.checksum) : undefined;
        const strength = g.emission ? Math.max(...g.emission) : 0;
        gltfMaterials.push({
            name: g.lightId || g.material,
            doubleSided: !(material?.singleSided ?? 0) || cut,
            ...(cut ? { alphaMode: "MASK", alphaCutoff: (material?.alphaCutoff ?? 128) / 255 } : {}),
            pbrMetallicRoughness: {
                metallicFactor: 0,
                roughnessFactor: 0.8,
                ...(image !== undefined && !g.emission ? { baseColorTexture: { index: image } } : {}),
                ...(image === undefined || g.emission ? { baseColorFactor: [0.5, 0.5, 0.5, 1] } : {}),
            },
            ...(g.emission && strength > 0
                ? {
                      emissiveFactor: g.emission.map((c) => c / strength),
                      extensions: { KHR_materials_emissive_strength: { emissiveStrength: strength } },
                  }
                : {}),
        });
        const n = g.triangles.length;
        const [p, nrm, uv, index] = [
            new Float32Array(n * 9),
            new Float32Array(n * 9),
            new Float32Array(n * 6),
            new Uint32Array(n * 3),
        ];
        const min = [Infinity, Infinity, Infinity];
        const max = [-Infinity, -Infinity, -Infinity];
        g.triangles.forEach((t, k) => {
            const face = normalOf(t);
            const size = Math.hypot(...face) || 1;
            for (let c = 0; c < 3; c++) {
                for (let axis = 0; axis < 3; axis++) {
                    const v = Math.fround(t.p[c]![axis]! * METRES);
                    p[k * 9 + c * 3 + axis] = v;
                    nrm[k * 9 + c * 3 + axis] = face[axis]! / size;
                    min[axis] = Math.min(min[axis]!, v);
                    max[axis] = Math.max(max[axis]!, v);
                }
                uv.set(t.uv[c]!, k * 6 + c * 2);
                index[k * 3 + c] = k * 3 + c;
            }
        });
        triangles += n;
        meshes.push({
            name: g.lightId || g.material,
            primitives: [
                {
                    attributes: {
                        POSITION: add(p, "VEC3", { min, max }),
                        NORMAL: add(nrm, "VEC3"),
                        TEXCOORD_0: add(uv, "VEC2"),
                    },
                    indices: add(index, "SCALAR"),
                    material: gltfMaterials.length - 1,
                },
            ],
        });
    }
    fs.writeFileSync(path.join(out, "scene.bin"), Buffer.concat(chunks));
    const gltf = {
        asset: { version: "2.0", generator: "gltf_scene.ts" },
        extensionsUsed: ["KHR_materials_emissive_strength"],
        scene: 0,
        scenes: [{ nodes: meshes.map((_, i) => i) }],
        nodes: meshes.map((_, i) => ({ mesh: i })),
        meshes,
        materials: gltfMaterials,
        textures: images.map((_, i) => ({ source: i, sampler: 0 })),
        samplers: [{ magFilter: 9729, minFilter: 9987, wrapS: 10497, wrapT: 10497 }],
        images,
        accessors,
        bufferViews: views,
        buffers: [{ uri: "scene.bin", byteLength: length }],
    };
    fs.writeFileSync(path.join(out, "scene.gltf"), JSON.stringify(gltf));
    const lightTriangles = [...lit.values()].reduce((a, g) => a + g.triangles.length, 0);
    const missing = file.lights.filter((l) => !lit.has(l.id)).map((l) => l.id);
    return (
        `${triangles} triangles, ${meshes.length} meshes, ${images.length} textures; ${lit.size} of ${file.lights.length} lights ` +
        `(${lightTriangles} triangles, ${flux} lm)${missing.length ? `, not found: ${missing.join(" ")}` : ""}; left out: ` +
        `${count.billboards} billboards / shadow volumes, ${count.blended} blended meshes, ${count.cards} light cards`
    );
}

if (isMain(import.meta.url)) {
    const { values, positionals } = parseArgs({
        allowPositionals: true,
        options: { "unit-nits": { type: "string", default: "1000" } },
    });
    const [scn, tex, lights, out] = positionals;
    if (!scn || !tex || !lights || !out) {
        console.error(
            "usage: gltf_scene.ts <level.scn.xbx> <level.tex.xbx> <lights.json> <out folder> [--unit-nits N]",
        );
        process.exitCode = 2;
    } else console.log(exportScene(scn, tex, lights, out, Number(values["unit-nits"])));
}
