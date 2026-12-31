// NOT ORIGINAL - what each of the player's own textures shows - its material kind (kinds.ts: asphalt, brick, wood,
// skin...) - for the Vulkan renderer's per-pixel lighting ([Graphics] rt_pbr; docs/design/vulkan.md "Per-pixel lighting
// and material kinds"): the renderer lights a surface with its kind's roughness and F0, one value for the whole
// material. For each level texture dictionary (Data\levels\<x>\<x>.tex.xbx, the skies left out) a file beside it - the
// dictionary's name + ".kinds" (src/formats/material_kind_format.h) - holds an entry per texture that shows a surface:
// its class from how the level's materials use it and its pixels (classes.ts: text, decals, UI, overlays and atlases
// left out), then the terrain of the collision faces drawn with it, where that says more (texture_terrain.ts, kinds.ts
// decideKind), and its mean albedo. No texel is made or changed. The game matches an entry to its texture by checksum and
// the texture's content hash, so a texture changed later (a mod's) keeps no stale kind - make them again after replacing
// textures.
//
//   node tools/material_kinds/material_kinds.ts make --game <folder> [--levels bo,au,foun]
//        [--models | --models-only] [--out <folder>] [--report <file.tsv>]
//   node tools/material_kinds/material_kinds.ts remove --game <folder>      every .kinds file made removed
//
// --levels: only those levels' files (a texture's terrain is still gathered over every level that draws it). --models:
// the character models' dictionaries too (characters.ts: the skaters', CAS parts', peds', cutscenes'), told apart as skin
// / cloth / denim / leather / rubber / hair, their entries flagged as a model's; --models-only: those alone. --out: the
// files under that folder (the game's layout), not beside the dictionaries - the game folder only read. --report: a line
// per level texture (the level, checksum, class, kind, evidence, terrain areas). unpack_game.ts --material-kinds runs
// `make` and records the files for --restore. The files are side files beside the dictionaries (the originals are never
// written).
import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, relative } from "node:path";
import { readTex, type Texture } from "thug2-level-converter-core/level_port/tex.ts";
import * as scene from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain } from "thug2-level-converter-core/lib/cli.ts";
import { gameRoot } from "../qbjs/game_scripts.ts";
import { classifyCharacter, hintOf, modelDictionaries, skinShare, strandsAlongU } from "./characters.ts";
import { type ClassName, classify, type Usage } from "./classes.ts";
import { type Dictionary, dataOverlays, dictionaries, levelOf, walk } from "./dictionaries.ts";
import { meanAlbedo, statsOf, textureRgba } from "./image.ts";
import { type Decision, decideKind, type KindName, kindOfClass, type TerrainEvidence } from "./kinds.ts";
import {
    contentHash,
    FLAG_MODEL,
    FLAG_STRANDS_U,
    type KindEntry,
    readKinds,
    SUFFIX,
    writeKinds,
} from "./kinds_file.ts";
import { mergeTerrain, noTerrain, textureTerrains } from "./texture_terrain.ts";

export interface MakeOptions {
    levels?: string[] | undefined; // lower-case level folder names (all when absent)
    out?: string | undefined; // the files written under this folder (the game's layout) instead of beside the dictionaries
    log?: (line: string) => void;
    models?: "no" | "also" | "only"; // the character models' dictionaries (characters.ts)
}

export interface MakeResult {
    made: string[]; // the .kinds files, relative to the game's root
    entries: number;
    skipped: Map<string, number>; // why, how many
    kinds: Map<KindName, number>;
    report: string[]; // --report's lines
}

// How the dictionary's level uses each texture (its scene: <x>.scn.xbx for <x>.tex.xbx).
export function usageOf(scn: Buffer | null): Map<number, Usage> {
    const usage = new Map<number, Usage>();
    if (!scn) return usage;
    let parsed: scene.Scene;
    try {
        parsed = scene.readScene(scn, "scene");
    } catch {
        return usage;
    }
    const of = (checksum: number): Usage => {
        let u = usage.get(checksum);
        if (!u) {
            u = { base: false, overlay: false, environment: false, shiny: false, decal: false, transparent: false };
            usage.set(checksum, u);
        }
        return u;
    };
    for (const material of parsed.materials) {
        const shiny = material.passes.some((pass) => (pass.flags & scene.PASS_ENVIRONMENT) !== 0);
        material.passes.forEach((pass, index) => {
            if (!pass.texture) return;
            const u = of(pass.texture);
            if ((pass.flags & scene.PASS_ENVIRONMENT) !== 0) u.environment = true;
            else if (index === 0) u.base = true;
            else u.overlay = true;
            if (index === 0 && shiny) u.shiny = true;
            if ((pass.flags & scene.PASS_DECAL) !== 0) u.decal = true;
            if ((pass.flags & scene.PASS_TRANSPARENT) !== 0) u.transparent = true;
        });
    }
    return usage;
}

