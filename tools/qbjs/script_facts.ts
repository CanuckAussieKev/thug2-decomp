// NOT ORIGINAL - (round EDHINTS) what the level editor's Script panel and VS Code know about the commands a level's
// script file calls, made from the player's own game files: every command the game's .qb files call or define - a C
// function (core's level_port/thug2_cfuncs.ts), a script (where it is defined, its defaults, the parameters it reads),
// a member function (core's level_port/thug2_members.ts: the components that take it) - with each named argument and
// the types the game's calls give it, the unnamed values and the names passed bare (flags), how many calls, and
// whether it waits. Nothing of the game is shipped: the editor runs this from its tools folder (editor-tools\pipeline\
// script_facts\, tools/editor_tools.ts) on the player's machine the first time its Script panel opens in a session
// (src/editor/level_editor_script_hints.h); a run whose game files haven't changed since the last one only writes the
// VS Code files again.
//
//   node tools/qbjs/script_facts.ts --game <folder> [--out <folder>] [--layouts <folder>] [--force]
//
// Writes into <out> (default <game>\thug2-decomp-ts\editor): facts.txt - the panel's (FACTS_HEADER, read by
// script_text::parse_facts) - and into <layouts> (default <game>\thug2-decomp-layouts), for VS Code beside the level
// script files: types\qb.d.ts (the "qb" module - docs/qb-ts.md), types\commands.d.ts (the commands, typed from the
// facts) and tsconfig.json. Waits: a C function or member function waits when its name says so (Wait..., Block - the
// rule script_rules::endless_loops uses) or the game was seen waiting in it ([debug] ts_types=1's recording,
// thug2-decomp-ts\types-recorded.json); a script when something it calls (through scripts) waits; "maybe" when it
// calls a command named by a parameter and nothing that surely waits.
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join, sep } from "node:path";
import { checksum } from "thug2-level-converter-core/level_port/qbts/checksum.ts";
import {
    careerSourceScripts,
    gameRoot,
    overlayFolders,
    qbVersions,
} from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import type { Expr, Field, ModuleIR, Statement } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { CFUNC_NAMES, ENGINE_CFUNC_NAMES } from "thug2-level-converter-core/level_port/thug2_cfuncs.ts";
import { NAMED_MEMBERS, TABLE_MEMBERS } from "thug2-level-converter-core/level_port/thug2_members.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";

export const FACTS_VERSION = 1;
export const FACTS_HEADER = `thug2-decomp script facts ${FACTS_VERSION}`;

// site -> type -> count (the recorded file's shape - tools/qbjs/types.ts reads it too)
export type Counts = Map<string, Map<string, number>>;

const LITERAL_TYPES: Record<number, string> = {
    1: "int",
    2: "float",
    3: "string",
    4: "localstring",
    5: "pair",
    6: "vector",
    13: "name",
};
const hex = (n: number) => (n >>> 0).toString(16).padStart(8, "0");

// A value's type where the .qb file shows it (undefined: only known when it runs - a parameter, an expression...).
export function staticType(x: Expr): string | undefined {
    switch (x.kind) {
        case "literal":
            return LITERAL_TYPES[x.value.type];
        case "structure":
            return "struct";
        case "array": {
            const first = x.items[0];
            const inner = first ? staticType(first) : "empty";
            return `array<${inner ?? "unknown"}>`;
        }
        case "inlineScript":
            return "script";
        case "randomRange":
            return "float";
        default:
            return undefined;
    }
}

export function readRecorded(path: string): Counts {
    const counts: Counts = new Map();
    if (!existsSync(path)) return counts;
    const sites = (JSON.parse(readFileSync(path, "utf8")) as { sites?: Record<string, Record<string, number>> }).sites;
    for (const [site, types] of Object.entries(sites ?? {}))
        for (const [type, n] of Object.entries(types)) {
            let m = counts.get(site);
            if (!m) {
                m = new Map();
                counts.set(site, m);
            }
            m.set(type, (m.get(type) ?? 0) + Number(n));
        }
    return counts;
}

