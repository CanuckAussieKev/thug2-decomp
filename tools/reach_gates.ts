// NOT ORIGINAL - (round REACHGATES) the reachability gates of the ported careers' converters (THPS3, THPS4, THUG1), run
// over a convert with the inputs their allow-lists' counts were taken with: THUG2's packed qb_scripts.prx, the source
// game, and the engine-started scripts list (tools/pipeline/menu_level/engine_started_scripts.json). Each converter's
// own gate test is skipped unless its four env vars are set, and a gate run without the engine list counted other
// numbers (2026-12-23: THPS4 33 / THUG1 77 false failures) - so the release chains call this, which has no skip: a
// game whose convert is missing, an input not found, or a gate that fails makes it exit 1.
//
//     node tools/reach_gates.ts --game <workspace> [--thug2 <packed THUG2 folder>] [--out <convert --out folder>]
//         [--thps3 <THPS3>] [--thps4 <THPS4>] [--thug1 <THUG1>] [thps3 thps4 thug1]
//
// The converts: <workspace>\thug2-decomp-<game> (a convert with --thug2 <workspace>), or <out>\<game> with --out (a
// convert with --out <out>\<game>). THUG2's definitions: --thug2, else the workspace when it has
// Data\pre\qb_scripts.prx (an unpacked install has none: give a packed one, e.g. C:\Games\THUG2-ORIG\Game). The source
// games: the converters' own defaults unless given. `npm run reach-gates -- --game ...` runs it too.
//
// (round EMPTYPARAMS) Then the parse gate: core's level_port/qb_arguments.ts over every converted overlay - the
// workspace's data overlay and each thug2-decomp-<game> with a levels.json (THPS2 ... THPG), or each <out>\<game>:
// a statement with a `=` where a value should be (the engine's parser would never get past it; TypeScript mode can't
// translate the file) fails it.

import { spawnSync } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { findArchive } from "thug2-level-converter-core/level_port/archive_files.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { LIST as ENGINE_LIST } from "./engine_started_scripts.ts";

const ROOT = path.join(import.meta.dirname, "..");
const RUN = path.join(ROOT, "tools", "pipeline", "run.ts");
export const GAMES = ["thps3", "thps4", "thug1"] as const;
export type Game = (typeof GAMES)[number];

export interface GateOptions {
    game: string | undefined; // the workspace (its thug2-decomp-<game> converts, maybe its qb_scripts.prx)
    out: string | undefined; // a convert --out folder holding <game> folders
    thug2: string | undefined;
    sources: Partial<Record<Game, string | undefined>>;
    engine: string;
    games: readonly Game[];
}

export interface GateRun {
    game: Game;
    args: string[]; // run.ts's arguments
}

// (THUG2's scripts archive either way it is there: packed, or soft-deleted by an unpack and read by its list)
const hasPrx = (dir: string): boolean => findArchive(dir, "Data", "pre", "qb_scripts.prx") !== null;

// The gate commands, or the problems that stop them (every problem is a failure, never a skip).
export function gatePlan(o: GateOptions): { runs: GateRun[]; problems: string[] } {
    const problems: string[] = [];
    if (!o.game && !o.out) problems.push("--game <workspace> or --out <convert folder> is required");
    if (!fs.existsSync(o.engine)) problems.push(`${o.engine}: the engine-started scripts list is not found`);
    const thug2 = o.thug2 ?? (o.game && hasPrx(o.game) ? o.game : undefined);
    if (thug2 === undefined)
        problems.push(
            "--thug2 <THUG2 folder> is required (the workspace has no Data\\pre\\qb_scripts.prx or its list)",
        );
    else if (!hasPrx(thug2)) problems.push(`--thug2 ${thug2}: no Data\\pre\\qb_scripts.prx or its list`);
    const runs: GateRun[] = [];
    for (const g of o.games) {
        const staging = o.out ? path.join(o.out, g) : o.game ? path.join(o.game, `thug2-decomp-${g}`) : undefined;
        if (staging === undefined) continue;
        if (!fs.existsSync(path.join(staging, "levels.json"))) {
            problems.push(`${g}: no convert at ${staging} (levels.json not found)`);
            continue;
        }
        const source = o.sources[g];
        runs.push({
            game: g,
            args: [
                `${g}_levels/${g}_reach.ts`,
                "--staging",
                staging,
                "--thug2",
                thug2 ?? "",
                "--engine",
                o.engine,
                ...(source ? ["--source", source] : []),
                "--gate",
            ],
        });
    }
    return { runs, problems };
}

