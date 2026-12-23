// NOT ORIGINAL - (round TWIN7) the globals the engine reads by name: every call in src/ that reads a global symbol of a
// constant name - script::resolve_symbol / find_symbol / fetch_int_value / fetch_float / fetch_text / get_symbol_value /
// read_sub_struct / fetch_list (the free functions: one argument, the global's checksum) and the wrappers that pass a
// name on to one (READ_WRAPPERS) - with the name the constant spells. No script reads these: a ported career whose
// code never names one would keep THUG2's definition (TWIN6CAM: walk_camera_parameters, THUG1's flush_slerp_factor 12
// vs THUG2's 3). They are roots of each career's source definitions (tools/pipeline/menu_level/career_definitions.ts:
// a global the source game defines differently is brought and installed while the career runs, unless a host entry
// says the engine needs THUG2's form).
//
//     node tools/engine_read_globals.ts [--write] [--check]
//
// Prints the names with their call sites; --write puts the list in tools/pipeline/menu_level/engine_read_globals.json
// (the pipeline reads it - it doesn't read src/); --check fails when that file isn't what src/ gives (npm test runs it:
// engine_read_globals.test.ts). A name's constant is read as tools/engine_started_scripts.ts reads a script's.

import * as fs from "node:fs";
import * as path from "node:path";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { constantsOf, nthArgument, resolve } from "./engine_started_scripts.ts";

const ROOT = path.join(import.meta.dirname, "..");
export const LIST = path.join(ROOT, "tools", "pipeline", "menu_level", "engine_read_globals.json");

// The script runtime's readers of a global by its checksum (engine/script/param_struct.h): called as free functions
// (not a structure's member of the same name - `params->read_sub_struct(k, &s, 0)` reads the structure's own field).
export const READERS = [
    "resolve_symbol",
    "find_symbol",
    "fetch_int_value",
    "fetch_float",
    "fetch_text",
    "get_symbol_value",
    "read_sub_struct",
    "fetch_list",
];
// Functions that hand their argument `index` on to a reader as the global's name (each: where it reads it).
export const READ_WRAPPERS: Readonly<Record<string, number>> = {};

export interface Read {
    name: string; // the name (a checksum no comment names: #xxxxxxxx)
    sites: string[]; // the files of its reads (forward slashes, from src/)
    lines: string[]; // file:line of each read (printed only)
}

function listFiles(dir: string, out: string[] = []): string[] {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) listFiles(p, out);
        else if (/\.(cpp|h|hpp)$/.test(e.name)) out.push(p);
    }
    return out;
}

// Every global src/ reads by a constant name, sorted by name (case-insensitively, as the game's checksums). The script
// runtime itself (engine/script) is left out: its reads are of names it is handed.
export function engineReads(src = path.join(ROOT, "src")): Read[] {
    const files = listFiles(src).sort();
    const texts = new Map(files.map((f) => [f, fs.readFileSync(f, "utf-8")]));
    const shared = new Map<string, { name: string | null; hash: number } | null>();
    for (const text of texts.values())
        for (const [k, v] of constantsOf(text)) {
            const had = shared.get(k);
            if (had === undefined) shared.set(k, v);
            else if (had !== null && had.hash !== v.hash) shared.set(k, null);
            else if (had !== null && had.name === null && v.name !== null) shared.set(k, v);
        }
    const byHash = new Map<number, { name: string | null; sites: Set<string>; lines: Set<string> }>();
    const call = new RegExp(
        `(^|[^A-Za-z0-9_>.])((?:script::)?)(${[...READERS, ...Object.keys(READ_WRAPPERS)].join("|")})\\s*\\(`,
        "g",
    );
    for (const [f, text] of texts) {
        const rel = path.relative(src, f).split(path.sep).join("/");
        if (rel.startsWith("engine/script/")) continue;
        const local = constantsOf(text);
        for (const m of text.matchAll(call)) {
            const at = m.index + m[1]!.length;
            const lineStart = text.lastIndexOf("\n", at) + 1;
            const before = text.slice(lineStart, at);
            if (/^\s*(?:\/\/|\*)/.test(before)) continue;
            // (a declaration: a type before the name)
            if (
                /(?:\b(?:int|float|bool|void|auto|uint32_t|const char|Struct|Array|SymbolTableEntry)\s*\**\s*)$/.test(
                    before,
                )
            )
                continue;
            const open = at + m[0].length - m[1]!.length;
            const name = m[3]!;
            const index = READ_WRAPPERS[name] ?? 0;
            // (a free reader takes one argument; one with more is another function of the name)
            if (READ_WRAPPERS[name] === undefined && nthArgument(text, open, 1) !== "") continue;
            const arg = nthArgument(text, open, index);
            for (const v of resolve(arg, local, shared)) {
                const line = text.slice(0, at).split("\n").length;
                const e = byHash.get(v.hash) ?? { name: null, sites: new Set<string>(), lines: new Set<string>() };
                e.name ??= v.name;
                e.sites.add(rel);
                e.lines.add(`${rel}:${line}`);
                byHash.set(v.hash, e);
            }
        }
    }
    return [...byHash]
        .map(([hash, e]) => ({
            name: e.name ?? `#${hash.toString(16).padStart(8, "0")}`,
            sites: [...e.sites].sort(),
            lines: [...e.lines].sort(),
        }))
        .sort((a, b) => a.name.toLowerCase().localeCompare(b.name.toLowerCase()) || a.name.localeCompare(b.name));
}

// The list file's text (what --write writes).
export function listText(reads: readonly Read[]): string {
    const rows = reads.map(
        (s) =>
            `    {"name": ${JSON.stringify(s.name)}, "sites": [${s.sites.map((x) => JSON.stringify(x)).join(", ")}]}`,
    );
    return (
        `{\n  "comment": "Generated by tools/engine_read_globals.ts from the decomp's src/: the globals the engine reads by name. Don't edit - run it with --write.",\n` +
        `  "globals": [\n${rows.join(",\n")}\n  ]\n}\n`
    );
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values } = parseCli("engine_read_globals.ts [--write] [--check]", {
        args: argv,
        options: {
            write: { type: "boolean", default: false },
            check: { type: "boolean", default: false },
        },
    });
    const reads = engineReads();
    const text = listText(reads);
    if (values.write) {
        fs.writeFileSync(LIST, text);
        print(`engine_read_globals.ts: ${reads.length} names -> ${LIST}`);
        return 0;
    }
    if (values.check) {
        const have = fs.existsSync(LIST) ? fs.readFileSync(LIST, "utf-8").replace(/\r\n/g, "\n") : "";
        if (have !== text)
            exitWith(
                `engine_read_globals.ts: ${LIST} isn't src/'s list - run node tools/engine_read_globals.ts --write`,
            );
        print(`engine_read_globals.ts: ${reads.length} names, the list is current`);
        return 0;
    }
    for (const s of reads)
        print(`${s.name}  ${s.lines.slice(0, 3).join(" ")}${s.lines.length > 3 ? ` (+${s.lines.length - 3})` : ""}`);
    print(`${reads.length} names`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