export type FactKind = "cfunc" | "script" | "member" | "other";
export type Waits = "yes" | "no" | "maybe";
export type FieldFact = { name: string; types: Map<string, number>; calls: number; value?: string; read?: boolean };
export type CommandFact = {
    name: string;
    kind: FactKind;
    calls: number;
    waits: Waits;
    where: string[]; // a script's modules
    components: string[]; // a member function's
    fields: Map<number, FieldFact>; // by checksum
    values: Map<string, number>; // the unnamed values' types
    flags: Map<number, number>; // names passed bare, by checksum
};

const inc = (m: Map<string, number>, key: string, n = 1) => m.set(key, (m.get(key) ?? 0) + n);
const incN = (m: Map<number, number>, key: number, n = 1) => m.set(key, (m.get(key) ?? 0) + n);

// The name rule for a command that isn't a script: it makes the calling script wait (Wait, WaitOneGameFrame,
// Obj_WaitMove, Block...).
export const waitsByName = (name: string): boolean => /wait/i.test(name) || name.toLowerCase() === "block";

export type Facts = { commands: Map<number, CommandFact>; names: Map<number, string> };

// The facts of a set of modules (one version of each game file) and the game's recording.
export function scriptFacts(modules: ModuleIR[], recorded: Counts = new Map()): Facts {
    const names = new Map<number, string>();
    for (const m of modules) for (const [n, s] of Object.entries(m.names ?? {})) names.set(Number(n) >>> 0, s);
    const cfuncs = new Set<number>();
    for (const s of [...CFUNC_NAMES, ...ENGINE_CFUNC_NAMES]) {
        const n = checksum(s) >>> 0;
        names.set(n, s);
        cfuncs.add(n);
    }
    const members = new Map<number, Set<string>>();
    for (const [n, component] of TABLE_MEMBERS) {
        const set = members.get(n >>> 0) ?? new Set<string>();
        set.add(component);
        members.set(n >>> 0, set);
    }
    for (const [s, components] of NAMED_MEMBERS) {
        const n = checksum(s) >>> 0;
        names.set(n, s);
        const set = members.get(n) ?? new Set<string>();
        for (const c of components) set.add(c);
        members.set(n, set);
    }
    const nameOf = (n: number) => names.get(n >>> 0) ?? `_0x${hex(n)}`;

    const commands = new Map<number, CommandFact>();
    const fact = (n: number): CommandFact => {
        let f = commands.get(n >>> 0);
        if (!f) {
            f = {
                name: "",
                kind: "other",
                calls: 0,
                waits: "no",
                where: [],
                components: [],
                fields: new Map(),
                values: new Map(),
                flags: new Map(),
            };
            commands.set(n >>> 0, f);
        }
        return f;
    };
    const fieldOf = (f: CommandFact, n: number): FieldFact => {
        let x = f.fields.get(n >>> 0);
        if (!x) {
            x = { name: "", types: new Map(), calls: 0 };
            f.fields.set(n >>> 0, x);
        }
        return x;
    };
    // a script's callees (scripts' names; -1: one named at run time)
    const callees = new Map<number, Set<number>>();
    let current = 0;
    const called = (n: number) => callees.get(current)?.add(n === -1 ? -1 : n >>> 0);

    const argumentsOf = (cmd: number, fields: Field[]) => {
        const f = fact(cmd);
        ++f.calls;
        const seen = new Set<number>();
        for (const x of fields) {
            if ("spread" in x) continue;
            if ("kind" in x) {
                for (const branch of x.branches) for (const y of branch) if ("value" in y) values(y.value);
                continue;
            }
            values(x.value);
            const t = staticType(x.value);
            if (x.name) {
                const field = fieldOf(f, x.name);
                if (!seen.has(x.name)) ++field.calls;
                seen.add(x.name);
                if (t) inc(field.types, t);
            } else if (x.value.kind === "literal" && x.value.value.type === 13) {
                incN(f.flags, x.value.value.bits);
            } else if (t) inc(f.values, t);
        }
    };
    const values = (x: Expr | undefined): void => {
        if (!x) return;
        if (x.kind === "parameter") {
            const f = commands.get(current);
            if (f?.kind === "script") fieldOf(f, x.name).read = true;
        }
        if (x.kind === "binary") [x.left, x.right].forEach(values);
        if (x.kind === "expressionResult") values(x.value);
        if (x.kind === "randomChoice") x.choices.forEach(values);
        if (x.kind === "array") x.items.forEach(values);
        if (x.kind === "structure") for (const f of x.fields) if ("value" in f) values(f.value);
        if (x.kind === "functionCall") {
            argumentsOf(x.name, x.fields);
            called(x.name);
        }
        if (x.kind === "inlineScript") statements(x.body);
    };
    const statements = (xs: Statement[]): void => {
        for (const x of xs) {
            if (x.kind === "call") {
                if (x.name && x.via === undefined && !x.byExpr) {
                    argumentsOf(x.name, x.fields);
                    called(x.name);
                } else {
                    called(-1);
                    for (const f of x.fields) if ("value" in f) values(f.value);
                }
                values(x.byExpr);
                values(x.onExpr);
            } else if (x.kind === "assign") values(x.value);
            else if (x.kind === "if") {
                if (x.condition.kind === "call") statements([x.condition]);
                else if (x.condition.kind === "assign") values(x.condition.value);
                else values(x.condition);
                statements(x.yes);
                statements(x.no);
            } else if (x.kind === "loop") statements(x.body);
            else if (x.kind === "randomBlock") x.branches.forEach(statements);
            else if (x.kind === "switch") {
                for (const c of x.cases) statements(c.body);
                if (x.fallback) statements(x.fallback);
            } else if (x.kind === "return") for (const f of x.fields) if ("value" in f) values(f.value);
        }
    };
    // the scripts first (so a parameter read counts for its own script), then their bodies
    for (const module of modules)
        for (const d of module.definitions) {
            if (d.kind !== "script") continue;
            const f = fact(d.name);
            f.kind = "script";
            if (!f.where.includes(module.source)) f.where.push(module.source);
        }
    for (const module of modules)
        for (const d of module.definitions) {
            current = 0;
            if (d.kind === "global") {
                values(d.value);
                continue;
            }
            current = d.name >>> 0;
            if (!callees.has(current)) callees.set(current, new Set());
            const f = fact(d.name);
            for (const x of d.defaults) {
                if (!("value" in x)) continue;
                if (x.name) {
                    const field = fieldOf(f, x.name);
                    const t = staticType(x.value);
                    if (t) inc(field.types, t);
                    field.value ??= valueText(x.value, nameOf);
                } else if (x.value.kind === "literal" && x.value.value.type === 13) {
                    const field = fieldOf(f, x.value.value.bits);
                    field.value ??= "(flag)";
                }
            }
            statements(d.body);
        }
    // the recording: argument types seen (arg <cmd> <field | #n>) and waits seen (wait <cmd>)
    for (const [site, types] of recorded) {
        const [kind, cmd, arg] = site.split(" ");
        if (!cmd || !/^[0-9a-f]{8}$/.test(cmd)) continue;
        const n = Number.parseInt(cmd, 16) >>> 0;
        if (kind === "arg" && arg) {
            const f = fact(n);
            for (const [t, count] of types) {
                if (arg.startsWith("#")) {
                    if (t !== "name") inc(f.values, t, count);
                } else if (/^[0-9a-f]{8}$/.test(arg)) inc(fieldOf(f, Number.parseInt(arg, 16)).types, t, count);
            }
        } else if (kind === "wait" && (types.get("waited") ?? 0) > 0) fact(n).waits = "yes";
    }
    // kinds and names
    for (const [n, f] of commands) {
        f.name = nameOf(n);
        if (f.kind !== "script") f.kind = cfuncs.has(n) ? "cfunc" : members.has(n) ? "member" : "other";
        f.components = [...(members.get(n) ?? [])].sort();
        for (const [k, field] of f.fields) field.name = nameOf(k);
        if (f.kind !== "script" && waitsByName(f.name)) f.waits = "yes";
    }
    // a script waits when something it reaches waits (to a fixed point); maybe when it reaches a call named at run time
    const state = new Map<number, Waits>();
    for (const [n, f] of commands) if (f.kind === "script") state.set(n, f.waits === "yes" ? "yes" : "no");
    for (let changed = true; changed; ) {
        changed = false;
        for (const [n, set] of callees) {
            if (state.get(n) === "yes") continue;
            let to: Waits = state.get(n) ?? "no";
            for (const c of set) {
                const w: Waits = c === -1 ? "maybe" : (state.get(c) ?? commands.get(c)?.waits ?? "no");
                if (w === "yes") to = "yes";
                else if (w === "maybe" && to === "no") to = "maybe";
            }
            if (to !== state.get(n)) {
                state.set(n, to);
                changed = true;
            }
        }
    }
    for (const [n, w] of state) fact(n).waits = w;
    return { commands, names };
}

