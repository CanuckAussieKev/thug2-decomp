// NOT ORIGINAL - the command line's choices made into Choices: the folders looked at, each port's game found and its levels
// checked (import_levels.ts's detect / list, run as a child), the payload located. Nothing is written.

import * as fs from "node:fs";
import * as path from "node:path";
import { findPayload } from "./payload.ts";
import type { Choices, PortChoice, PortGame, TextureModel } from "./types.ts";

export const PORT_GAMES: readonly PortGame[] = ["thps2", "thps3", "thps4", "thug1", "thaw", "thp8", "thpg"];

// Runs a tool of the tools root with this Node and returns its stdout.
export type ToolRun = (script: string, args: string[]) => Promise<string>;

export interface RawArgs {
    source?: string | undefined;
    dest?: string | undefined;
    payload?: string | undefined;
    noDeploy?: boolean | undefined;
    toolsRoot?: string | undefined;
    manifest?: string | undefined;
    strictSource?: boolean | undefined;
    ns?: string | undefined;
    port?: string[] | undefined; // "<game>=<folder>" or "<folder>"
    levels?: string[] | undefined; // "<game>=a,b"
    compat?: string | undefined;
    hdUi?: string | undefined;
    anteara?: boolean | undefined;
    thawBmx?: boolean | undefined;
    noSurfaceMaps?: boolean | undefined;
    noBuildingRelief?: boolean | undefined;
    detailMaterials?: boolean | undefined;
    detailCache?: string | undefined;
    mapLevels?: string | undefined;
    noLights?: boolean | undefined;
    lightsFrom?: string | undefined;
    noUnpack?: boolean | undefined;
    withPdb?: boolean | undefined;
    settings?: string | undefined;
    textures?: string | undefined;
    offline?: boolean | undefined;
}

export interface Resolved {
    choices: Choices;
    levelCounts: Record<string, number>; // each port's default levels
}

const need = (v: string | undefined, name: string): string => {
    if (!v) throw new Error(`--${name} is needed`);
    return v;
};

export const DEFAULT_TOOLS_ROOT = path.resolve(import.meta.dirname, "..", "..");

export async function resolveChoices(a: RawArgs, run: ToolRun): Promise<Resolved> {
    const toolsRoot = path.resolve(a.toolsRoot ?? DEFAULT_TOOLS_ROOT);
    const importLevels = path.join(toolsRoot, "tools", "pipeline", "editor_import", "import_levels.ts");
    const source = path.resolve(need(a.source, "source"));
    const dest = path.resolve(need(a.dest, "dest"));
    if (!fs.statSync(source, { throwIfNoEntry: false })?.isDirectory())
        throw new Error(`--source ${source}: not a folder`);

    const compat = a.compat ?? "thugpro";
    if (compat !== "thugpro" && compat !== "none") throw new Error("--compat is thugpro or none");
    const hdUi = Number(a.hdUi ?? "4");
    if (hdUi !== 0 && hdUi !== 2 && hdUi !== 4) throw new Error("--hd-ui is 0, 2 or 4");
    const textures = (a.textures ?? "none") as TextureModel;
    if (!["none", "pbrify", "seedvr2", "realesrgan"].includes(textures))
        throw new Error("--textures is none, pbrify, seedvr2 or realesrgan");

    let payload: string | null = null;
    if (!a.noDeploy) {
        const given = need(a.payload, "payload (or --no-deploy)");
        payload = findPayload(path.resolve(given));
        if (payload === null) throw new Error(`--payload ${given}: no thug2-decomp.exe in it or its Game folder`);
    }

    const wantLevels = new Map<string, string[]>();
    for (const spec of a.levels ?? []) {
        const [game, list] = spec.split("=");
        if (!game || !list) throw new Error(`--levels ${spec}: <game>=<level>,<level>`);
        wantLevels.set(
            game,
            list.split(",").filter((l) => l),
        );
    }
    const ports: PortChoice[] = [];
    const levelCounts: Record<string, number> = {};
    for (const spec of a.port ?? []) {
        const eq = spec.indexOf("=");
        let game =
            eq > 0 && PORT_GAMES.includes(spec.slice(0, eq) as PortGame) ? (spec.slice(0, eq) as PortGame) : null;
        const folder = path.resolve(game ? spec.slice(eq + 1) : spec);
        const args = game ? ["list", folder, "--game", game] : ["detect", folder];
        const lines = (await run(importLevels, args)).split(/\r?\n/).filter((l) => l);
        const head = lines.find((l) => l.startsWith("game\t"))?.split("\t");
        if (!head) throw new Error(`--port ${spec}: no game found there`);
        game ??= head[1] as PortGame;
        if (ports.some((p) => p.game === game)) throw new Error(`--port: ${game} given twice`);
        const gameFolder = head[3] ?? folder;
        let levels = wantLevels.get(game) ?? [];
        const listed =
            game && !lines.some((l) => l.startsWith("level\t"))
                ? (await run(importLevels, ["list", gameFolder, "--game", game])).split(/\r?\n/)
                : lines;
        const rows = listed.filter((l) => l.startsWith("level\t")).map((l) => l.split("\t"));
        const ids = new Map(rows.map((r) => [r[1]!.toLowerCase(), r[1]!]));
        if (rows.length) {
            const unknown = levels.filter((l) => !ids.has(l.toLowerCase()));
            if (unknown.length)
                throw new Error(
                    `${game}: no level ${unknown.join(", ")} (the converter's: ${[...ids.values()].join(", ")})`,
                );
            levels = levels.map((l) => ids.get(l.toLowerCase())!);
        }
        levelCounts[game] = rows.filter(
            (r) => (r[4] ?? "").includes("default") && !(r[4] ?? "").includes("missing"),
        ).length;
        ports.push({ game, folder: gameFolder, levels });
    }
    for (const g of wantLevels.keys())
        if (!ports.some((p) => p.game === g)) throw new Error(`--levels ${g}: no --port for that game`);

    let settings: Choices["settings"] = {};
    if (a.settings) settings = JSON.parse(fs.readFileSync(a.settings, "utf-8")) as Choices["settings"];

    const choices: Choices = {
        source,
        dest,
        payload,
        toolsRoot,
        manifest: a.manifest ? path.resolve(a.manifest) : null,
        strictSource: !!a.strictSource,
        ns: a.ns ? path.resolve(a.ns) : null,
        ports,
        compat,
        hdUi,
        anteara: !!a.anteara,
        thawBmx: !!a.thawBmx,
        surfaceMaps: !a.noSurfaceMaps,
        buildingRelief: !a.noBuildingRelief,
        detailMaterials: !!a.detailMaterials,
        detailCache: a.detailCache ? path.resolve(a.detailCache) : null,
        mapLevels: (a.mapLevels ?? "").split(",").filter((l) => l),
        lights: !a.noLights,
        lightsFrom: a.lightsFrom ? path.resolve(a.lightsFrom) : null,
        unpack: !a.noUnpack,
        withPdb: !!a.withPdb,
        settings,
        textures,
        offline: !!a.offline,
    };
    return { choices, levelCounts };
}
