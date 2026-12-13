// NOT ORIGINAL - the kills that look for their restart from the script's node (round SHPRETRY). KillSkater with neither
// node= nor prefix= takes the first restart linked from the node its script runs on (src/game/rider/rider.cpp, the
// original's 0x005835D0); SK3_KillSkater / _Water / _Pungee without nodename= end in that KillSkater
// (SK3_Killskater_Finish3, THUG2's sk4_scripts). A script that runs on no node - a level or goal script, a script
// spawned without a node, or SK3_Killskater_Finish3 itself when the kill is cut short (its OnExitRun,
// SK3_Killskater_Finish2, makes the skater go to Finish3 on the skater's own script, which runs on no node, with
// nodename = kill_skater_nodename: the integer 0 until a kill sets a name) - looks from node 0, which isn't there. The
// original read that missing node through null; the engine now reads a missing node as one with nothing in it
// (src/engine/script/nodes.cpp), so these kills find no restart instead of crashing.
//
//   node tools/game/kill_node_audit.ts [<game folder>] [--json]
//
// <game folder>: a game's root (default C:\Games\THUG2-1): its Data\levels and its thug2-decomp-data\levels (the
// overlay's ported and THUG2 levels) are read - every <level>.ts / <level>_career.ts and the node arrays in the .json
// beside them. Per file: the kill calls with no node of their own, and how many of them are in scripts that run on no
// node - no node names them as its TriggerScript, nor does any script that one calls in line (they look from no node
// even when not cut short; a script reached only through SpawnScript or another level's call is counted too).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

// The kill commands that end in KillSkater's restart search (THUG2's skater member and sk4_scripts' kill scripts).
const KILL_NAMES = ["killskater", "sk3_killskater", "sk3_killskater_water", "sk3_killskater_pungee"];
// The parameters that give a kill its own restart (KillSkater node= / prefix=, the SK3 scripts' nodename=).
const NODE_PARAMS = /\b(node|nodename|prefix)\s*:/i;

export interface KillCall {
    script: string;
    line: number;
    args: string;
}

export interface FileReport {
    file: string;
    kills: number; // kill calls
    withoutNode: KillCall[]; // of them, with no node= / nodename= / prefix=
    offNode: KillCall[]; // of those, in scripts that run on no node
}

// The arguments of the call whose "(" is at `open` (balanced; strings skipped), or null when unbalanced.
function callArgs(source: string, open: number): string | null {
    let depth = 0;
    let quote = "";
    for (let i = open; i < source.length; i++) {
        const c = source[i];
        if (quote) {
            if (c === "\\") i++;
            else if (c === quote) quote = "";
            continue;
        }
        if (c === '"' || c === "'" || c === "`") quote = c;
        else if (c === "(") depth++;
        else if (c === ")" && --depth === 0) return source.slice(open + 1, i);
    }
    return null;
}