// A default value as the script file writes it (docs/qb-ts.md's forms), shortened.
export function valueText(x: Expr, nameOf: (n: number) => string): string {
    const float = (bits: number) => {
        const v = new Float32Array(new Uint32Array([bits >>> 0]).buffer)[0]!;
        const s = String(Math.fround(v) === v ? Number(v.toPrecision(7)) : v);
        return Number.isInteger(Number(s)) ? `f(${s})` : s;
    };
    switch (x.kind) {
        case "literal": {
            const v = x.value;
            if (v.type === 1) return String(v.bits | 0);
            if (v.type === 2) return float(v.bits);
            if (v.type === 13) return `N.${nameOf(v.bits)}`;
            if (v.type === 3 || v.type === 4) {
                const text = JSON.stringify(String.fromCharCode(...v.bytes));
                return v.type === 4 ? `L(${text})` : text;
            }
            if (v.type === 5 || v.type === 6)
                return `${v.type === 6 ? "vec" : "pair"}(${v.coordinates.map(float).join(", ")})`;
            return "(worked out)";
        }
        case "structure":
            return "{ ... }";
        case "array":
            return "[ ... ]";
        default:
            return "(worked out)";
    }
}

// --- the panel's file -----------------------------------------------------------------------------------------------

// A type list ("int 3, float 1") most seen first.
const byCount = <K>(m: Map<K, number>): [K, number][] =>
    [...m].sort((a, b) => b[1] - a[1] || String(a[0]).localeCompare(String(b[0])));
