// NOT ORIGINAL - (round SEALEND) which waypoints of a ported level lost the script their source node runs on what
// arrives at it (SpawnObjScript, else SwitchObjScript - core path_spawns.ts pathScript). Read only.
//
//   node tools/path_script_audit.ts <converter output> <source levels folder>... [--list]
//
// <converter output>: a converter's `--out` folder (its levels/<name>/<name>.qb and <name>_career.qb; not the unpacked
// form); <source levels folder>: the source game's, searched for <name>.qb. Per level and key: how many source waypoints
// name a script, and what the port made of each - kept (the waypoint names a script, defined beside it or THUG2's),
// lost (the waypoint is there without one), absent (no such waypoint in the port). --list: each lost / absent one.

import * as fs from "node:fs";
import * as path from "node:path";
import { PATH_SCRIPT_KEYS, pathScript } from "thug2-level-converter-core/level_port/path_spawns.ts";
import { type Entry, Name, QbFile, type QbValue, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { exitWith, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface PathScripts {
    key: string;
    script: string;
}

// (a port's files carry THUG2's random weights, THPS3's and THPS4's have none: what reads whole is right)
function readArray(file: string): [readonly QbValue[], ReadonlyMap<number, string>] {
    const data = fs.readFileSync(file);
    for (const weights of [true, false]) {
        try {
            const q = new QbFile(data, file, weights);
            // (the level's node array and a career's own nodes: the arrays of named structures with a Class)
            const arrays = q.globals.flatMap(([, v]) => (Array.isArray(v) && v[0] instanceof Struct ? [v] : []));
            return [arrays.flatMap((a) => withIncluded(a, q)), q.names];
        } catch {}
    }
    return exitWith(`${file}: not read as a .qb file`);
}

// Each node with the fields of the structures it names (the port's shared node fields) in it.
function withIncluded(array: readonly QbValue[], q: QbFile): QbValue[] {
    const structs = new Map(q.globals.flatMap(([k, v]) => (v instanceof Struct ? [[k.value, v] as const] : [])));
    return array.map((node) =>
        node instanceof Struct
            ? new Struct(
                  node.entries.flatMap(([key, value]): Entry[] => {
                      const shared = key === null && value instanceof Name ? structs.get(value.value) : undefined;
                      return shared === undefined ? [[key, value]] : shared.entries;
                  }),
              )
            : node,
    );
}

/** The named nodes of a node array; those with a path script: the key and the script's name. */
export function readNodes(file: string): Map<number, { name: string; path: PathScripts | null }> {
    const [array, names] = readArray(file);
    const out = new Map<number, { name: string; path: PathScripts | null }>();
    for (const node of array) {
        if (!(node instanceof Struct)) continue;
        const name = node.get("Name");
        if (!(name instanceof Name)) continue;
        const script = pathScript(node);
        const text = (n: Name): string => names.get(n.value) ?? `#${n.value.toString(16)}`;
        const key = PATH_SCRIPT_KEYS.find((k) => node.get(k) instanceof Name) ?? "";
        out.set(name.value, { name: text(name), path: script === null ? null : { key, script: text(script) } });
    }
    return out;
}

function findFile(folder: string, name: string): string | null {
    for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
        const full = path.join(folder, entry.name);
        if (entry.isDirectory()) {
            const found = findFile(full, name);
            if (found !== null) return found;
        } else if (entry.name.toLowerCase() === name) return full;
    }
    return null;
}

export function main(argv: readonly string[]): number {
    const list = argv.includes("--list");
    const [output, ...sources] = argv.filter((a) => a !== "--list");
    if (output === undefined || !sources.length)
        exitWith("node tools/path_script_audit.ts <converter output> <source levels folder>... [--list]");
    const levels = path.join(output, "levels");
    const total = new Map<string, { named: number; kept: number; lost: number; absent: number }>();
    for (const level of fs.readdirSync(levels).sort()) {
        const ported = [`${level}.qb`, `${level}_career.qb`]
            .map((f) => path.join(levels, level, f))
            .filter((f) => fs.existsSync(f));
        const source = sources.map((s) => findFile(s, `${level.replace(/^thps\d_/, "")}.qb`)).find((f) => f !== null);
        if (!ported.length || !source) continue;
        const made = ported.map(readNodes);
        const here = new Map<string, { named: number; kept: number; lost: number; absent: number }>();
        for (const [id, node] of readNodes(source)) {
            if (node.path === null) continue;
            const found = made.map((m) => m.get(id)).filter((n) => n !== undefined);
            const what = !found.length ? "absent" : found.some((n) => n.path !== null) ? "kept" : "lost";
            for (const counts of [here, total]) {
                const row = counts.get(node.path.key) ?? { named: 0, kept: 0, lost: 0, absent: 0 };
                row.named += 1;
                row[what] += 1;
                counts.set(node.path.key, row);
            }
            if (list && what !== "kept")
                console.log(`  ${level}: ${what} ${node.name} ${node.path.key}=${node.path.script}`);
        }
        for (const [key, r] of here)
            console.log(`${level} ${key}: ${r.named} named, ${r.kept} kept, ${r.lost} lost, ${r.absent} absent`);
    }
    for (const [key, r] of total)
        console.log(`ALL ${key}: ${r.named} named, ${r.kept} kept, ${r.lost} lost, ${r.absent} absent`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
