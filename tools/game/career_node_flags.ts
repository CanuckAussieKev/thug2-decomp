// NOT ORIGINAL - which ported careers' nodes are made without the components their scripts need. An object's model has
// lights only when its node carries UseModelLights (the model component's init, src/engine/objects/model_component_init.cpp
// configure_from_data), and a LevelObject / GameObject has a stream component only with SupportStreams (THUG2's
// gameobj_add_components). The level converters flag the level's nodes whose TriggerScript - itself or through the
// scripts it names - runs a model-light command / a stream member (core nodes.useModelLights / supportStreams). A
// ported career adds its own nodes and replaces level nodes of the same name with its copy (PortedCareer_AddNodes,
// src/game/skate/ported_career.cpp): a copy without the flag makes the object without the lights / the stream component,
// and the first such command reads through null (THPS4 London's garage peds: Obj_EnableAmbientLight in
// Lon_GarageLighting when the career loads London - round LONDONCRASH).
//
//   node tools/game/career_node_flags.ts [<overlay folder>] [--json]
//
// <overlay folder>: a thug2-decomp-data folder (default C:\Games\THUG2-1\thug2-decomp-data); THUG2's own scripts are
// read from its game's Data\scripts (the folder beside it). For every levels\<L>\<L>_career.json with a career node
// array: the career's nodes (as the engine makes them: a career node of a level node's name in its place) whose
// TriggerScript needs model lights / a stream component and that lack the flag. The scripts are the level's .ts, the
// career's .ts and THUG2's; a script needs a command if it runs it, or a script it calls or spawns runs it.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { MODEL_LIGHT_COMMANDS } from "thug2-level-converter-core/level_port/nodes.ts";
import { checksum } from "thug2-level-converter-core/level_port/qb.ts";
import { TABLE_MEMBERS } from "thug2-level-converter-core/level_port/thug2_members.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

type Json = unknown;
type Node = Record<string, Json>;

// A key of a node, its case ignored (the game's keys are checksums).
function get(node: Node, key: string): Json {
    const wanted = key.toLowerCase();
    for (const [k, v] of Object.entries(node)) if (k.toLowerCase() === wanted) return v;
    return undefined;
}

// A name or string value as text (a name is written "Name" or {"$name": ...}, a string {"$string": ...}).
function text(value: Json): string | null {
    if (typeof value === "string") return value;
    if (value !== null && typeof value === "object") {
        for (const k of ["$string", "$name", "$tr"]) {
            const v = (value as Record<string, Json>)[k];
            if (typeof v === "string") return v;
        }
    }
    return null;
}

// The node with the structures it includes merged in (a bare name naming a global structure: `"lon_inc_67": true`).
export function expandNode(node: Node, globals: Record<string, Json>): Node {
    const out: Node = {};
    const lower = new Map(Object.entries(globals).map(([k, v]) => [k.toLowerCase(), v]));
    for (const [k, v] of Object.entries(node)) {
        const inc = v === true ? lower.get(k.toLowerCase()) : undefined;
        if (inc !== undefined && inc !== null && typeof inc === "object" && !Array.isArray(inc)) {
            Object.assign(out, expandNode(inc as Node, globals));
        } else {
            out[k] = v;
        }
    }
    return out;
}

// A name as the game compares it: its checksum (8 hex digits).
export function key(name: string): string {
    return checksum(name).toString(16).padStart(8, "0");
}