const clean = (s: string) => s.replace(/[\t\r\n]/g, " ");

// facts.txt: the header, `key <hex>`, then for each command
//   command <name> <kind> <waits> <calls> <where, ; between> <components, ; between>
//   field <name> <types: type count, ...> <calls> <default or empty> <read: 1 / 0>
//   value <types>          (the unnamed values)
//   flag <name> <count>    (names passed bare)
// tab-separated. Commands sorted by name (any case); at most MOST_FLAGS flags each.
export const MOST_FLAGS = 12;
export function factsText(facts: Facts, key: string): string {
    const out = [FACTS_HEADER, `key\t${key}`];
    const types = (m: Map<string, number>) =>
        byCount(m)
            .map(([t, n]) => `${t} ${n}`)
            .join(", ");
    const sorted = [...facts.commands.values()].sort((a, b) =>
        a.name.localeCompare(b.name, "en", { sensitivity: "base" }),
    );
    for (const f of sorted) {
        out.push(
            ["command", f.name, f.kind, f.waits, String(f.calls), f.where.join(";"), f.components.join(";")]
                .map(clean)
                .join("\t"),
        );
        const fields = [...f.fields.values()].sort((a, b) => b.calls - a.calls || a.name.localeCompare(b.name));
        for (const x of fields)
            out.push(
                ["field", x.name, types(x.types), String(x.calls), x.value ?? "", x.read ? "1" : "0"]
                    .map(clean)
                    .join("\t"),
            );
        if (f.values.size) out.push(`value\t${clean(types(f.values))}`);
        for (const [n, count] of byCount(f.flags).slice(0, MOST_FLAGS))
            out.push(`flag\t${clean(facts.names.get(n) ?? `_0x${hex(n)}`)}\t${count}`);
    }
    return `${out.join("\n")}\n`;
}

