// NOT ORIGINAL - the levels' light files (round LD1, docs/design/lights-data.md): which surfaces of a level emit, their
// colour, brightness and switch - data/lights/<scene>.json in the repo, thug2-decomp-lights\<scene>.json beside the game
// (src/engine/gfx/light_file.h - the format; the game reads it, src/render_pc/rt_light_world.cpp).
//
//   node tools/game/lights_draft.ts collect --game <folder> [--into data/lights] [--level <scene>=<name>]...
//     the drafts a game folder made ([debug] lights_draft=1 - src/render_pc/draft/lamp_inventory.h: thug2-decomp-lights-draft\
//     <scene>.json once a level with relit data is up) taken into the repo: each copied to <into>/<scene>.json and named in
//     <into>/index.json (scene -> level: the draft's own "level", else --level's).
//   node tools/game/lights_draft.ts install --game <folder> [--from data/lights] [--force]
//     the repo's light files put beside a game (<folder>\thug2-decomp-lights\): a file the game folder has from an earlier
//     install, unchanged since (its .installed.json says what was put there), is replaced; one changed in the game since
//     (the user's corrections - the editor saves there) is kept and named, unless --force. deploy_build.ps1 runs it.
//   node tools/game/lights_draft.ts table <file.json>... [--out <folder>]
//     each file's lights as a table (Markdown): its lights by switch, pattern and colour, and each light - its lamp in the
//     relit data (the draft's note), fixture, flux, emitting area, luminance, colour, switch and surfaces.
//
// Making drafts: a workspace (game_lock.ps1, deploy_build.ps1 -NoEditorTools), [debug] lights_draft=1 in its ini, for
// each level run_game.ps1 -Game <folder> -Level <level> -Seconds 90 (the log's "lights draft:" line says what was
// written), then collect.
import * as crypto from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export type Vec3 = [number, number, number];

export interface LightSurface {
    sector?: string;
    object?: boolean;
    material: string;
    texture?: string;
    triangles?: Vec3[];
}

export interface Light {
    id: string;
    surface?: LightSurface;
    surfaces?: LightSurface[];
    colour: { kelvin?: number; rgb?: Vec3 };
    flux_lm?: number;
    emitting_m2?: number;
    luminance_nits?: number;
    faces?: "front" | "back" | "both";
    pattern?: "texels" | "whole";
    switch?: "always" | "dark" | { photocell?: number; node?: string };
    draft?: { lamp?: number; fixture?: string; found_as?: string; source?: string; confidence?: string; node?: string };
}

export interface LightFile {
    version: number;
    scene: string;
    level: string;
    sun?: { toward: Vec3; from?: string };
    lights: Light[];
    cards?: { hide: string[]; show: string[] };
    unplaced?: { id: string; at: Vec3; flux_lm: number; node?: string }[];
    seals?: unknown[];
}

export function readLightFile(text: string): LightFile {
    const file = JSON.parse(text) as LightFile;
    if (file.version !== 1 || !/^[0-9a-f]{8}$/.test(file.scene)) {
        throw new Error("not a light file of version 1 (a scene checksum, 8 hex)");
    }
    return file;
}

export function surfacesOf(light: Light): LightSurface[] {
    return light.surface ? [light.surface] : (light.surfaces ?? []);
}

// A light's surface luminance (cd/m^2) as the file states it: light_file.h light_luminance over the file's emitting_m2
// (the game draws flux_lm over the area it measures - the `lights: photometry` log lines say where the two differ).
export function luminanceOf(light: Light): number {
    if (light.luminance_nits !== undefined && light.luminance_nits > 0) return light.luminance_nits;
    return light.emitting_m2 && light.flux_lm ? light.flux_lm / (Math.PI * light.emitting_m2) : 0;
}

export function switchText(s: Light["switch"]): string {
    if (s === undefined || s === "always") return "always";
    if (s === "dark") return "dark";
    if (s.node) return `node ${s.node}`;
    return `photocell ${s.photocell ?? 0}`;
}

export function colourText(light: Light): string {
    if (light.colour.kelvin !== undefined) return `${light.colour.kelvin} K`;
    return `rgb ${(light.colour.rgb ?? [1, 1, 1]).map((x) => x.toFixed(3)).join(" ")}`;
}