// script("<name>", function* ...) blocks of a converted .ts: each script's name -> the scripts and commands it runs on
// its own object (keys): its calls (`yield* Name(`), the scripts it spawns there (SpawnScript / Obj_SpawnScript
// N.Name) and its own exception handlers (Obj_SetException scr=). A name used any other way (a parameter, a script run
// on another object) isn't followed: that ran THPS4's pros' thps4_ped_stand through the skater's handlers to load_level.
export function scriptNames(source: string): Map<string, Set<string>> {
    const out = new Map<string, Set<string>>();
    const starts = [...source.matchAll(/^script\("([^"]+)"/gm)];
    starts.forEach((m, i) => {
        const end = i + 1 < starts.length ? starts[i + 1]!.index : source.length;
        const body = source.slice(m.index + m[0].length, end);
        const used = new Set(
            [
                ...body.matchAll(/\byield\*\s*([A-Za-z_]\w*)\s*\(/g),
                ...body.matchAll(/\b(?:Obj_)?SpawnScript\(\s*N\.([A-Za-z_]\w*)/g),
                ...body.matchAll(/\bObj_SetException\(\{[^}]*?\bscr:\s*N\.([A-Za-z_]\w*)/gi),
            ].map((t) => key(t[1]!)),
        );
        const name = key(m[1]!);
        out.set(name, new Set([...(out.get(name) ?? []), ...used]));
    });
    return out;
}

// The scripts that run one of `commands`, themselves or through a script they name.
export function scriptsReaching(
    calls: ReadonlyMap<string, ReadonlySet<string>>,
    commands: ReadonlySet<number>,
): Set<string> {
    const wanted = new Set([...commands].map((c) => c.toString(16).padStart(8, "0")));
    const found = new Set<string>();
    for (const [name, used] of calls) if ([...used].some((u) => wanted.has(u))) found.add(name);
    let grew = true;
    while (grew) {
        grew = false;
        for (const [name, used] of calls) {
            if (!found.has(name) && [...used].some((u) => found.has(u))) {
                found.add(name);
                grew = true;
            }
        }
    }
    return found;
}

export const LIGHT_COMMANDS: ReadonlySet<number> = new Set(MODEL_LIGHT_COMMANDS.map((c) => checksum(c)));
export const STREAM_MEMBERS: ReadonlySet<number> = new Set(
    TABLE_MEMBERS.filter(([, component]) => component === "stream").map(([name]) => name),
);
// (gameobj_add_components makes a stream component only with SupportStreams; peds and cars always have one)
const STREAM_CLASSES = new Set(["levelobject", "gameobject"]);

export interface Missing {
    node: string;
    script: string;
    replaces: boolean; // a career copy of a level node (true) or a node of the career's own
    levelHadIt: boolean; // the level's node of that name carried the flag
}
export interface LevelCount {
    level: string;
    careerNodes: number;
    lights: Missing[]; // career nodes whose scripts set the model's lights, without UseModelLights
    streams: Missing[]; // career LevelObject / GameObject nodes whose scripts play streams, without SupportStreams
    levelLights: string[]; // the free-skate level's own nodes the same way (what the level converter's rule left)
    levelStreams: string[];
}

function nameKey(node: Node, field: string): string | null {
    const t = text(get(node, field));
    return t === null ? null : key(t);
}

export function countLevel(
    level: string,
    levelNodes: readonly Node[],
    careerNodes: readonly Node[],
    calls: ReadonlyMap<string, ReadonlySet<string>>,
): LevelCount {
    const lightScripts = scriptsReaching(calls, LIGHT_COMMANDS);
    const streamScripts = scriptsReaching(calls, STREAM_MEMBERS);
    const byName = new Map<string, Node>();
    for (const n of levelNodes) {
        const name = nameKey(n, "Name");
        if (name !== null) byName.set(name, n);
    }
    const out: LevelCount = {
        level,
        careerNodes: careerNodes.length,
        lights: [],
        streams: [],
        levelLights: [],
        levelStreams: [],
    };
    for (const node of levelNodes) {
        const script = nameKey(node, "TriggerScript");
        if (script === null) continue;
        const name = text(get(node, "Name")) ?? "?";
        if (lightScripts.has(script) && get(node, "UseModelLights") === undefined) out.levelLights.push(name);
        const cls = text(get(node, "Class"))?.toLowerCase() ?? null;
        if (
            cls !== null &&
            STREAM_CLASSES.has(cls) &&
            streamScripts.has(script) &&
            get(node, "SupportStreams") === undefined
        )
            out.levelStreams.push(name);
    }
    for (const node of careerNodes) {
        const name = nameKey(node, "Name");
        const script = nameKey(node, "TriggerScript");
        if (name === null || script === null) continue;
        const there = byName.get(name);
        const entry = (flag: string): Missing => ({
            node: text(get(node, "Name")) ?? name,
            script: text(get(node, "TriggerScript")) ?? script,
            replaces: there !== undefined,
            levelHadIt: there !== undefined && get(there, flag) !== undefined,
        });
        if (lightScripts.has(script) && get(node, "UseModelLights") === undefined)
            out.lights.push(entry("UseModelLights"));
        const cls = text(get(node, "Class"))?.toLowerCase() ?? null;
        if (
            cls !== null &&
            STREAM_CLASSES.has(cls) &&
            streamScripts.has(script) &&
            get(node, "SupportStreams") === undefined
        )
            out.streams.push(entry("SupportStreams"));
    }
    return out;
}

function globalsOf(file: string): Record<string, Json> | null {
    if (!fs.existsSync(file)) return null;
    return (JSON.parse(fs.readFileSync(file, "utf8")) as { globals?: Record<string, Json> }).globals ?? {};
}

function arrayOf(globals: Record<string, Json>, suffix: string): Node[] | null {
    for (const [k, v] of Object.entries(globals)) {
        if (k.toLowerCase().endsWith(suffix) && Array.isArray(v)) return v as Node[];
    }
    return null;
}

function tsFiles(folder: string): string[] {
    if (!fs.existsSync(folder)) return [];
    const out: string[] = [];
    for (const e of fs.readdirSync(folder, { withFileTypes: true })) {
        const p = path.join(folder, e.name);
        if (e.isDirectory()) out.push(...tsFiles(p));
        else if (e.name.toLowerCase().endsWith(".ts")) out.push(p);
    }
    return out;
}

function addCalls(into: Map<string, Set<string>>, file: string): void {
    for (const [k, v] of scriptNames(fs.readFileSync(file, "utf8")))
        into.set(k, new Set([...(into.get(k) ?? []), ...v]));
}

export function countOverlay(overlay: string): LevelCount[] {
    const thug2 = new Map<string, Set<string>>();
    for (const f of tsFiles(path.join(overlay, "..", "Data", "scripts"))) addCalls(thug2, f);
    for (const f of tsFiles(path.join(overlay, "scripts"))) addCalls(thug2, f);
    const out: LevelCount[] = [];
    const levels = path.join(overlay, "levels");
    for (const level of fs.readdirSync(levels).sort()) {
        const careerGlobals = globalsOf(path.join(levels, level, `${level}_career.json`));
        const career = careerGlobals === null ? null : arrayOf(careerGlobals, "_career_nodes");
        if (careerGlobals === null || career === null) continue;
        const levelGlobals = globalsOf(path.join(levels, level, `${level}.json`)) ?? {};
        const own = (arrayOf(levelGlobals, "_nodearray") ?? []).map((n) => expandNode(n, levelGlobals));
        const calls = new Map([...thug2].map(([k, v]) => [k, new Set(v)]));
        for (const f of [`${level}.ts`, `${level}_career.ts`]) {
            const p = path.join(levels, level, f);
            if (fs.existsSync(p)) addCalls(calls, p);
        }
        out.push(
            countLevel(
                level,
                own,
                career.map((n) => expandNode(n, careerGlobals)),
                calls,
            ),
        );
    }
    return out;
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        options: { json: { type: "boolean" } },
        allowPositionals: true,
    });
    const overlay = positionals[0] ?? "C:/Games/THUG2-1/thug2-decomp-data";
    const counts = countOverlay(overlay);
    if (values.json) {
        console.log(JSON.stringify(counts, null, 2));
        return 0;
    }
    let lights = 0;
    let streams = 0;
    const line = (m: Missing): string =>
        `    ${m.node} (${m.script}${m.replaces ? `; replaces the level's node, which ${m.levelHadIt ? "has" : "hasn't"} it` : ""})`;
    for (const c of counts) {
        lights += c.lights.length;
        streams += c.streams.length;
        console.log(
            `${c.level}: ${c.careerNodes} career nodes; without UseModelLights ${c.lights.length}, without SupportStreams ${c.streams.length} (the level's own nodes: ${c.levelLights.length} / ${c.levelStreams.length})`,
        );
        for (const m of c.lights) console.log(`  lights:${line(m)}`);
        for (const m of c.streams) console.log(`  streams:${line(m)}`);
        for (const m of c.levelLights) console.log(`  level lights:    ${m}`);
        for (const m of c.levelStreams) console.log(`  level streams:    ${m}`);
    }
    console.log(
        `all careers (${counts.length} levels): without UseModelLights ${lights}, without SupportStreams ${streams}`,
    );
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