// --- VS Code --------------------------------------------------------------------------------------------------------

// The "qb" module as TypeScript sees it: what docs/qb-ts.md's forms are, typed so that what core's compiler accepts
// type-checks (every value a field takes is a Value; a command is a generator run by yield*). tools/editor_hints.test.ts
// runs tsc over the typing corpus with these.
export const QB_DTS = `// Made by the level editor (tools/qbjs/script_facts.ts): the "qb" module the level's script files import, for
// VS Code and tsc - docs/qb-ts.md has the forms. commands.d.ts beside it types the game's commands.
declare module "qb" {
    /** A name: N.<name>. */
    interface Name { readonly __qb: "name" }
    /** A localised string: L("..."). */
    interface LocalString { readonly __qb: "localstring" }
    /** pair(x, y). */
    interface Pair { readonly __qb: "pair" }
    /** vec(x, y, z). */
    interface Vector { readonly __qb: "vector" }
    /** A script as a value: code(function* (p) { ... }). */
    interface Script { readonly __qb: "script" }
    /** An integer (5) - a float is written with a point (1.5) or f(2). */
    type Int = number;
    /** A float: 1.5, f(2), fbits(0x...). */
    type Float = number;
    /** A structure: { a: 1 } or s({ a: 1 }, N.Flag). */
    type Struct = object;
    /** Any value a .qb holds. */
    type Value = number | string | object;
    /** A command's argument: its fields (F) or any value. */
    type Arg<F extends object> = F | Value;
    /** A command, run with yield*: its result (true / false) is what an if tests. */
    type Command = Generator<unknown, boolean, unknown>;
    /** A script's parameters: p.<name>. */
    type Params = { [name: string]: any };
    type Body = (p: Params) => Generator<unknown, Struct | void, unknown>;
    /** The game's commands (const { Name } = cmd; or on(...).Name(...)); commands.d.ts adds what is known of each. */
    interface Commands { [name: string]: (...args: Value[]) => Command }

    /** A script: script("<name>", [defaults,] function* (p) { ... }). */
    function script(name: string, body: Body): void;
    function script(name: string, defaults: Struct | ((p: Params) => Struct), body: Body): void;
    /** A global: global("<name>", value). */
    function global(name: string, value: Value): void;
    /** A script held by a global: scriptValue("<global>#<n>", code(...)). */
    function scriptValue(key: string, script: Script): void;
    /** A script as a value. */
    function code(body: Body): Script;
    function code(defaults: Struct | ((p: Params) => Struct), body: Body): Script;
    /** The game's commands: const { Wait } = cmd; */
    const cmd: Commands;
    /** A command run on an object: on(N.Ped01).Obj_MoveToNode(...); on(p.id), on(() => expression). */
    function on(object: Value | (() => any)): Commands;
    /** A C function inside an expression: fn.F({ arg: 1 }) - its result 0 / 1. */
    const fn: { readonly [name: string]: (...args: Value[]) => any };
    /** A name as a value: N.Flag (N._0x1234abcd for an unknown checksum). */
    const N: { readonly [name: string]: Name };
    /** A global's value inside an expression: G.Name. */
    const G: { readonly [name: string]: any };
    function vec(x: number, y: number, z: number): Vector;
    function pair(x: number, y: number): Pair;
    /** A whole-number float: f(2). */
    function f(value: number): Float;
    function fbits(bits: number): Float;
    /** A structure with unnamed or repeated members: s({ a: 1 }, N.Flag). */
    function s(...members: Value[]): Struct;
    /** A localised string. */
    function L(text: string): LocalString;
    /** A token's text in the language's table: tr("<token>"). */
    function tr(token: string): string;
    /** All the parameters: as an argument, a value or (params) inside an expression. */
    function all(p: Params): any;
    function params(p: Params): any;
    /** A command named by a parameter: call(p.script, ...), call(all(p), ...), call(0, ...). */
    function call(command: any, ...args: Value[]): Command;
    /** callOn(N.object, p.cmd, ...). */
    function callOn(object: Value | (() => any), command: any, ...args: Value[]): Command;
    /** An expression run as a statement or an if's condition. */
    function run(expression: any, ...args: Value[]): Command;
    /** An expression's truth: test(add(...)), test(val(...)). */
    function test(expression: any): boolean;
    /** A switch's case: is(p.x, 1). */
    function is(selector: any, ...labels: Value[]): boolean;
    /** A switch's selector that isn't a plain value: const on0 = select(...). */
    function select(...fields: Value[]): any;
    /** Random(@a @b): random(k, [a, b]) - k numbers the call site; weights first when not all 1. */
    const random: Chooser;
    const random2: Chooser;
    const randomNoRepeat: Chooser;
    const randomPermute: Chooser;
    interface Chooser {
        (site: number, choices: readonly any[]): any;
        (site: number, weights: readonly number[], choices: readonly any[]): any;
        /** after a bare name: drawn twice, the first dropped. */
        twice(site: number, choices: readonly any[]): any;
        twice(site: number, weights: readonly number[], choices: readonly any[]): any;
    }
    function randomRange(a: number, b: number): any;
    function randomRange2(a: number, b: number): any;
    /** begin ... repeat n: const loop = repeat(); do { ... } while (loop.again(n)); */
    function repeat(): { again(...count: any[]): boolean };
    function add(a: any, b: any): any;
    function sub(a: any, b: any): any;
    function mul(a: any, b: any): any;
    function div(a: any, b: any): any;
    function eq(a: any, b: any): any;
    function lt(a: any, b: any): any;
    function gt(a: any, b: any): any;
    function and(a: any, b: any): any;
    function or(a: any, b: any): any;
    /** a[i] */
    function at(a: any, i: any): any;
    /** a.b: dot(a, N.b) */
    function dot(a: any, b: any): any;
    /** An expression's result, names resolved: val(p.x). */
    function val(value: any): any;
}
`;

