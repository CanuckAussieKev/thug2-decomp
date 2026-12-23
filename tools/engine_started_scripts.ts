// NOT ORIGINAL - (round SRCDEFS2) the scripts the engine starts by name: every call in src/ that runs, spawns or picks a
// script of a constant name - script::spawn_script / launch_script / run_script_once and the wrappers that pass a name
// on (a module's get_run, the model viewer's spawn_script_if_exists...), ported_career::hook_script and the minigame's
// panel_script - with the name the constant spells. A ported career's code doesn't call these; the engine does, so they
// are roots of each career's source-definitions closure (tools/pipeline/menu_level/career_resolution.ts: a name the source
// game defines differently is brought and installed while the career runs, unless a host entry says the engine needs
// THUG2's form).
//
//     node tools/engine_started_scripts.ts [--write] [--check]
//
// Prints the names with their call sites; --write puts the list in tools/pipeline/menu_level/engine_started_scripts.json
// (the pipeline reads it - it doesn't read src/); --check fails when that file isn't what src/ gives (npm test runs it:
// engine_started_scripts.test.ts).
//
// What a call's name argument may be: a string literal, name_hash("...") / hash_from_text("..."), a 0x........ literal,
// a constant (`constexpr uint32_t kName = 0x........; // Name` - the comment's name when its checksum is the value -,
// `= name_hash("...")`...) of the call's file or, when every file defining it agrees, of another (a header's), a
// `cond ? a : b` of those, or a hook_script("...", k) call. A parameter or a value read at run time isn't a constant:
// not listed (a name the data gives - a goal's own *_script - is the career's code already).

import * as fs from "node:fs";
import * as path from "node:path";
import { checksum } from "thug2-level-converter-core/level_port/qb.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const ROOT = path.join(import.meta.dirname, "..");
export const LIST = path.join(ROOT, "tools", "pipeline", "menu_level", "engine_started_scripts.json");

// The functions whose first argument is a script the call runs, spawns or picks by name.
export const RUNNERS = [
    "spawn_script",
    "launch_script",
    "run_script_once",
    "spawn_script_if_exists",
    "run_script_with",
    "get_run",
    "hook_script",
    "panel_script",
    "get_request", // (round TWIN6: the skate module's game flow - StandardGameFlow, InitializeGameFlow, ChangeLevelGameFlow)
];
// (round T1CASBODY) The functions that hand a script on as another argument (its index): a model's build script - the
// script ModelAssembler::get_build runs on itself to make a model from an appearance (create_model_from_appearance, the
// default; preload_ / color_ / scale_ / hide_model_from_appearance, set_uv_from_appearance,
// replace_cutscene_skater_from_appearance) - given to get_build, MeshInstanceModule::set_up_mesh_from_profile /
// rebuild_from_profile and the appearance commands' refresh_skater. Left out, a career's closure never reached the
// skater's build script: the source game's (THUG1's casutils) wasn't brought, and THUG2's ran on its parts.
export const ARGUMENT_RUNNERS: Readonly<Record<string, number>> = {
    get_build: 3,
    set_up_mesh_from_profile: 3,
    rebuild_from_profile: 1,
    refresh_skater: 1,
};

export interface Started {
    name: string; // the name (a checksum no comment names: #xxxxxxxx)
    sites: string[]; // the files of its calls (forward slashes, from src/)
    lines: string[]; // file:line of each call (printed; not in the list file - it would change with every edit)
    hook: boolean; // started through ported_career::hook_script (or the minigame's panel_script): a career's
    // `<script_prefix><name>` runs in its place when the career defines one
}

// A constant's value: its name when the source spells it, else its checksum.
type Value = { name: string | null; hash: number };

function fromLiteral(text: string): Value | null {
    const t = text.trim();
    let m = /^"([A-Za-z0-9_]+)"$/.exec(t);
    if (m) return { name: m[1]!, hash: checksum(m[1]!) };
    m = /^(?:[a-z_]+::)*(?:name_hash|hash_from_text)\(\s*"([A-Za-z0-9_]+)"\s*\)$/.exec(t);
    if (m) return { name: m[1]!, hash: checksum(m[1]!) };
    m = /^(?:[a-z_]+::)*Name\s*\{\s*"([A-Za-z0-9_]+)"\s*\}$/.exec(t);
    if (m) return { name: m[1]!, hash: checksum(m[1]!) };
    return null;
}

