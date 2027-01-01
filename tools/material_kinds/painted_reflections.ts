// NOT ORIGINAL - the surfaces whose colour the game paints with a picture of a reflection (an environment-mapped pass:
// src/engine/gfx/rt_scene.h Material::painted_reflection): every level's materials with one, the colour their passes
// compose to with the picture's mean (what the original shows on average, before its vertex light) and with the picture
// taken as black - how much of the surface's colour is in the picture alone. Each mesh is solid or a pane light passes
// (src/engine/gfx/rt_surface_class.h surface_class, paints_reflection): the picture is a solid one's colour; on a pane it
// is only what the pane mirrors.
//
//   node tools/material_kinds/painted_reflections.ts --game <folder> [--levels sj,bo] [--top N] [--json <file>]
import { writeFileSync } from "node:fs";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import * as scene from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain } from "thug2-level-converter-core/lib/cli.ts";
import { gameRoot } from "../qbjs/game_scripts.ts";
import { dictionaries, levelOf } from "./dictionaries.ts";
import { type Rgba, textureRgba } from "./image.ts";

export type Colour = [number, number, number];
const DISPLAY_GAMMA = 2.2; // (src/engine/gfx/rt_display.h)
const PASS_TEXTURE_ALPHA = 0x1000; // (src/render_pc/pc_material.cpp kPassTextureAlpha)
const GRID = 64; // the points a material's passes are composed at, a side (all at the same texture coordinates)

const linear = (display: number): number => Math.max(0, display) ** DISPLAY_GAMMA;
const luma = (c: Colour): number => 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
const per = (f: (channel: 0 | 1 | 2) => number): Colour => [f(0), f(1), f(2)];

// The colour whose light is the picture's mean light (vulkan_formats.cpp level_mean).
export function meanTexel(image: Rgba): [number, number, number, number] {
    const count = image.data.length / 4;
    const sum = [0, 0, 0, 0];
    for (let k = 0; k < image.data.length; k++) {
        const value = image.data[k]! / 255;
        sum[k % 4]! += k % 4 === 3 ? value : linear(value);
    }
    const colour = per((c) => (sum[c]! / count) ** (1 / DISPLAY_GAMMA));
    return [...colour, sum[3]! / count];
}

function leastTexel(image: Rgba | null): number {
    let least = 255;
    for (let k = 3; k < (image?.data.length ?? 0); k += 4) least = Math.min(least, image!.data[k]!);
    return least / 255;
}

export interface PassTexel {
    mode: number;
    colour: Colour; // the pass's colour doubled
    fixedAlpha: number; // 0 - 1
    texel: [number, number, number, number];
}

// A pixel's colour as the game composes a material's passes (src/render_pc/pixel_shaders.cpp generated_pixel_shader), the
// vertex alpha the usual 128.
export function compose(passes: readonly PassTexel[]): Colour {
    let out: Colour = [0, 0, 0];
    let before = 1;
    for (const [index, pass] of passes.entries()) {
        const painted = per((c) => pass.texel[c] * pass.colour[c]);
        const alpha = Math.min(1, pass.texel[3]);
        const toward = (share: number): Colour => per((c) => out[c] + (painted[c] - out[c]) * share);
        const times = (share: number): Colour => per((c) => out[c] * share);
        const plus = (share: number): Colour => per((c) => out[c] + painted[c] * share);
        if (index === 0) out = painted;
        else if (pass.mode === 1) out = plus(alpha);
        else if (pass.mode === 2) out = plus(pass.fixedAlpha);
        else if (pass.mode === 3) out = plus(-alpha);
        else if (pass.mode === 4) out = plus(-pass.fixedAlpha);
        else if (pass.mode === 5) out = toward(alpha);
        else if (pass.mode === 6) out = toward(pass.fixedAlpha);
        else if (pass.mode === 7) out = times(alpha);
        else if (pass.mode === 8) out = times(pass.fixedAlpha);
        else if (pass.mode === 9) out = times(1 + alpha);
        else if (pass.mode === 10) out = times(1 + pass.fixedAlpha);
        else if (pass.mode === 12) out = toward(before);
        else if (pass.mode === 13) out = toward(1 - before);
        out = per((c) => Math.min(1, Math.max(0, out[c])));
        if (pass.mode !== 12 && pass.mode !== 13) before = alpha;
    }
    return out;
}

export interface Row {
    level: string;
    material: string;
    texture: string;
    picture: string;
    pass: number; // the environment-mapped one
    mode: number; // its blend mode (the first pass's: how the material blends)
    pane: boolean; // light passes the meshes it is on
    area: number;
    shown: number; // the mean albedo (luminance, linear) with the picture's mean
    black: number; // ... and with the picture black
}