/** The kill calls of a TypeScript script file, each with the script it is in. */
export function killCalls(source: string): KillCall[] {
    const calls: KillCall[] = [];
    const scripts = [...source.matchAll(/^script\("([^"]+)"/gm)].map((m) => ({ name: m[1], at: m.index }));
    const call = /yield\*\s+([A-Za-z0-9_]+)\(/g;
    for (const m of source.matchAll(call)) {
        if (!KILL_NAMES.includes((m[1] ?? "").toLowerCase())) continue;
        const args = callArgs(source, m.index + m[0].length - 1);
        if (args === null) continue;
        const owner = scripts.filter((s) => s.at < m.index).at(-1);
        const line = source.slice(0, m.index).split("\n").length;
        calls.push({ script: owner?.name ?? "", line, args: args.replace(/\s+/g, " ").trim() });
    }
    return calls;
}

/** The script names the node arrays of a .json name as a TriggerScript (lower case). */
export function triggerScripts(json: string): Set<string> {
    const names = new Set<string>();
    for (const m of json.matchAll(/"TriggerScript"\s*:\s*(?:"([^"]+)"|\{\s*"\$name"\s*:\s*"([^"]+)")/gi)) {
        names.add((m[1] ?? m[2] ?? "").toLowerCase());
    }
    return names;
}

/** The scripts that run on a node (lower case): those a node names as its TriggerScript and, from them, every script
 * they call in line (a call runs in the caller's script, on its node; a spawned script doesn't, and isn't followed).
 * `sources`: the script files whose calls count (a level's and its career's). */
export function onNodeScripts(sources: readonly string[], triggers: Set<string>): Set<string> {
    const calls = new Map<string, Set<string>>();
    for (const source of sources) {
        const scripts = [...source.matchAll(/^script\("([^"]+)"/gm)];
        scripts.forEach((m, i) => {
            const body = source.slice(m.index, scripts[i + 1]?.index ?? source.length);
            const name = (m[1] ?? "").toLowerCase();
            const callees = calls.get(name) ?? new Set<string>();
            for (const c of body.matchAll(/yield\*\s+([A-Za-z0-9_]+)\(/g)) callees.add((c[1] ?? "").toLowerCase());
            calls.set(name, callees);
        });
    }
    const reached = new Set<string>();
    const queue = [...triggers];
    for (let name = queue.pop(); name !== undefined; name = queue.pop()) {
        if (reached.has(name)) continue;
        reached.add(name);
        for (const callee of calls.get(name) ?? []) queue.push(callee);
    }
    return reached;
}

/** One file's report: its kills, those with no node of their own, and those of them in scripts that run on no node.
 * `onNode`: the scripts that run on a node (onNodeScripts). */
export function reportFile(file: string, source: string, onNode: Set<string>): FileReport {
    const kills = killCalls(source);
    const withoutNode = kills.filter((k) => !NODE_PARAMS.test(k.args));
    const offNode = withoutNode.filter((k) => !onNode.has(k.script.toLowerCase()));
    return { file, kills: kills.length, withoutNode, offNode };
}

function levelFiles(root: string): string[] {
    if (!fs.existsSync(root)) return [];
    const out: string[] = [];
    for (const level of fs.readdirSync(root, { withFileTypes: true })) {
        if (!level.isDirectory()) continue;
        const dir = path.join(root, level.name);
        for (const f of fs.readdirSync(dir)) if (f.toLowerCase().endsWith(".ts")) out.push(path.join(dir, f));
    }
    return out.sort();
}

/** Every level script file of a game folder (Data\levels, then the overlay's), reported. */
export function audit(game: string): FileReport[] {
    const files = [
        ...levelFiles(path.join(game, "Data", "levels")),
        ...levelFiles(path.join(game, "thug2-decomp-data", "levels")),
    ];
    const reports: FileReport[] = [];
    const read = (f: string): string => (fs.existsSync(f) ? fs.readFileSync(f, "utf8") : "");
    for (const file of files) {
        const source = read(file);
        // A level and its career share their nodes and scripts (the career's nodes join the level's, its scripts call
        // the level's and are named by its nodes).
        const base = file.replace(/(_career)?\.ts$/i, "");
        const sources = [read(`${base}.ts`), read(`${base}_career.ts`)];
        const triggers = triggerScripts(read(`${base}.json`) + read(`${base}_career.json`));
        const report = reportFile(path.relative(game, file), source, onNodeScripts(sources, triggers));
        if (report.kills > 0) reports.push(report);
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
    let kills = 0;
    let without = 0;
    let off = 0;
    for (const r of reports) {
        kills += r.kills;
        without += r.withoutNode.length;
        off += r.offNode.length;
        if (r.withoutNode.length > 0) {
            console.log(
                `${r.file}: ${r.kills} kills, ${r.withoutNode.length} with no node, ${r.offNode.length} of them in scripts on no node`,
            );
            for (const k of r.offNode) console.log(`    ${k.script} (line ${k.line}): ${k.args || "(no arguments)"}`);
        }
    }
    console.log(
        `total: ${kills} kill calls in ${reports.length} files; ${without} with no node of their own (each looks from no node when` +
            ` cut short); ${off} in scripts that run on no node (they look from no node every time)`,
    );
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