export function surfaceText(s: LightSurface): string {
    const where = s.object ? "object" : (s.sector ?? "?");
    const tris = s.triangles ? `${s.triangles.length} tris` : "every tri";
    return `${where} / ${s.material}${s.texture ? ` / ${s.texture}` : ""} (${tris})`;
}

const cell = (s: string): string => s.replaceAll("|", "/");

export function table(file: LightFile): string[] {
    const by = (key: (l: Light) => string): string => {
        const m = new Map<string, number>();
        for (const l of file.lights) m.set(key(l), (m.get(key(l)) ?? 0) + 1);
        return [...m.entries()]
            .sort((a, b) => b[1] - a[1])
            .map(([k, n]) => `${k} ${n}`)
            .join(", ");
    };
    const flux = file.lights.reduce((sum, l) => sum + (l.flux_lm ?? 0), 0);
    const rows = [...file.lights]
        .sort((a, b) => (b.flux_lm ?? 0) - (a.flux_lm ?? 0))
        .map((l) =>
            [
                l.id,
                String(l.draft?.lamp ?? "-"),
                l.draft?.fixture ?? "-",
                l.flux_lm !== undefined ? l.flux_lm.toFixed(0) : "-",
                l.emitting_m2 !== undefined ? l.emitting_m2.toPrecision(4) : "-",
                luminanceOf(l).toPrecision(4),
                colourText(l),
                switchText(l.switch),
                `${l.faces ?? "front"}, ${l.pattern ?? "whole"}`,
                surfacesOf(l).map(surfaceText).join("; "),
            ].map(cell),
        );
    return [
        `# Lights - ${file.level || "?"} (scene ${file.scene})`,
        "",
        `${file.lights.length} lights, ${flux.toFixed(0)} lm in all; ${file.unplaced?.length ?? 0} with no surface (unplaced); ${file.cards?.hide.length ?? 0} light cards hidden, ${file.cards?.show.length ?? 0} kept; ${file.sun ? `its own sun toward ${file.sun.toward.map((x) => x.toFixed(3)).join(" ")}` : "no sun of its own"}.`,
        "",
        `Switches: ${by((l) => switchText(l.switch).split(" ")[0] ?? "")}. Patterns: ${by((l) => l.pattern ?? "whole")}. Colours: ${by((l) => (l.colour.kelvin !== undefined ? "black body" : "rgb"))}.`,
        "",
        "| light | lamp | fixture | lm | emitting m2 | cd/m2 | colour | switch | faces, pattern | surfaces |",
        "|---|---|---|---|---|---|---|---|---|---|",
        ...rows.map((r) => `| ${r.join(" | ")} |`),
        "",
    ];
}

// The game folder's root (its Game folder when it has one).
export function gameRoot(game: string): string {
    return fs.existsSync(path.join(game, "Game")) ? path.join(game, "Game") : game;
}

export function draftsIn(game: string): string[] {
    const folder = path.join(gameRoot(game), "thug2-decomp-lights-draft");
    if (!fs.existsSync(folder)) return [];
    return fs
        .readdirSync(folder)
        .filter((f) => /^[0-9a-f]{8}\.json$/.test(f))
        .map((f) => path.join(folder, f));
}

export type Index = Record<string, string>;

export function readIndex(folder: string): Index {
    const file = path.join(folder, "index.json");
    return fs.existsSync(file) ? (JSON.parse(fs.readFileSync(file, "utf-8")) as Index) : {};
}

export function indexText(index: Index): string {
    const sorted = Object.fromEntries(Object.entries(index).sort((a, b) => a[0].localeCompare(b[0])));
    return `${JSON.stringify(sorted, null, 2)}\n`;
}

export function collect(game: string, into: string, levels: Index): string[] {
    const out: string[] = [];
    fs.mkdirSync(into, { recursive: true });
    const index = readIndex(into);
    for (const draft of draftsIn(game)) {
        const text = fs.readFileSync(draft, "utf-8");
        const file = readLightFile(text);
        const level = file.level || levels[file.scene] || index[file.scene] || "";
        let written = text;
        if (!file.level && level) {
            written = text.replace(/"level": ""/, `"level": ${JSON.stringify(level)}`);
        }
        fs.writeFileSync(path.join(into, `${file.scene}.json`), written, "utf-8");
        if (level) index[file.scene] = level;
        out.push(
            `${draft} -> ${path.join(into, `${file.scene}.json`)} (${level || "level not named"}: ${file.lights.length} lights)`,
        );
    }
    fs.writeFileSync(path.join(into, "index.json"), indexText(index), "utf-8");
    return out;
}