// Whether light passes a mesh drawn with these passes (rt_surface_class.cpp surface_class; a blended cut-out is solid).
export function isPane(
    first: { transparent: boolean; mode: number; fixedAlpha: number; textureAlpha: boolean },
    leastTexel: number,
    leastVertex: number,
    cutOut: boolean,
): boolean {
    if (!first.transparent) return false;
    if ((first.mode >= 1 && first.mode <= 4) || [7, 8, 9, 10, 15].includes(first.mode)) return true;
    let drawn = 1;
    if (first.mode === 5) drawn = first.textureAlpha ? leastTexel : Math.min(1, 2 * leastVertex * leastTexel);
    else if (first.mode === 6) drawn = first.fixedAlpha;
    return drawn < 1 && !cutOut;
}

const hex = (checksum: number): string => checksum.toString(16).toUpperCase().padStart(8, "0");

// A mesh's least vertex alpha (0 - 1; 1 without vertex colours).
function leastVertexAlpha(mesh: scene.Mesh): number {
    const buffer = mesh.buffers[0]?.[1];
    const at = mesh.offsets[1] ?? 0;
    if (!buffer || at < 12 || at + 4 > mesh.stride) return 1;
    let least = 255;
    for (let i = 0; i < mesh.vertexCount && (i + 1) * mesh.stride <= buffer.length; i++)
        least = Math.min(least, buffer[i * mesh.stride + at + 3]!);
    return least / 255;
}

function meshArea(mesh: scene.Mesh): number {
    const buffer = mesh.buffers[0]?.[1];
    const strip = mesh.strips[0] ?? [];
    if (!buffer || mesh.stride < 12) return 0;
    const at = (index: number): Colour => per((c) => buffer.readFloatLE(index * mesh.stride + 4 * c));
    let area = 0;
    for (let j = 2; j < strip.length; j++) {
        const [ia, ib, ic] = [strip[j - 2]!, strip[j - 1]!, strip[j]!];
        if (ia === ib || ib === ic || ia === ic) continue;
        if (Math.max(ia, ib, ic) * mesh.stride + 12 > buffer.length) continue;
        const [a, b, c] = [at(ia), at(ib), at(ic)];
        const u = per((k) => b[k] - a[k]);
        const v = per((k) => c[k] - a[k]);
        area += Math.hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]) / 2;
    }
    return area;
}

export function audit(root: string, levels?: string[]): Row[] {
    const rows: Row[] = [];
    for (const dictionary of dictionaries(root, levels)) {
        const scn = dictionary.scn();
        if (!scn || dictionary.name.endsWith("_net.tex.xbx")) continue; // (the online variant: the same materials)
        let parsed: scene.Scene;
        const textures = new Map<number, Texture>();
        try {
            parsed = scene.readScene(scn, dictionary.name);
            for (const texture of readTex(dictionary.tex(), dictionary.name).textures)
                textures.set(texture.checksum, texture);
        } catch {
            continue;
        }
        const images = new Map<number, Rgba | null>();
        const image = (checksum: number): Rgba | null => {
            if (!images.has(checksum)) {
                const texture = textures.get(checksum);
                images.set(checksum, texture ? textureRgba(texture) : null);
            }
            return images.get(checksum) ?? null;
        };
        const areas = new Map<number, number>();
        const alphas = new Map<number, number>();
        for (const mesh of parsed.sectors.flatMap((sector) => sector.meshes)) {
            areas.set(mesh.material, (areas.get(mesh.material) ?? 0) + meshArea(mesh));
            alphas.set(mesh.material, Math.min(alphas.get(mesh.material) ?? 1, leastVertexAlpha(mesh)));
        }
        for (const material of parsed.materials) {
            const painted = material.passes.map((p) => (p.flags & scene.PASS_ENVIRONMENT) !== 0 && p.texture !== 0);
            const pass = painted.indexOf(true);
            if (pass < 0) continue;
            const means = material.passes.map((p, i) => {
                const picture = painted[i] ? image(p.texture) : null;
                return picture ? meanTexel(picture) : null;
            });
            const sums = [0, 0];
            for (let point = 0; point < GRID * GRID; point++) {
                const u = ((point % GRID) + 0.5) / GRID;
                const v = (Math.floor(point / GRID) + 0.5) / GRID;
                const passes = (black: boolean): PassTexel[] =>
                    material.passes.map((p, i) => {
                        const mean = means[i];
                        let texel: PassTexel["texel"] = [1, 1, 1, 1];
                        const picture = image(p.texture);
                        if (mean) texel = black ? [0, 0, 0, mean[3]] : mean;
                        else if (picture) {
                            const at =
                                (Math.floor(v * picture.height) * picture.width + Math.floor(u * picture.width)) * 4;
                            const byte = (c: number): number => picture.data[at + c]! / 255;
                            texel = [byte(0), byte(1), byte(2), byte(3)];
                        }
                        return {
                            mode: p.blendMode & 0xff,
                            colour: per((c) => 2 * p.color[c]!),
                            fixedAlpha: Math.min(1, p.fixedAlpha / 128),
                            texel,
                        };
                    });
                for (const [i, black] of [false, true].entries()) {
                    const colour = compose(passes(black));
                    sums[i]! += luma(per((c) => linear(colour[c]))) / (GRID * GRID);
                }
            }
            const first = material.passes[0]!;
            rows.push({
                level: levelOf(dictionary.name),
                material: hex(material.checksum),
                texture: hex(first.texture),
                picture: hex(material.passes[pass]!.texture),
                pass,
                mode: material.passes[pass]!.blendMode & 0xff,
                pane: isPane(
                    {
                        transparent: (first.flags & scene.PASS_TRANSPARENT) !== 0,
                        mode: first.blendMode & 0xff,
                        fixedAlpha: first.fixedAlpha / 128,
                        textureAlpha: (first.flags & PASS_TEXTURE_ALPHA) !== 0,
                    },
                    leastTexel(image(first.texture)),
                    alphas.get(material.checksum) ?? 1,
                    material.alphaCutoff > 1,
                ),
                area: areas.get(material.checksum) ?? 0,
                shown: sums[0]!,
                black: sums[1]!,
            });
        }
    }
    return rows;
}