// A hex value with the line's comment: the comment's first word when it spells the value (`// Name`, `// "name"`).
function fromHex(hex: string, comment: string): Value {
    const hash = Number.parseInt(hex, 16) >>> 0;
    const m = /^\s*\/\/\s*"?([A-Za-z_][A-Za-z0-9_]*)/.exec(comment);
    return { name: m && checksum(m[1]!) === hash ? m[1]! : null, hash };
}

// The uint32_t constants a file defines.
export function constantsOf(text: string): Map<string, Value> {
    const out = new Map<string, Value>();
    const re =
        /(?:constexpr|const)\s+(?:uint32_t|auto|(?:[a-z_]+::)*Name)\s+(k[A-Za-z0-9_]+)\s*(?:=\s*([^;\n]+?)|\{\s*([^;\n]+?)\s*\})\s*;([^\n]*)/g;
    for (const m of text.matchAll(re)) {
        const expr = (m[2] ?? m[3] ?? "").trim();
        const hex = /^(?:[a-z_]+::)*(?:Name\s*\{\s*)?0x([0-9A-Fa-f]{1,8})u?\s*\}?$/.exec(expr);
        const v = hex ? fromHex(hex[1]!, m[4] ?? "") : fromLiteral(expr);
        if (v) out.set(m[1]!, v);
    }
    return out;
}

// A call's argument `index` (0: the first - the text up to its first top-level comma or the call's close; "" when the
// call has fewer).
export function nthArgument(text: string, open: number, index = 0): string {
    let depth = 0;
    let quoted = false;
    let start = open;
    let n = 0;
    for (let i = open; i < text.length; i++) {
        const c = text[i]!;
        if (quoted) {
            if (c === "\\") i++;
            else if (c === '"') quoted = false;
            continue;
        }
        if (c === '"') quoted = true;
        else if (c === "(" || c === "{" || c === "[") depth++;
        else if (c === ")" || c === "}" || c === "]") {
            if (depth === 0) return n === index ? text.slice(start, i) : "";
            depth--;
        } else if (c === "," && depth === 0) {
            if (n === index) return text.slice(start, i);
            n++;
            start = i + 1;
        }
    }
    return "";
}

// An argument's names (a ternary's both), or [] when it isn't a constant.
export function resolve(
    arg: string,
    local: ReadonlyMap<string, Value>,
    shared: ReadonlyMap<string, Value | null>,
): Value[] {
    const t = arg
        .trim()
        .replace(/^\((.*)\)$/s, "$1")
        // (a constant wrapped as a name: checksums::Name{kX})
        .replace(/^(?:[a-z_]+::)*Name\s*\{\s*(k[A-Za-z0-9_]+)\s*\}$/, "$1");
    const hook = /^(?:[a-z_]+::)*hook_script\(\s*"([A-Za-z0-9_]+)"/.exec(t);
    if (hook) return [{ name: hook[1]!, hash: checksum(hook[1]!) }];
    const q = splitTernary(t);
    if (q) return [...resolve(q[0], local, shared), ...resolve(q[1], local, shared)];
    const lit = fromLiteral(t);
    if (lit) return [lit];
    const hex = /^0x([0-9A-Fa-f]{8})u?$/.exec(t);
    if (hex) return [fromHex(hex[1]!, "")];
    const id = /^(?:[A-Za-z_]+::)*(k[A-Za-z0-9_]+)$/.exec(t);
    if (id) {
        const v = local.get(id[1]!) ?? shared.get(id[1]!);
        if (v) return [v];
    }
    return [];
}

// `cond ? a : b` at the top level: [a, b].
function splitTernary(t: string): [string, string] | null {
    let depth = 0;
    let quoted = false;
    let question = -1;
    for (let i = 0; i < t.length; i++) {
        const c = t[i]!;
        if (quoted) {
            if (c === '"') quoted = false;
            continue;
        }
        if (c === '"') quoted = true;
        else if ("({[".includes(c)) depth++;
        else if (")}]".includes(c)) depth--;
        else if (depth === 0 && c === "?" && question < 0) question = i;
        else if (depth === 0 && c === ":" && question >= 0 && t[i + 1] !== ":" && t[i - 1] !== ":")
            return [t.slice(question + 1, i), t.slice(i + 1)];
    }
    return null;
}

function listFiles(dir: string, out: string[] = []): string[] {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) listFiles(p, out);
        else if (/\.(cpp|h|hpp)$/.test(e.name)) out.push(p);
    }
    return out;
}

