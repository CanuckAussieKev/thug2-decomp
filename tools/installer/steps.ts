// NOT ORIGINAL - the install's steps: each has its inputs (what it reads from the choices), the bytes it writes, a
// `done` test of its outputs and an idempotent `run` that calls the existing tools (as child processes with this Node,
// from the tools root) - nothing they do is done again here. The plan is the list in order; a step's key is the hash of
// its inputs and its dependencies' keys, so changing a choice re-runs the steps that read it and those after them.

import * as fs from "node:fs";
import * as path from "node:path";
import { compareToManifest, type FileEntry, kind, knownExe, skipped } from "../game/install_manifest.ts";
import {
    buildManifest,
    copyFileAtomic,
    diffManifests,
    folderBytes,
    type Manifest,
    readJson,
    sha256Text,
    totalBytes,
    walkTree,
    writeJsonAtomic,
} from "./files.ts";
import { applyIni, iniHasAll, wantedIni } from "./ini.ts";
import { listPayload, PAYLOAD_FOLDERS } from "./payload.ts";
import type { Choices, Ctx, PlannedStep, PortChoice, PortGame, Step } from "./types.ts";

// The converters (run.ts's names) and the option naming each game's folder; compat: it has --compat / --no-thugpro-new.
// (tools/pipeline/editor_import/import_levels.ts's GAMES - steps.test.ts compares the two.)
export const PORT_TOOLS: Readonly<
    Record<PortGame, { tool: string; option: string; staging: string; compat: boolean }>
> = {
    thps2: { tool: "thps2_levels/thps2_levels.ts", option: "--thps2", staging: "thug2-decomp-thps2", compat: false },
    thps3: { tool: "thps3_levels/thps3_levels.ts", option: "--thps3", staging: "thug2-decomp-thps3", compat: true },
    thps4: { tool: "thps4_levels/thps4_levels.ts", option: "--thps4", staging: "thug2-decomp-thps4", compat: true },
    thug1: { tool: "thug1_levels/thug1_levels.ts", option: "--thug1", staging: "thug2-decomp-thug1", compat: true },
    thaw: { tool: "thaw_levels/thaw_levels.ts", option: "--thaw", staging: "thug2-decomp-thaw", compat: true },
    thp8: { tool: "thp8_levels/thp8_levels.ts", option: "--thp8", staging: "thug2-decomp-thp8", compat: false },
    thpg: { tool: "thpg_levels/thpg_levels.ts", option: "--thpg", staging: "thug2-decomp-thpg", compat: false },
};

// The games make_menu_level reads loading pictures from (its --thps2 ... --thp8).
const LOADING_ART: readonly PortGame[] = ["thps2", "thps3", "thps4", "thug1", "thaw", "thp8"];

// Bytes written, per level or per step - measured on the real run (README "Disk estimates"); a margin is added on top.
export const ESTIMATE = {
    perLevel: { thps2: 20e6, thps3: 20e6, thps4: 25e6, thug1: 30e6, thaw: 40e6, thp8: 40e6, thpg: 40e6 } as Record<
        PortGame,
        number
    >,
    overlay: 120e6,
    overlayHd: 1.5e9,
    upscaler: 120e6, // Real-ESRGAN's release, unpacked, in the tools root (a guess: not measured)
    thawBmx: 40e6,
    surfaceMaps: 400e6,
    buildingRelief: 20e6,
    detailMaterials: 300e6,
    unpackFactor: 1.3, // of the Data\pre archives' size
    margin: 1e9,
};

// The pinned Real-ESRGAN release tools/pipeline/hd_textures/fetch.ts unpacks into <tools root>\out\hd_textures (a test
// compares both names with the converters' core). The tools root is the install's own tools folder: nothing of it is
// written into the game folder.
export const UPSCALER_RELEASE = "realesrgan-ncnn-vulkan-20220424";
const upscalerExe = (ctx: Ctx): string =>
    ctx.tool("out", "hd_textures", UPSCALER_RELEASE, "realesrgan-ncnn-vulkan.exe");

const SOURCE_MANIFEST = "source-manifest.json";
const COPY_LOG = "copied.jsonl";
const COPY_DONE = "copy-complete.json";

const exists = (p: string): boolean => fs.existsSync(p);

// A file whose name ends so, anywhere under a folder.
function anyFile(folder: string, ending: string): boolean {
    if (!exists(folder)) return false;
    return walkTree(folder).files.some((f) => f.toLowerCase().endsWith(ending));
}