function argValue(args: string[], name: string): string | undefined {
    const at = args.indexOf(name);
    return at >= 0 ? args[at + 1] : undefined;
}

export function main(args: string[]): void {
    const game = argValue(args, "--game");
    if (!game) exitWith("usage: painted_reflections.ts --game <folder> [--levels sj,bo] [--top N] [--json <file>]");
    const rows = audit(gameRoot(game), argValue(args, "--levels")?.split(",").filter(Boolean));
    const darker = (part: readonly Row[], share: number): number =>
        part.filter((r) => r.black < share * r.shown).length;
    const line = (name: string, part: readonly Row[]): void =>
        console.log(
            `${name.padEnd(34)} ${String(part.length).padStart(5)}  under half ${String(darker(part, 0.5)).padStart(4)}` +
                `  under a tenth ${String(darker(part, 0.1)).padStart(4)}`,
        );
    line(`all (${new Set(rows.map((r) => r.level)).size} levels)`, rows);
    const solid = rows.filter((r) => !r.pane);
    line("solid: the picture its colour", solid);
    line(
        "panes: the picture what they mirror",
        rows.filter((r) => r.pane),
    );
    const groups = Map.groupBy(
        rows,
        (r) => `${r.pass === 0 ? "first pass" : `later pass, mode ${r.mode}`}, ${r.pane ? "pane" : "solid"}`,
    );
    for (const [name, part] of [...groups].sort((a, b) => b[1].length - a[1].length)) line(`  ${name}`, part);
    console.log(
        "how dark each level's solid ones are with the picture black: under half / all, the median of black over shown",
    );
    for (const [level, part] of [...Map.groupBy(solid, (r) => r.level)].sort((a, b) => a[0].localeCompare(b[0]))) {
        const ratios = part.map((r) => (r.shown > 0 ? r.black / r.shown : 1)).sort((a, b) => a - b);
        console.log(
            `  ${level.padEnd(24)} ${darker(part, 0.5)} / ${part.length}  ${ratios[ratios.length >> 1]!.toFixed(2)}`,
        );
    }
    const dark = solid.filter((r) => r.black < 0.5 * r.shown).sort((a, b) => b.area - a.area);
    for (const r of dark.slice(0, Number(argValue(args, "--top") ?? "0"))) {
        console.log(
            `  ${r.level} ${r.material} texture ${r.texture} picture ${r.picture} pass ${r.pass} mode ${r.mode}` +
                `  ${r.black.toFixed(3)} for ${r.shown.toFixed(3)}  area ${r.area.toFixed(0)}`,
        );
    }
    const json = argValue(args, "--json");
    if (json) writeFileSync(json, JSON.stringify(rows, null, 1));
}

if (isMain(import.meta.url)) main(process.argv.slice(2));