// Every script src/ starts by a constant name, sorted by name (case-insensitively, as the game's checksums).
export function engineStarted(src = path.join(ROOT, "src")): Started[] {
    const files = listFiles(src).sort();
    const texts = new Map(files.map((f) => [f, fs.readFileSync(f, "utf-8")]));
    // (a constant every defining file agrees on: usable from another file - a header's)
    const shared = new Map<string, Value | null>();
    for (const text of texts.values())
        for (const [k, v] of constantsOf(text)) {
            const had = shared.get(k);
            if (had === undefined) shared.set(k, v);
            else if (had !== null && had.hash !== v.hash) shared.set(k, null);
            else if (had !== null && had.name === null && v.name !== null) shared.set(k, v);
        }
    const byHash = new Map<number, { name: string | null; sites: Set<string>; lines: Set<string>; hook: boolean }>();
    const call = new RegExp(
        `(?<![A-Za-z0-9_])(${[...RUNNERS, ...Object.keys(ARGUMENT_RUNNERS)].join("|")})\\s*\\(`,
        "g",
    );
    for (const [f, text] of texts) {
        const local = constantsOf(text);
        const rel = path.relative(src, f).split(path.sep).join("/");
        for (const m of text.matchAll(call)) {
            const at = m.index;
            // (a declaration or definition of the runner itself: its first argument is a parameter)
            const before = text.slice(text.lastIndexOf("\n", at) + 1, at);
            if (/^\s*(?:\/\/|\*)/.test(before)) continue;
            const arg = nthArgument(text, at + m[0].length, ARGUMENT_RUNNERS[m[1]!] ?? 0);
            const hook =
                m[1] === "hook_script" || m[1] === "panel_script" || /^\s*(?:[a-z_]+::)*hook_script\(/.test(arg);
            for (const v of resolve(arg, local, shared)) {
                const line = text.slice(0, at).split("\n").length;
                const e = byHash.get(v.hash) ?? {
                    name: null,
                    sites: new Set<string>(),
                    lines: new Set<string>(),
                    hook,
                };
                e.name ??= v.name;
                e.sites.add(rel);
                e.lines.add(`${rel}:${line}`);
                e.hook ||= hook;
                byHash.set(v.hash, e);
            }
        }
    }
    return [...byHash]
        .map(([hash, e]) => ({
            name: e.name ?? `#${hash.toString(16).padStart(8, "0")}`,
            sites: [...e.sites].sort(),
            lines: [...e.lines].sort(),
            hook: e.hook,
        }))
        .sort((a, b) => a.name.toLowerCase().localeCompare(b.name.toLowerCase()) || a.name.localeCompare(b.name));
}

// The list file's text (what --write writes).
export function listText(started: readonly Started[]): string {
    const rows = started.map(
        (s) =>
            `    {"name": ${JSON.stringify(s.name)}, ${s.hook ? `"hook": true, ` : ""}"sites": [${s.sites.map((x) => JSON.stringify(x)).join(", ")}]}`,
    );
    return (
        `{\n  "comment": "Generated by tools/engine_started_scripts.ts from the decomp's src/: the scripts the engine starts by name (hook: through ported_career::hook_script). Don't edit - run it with --write.",\n` +
        `  "scripts": [\n${rows.join(",\n")}\n  ]\n}\n`
    );
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values } = parseCli("engine_started_scripts.ts [--write] [--check]", {
        args: argv,
        options: {
            write: { type: "boolean", default: false },
            check: { type: "boolean", default: false },
        },
    });
    const started = engineStarted();
    const text = listText(started);
    if (values.write) {
        fs.writeFileSync(LIST, text);
        print(`engine_started_scripts.ts: ${started.length} names -> ${LIST}`);
        return 0;
    }
    if (values.check) {
        const have = fs.existsSync(LIST) ? fs.readFileSync(LIST, "utf-8").replace(/\r\n/g, "\n") : "";
        if (have !== text)
            exitWith(
                `engine_started_scripts.ts: ${LIST} isn't src/'s list - run node tools/engine_started_scripts.ts --write`,
            );
        print(`engine_started_scripts.ts: ${started.length} names, the list is current`);
        return 0;
    }
    for (const s of started)
        print(
            `${s.name}${s.hook ? " (hook)" : ""}  ${s.lines.slice(0, 3).join(" ")}${s.lines.length > 3 ? ` (+${s.lines.length - 3})` : ""}`,
        );
    print(`${started.length} names`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