export interface Facts {
    sourceBytes: number; // the source folder's files
    archiveBytes: number; // its Data\pre archives
    sourceRel: string; // the game folder's path inside the source ("" or "Game")
}

export const sourceManifestFile = (ctx: Ctx): string => path.join(ctx.stateDir, SOURCE_MANIFEST);
const loadSourceManifest = (ctx: Ctx): Manifest | null => readJson<Manifest>(sourceManifestFile(ctx));

function progressEvery(ctx: Ctx, step: string): (done: number, total: number, message: string) => void {
    let last = 0;
    return (done, total, message) => {
        const now = Date.now();
        if (done !== total && now - last < 250) return;
        last = now;
        ctx.emit({ step, status: "progress", done, total, message });
    };
}

function checkSource(c: Choices): Step {
    return {
        id: "check-source",
        title: "Check the THUG2 install and note its files",
        network: false,
        deps: [],
        inputs: { source: path.resolve(c.source), manifest: c.manifest, strict: c.strictSource },
        estimate: 5e6,
        done: (ctx) => exists(sourceManifestFile(ctx)),
        async run(ctx) {
            const progress = progressEvery(ctx, "check-source");
            const previous = loadSourceManifest(ctx) ?? undefined;
            const manifest = buildManifest(ctx.choices.source, {
                previous,
                onFile: (n, total, rel) => progress(n, total, rel),
            });
            const warn = (message: string): void =>
                ctx.emit({ step: "check-source", status: "warn", done: null, total: null, message });
            if (ctx.choices.manifest) compareSource(ctx, manifest, warn);
            else warn("no manifest given (--manifest): the install is not compared with a vanilla one");
            // (written last: a failed check is made again, not taken for done)
            writeJsonAtomic(sourceManifestFile(ctx), manifest);
        },
    };
}

// What the game needs from the player's install, by the vanilla manifest's evidence: the game's data files (kind "game"
// under Data\ - the archives, levels, movies, fonts, sounds) and an executable marking the folder. PartyMod's SDL2.dll and
// gamecontrollerdb.txt (ours ships its own SDL3 and controller db), binkw32.dll (Bink is gone; FFmpeg plays the movies)
// and anything outside Data\ are not needed; neither are the demo movies (not in the manifest at all).
export const needed = (rel: string, f: FileEntry): boolean => f.kind === "game" && /^data\//i.test(rel);

// Missing needed files are an error; changed files an error with --strict-source; the rest are warnings.
function compareSource(ctx: Ctx, manifest: Manifest, warn: (message: string) => void): void {
    const reference = readJson<{ manifest: Record<string, FileEntry> }>(ctx.choices.manifest!)?.manifest;
    if (!reference) throw new Error(`${ctx.choices.manifest}: not an install manifest`);
    // (paths inside the game folder; what we or the player made - saves, faces, thug2-decomp-* - left out as the check does)
    const prefix = path.relative(ctx.choices.source, ctx.sourceRoot).split(path.sep).join("/");
    const scanned = new Map<string, FileEntry>();
    for (const [rel, f] of Object.entries(manifest.files)) {
        const inside = prefix ? (rel.startsWith(`${prefix}/`) ? rel.slice(prefix.length + 1) : null) : rel;
        if (inside === null || skipped(inside.split("/")[0]!)) continue;
        scanned.set(inside, { size: f.size, sha256: f.sha256, kind: kind(inside) });
    }
    const diff = compareToManifest(reference, scanned);
    for (const [name, f] of diff.exes) {
        const known = knownExe(f.sha256);
        if (!known?.[0]) warn(`${name}: ${known ? known[1] : "an executable this project does not know"}`);
    }
    const missingNeeded = diff.missing.filter((p) => needed(p, reference[p]!));
    const missingOther = diff.missing.filter((p) => !missingNeeded.includes(p));
    const text = `${diff.same} game files identical; ${diff.changed.length} changed, ${missingNeeded.length} needed and ${missingOther.length} other files missing, ${diff.extra.length} extra (mods?)`;
    const errors: string[] = [];
    if (diff.exes.size === 0) errors.push("no THUG2 executable in the install");
    errors.push(...missingNeeded.map((p) => `missing: ${p}`));
    if (ctx.choices.strictSource) errors.push(...diff.changed.map((p) => `changed: ${p}`));
    if (errors.length)
        throw new Error(
            `the install is missing files the game needs${ctx.choices.strictSource ? " or is not a vanilla one" : ""}: ${text}\n${errors.slice(0, 20).join("\n")}`,
        );
    warn(text);
    const notes = [
        ...diff.changed.map((p) => `changed: ${p}`),
        ...missingOther.map((p) => `missing (not needed): ${p}`),
        ...diff.extra.map((e) => `extra: ${e}`),
    ];
    for (const p of notes.slice(0, 10)) warn(p);
}