const PLAIN_USE: Usage = {
    base: true,
    overlay: false,
    environment: false,
    shiny: false,
    decal: false,
    transparent: false,
};

// A dictionary's texture that shows a surface.
interface Surface {
    checksum: number;
    contentHash: bigint;
    className: ClassName;
    meanAlbedo: number;
    flags: number;
}

// A dictionary's surfaces (a checksum's first texture); the others counted in `skip`.
function surfacesOf(
    name: string,
    textures: readonly Texture[],
    usage: ReadonlyMap<number, Usage>,
    model: boolean,
    skip: (why: string) => void,
): Surface[] {
    const out = new Map<number, Surface>();
    const hint = model ? hintOf(name) : "none";
    for (const texture of textures) {
        if (out.has(texture.checksum)) continue;
        const image = textureRgba(texture);
        if (!image) {
            skip("a format not read");
            continue;
        }
        const used = usage.get(texture.checksum) ?? PLAIN_USE;
        const verdict = model
            ? classifyCharacter(statsOf(image), used, hint, skinShare(image))
            : classify(statsOf(image), used);
        if (verdict.skip) {
            skip(verdict.skip);
            continue;
        }
        const strands = model && verdict.name === "hair" && strandsAlongU(image) ? FLAG_STRANDS_U : 0;
        out.set(texture.checksum, {
            checksum: texture.checksum,
            contentHash: contentHash(texture.levels[0]!),
            className: verdict.name,
            meanAlbedo: meanAlbedo(image),
            flags: model ? FLAG_MODEL | strands : 0,
        });
    }
    return [...out.values()];
}

// A texture as it stands in any dictionary: its class (the first level's that uses it) and the terrains under it in every
// level that draws it - so it has one kind everywhere.
interface Gathered {
    className: ClassName;
    level: string;
    terrain: TerrainEvidence;
}
const keyOf = (surface: Surface): string => `${surface.checksum}:${surface.contentHash}`;