const identifier = (s: string) => /^[A-Za-z_$][\w$]*$/.test(s);
const TS_TYPES: Record<string, string> = {
    int: "Int",
    float: "Float",
    string: "string",
    localstring: "LocalString",
    pair: "Pair",
    vector: "Vector",
    name: "Name",
    struct: "Struct",
    script: "Script",
};
const tsType = (t: string): string => {
    const array = /^array<(.*)>$/.exec(t);
    if (array)
        return array[1] === "empty" || array[1] === "unknown" ? "readonly Value[]" : `readonly ${tsType(array[1]!)}[]`;
    return TS_TYPES[t] ?? "Value";
};
const union = (m: Map<string, number>) => [...new Set(byCount(m).map(([t]) => tsType(t)))].join(" | ") || "Value";
const KIND_TEXT: Record<FactKind, string> = {
    cfunc: "C function",
    script: "Script",
    member: "Member function",
    other: "Command",
};
const WAIT_TEXT: Record<Waits, string> = { yes: "Waits.", no: "Returns at once.", maybe: "May wait." };

// A script only a level's own files define (loaded with that level alone): left out of VS Code's typings - the panel
// offers one while it is loaded.
export const levelOnly = (f: CommandFact): boolean =>
    f.kind === "script" && f.where.length > 0 && f.where.every((w) => /(^|\\)levels\\/i.test(w));