function copyStep(c: Choices, facts: Facts): Step {
    return {
        id: "copy",
        title: "Copy the install to the new folder",
        network: false,
        deps: ["check-source"],
        inputs: { source: path.resolve(c.source) },
        estimate: facts.sourceBytes,
        done(ctx) {
            const marker = readJson<{ files: number }>(path.join(ctx.stateDir, COPY_DONE));
            const m = loadSourceManifest(ctx);
            return !!marker && !!m && marker.files === Object.keys(m.files).length;
        },
        async run(ctx) {
            const m = loadSourceManifest(ctx);
            if (!m) throw new Error("copy: the source's file list is missing (check-source did not finish)");
            const dest = ctx.choices.dest;
            fs.rmSync(path.join(ctx.stateDir, COPY_DONE), { force: true });
            const logFile = path.join(ctx.stateDir, COPY_LOG);
            const finished = new Set(
                exists(logFile)
                    ? fs
                          .readFileSync(logFile, "utf-8")
                          .split("\n")
                          .filter((l) => l)
                    : [],
            );
            for (const d of m.dirs) fs.mkdirSync(path.join(dest, ...d.split("/")), { recursive: true });
            const total = totalBytes(m);
            const progress = progressEvery(ctx, "copy");
            let bytes = 0;
            const log = fs.openSync(logFile, "a");
            try {
                for (const [rel, f] of Object.entries(m.files)) {
                    const to = path.join(dest, ...rel.split("/"));
                    const ok = finished.has(rel) && exists(to) && fs.statSync(to).size === f.size;
                    if (ok) fs.rmSync(`${to}.part`, { force: true });
                    else {
                        copyFileAtomic(path.join(ctx.choices.source, ...rel.split("/")), to);
                        if (fs.statSync(to).size !== f.size)
                            throw new Error(`copy: ${rel} has another size after copying`);
                        fs.writeSync(log, `${rel}\n`);
                    }
                    bytes += f.size;
                    progress(bytes, total, rel);
                }
            } finally {
                fs.closeSync(log);
            }
            writeJsonAtomic(path.join(ctx.stateDir, COPY_DONE), { files: Object.keys(m.files).length, bytes });
        },
    };
}

function deployStep(c: Choices): Step {
    const files = c.payload ? listPayload(c.payload, c.withPdb) : [];
    return {
        id: "deploy",
        title: "Install the game build",
        network: false,
        deps: ["copy"],
        inputs: { files },
        estimate: files.reduce((n, f) => n + f.size, 0),
        done: (ctx) =>
            files.every((f) => {
                const p = path.join(ctx.root, ...f.rel.split("/"));
                return exists(p) && fs.statSync(p).size === f.size;
            }),
        async run(ctx) {
            const payload = ctx.choices.payload!;
            for (const folder of PAYLOAD_FOLDERS)
                fs.rmSync(path.join(ctx.root, folder), { recursive: true, force: true });
            const total = files.reduce((n, f) => n + f.size, 0);
            const progress = progressEvery(ctx, "deploy");
            let bytes = 0;
            for (const f of files) {
                copyFileAtomic(path.join(payload, ...f.rel.split("/")), path.join(ctx.root, ...f.rel.split("/")));
                bytes += f.size;
                progress(bytes, total, f.rel);
            }
        },
    };
}

function portStep(c: Choices, port: PortChoice, levelCount: number): Step {
    const info = PORT_TOOLS[port.game];
    const levelIds = port.levels.map((l) => l.toLowerCase());
    return {
        id: `ports-${port.game}`,
        title: `Convert ${port.game.toUpperCase()}'s levels`,
        network: false,
        deps: ["copy"],
        inputs: {
            game: port.game,
            folder: path.resolve(port.folder),
            levels: levelIds,
            compat: info.compat ? c.compat : null,
        },
        estimate: ESTIMATE.perLevel[port.game] * levelCount,
        done(ctx) {
            const manifest = readJson<{ levels?: { folder?: string; level?: string }[] }>(
                path.join(ctx.root, info.staging, "levels.json"),
            );
            if (!manifest?.levels) return false;
            const have = new Set(
                manifest.levels
                    .flatMap((l) => [l.folder, l.level])
                    .filter((n): n is string => !!n)
                    .map((n) => n.toLowerCase()),
            );
            return levelIds.length ? levelIds.every((l) => have.has(l)) : manifest.levels.length > 0;
        },
        async run(ctx) {
            const args = [info.tool, "convert", ...port.levels, info.option, port.folder, "--thug2", ctx.root];
            // (THUGPRO's own new content is the THUGPRO round's: a port here is made from the player's game alone)
            if (info.compat) args.push("--compat", c.compat, "--no-thugpro-new");
            await ctx.node(`ports-${port.game}`, ctx.tool("tools", "pipeline", "run.ts"), args, nsEnv(ctx));
        },
    };
}