export function make(game: string, options: MakeOptions): MakeResult {
    const root = gameRoot(game);
    const log = options.log ?? (() => {});
    const result: MakeResult = { made: [], entries: 0, skipped: new Map(), kinds: new Map(), report: [] };
    const models = options.models ?? "no";
    const wanted = options.levels?.map((l) => l.toLowerCase());
    const read = (dictionary: Dictionary, model: boolean): Surface[] => {
        const counted = model || !wanted || wanted.includes(levelOf(dictionary.name));
        const skip = (why: string) => {
            if (counted) result.skipped.set(why, (result.skipped.get(why) ?? 0) + 1);
        };
        try {
            const textures = readTex(dictionary.tex(), dictionary.name).textures;
            return surfacesOf(dictionary.name, textures, usageOf(dictionary.scn()), model, skip);
        } catch (error) {
            log(`${dictionary.name}: not read (${(error as Error).message})`);
            return [];
        }
    };
    const write = (dictionary: Dictionary, surfaces: Surface[], kindOf: (surface: Surface) => KindName): void => {
        if (!surfaces.length) return;
        const entries: KindEntry[] = surfaces.map((surface) => ({
            checksum: surface.checksum,
            contentHash: surface.contentHash,
            kind: kindOf(surface),
            flags: surface.flags,
            meanAlbedo: surface.meanAlbedo,
        }));
        for (const { kind } of entries) result.kinds.set(kind, (result.kinds.get(kind) ?? 0) + 1);
        const out = join(options.out ?? root, dictionary.folder, `${dictionary.name}${SUFFIX}`);
        mkdirSync(dirname(out), { recursive: true });
        writeFileSync(out, writeKinds(entries));
        result.made.push(options.out ? out : relative(root, out));
        result.entries += entries.length;
        log(`${dictionary.name}: ${entries.length} textures' kinds`);
    };

    if (models !== "only") {
        const levels = dictionaries(root).map((dictionary) => ({ dictionary, surfaces: read(dictionary, false) }));
        const gathered = new Map<string, Gathered>();
        for (const { dictionary, surfaces } of levels) {
            const scn = dictionary.scn();
            let terrains = new Map<number, TerrainEvidence>();
            if (scn) {
                try {
                    terrains = textureTerrains(scn, dictionary.col(), dictionary.name);
                } catch (error) {
                    log(`${dictionary.name}: scene or collision not read (${(error as Error).message})`);
                }
            }
            for (const surface of surfaces) {
                let known = gathered.get(keyOf(surface));
                if (!known) {
                    known = { className: surface.className, level: levelOf(dictionary.name), terrain: noTerrain() };
                    gathered.set(keyOf(surface), known);
                }
                const terrain = terrains.get(surface.checksum);
                if (terrain) mergeTerrain(known.terrain, terrain);
            }
        }
        const decisions = new Map<string, Decision>();
        result.report.push("level\tchecksum\tclass\tkind\tevidence\tterrain");
        for (const [key, { className, level, terrain }] of gathered) {
            const decision = decideKind(className, terrain.total > 0 ? terrain : undefined);
            decisions.set(key, decision);
            const areas = [...terrain.areas].sort((a, b) => b[1] - a[1]).map(([n, a]) => `${n}:${Math.round(a)}`);
            if (terrain.unmatched > 0) areas.push(`unmatched:${Math.round(terrain.unmatched)}`);
            const checksum = Number(key.split(":")[0]).toString(16).padStart(8, "0");
            result.report.push(
                [level, checksum, className, decision.kind, decision.evidence, areas.join(" ")].join("\t"),
            );
        }
        for (const { dictionary, surfaces } of levels) {
            if (wanted && !wanted.includes(levelOf(dictionary.name))) continue;
            write(dictionary, surfaces, (surface) => decisions.get(keyOf(surface))!.kind);
        }
    }
    if (models !== "no") {
        for (const dictionary of modelDictionaries(root, dataOverlays(root))) {
            write(dictionary, read(dictionary, true), (surface) => kindOfClass(surface.className));
        }
    }
    return result;
}

// Every material-kinds file under Data\levels, Data\models and the overlays' removed (only files that are ours: the magic
// checked). Returns how many.
export function remove(game: string): number {
    const root = gameRoot(game);
    let removed = 0;
    const folders = ["Data", ...dataOverlays(root)].flatMap((o) => [join(root, o, "levels"), join(root, o, "models")]);
    for (const path of folders.flatMap(walk)) {
        if (!path.toLowerCase().endsWith(`.tex.xbx${SUFFIX}`)) continue;
        try {
            readKinds(readFileSync(path));
        } catch {
            continue;
        }
        rmSync(path, { force: true });
        removed++;
    }
    return removed;
}

function argValue(args: string[], name: string): string | undefined {
    const at = args.indexOf(name);
    return at >= 0 ? args[at + 1] : undefined;
}

export function main(args: string[]): void {
    const [command] = args;
    const game = argValue(args, "--game");
    if (!game || (command !== "make" && command !== "remove")) {
        exitWith(
            "Usage: node tools/material_kinds/material_kinds.ts make --game <folder> [--levels a,b] " +
                "[--models | --models-only] [--out <folder>] [--report <file.tsv>]\n" +
                "       node tools/material_kinds/material_kinds.ts remove --game <folder>",
        );
    }
    if (command === "remove") {
        console.log(`removed ${remove(game)} material-kinds files`);
        return;
    }
    const result = make(game, {
        levels: argValue(args, "--levels")?.split(",").filter(Boolean),
        out: argValue(args, "--out"),
        log: (line) => console.log(line),
        models: args.includes("--models-only") ? "only" : args.includes("--models") ? "also" : "no",
    });
    const report = argValue(args, "--report");
    if (report) writeFileSync(report, `${result.report.join("\n")}\n`);
    console.log(`${result.entries} textures' kinds in ${result.made.length} files`);
    console.log(`kinds: ${[...result.kinds].map(([k, v]) => `${k} ${v}`).join(", ")}`);
    console.log(`left out: ${[...result.skipped].map(([k, v]) => `${k} ${v}`).join(", ") || "none"}`);
}

if (isMain(import.meta.url)) main(process.argv.slice(2));