// The commands as members of qb's Commands (a module augmentation beside qb.d.ts): each argument a field object of
// the fields seen, typed as seen, or any value - so a call the compiler accepts type-checks, and VS Code completes and
// shows the fields.
export function commandsDts(facts: Facts): string {
    const lines = [
        "// Made by the level editor (tools/qbjs/script_facts.ts) from this game folder's scripts: the commands they call,",
        "// each field with the types the game's calls give it. Made again when the game's scripts change.",
        'declare module "qb" {',
        "    interface Commands {",
    ];
    const sorted = [...facts.commands.values()]
        .filter((f) => identifier(f.name) && !levelOnly(f))
        .sort((a, b) => a.name.localeCompare(b.name, "en", { sensitivity: "base" }));
    const seen = new Set<string>();
    for (const f of sorted) {
        if (seen.has(f.name)) continue; // (two spellings of one checksum never; one spelling once)
        seen.add(f.name);
        const fields = [...f.fields.values()]
            .filter((x) => identifier(x.name))
            .sort((a, b) => b.calls - a.calls || a.name.localeCompare(b.name));
        const doc = [`${KIND_TEXT[f.kind]}. ${WAIT_TEXT[f.waits]}`];
        if (f.kind === "script" && f.where.length) doc.push(`Defined in ${f.where.slice(0, 3).join(", ")}.`);
        if (f.kind === "member" && f.components.length) doc.push(`On: ${f.components.slice(0, 4).join(", ")}.`);
        if (f.calls) doc.push(`The game's scripts call it ${f.calls} time${f.calls === 1 ? "" : "s"}.`);
        if (f.values.size) doc.push(`Values: ${union(f.values)}.`);
        if (f.flags.size)
            doc.push(
                `Flags: ${byCount(f.flags)
                    .slice(0, MOST_FLAGS)
                    .map(([n]) => `N.${facts.names.get(n) ?? `_0x${hex(n)}`}`)
                    .join(", ")}.`,
            );
        lines.push(`        /** ${doc.join(" ")} */`);
        const members = fields.map((x) => {
            const notes = [
                x.calls ? `passed ${x.calls} time${x.calls === 1 ? "" : "s"}` : "",
                x.value !== undefined ? `default ${x.value}` : "",
                x.read && !x.calls && x.value === undefined ? "read by the script" : "",
            ].filter(Boolean);
            return `/** ${notes.join("; ").replaceAll("*/", "* /") || "seen"} */ ${x.name}?: ${union(x.types)}`;
        });
        lines.push(
            `        ${f.name}(...args: ${members.length ? `Arg<{ ${members.join("; ")} }>` : "Value"}[]): Command;`,
        );
    }
    lines.push("    }", "}", "");
    return lines.join("\n");
}

// The VS Code project beside the level script files: they and the typings, strict, nothing emitted.
export const TSCONFIG = `${JSON.stringify(
    {
        compilerOptions: {
            target: "ES2022",
            module: "ESNext",
            moduleResolution: "Bundler",
            lib: ["ES2022"],
            types: [],
            strict: true,
            noEmit: true,
            skipLibCheck: true,
        },
        include: ["*.editor.ts", "types/*.d.ts"],
    },
    null,
    4,
)}\n`;

// --- the game folder ------------------------------------------------------------------------------------------------