const nsEnv = (ctx: Ctx): Record<string, string> => (ctx.choices.ns ? { NEVERSCRIPT: ctx.choices.ns } : {});

function thawBmxStep(c: Choices, thaw: PortChoice): Step {
    return {
        id: "thaw-bmx",
        title: "Convert THAW's BMX",
        network: false,
        deps: ["copy"],
        inputs: { folder: path.resolve(thaw.folder) },
        estimate: ESTIMATE.thawBmx,
        done: (ctx) => exists(path.join(ctx.root, "thug2-decomp-thaw-bmx", "thaw_bmx.json")),
        async run(ctx) {
            const args = ["convert", "--thug2", ctx.root, "--thaw", thaw.folder];
            if (c.ns) args.push("--ns", c.ns);
            await ctx.node("thaw-bmx", ctx.tool("tools", "pipeline", "thaw_bmx", "convert.ts"), args, nsEnv(ctx));
        },
    };
}

function upscalerStep(): Step {
    return {
        id: "ui-upscaler",
        title: "Fetch the menu art upscaler (Real-ESRGAN, once)",
        network: true,
        deps: [],
        inputs: { release: UPSCALER_RELEASE },
        estimate: ESTIMATE.upscaler,
        done: (ctx) => exists(upscalerExe(ctx)),
        run: (ctx) =>
            ctx.node("ui-upscaler", ctx.tool("tools", "pipeline", "hd_textures", "fetch.ts"), []).then(() => undefined),
    };
}

function overlayStep(c: Choices, deps: string[]): Step {
    return {
        id: "overlay",
        title: "Make the data overlay (menus, level select, ported levels, Anteara Mod)",
        network: false,
        deps: ["copy", ...deps],
        inputs: {
            hdUi: c.uiUpscale ? 4 : 0,
            art: c.ports.filter((p) => LOADING_ART.includes(p.game)).map((p) => [p.game, path.resolve(p.folder)]),
        },
        estimate: c.uiUpscale ? ESTIMATE.overlayHd : ESTIMATE.overlay,
        done: (ctx) => {
            const overlay = path.join(ctx.root, "thug2-decomp-data");
            return (
                exists(path.join(overlay, "made-by-make_menu_level.txt")) &&
                exists(path.join(overlay, "anteara")) &&
                exists(path.join(overlay, "hd_ui")) === c.uiUpscale
            );
        },
        async run(ctx) {
            // (make_menu_level adds Anteara Mod only when its repository is beside the pipeline: it is always wanted here)
            if (!exists(ctx.tool("tools", "anteara", "anteara.ts")))
                throw new Error(`Anteara Mod is missing from the tools root (${ctx.tool("tools", "anteara")})`);
            const args = ["--game", ctx.root, "--hd-ui", c.uiUpscale ? "4" : "0"];
            if (c.ns) args.push("--ns", c.ns);
            for (const p of c.ports) if (LOADING_ART.includes(p.game)) args.push(`--${p.game}`, p.folder);
            await ctx.node(
                "overlay",
                ctx.tool("tools", "pipeline", "menu_level", "make_menu_level.ts"),
                args,
                nsEnv(ctx),
            );
        },
    };
}

function unpackStep(facts: Facts): Step {
    return {
        id: "unpack",
        title: "Unpack the scripts (TypeScript, loose files)",
        network: false,
        deps: ["overlay"],
        inputs: { unpack: true },
        estimate: facts.archiveBytes * ESTIMATE.unpackFactor,
        done: (ctx) => exists(path.join(ctx.root, "thug2-decomp-backup", "unpacked.json")),
        async run(ctx) {
            const args = ["--game", ctx.root];
            // (made again when an earlier unpack is there: the overlay or a converter changed since)
            if (exists(path.join(ctx.root, "thug2-decomp-backup", "unpacked.json"))) args.push("--refresh");
            await ctx.node("unpack", ctx.tool("tools", "qbjs", "unpack_game.ts"), args, nsEnv(ctx));
        },
    };
}

