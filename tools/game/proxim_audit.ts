// NOT ORIGINAL - the proximity nodes of every level and how their scripts ask which way the camera crossed (round
// PROXIMFIRE). A ProximNode (src/engine/objects/proximity.cpp) runs its TriggerScript on the skater when the camera (Type
// Camera; the skater, Type Object) comes into its shape and when it leaves, and once on the way out as the node is
// made; the script tells which with the Inside command (src/engine/script/debug_cfuncs.cpp cfunc_inside: the manager's
// flag, so a script the node's own script calls reads it too). The engine passes the script no parameter, so a
// `GotParam Inside` is never true from a node: THPS4's ports asked it after a ghost watcher's ObjectInRadius exception
// that passed Inside to the node's own script only - every `if Inside` in a script it called (London's Lon_Proxim_SB,
// the Junkyard's Jnk_SFX_Proxim, ...) stayed on the outside side. A level whose count of `GotParam Inside` isn't 0 has
// that class of bug.
//
//   node tools/game/proxim_audit.ts [<game folder>] [--json]
//
// <game folder>: a game's root (default C:\Games\THUG2-1), unpacked (ts_scripts=1): its Data\levels and its
// thug2-decomp-data\levels are read - each level's .json (its node array, the included structures merged) and its .ts
// files. Per level: the ProximNodes, the `Inside` commands asked and the `GotParam Inside` asked; in all.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface LevelReport {
    level: string; // its folder, relative to the game
    proximNodes: number;
    insideCommands: number; // `if Inside` - the command
    gotParamInside: number; // `GotParam Inside` - never true from a node
}

type Json = null | boolean | number | string | Json[] | { [key: string]: Json };
const isObject = (v: Json | undefined): v is { [key: string]: Json } =>
    typeof v === "object" && v !== null && !Array.isArray(v);

// The value of `key` in a node (the game's names don't care about case: class / Class).
function field(node: { [key: string]: Json }, key: string): Json | undefined {
    const want = key.toLowerCase();
    for (const [k, v] of Object.entries(node)) if (k.toLowerCase() === want) return v;
    return undefined;
}

/** The ProximNodes of a level's .json (its globals' node arrays; an included structure's class counts). */
export function proximNodes(json: string): number {
    const parsed = JSON.parse(json) as Json;
    const globals = isObject(parsed) ? field(parsed, "globals") : undefined;
    if (!isObject(globals)) return 0;
    const byName = new Map(Object.entries(globals).map(([k, v]) => [k.toLowerCase(), v]));
    let count = 0;
    for (const [key, value] of Object.entries(globals)) {
        if (!key.toLowerCase().endsWith("_nodearray") || !Array.isArray(value)) continue;
        for (const node of value) {
            if (!isObject(node)) continue;
            let cls = field(node, "class");
            for (const [k, v] of Object.entries(node)) {
                const included = v === true ? byName.get(k.toLowerCase()) : undefined;
                if (cls === undefined && isObject(included)) cls = field(included, "class");
            }
            if (typeof cls === "string" && cls.toLowerCase() === "proximnode") count++;
        }
    }
    return count;
}

/** The `Inside` commands and the `GotParam Inside` a script file asks. */
export function insideAsks(source: string): { insideCommands: number; gotParamInside: number } {
    return {
        insideCommands: (source.match(/yield\* inside\(\)/gi) ?? []).length,
        gotParamInside: (source.match(/GotParam\(N\.inside\)/gi) ?? []).length,
    };
}

function levelDirs(root: string): string[] {
    if (!fs.existsSync(root)) return [];
    return fs
        .readdirSync(root, { withFileTypes: true })
        .filter((e) => e.isDirectory())
        .map((e) => path.join(root, e.name))
        .sort();
}

/** Every level of a game folder (Data\levels, then the overlay's), reported - those with a node or an ask. */
export function audit(game: string): LevelReport[] {
    const reports: LevelReport[] = [];
    for (const dir of [
        ...levelDirs(path.join(game, "Data", "levels")),
        ...levelDirs(path.join(game, "thug2-decomp-data", "levels")),
    ]) {
        const report: LevelReport = {
            level: path.relative(game, dir),
            proximNodes: 0,
            insideCommands: 0,
            gotParamInside: 0,
        };
        for (const f of fs.readdirSync(dir)) {
            const file = path.join(dir, f);
            const lower = f.toLowerCase();
            if (lower.endsWith(".ts")) {
                const asks = insideAsks(fs.readFileSync(file, "utf8"));
                report.insideCommands += asks.insideCommands;
                report.gotParamInside += asks.gotParamInside;
            } else if (lower.endsWith(".json") && !lower.includes("particle")) {
                try {
                    report.proximNodes += proximNodes(fs.readFileSync(file, "utf8"));
                } catch {
                    // (not a level's data: no node array)
                }
            }
        }
        if (report.proximNodes || report.insideCommands || report.gotParamInside) reports.push(report);
    }
    return reports;
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        options: { json: { type: "boolean" } },
        allowPositionals: true,
    });
    const game = positionals[0] ?? "C:/Games/THUG2-1";
    const reports = audit(game);
    if (values.json) {
        console.log(JSON.stringify(reports, null, 2));
        return 0;
    }
    const total = { proximNodes: 0, insideCommands: 0, gotParamInside: 0 };
    for (const r of reports) {
        total.proximNodes += r.proximNodes;
        total.insideCommands += r.insideCommands;
        total.gotParamInside += r.gotParamInside;
        console.log(
            `${r.level}: ${r.proximNodes} ProximNodes, ${r.insideCommands} Inside asked, ${r.gotParamInside} GotParam Inside` +
                (r.gotParamInside ? " (never true from a node)" : ""),
        );
    }
    console.log(
        `total: ${total.proximNodes} ProximNodes in ${reports.length} levels; ${total.insideCommands} Inside asked; ` +
            `${total.gotParamInside} GotParam Inside (never true from a node - 0 when every level is right)`,
    );
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