const hash = (text: string): string => crypto.createHash("sha256").update(text).digest("hex");

// What install put beside the game (the files' hashes as installed) - a file changed since is the user's.
export interface Installed {
    files: Record<string, string>;
}

export interface InstallResult {
    copied: string[];
    same: string[];
    kept: string[]; // changed in the game folder since its install: the user's corrections, left as they are
}

export function install(from: string, game: string, force = false): InstallResult {
    const target = path.join(gameRoot(game), "thug2-decomp-lights");
    fs.mkdirSync(target, { recursive: true });
    const recordFile = path.join(target, ".installed.json");
    const record: Installed = fs.existsSync(recordFile)
        ? (JSON.parse(fs.readFileSync(recordFile, "utf-8")) as Installed)
        : { files: {} };
    const result: InstallResult = { copied: [], same: [], kept: [] };
    const names = fs.existsSync(from) ? fs.readdirSync(from).filter((f) => /^[0-9a-f]{8}\.json$/.test(f)) : [];
    for (const name of names.sort()) {
        const text = fs.readFileSync(path.join(from, name), "utf-8");
        readLightFile(text); // (a broken file is never installed)
        const dest = path.join(target, name);
        if (fs.existsSync(dest)) {
            const there = fs.readFileSync(dest, "utf-8");
            if (there === text) {
                record.files[name] = hash(text);
                result.same.push(name);
                continue;
            }
            const changedThere = record.files[name] === undefined || record.files[name] !== hash(there);
            if (changedThere && !force) {
                result.kept.push(name);
                continue;
            }
        }
        fs.writeFileSync(dest, text, "utf-8");
        record.files[name] = hash(text);
        result.copied.push(name);
    }
    fs.writeFileSync(recordFile, `${JSON.stringify(record, null, 2)}\n`, "utf-8");
    return result;
}

function main(argv: string[]): number {
    const [command, ...rest] = argv;
    const { values, positionals } = parseArgs({
        args: rest,
        allowPositionals: true,
        options: {
            game: { type: "string" },
            into: { type: "string" },
            from: { type: "string" },
            out: { type: "string" },
            level: { type: "string", multiple: true },
            force: { type: "boolean" },
        },
    });
    const repo = path.resolve(import.meta.dirname, "..", "..");
    if (command === "collect" && values.game) {
        const levels: Index = {};
        for (const pair of values.level ?? []) {
            const [scene, name] = pair.split("=");
            if (scene && name) levels[scene.toLowerCase()] = name;
        }
        const lines = collect(values.game, values.into ?? path.join(repo, "data", "lights"), levels);
        for (const line of lines) console.log(line);
        if (lines.length === 0) console.log(`no drafts in ${values.game} (thug2-decomp-lights-draft)`);
        return 0;
    }
    if (command === "install" && values.game) {
        const r = install(values.from ?? path.join(repo, "data", "lights"), values.game, values.force ?? false);
        console.log(
            `lights: ${r.copied.length} light files installed, ${r.same.length} already there${r.kept.length ? `; KEPT (changed in the game folder since - the user's corrections; --force replaces them): ${r.kept.join(", ")}` : ""}`,
        );
        return 0;
    }
    if (command === "table" && positionals.length > 0) {
        for (const file of positionals) {
            const page = table(readLightFile(fs.readFileSync(file, "utf-8")));
            if (values.out) {
                fs.mkdirSync(values.out, { recursive: true });
                const target = path.join(values.out, `lights-${path.basename(file, ".json")}.md`);
                fs.writeFileSync(target, page.join("\n"), "utf-8");
                console.log(`${file}: ${page[2]} -> ${target}`);
            } else {
                console.log(page.join("\n"));
            }
        }
        return 0;
    }
    console.error(
        "usage: lights_draft.ts collect --game <folder> [--into data/lights] [--level <scene>=<name>]...\n" +
            "       lights_draft.ts install --game <folder> [--from data/lights] [--force]\n" +
            "       lights_draft.ts table <file.json>... [--out <folder>]",
    );
    return 2;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
