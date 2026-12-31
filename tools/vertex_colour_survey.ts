// NOT ORIGINAL - the object models' vertex colours against their textures (round VCOLOUR): which models are painted by
// their vertex colours over a plain or tiny texture (THUG2's C-O-M-B-O / S-K-A-T-E letters: yellow vertex colours over an
// 8x8 white texture) and which hold baked shading in them. For every material of every object model (models\...\*.mdl.xbx
// / *.skin.xbx under the game's Data and the overlays given) its first pass's texture - size, mean colour, how much its
// texels' luma spreads - and its meshes' vertex colours - mean, spread, how coloured - as the engine's rule reads them
// (src/engine/gfx/rt_own_colour.h texture_leaves_colour_to_vertices: the thresholds are the engine's; this tool reports
// where each material falls).
//
//   node tools/vertex_colour_survey.ts --game <folder> [--overlay <sub-folder> ...] [--json <file>] [--all]
import { existsSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { dirname, join, relative } from "node:path";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import * as scene from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain } from "thug2-level-converter-core/lib/cli.ts";
import { textureRgba } from "./material_kinds/image.ts";

// The engine's rule (src/engine/gfx/rt_own_colour.h kPlainMostSpread / kPlainLeastLuma / kTinyMostTexels - keep the two
// the same): a texture is "plain" when its texels' luma
// spreads by at most PLAIN_SPREAD (0 - 1) and its mean is at least PLAIN_LEAST (0 - 1: near white), "tiny" when it has
// at most TINY_TEXELS texels.
export const PLAIN_SPREAD = 0.04;
export const PLAIN_LEAST = 0.9;
export const TINY_TEXELS = 16 * 16;
// (round VCOLOUR2 - kConstantMostRange) a material's vertex colour is "constant" when every channel's largest byte less
// its smallest, over all its meshes' vertices, is at most CONSTANT_RANGE: then it is the material's colour, whatever its
// texture
export const CONSTANT_RANGE = 6;

export interface TextureStats {
    width: number;
    height: number;
    mean: [number, number, number]; // 0 - 1
    spread: number; // the luma's standard deviation, 0 - 1
}

export interface ColourStats {
    vertices: number;
    mean: [number, number, number]; // 0 - 2 (128: 1 - the game's neutral)
    spread: number; // the luma's standard deviation (in the same unit)
    chroma: number; // the mean's largest channel less its smallest
    range: number; // the widest channel's largest byte less its smallest (0 - 255): 0 for one colour over the material
}

export interface Row {
    file: string;
    material: string;
    passes: number;
    texture: TextureStats | null;
    colours: ColourStats | null;
    normals: boolean;
    untextured: boolean;
    taken: boolean;
    constant: boolean; // (round VCOLOUR2) taken for its one vertex colour
}

const luma = (r: number, g: number, b: number): number => 0.2126 * r + 0.7152 * g + 0.0722 * b;
const hex8 = (n: number): string => (n >>> 0).toString(16).toUpperCase().padStart(8, "0");

export function textureStats(texture: Texture): TextureStats | null {
    const image = textureRgba(texture);
    if (!image) return null;
    const n = image.width * image.height;
    let r = 0;
    let g = 0;
    let b = 0;
    let sum = 0;
    let squares = 0;
    for (let i = 0; i < n; i++) {
        const R = image.data[i * 4]! / 255;
        const G = image.data[i * 4 + 1]! / 255;
        const B = image.data[i * 4 + 2]! / 255;
        r += R;
        g += G;
        b += B;
        const l = luma(R, G, B);
        sum += l;
        squares += l * l;
    }
    const mean = sum / n;
    return {
        width: texture.width,
        height: texture.height,
        mean: [r / n, g / n, b / n],
        spread: Math.sqrt(Math.max(0, squares / n - mean * mean)),
    };
}

// The engine's rule on a texture (rt_own_colour.h texture_leaves_colour_to_vertices): plain near-white, or tiny.
export function textureTaken(t: TextureStats): boolean {
    const plain = t.spread <= PLAIN_SPREAD && luma(...t.mean) >= PLAIN_LEAST;
    return plain || (t.width * t.height > 0 && t.width * t.height <= TINY_TEXELS);
}

