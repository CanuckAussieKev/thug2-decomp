// NOT ORIGINAL - the installer's engine, headless: turns a vanilla THUG2 install into a thug2-decomp install in a NEW
// folder. Resumable (run it again after a kill or a failure), the source only read, progress as JSON lines on stdout.
// The wizard (thug2-setup.exe) drives this; README.md beside it says what each step does.
//
//   node tools/installer/install.ts plan   --source <THUG2> --dest <folder> --payload <build folder> [choices] [--json]
//   node tools/installer/install.ts run    (the same arguments)
//   node tools/installer/install.ts status --dest <folder>
//
//   --source <folder>          the vanilla THUG2 install (the folder holding THUG2.exe, or the one above its Game folder)
//   --dest <folder>            the new install (made; or the one a run was started in - the run resumes)
//   --payload <folder>         our build's files (thug2-decomp.exe, its DLLs, plugins\, editor-tools\); --no-deploy: none
//   --tools-root <folder>      where tools\ (pipeline, qbjs, pbr_maps, detail_materials, game) and data\lights are: the
//                              checkout (the default) or the installer's bundle
//   --manifest <file>          the vanilla install's manifest (tools/game/install_manifest.ts make): changed and missing
//                              game files are warnings (--strict-source: errors)
//   --ns <ns>                  NeverScript's ns (else NEVERSCRIPT, else what the tools find)
//   --port <game>=<folder>     a game to import levels from (thps2 thps3 thps4 thug1 thaw thp8 thpg), or just <folder>
//                              (detected); repeat for more. --levels <game>=a,b the levels (default: the converter's)
//   --compat thugpro|none      the converters' compatibility profile (default thugpro)
//   --ui-upscale               the menus' art upscaled 4x (default off; fetches Real-ESRGAN once: needs the network)
//   --thaw-bmx                 (Anteara Mod is always installed: the game's own setting turns it on)
//   --no-surface-maps  --no-building-relief  --detail-materials [--detail-cache <folder>]  --map-levels bo,au
//   --no-lights  --lights-from <folder>  --no-unpack  --with-pdb  --settings <file.json>  --textures <model>
//   --offline                  steps that need the network don't run (one that finds its files there is done)
//   --json                     plan: the plan as one JSON object
//
// Exit codes: 0 finished, 1 failed, 2 usage, 3 unfinished (a step blocked offline, or waiting on one).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { EXIT, planReport, prepare, run, runNode } from "./engine.ts";
import { type RawArgs, resolveChoices } from "./resolve.ts";
import { loadState } from "./state.ts";
import type { ProgressEvent } from "./types.ts";

const OPTIONS = {
    source: { type: "string" },
    dest: { type: "string" },
    payload: { type: "string" },
    "no-deploy": { type: "boolean" },
    "tools-root": { type: "string" },
    manifest: { type: "string" },
    "strict-source": { type: "boolean" },
    ns: { type: "string" },
    port: { type: "string", multiple: true },
    levels: { type: "string", multiple: true },
    compat: { type: "string" },
    "ui-upscale": { type: "boolean" },
    "thaw-bmx": { type: "boolean" },
    "no-surface-maps": { type: "boolean" },
    "no-building-relief": { type: "boolean" },
    "detail-materials": { type: "boolean" },
    "detail-cache": { type: "string" },
    "map-levels": { type: "string" },
    "no-lights": { type: "boolean" },
    "lights-from": { type: "string" },
    "no-unpack": { type: "boolean" },
    "with-pdb": { type: "boolean" },
    settings: { type: "string" },
    textures: { type: "string" },
    offline: { type: "boolean" },
    json: { type: "boolean" },
    "reserve-gb": { type: "string" },
} as const;

const camel = (s: string): string => s.replace(/-([a-z])/g, (_, c: string) => c.toUpperCase());

export const emitLine = (e: ProgressEvent): void => {
    process.stdout.write(`${JSON.stringify(e)}\n`);
};

const gb = (n: number): string => `${(n / 1e9).toFixed(2)} GB`;

export async function main(argv: string[]): Promise<number> {
    const [command, ...rest] = argv;
    if (command !== "plan" && command !== "run" && command !== "status") {
        process.stderr.write(
            "usage: install.ts plan|run|status --source <THUG2> --dest <folder> --payload <build> [options]  (see the file's header)\n",
        );
        return EXIT.usage;
    }
    let values: Record<string, unknown>;
    try {
        values = parseArgs({ args: rest, options: OPTIONS }).values;
    } catch (e) {
        process.stderr.write(`install.ts: ${(e as Error).message}\n`);
        return EXIT.usage;
    }
    const raw = Object.fromEntries(Object.entries(values).map(([k, v]) => [camel(k), v])) as RawArgs & {
        json?: boolean;
        reserveGb?: string;
    };
    if (command === "status") {
        if (!raw.dest) {
            process.stderr.write("status: --dest is needed\n");
            return EXIT.usage;
        }
        const state = loadState(path.resolve(raw.dest), "");
        process.stdout.write(`${JSON.stringify(state, null, 1)}\n`);
        return EXIT.ok;
    }
    try {
        const toolRun = (script: string, args: string[]): Promise<string> => runNode(script, args, {});
        const { choices, levelCounts } = await resolveChoices(raw, toolRun);
        const reserve = raw.reserveGb === undefined ? undefined : Number(raw.reserveGb) * 1e9;
        if (command === "plan") {
            const p = prepare(choices, emitLine, levelCounts);
            const report = planReport(p, reserve);
            if (raw.json) {
                process.stdout.write(`${JSON.stringify(report, null, 1)}\n`);
            } else {
                for (const r of report.rows)
                    process.stdout.write(
                        `${r.state.padEnd(15)} ${r.id.padEnd(16)} ${gb(r.estimate).padStart(9)}  ${r.title}${r.network ? "  [network]" : ""}\n`,
                    );
                process.stdout.write(
                    `needed ${gb(report.neededBytes)}, free ${gb(report.freeBytes)}${report.enoughSpace ? "" : "  - NOT ENOUGH ROOM"}\n`,
                );
            }
            return report.enoughSpace ? EXIT.ok : EXIT.failed;
        }
        fs.mkdirSync(path.dirname(choices.dest), { recursive: true });
        return await run(choices, emitLine, { ...(reserve === undefined ? {} : { reserve }), levelCounts });
    } catch (e) {
        emitLine({ step: "install", status: "failed", done: null, total: null, message: (e as Error).message });
        return EXIT.failed;
    }
}

if (process.argv[1] && path.resolve(process.argv[1]) === import.meta.filename) {
    process.exitCode = await main(process.argv.slice(2));
}