// One version of each file the game may load (the one it looks at first: the data overlay's, an archive's, Data's),
// without a converter's staged source scripts (another game's, never loaded) - and the key over their bytes.
export function gameModules(root: string): { modules: ModuleIR[]; key: string; files: number } {
    const rank = (origin: string) =>
        origin === "thug2-decomp-data" ? 0 : origin.toLowerCase().endsWith(".prx") ? 1 : origin === "Data" ? 3 : 2;
    const sources = overlayFolders(root).flatMap((o) => careerSourceScripts(join(root, o)));
    const chosen = new Map<string, { origin: string; bytes: Buffer }>();
    for (const v of qbVersions(root)) {
        if (v.path && sources.some((s) => v.path!.toLowerCase().startsWith(s))) continue;
        if (v.name.startsWith(`anteara${sep}`) || v.name.startsWith("anteara\\")) continue; // (Anteara Mod's, only with anteara_mod=1)
        const key = `${rank(v.origin) === 2 ? `${v.origin}${sep}` : ""}${v.name}`;
        const had = chosen.get(key);
        if (!had || rank(v.origin) < rank(had.origin)) chosen.set(key, { origin: v.origin, bytes: v.bytes });
    }
    const hash = createHash("sha256").update(`${FACTS_HEADER}\n`);
    const modules: ModuleIR[] = [];
    for (const [name, v] of [...chosen].sort((a, b) => (a[0] < b[0] ? -1 : 1))) {
        hash.update(`${name}\n`).update(v.bytes);
        try {
            modules.push(readIR(v.bytes, name));
        } catch {
            // (a file the reader refuses: left out - unpack_game.ts lists them)
        }
    }
    const recorded = join(root, "thug2-decomp-ts", "types-recorded.json");
    if (existsSync(recorded)) hash.update(readFileSync(recorded));
    return { modules, key: hash.digest("hex").slice(0, 16), files: chosen.size };
}

const readKey = (file: string): string | null => {
    if (!existsSync(file)) return null;
    const lines = readFileSync(file, "utf8").split("\n", 2);
    return lines[0] === FACTS_HEADER && lines[1]?.startsWith("key\t") ? lines[1].slice(4) : null;
};
const writeIfChanged = (file: string, text: string) => {
    if (existsSync(file) && readFileSync(file, "utf8") === text) return false;
    writeFileSync(file, text);
    return true;
};

export function writeFacts(
    game: string,
    options: { out?: string | undefined; layouts?: string | undefined; force?: boolean } = {},
) {
    const root = gameRoot(game);
    const out = options.out ?? join(root, "thug2-decomp-ts", "editor");
    const layouts = options.layouts ?? join(root, "thug2-decomp-layouts");
    const factsFile = join(out, "facts.txt");
    const dtsFile = join(layouts, "types", "commands.d.ts");
    const { modules, key, files } = gameModules(root);
    let made = false;
    if (options.force || readKey(factsFile) !== key || !existsSync(dtsFile)) {
        const facts = scriptFacts(modules, readRecorded(join(root, "thug2-decomp-ts", "types-recorded.json")));
        mkdirSync(out, { recursive: true });
        writeFileSync(factsFile, factsText(facts, key));
        mkdirSync(join(layouts, "types"), { recursive: true });
        writeIfChanged(dtsFile, commandsDts(facts));
        made = true;
        console.log(`script facts: ${facts.commands.size} commands from ${modules.length} of ${files} script files`);
    } else console.log(`script facts: up to date (${files} script files)`);
    mkdirSync(join(layouts, "types"), { recursive: true });
    writeIfChanged(join(layouts, "types", "qb.d.ts"), QB_DTS);
    writeIfChanged(join(layouts, "tsconfig.json"), TSCONFIG);
    return { made, key, factsFile };
}

if (isMain(import.meta.url)) {
    const args = process.argv.slice(2);
    const value = (flag: string) => {
        const i = args.indexOf(flag);
        return i >= 0 ? args[i + 1] : undefined;
    };
    const game = value("--game");
    if (!game || !existsSync(game) || !statSync(game).isDirectory()) {
        console.error("Usage: node script_facts.ts --game <folder> [--out <folder>] [--layouts <folder>] [--force]");
        process.exit(2);
    }
    writeFacts(game, { out: value("--out"), layouts: value("--layouts"), force: args.includes("--force") });
}