function mapLevelArgs(c: Choices): string[] {
    return c.mapLevels.length ? ["--levels", c.mapLevels.join(",")] : [];
}

function surfaceSteps(c: Choices, after: string): Step[] {
    const out: Step[] = [];
    const levels = c.mapLevels.map((l) => l.toLowerCase());
    if (c.surfaceMaps) {
        out.push({
            id: "surface-maps",
            title: "Make the surface maps",
            network: false,
            deps: [after],
            inputs: { generator: "classical", levels },
            estimate: ESTIMATE.surfaceMaps,
            done: (ctx) => anyFile(path.join(ctx.root, "Data", "levels"), ".pbr"),
            run: (ctx) =>
                ctx
                    .node(
                        "surface-maps",
                        ctx.tool("tools", "pbr_maps", "pbr_maps.ts"),
                        ["make", "--game", ctx.root, "--generator", "classical", ...mapLevelArgs(c)],
                        nsEnv(ctx),
                    )
                    .then(() => undefined),
        });
    }
    if (c.buildingRelief) {
        out.push({
            id: "building-relief",
            title: "Find the buildings' facades",
            network: false,
            deps: [after],
            inputs: { levels },
            estimate: ESTIMATE.buildingRelief,
            done: (ctx) => anyFile(path.join(ctx.root, "Data", "levels"), ".relief"),
            run: (ctx) =>
                ctx
                    .node(
                        "building-relief",
                        ctx.tool("tools", "pbr_maps", "building_relief.ts"),
                        ["make", "--game", ctx.root, "--set", "none", ...mapLevelArgs(c)],
                        nsEnv(ctx),
                    )
                    .then(() => undefined),
        });
    }
    if (c.detailMaterials) {
        const cache = c.detailCache ? path.resolve(c.detailCache) : null;
        out.push({
            id: "detail-fetch",
            title: "Fetch the detail materials' scans",
            network: true,
            deps: [],
            inputs: { cache },
            estimate: 0,
            done: (ctx) => detailCacheComplete(ctx, cache),
            run: (ctx) =>
                ctx
                    .node(
                        "detail-fetch",
                        ctx.tool("tools", "detail_materials", "detail_materials.ts"),
                        ["fetch", ...(cache ? ["--cache", cache] : [])],
                        nsEnv(ctx),
                    )
                    .then(() => undefined),
        });
        out.push({
            id: "detail-pack",
            title: "Pack the detail materials",
            network: false,
            deps: [after, "detail-fetch"],
            inputs: { levels, cache },
            estimate: ESTIMATE.detailMaterials,
            done: (ctx) => exists(path.join(ctx.root, "thug2-decomp-materials.t2dm")),
            run: (ctx) =>
                ctx
                    .node(
                        "detail-pack",
                        ctx.tool("tools", "detail_materials", "detail_materials.ts"),
                        ["pack", "--game", ctx.root, ...(cache ? ["--cache", cache] : []), ...mapLevelArgs(c)],
                        nsEnv(ctx),
                    )
                    .then(() => undefined),
        });
    }
    return out;
}

// Every scan the library lists is in the cache with its size (tools/detail_materials/materials.json): no download needed.
export function detailCacheComplete(ctx: Ctx, cache: string | null): boolean {
    const list = readJson<{ materials: { asset: string; files: Record<string, { url: string; bytes: number }> }[] }>(
        ctx.tool("tools", "detail_materials", "materials.json"),
    );
    if (!list) return false;
    const folder = cache ?? ctx.tool("out", "detail_materials");
    return list.materials.every((m) =>
        Object.values(m.files).every((f) => {
            const p = path.join(folder, m.asset, f.url.slice(f.url.lastIndexOf("/") + 1));
            return exists(p) && fs.statSync(p).size === f.bytes;
        }),
    );
}

function lightsStep(c: Choices): Step {
    return {
        id: "lights",
        title: "Install the levels' light files",
        network: false,
        deps: ["copy"],
        inputs: { from: c.lightsFrom },
        estimate: 5e6,
        done(ctx) {
            const from = c.lightsFrom ?? ctx.tool("data", "lights");
            const there = path.join(ctx.root, "thug2-decomp-lights");
            return (
                exists(from) &&
                fs
                    .readdirSync(from)
                    .filter((f) => f.endsWith(".json"))
                    .every((f) => exists(path.join(there, f)))
            );
        },
        run: (ctx) =>
            ctx
                .node("lights", ctx.tool("tools", "game", "lights_draft.ts"), [
                    "install",
                    "--game",
                    ctx.root,
                    "--from",
                    c.lightsFrom ?? ctx.tool("data", "lights"),
                ])
                .then(() => undefined),
    };
}