// (round EMPTYPARAMS) The folders the parse gate reads: the workspace's data overlay (thug2-decomp-data) and every
// converted overlay (a thug2-decomp-* folder with a levels.json: THPS2 ... THPG), or each game's <out>\<game>.
export function parseGateFolders(o: Pick<GateOptions, "game" | "out" | "games">): string[] {
    if (o.out) return o.games.map((g) => path.join(o.out!, g)).filter((d) => fs.existsSync(d));
    if (!o.game || !fs.existsSync(o.game)) return [];
    return fs
        .readdirSync(o.game, { withFileTypes: true })
        .filter(
            (e) =>
                e.isDirectory() &&
                (e.name.toLowerCase() === "thug2-decomp-data" ||
                    (/^thug2-decomp-/i.test(e.name) && fs.existsSync(path.join(o.game!, e.name, "levels.json")))),
        )
        .map((e) => path.join(o.game!, e.name))
        .sort();
}

function main(): number {
    const { values, positionals } = parseCli(
        "usage: node tools/reach_gates.ts --game <workspace> [--thug2 <packed THUG2>] [--out <folder>] [--thps3 <dir>] [--thps4 <dir>] [--thug1 <dir>] [games...]",
        {
            allowPositionals: true,
            options: {
                game: { type: "string" },
                out: { type: "string" },
                thug2: { type: "string" },
                thps3: { type: "string" },
                thps4: { type: "string" },
                thug1: { type: "string" },
            },
        },
    );
    const games = positionals.length ? positionals.map((p) => p.toLowerCase()) : [...GAMES];
    for (const g of games) if (!(GAMES as readonly string[]).includes(g)) exitWith(`unknown game: ${g}`);
    const plan = gatePlan({
        game: values.game,
        out: values.out,
        thug2: values.thug2,
        sources: { thps3: values.thps3, thps4: values.thps4, thug1: values.thug1 },
        engine: ENGINE_LIST,
        games: games as Game[],
    });
    const failed: string[] = [...plan.problems];
    for (const p of plan.problems) print(`REACH GATES: ${p}`);
    for (const r of plan.runs) {
        // (THUG1's audit is heavy: REACH2's all-levels run ran out of the default heap)
        const res = spawnSync(process.execPath, ["--max-old-space-size=8192", RUN, ...r.args], {
            cwd: ROOT,
            encoding: "utf-8",
            maxBuffer: 256 * 1024 * 1024,
        });
        const out = `${res.stdout ?? ""}${res.stderr ?? ""}`;
        const lines = out.split(/\r?\n/).filter((l) => l.startsWith("GATE:") || /^gate: |findings, /.test(l));
        for (const l of lines) print(`${r.game}: ${l}`);
        if (res.status !== 0 || !/^gate: passed$/m.test(out)) {
            if (!lines.length) print(out.trimEnd());
            failed.push(`${r.game}: exit ${res.status}`);
        }
    }
    for (const folder of parseGateFolders({ game: values.game, out: values.out, games: games as Game[] })) {
        const res = spawnSync(process.execPath, [RUN, "level_port/qb_arguments.ts", folder], {
            cwd: ROOT,
            encoding: "utf-8",
            maxBuffer: 256 * 1024 * 1024,
        });
        const out = `${res.stdout ?? ""}${res.stderr ?? ""}`.trimEnd();
        print(`parse: ${out.split(/\r?\n/).slice(0, 6).join("\n    ")}`);
        if (res.status !== 0) failed.push(`parse ${path.basename(folder)}: exit ${res.status}`);
    }
    print(failed.length ? `reach gates: FAILED (${failed.join("; ")})` : `reach gates: passed (${games.join(", ")})`);
    return failed.length ? 1 : 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