// A mesh's vertex colours (BGRA, 128 = 1): where its vertex keeps them.
function meshColours(mesh: scene.Mesh, skinned: boolean): number[][] {
    const shader = mesh.vertexShader[0] ?? 0;
    let at = -1;
    if (skinned) at = scene.SKIN_OFFSETS[1];
    else if (shader > 6) {
        if (!(shader & scene.FVF_DIFFUSE)) return [];
        at = 12 + (shader & scene.FVF_NORMAL ? 12 : 0);
    } else at = mesh.offsets[1] ?? -1;
    const data = mesh.buffers[0]?.[1];
    if (!data || at < 0 || mesh.stride < at + 4) return [];
    const out: number[][] = [];
    for (let v = 0; v < mesh.vertexCount; v++) {
        const o = v * mesh.stride + at;
        if (o + 4 > data.length) break;
        out.push([data[o + 2]! / 128, data[o + 1]! / 128, data[o]! / 128]);
    }
    return out;
}

function meshHasNormals(mesh: scene.Mesh, skinned: boolean): boolean {
    const shader = mesh.vertexShader[0] ?? 0;
    return skinned || (shader > 6 ? (shader & scene.FVF_NORMAL) !== 0 : true);
}

function colourStats(colours: number[][]): ColourStats | null {
    if (!colours.length) return null;
    let r = 0;
    let g = 0;
    let b = 0;
    let sum = 0;
    let squares = 0;
    for (const [R, G, B] of colours) {
        r += R!;
        g += G!;
        b += B!;
        const l = luma(R!, G!, B!);
        sum += l;
        squares += l * l;
    }
    const n = colours.length;
    const mean: [number, number, number] = [r / n, g / n, b / n];
    let range = 0;
    for (let c = 0; c < 3; c++) {
        let least = Infinity;
        let most = -Infinity;
        for (const colour of colours) {
            least = Math.min(least, colour[c]!);
            most = Math.max(most, colour[c]!);
        }
        range = Math.max(range, Math.round((most - least) * 128));
    }
    const m = sum / n;
    return {
        vertices: n,
        mean,
        spread: Math.sqrt(Math.max(0, squares / n - m * m)),
        chroma: Math.max(...mean) - Math.min(...mean),
        range,
    };
}

const walk = (path: string): string[] =>
    !existsSync(path)
        ? []
        : statSync(path).isDirectory()
          ? readdirSync(path).flatMap((name) => walk(join(path, name)))
          : [path];

function dictionaryOf(model: string): Map<number, Texture> {
    const textures = new Map<number, Texture>();
    const base = model.replace(/\.(mdl|skin)\.xbx$/i, ".tex.xbx");
    const candidates = [base, ...readdirSync(dirname(model)).map((f) => join(dirname(model), f))].filter((f) =>
        /\.tex\.xbx$/i.test(f),
    );
    for (const file of [...new Set(candidates)]) {
        if (!existsSync(file)) continue;
        try {
            for (const t of readTex(readFileSync(file), file).textures)
                if (!textures.has(t.checksum)) textures.set(t.checksum, t);
        } catch {
            // (a dictionary this reader can't take: its textures unknown)
        }
    }
    return textures;
}

export function surveyModel(path: string, root: string): Row[] {
    let s: scene.Scene;
    try {
        s = scene.readScene(readFileSync(path), path);
    } catch {
        return [];
    }
    const dictionary = dictionaryOf(path);
    const colours = new Map<number, number[][]>();
    const normals = new Map<number, boolean>();
    for (const sector of s.sectors) {
        const skinned = (sector.flags & scene.SEC_WEIGHTS) !== 0;
        for (const mesh of sector.meshes) {
            const list = colours.get(mesh.material) ?? [];
            list.push(...meshColours(mesh, skinned));
            colours.set(mesh.material, list);
            normals.set(mesh.material, (normals.get(mesh.material) ?? false) || meshHasNormals(mesh, skinned));
        }
    }
    return s.materials.map((m) => {
        const first = m.passes[0];
        const untextured = !first || first.texture === 0;
        const texture = untextured ? undefined : dictionary.get(first.texture);
        const t = texture ? textureStats(texture) : null;
        const c = colourStats(colours.get(m.checksum) ?? []);
        const byTexture = c !== null && (untextured || (t !== null && textureTaken(t)));
        const constant = c !== null && c.range <= CONSTANT_RANGE;
        return {
            file: relative(root, path).replaceAll("\\", "/"),
            material: hex8(m.checksum),
            passes: m.passes.length,
            texture: t,
            colours: c,
            normals: normals.get(m.checksum) ?? false,
            untextured,
            taken: byTexture || constant,
            constant: constant && !byTexture,
        };
    });
}