function iniStep(c: Choices): Step {
    const wanted = wantedIni(c);
    return {
        id: "ini",
        title: "Write thug2-decomp.ini",
        network: false,
        deps: ["copy"],
        inputs: { wanted },
        estimate: 1e4,
        done(ctx) {
            const f = path.join(ctx.root, "thug2-decomp.ini");
            return exists(f) && iniHasAll(fs.readFileSync(f, "utf-8"), wanted);
        },
        async run(ctx) {
            const f = path.join(ctx.root, "thug2-decomp.ini");
            const text = exists(f) ? fs.readFileSync(f, "utf-8") : "";
            fs.writeFileSync(f, applyIni(text, wanted), "utf-8");
        },
    };
}

function texturesStep(c: Choices, after: string): Step {
    return {
        id: "textures",
        title: `Upscale the textures (${c.textures})`,
        network: false,
        deps: [after],
        inputs: { model: c.textures },
        estimate: 0,
        notYet: true,
        done: () => false,
        async run() {},
    };
}

function verifySourceStep(): Step {
    return {
        id: "verify-source",
        title: "Check the source install is unchanged",
        network: false,
        deps: [],
        inputs: {},
        estimate: 0,
        always: true,
        done: () => false,
        async run(ctx) {
            const before = loadSourceManifest(ctx);
            if (!before) throw new Error("verify-source: the source's file list from before is missing");
            const progress = progressEvery(ctx, "verify-source");
            // (hashed again from the files: no stat shortcut)
            const after = buildManifest(ctx.choices.source, { onFile: (n, t, rel) => progress(n, t, rel) });
            const problems = diffManifests(before, after);
            if (problems.length)
                throw new Error(`the source install changed during the run:\n${problems.slice(0, 20).join("\n")}`);
            ctx.emit({
                step: "verify-source",
                status: "log",
                done: null,
                total: null,
                message: `${Object.keys(after.files).length} files, SHA-256 equal before and after`,
            });
        },
    };
}

// The plan, in order.
export function buildSteps(c: Choices, facts: Facts, levelCounts: Record<string, number> = {}): Step[] {
    const steps: Step[] = [checkSource(c), copyStep(c, facts)];
    if (c.payload) steps.push(deployStep(c));
    const portIds: string[] = [];
    for (const p of c.ports) {
        steps.push(portStep(c, p, p.levels.length || levelCounts[p.game] || 1));
        portIds.push(`ports-${p.game}`);
    }
    const thaw = c.ports.find((p) => p.game === "thaw");
    if (c.thawBmx && thaw) {
        steps.push(thawBmxStep(c, thaw));
        portIds.push("thaw-bmx");
    }
    if (c.uiUpscale) {
        steps.push(upscalerStep());
        portIds.push("ui-upscaler");
    }
    steps.push(overlayStep(c, portIds));
    const tail = c.unpack ? "unpack" : "overlay";
    if (c.unpack) steps.push(unpackStep(facts));
    steps.push(...surfaceSteps(c, tail));
    if (c.lights) steps.push(lightsStep(c));
    steps.push(iniStep(c));
    if (c.textures !== "none") steps.push(texturesStep(c, tail));
    steps.push(verifySourceStep());
    return steps;
}

// Keys: a step's inputs and its dependencies' keys, hashed.
export function planKeys(steps: Step[]): PlannedStep[] {
    const keys = new Map<string, string>();
    const planned: PlannedStep[] = [];
    for (const s of steps) {
        const key = sha256Text(
            JSON.stringify({ id: s.id, inputs: s.inputs, deps: s.deps.map((d) => keys.get(d) ?? `missing:${d}`) }),
        );
        keys.set(s.id, key);
        planned.push({ ...s, key });
    }
    return planned;
}

// Folder sizes for the plan's estimates.
export function factsOf(source: string, sourceRoot: string): Facts {
    return {
        sourceBytes: folderBytes(source),
        archiveBytes: folderBytes(path.join(sourceRoot, "Data", "pre")),
        sourceRel: path.relative(source, sourceRoot).split(path.sep).join("/"),
    };
}