const f2 = (n: number): string => n.toFixed(2);

export function main(args: string[]): void {
    let game = "";
    let json = "";
    let all = false;
    const overlays: string[] = [];
    for (let i = 0; i < args.length; i++) {
        const a = args[i];
        if (a === "--game") game = args[++i] ?? "";
        else if (a === "--overlay") overlays.push(args[++i] ?? "");
        else if (a === "--json") json = args[++i] ?? "";
        else if (a === "--all") all = true;
        else exitWith(`unknown argument ${a}`);
    }
    if (!game)
        exitWith(
            "usage: node tools/vertex_colour_survey.ts --game <folder> [--overlay <sub-folder> ...] [--json <file>] [--all]",
        );
    const rows: Row[] = [];
    for (const folder of ["Data", ...overlays]) {
        for (const path of walk(join(game, folder))) {
            if (/\.(mdl|skin)\.xbx$/i.test(path)) rows.push(...surveyModel(path, game));
        }
    }
    const known = rows.filter((r) => r.texture && r.colours);
    const taken = rows.filter((r) => r.taken);
    console.log(
        `${rows.length} materials in ${new Set(rows.map((r) => r.file)).size} models; ${known.length} with a texture and vertex colours; taken: ${taken.length} in ${new Set(taken.map((r) => r.file)).size} models`,
    );
    const line = (r: Row): string =>
        `${r.constant ? "CONST" : r.taken ? "TAKEN" : "     "} ${r.file} ${r.material} ${r.texture ? `tex ${r.texture.width}x${r.texture.height} mean ${r.texture.mean.map(f2).join(" ")} spread ${f2(r.texture.spread)}` : "untextured"} | vc n ${r.colours!.vertices} mean ${r.colours!.mean.map(f2).join(" ")} spread ${f2(r.colours!.spread)} chroma ${f2(r.colours!.chroma)} range ${r.colours!.range}${r.normals ? " normals" : ""}`;
    const neutral = (r: Row): boolean => r.colours!.mean.every((m) => Math.abs(m - 1) < 0.5 / 128);
    const constant = taken.filter((r) => r.constant);
    const changed = constant.filter((r) => !neutral(r));
    const unique = (list: Row[]): number =>
        new Set(list.map((r) => `${r.file.replace(/^[^/]*\//, "")} ${r.material}`)).size;
    console.log(
        `of them by their one vertex colour (range <= ${CONSTANT_RANGE}): ${constant.length} in ${new Set(constant.map((r) => r.file)).size} models; ${changed.length} not the neutral 128 (${unique(changed)} unique, in ${new Set(changed.map((r) => r.file)).size} models)`,
    );
    for (const r of all ? known : taken) console.log(line(r));
    // the near misses: textures just past the thresholds
    if (!all) {
        const near = known.filter(
            (r) =>
                !r.taken &&
                ((r.texture!.spread <= 2 * PLAIN_SPREAD && luma(...r.texture!.mean) >= PLAIN_LEAST - 0.15) ||
                    r.texture!.width * r.texture!.height <= 4 * TINY_TEXELS),
        );
        console.log(`near misses (left alone): ${near.length}`);
        for (const r of near) console.log(line(r));
    }
    if (json) writeFileSync(json, `${JSON.stringify(rows, null, 1)}\n`);
}

if (isMain(import.meta.url)) main(process.argv.slice(2));
