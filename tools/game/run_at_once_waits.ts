// Audit (round RIOHANG): the scripts the engine runs to their end at once that wait on time.
// launch_script (THUG2) and THPS3's RunScript (THPS3.exe 0x00428180) both spin a script's update until it ends, in one
// frame. A timed wait (`wait n seconds | frames | <ms>`) inside such a script ends only if the clock the wait reads runs
// on through the spin: THUG2's countdown takes a frame's time each update, THPS4's (0x00411B60) whole ms each update,
// THPS3's wall clock (0x00409AE0) runs in real time - the vblank clock a ported THPS3 career's wait read (round PHYS16)
// stood still within the frame, and the spin never ended (the THPS3 career hung entering Rio: goal_comp_activate's
// "wait 0.1 seconds"). This counts, in the .qb the game reads (archives or loose files), the scripts a goal runs at once -
// those named by a goal's init / uninit / activate / deactivate / destroy / expire / success / fail (goal_life.cpp's
// launch_script calls) - whose run reaches a timed wait: in the script, or in a script it calls (a plain call or
// object:Script; scripts it spawns run later, as spawned scripts). Waits on game frames (Updates) and one_per_frame
// are counted apart: they end by the update count / not inside a spin.
//
//   node tools/game/run_at_once_waits.ts <.qb file | folder | .prx>... [--career <folder>]
//
// --career: only the goal scripts of the career's levels (that folder's .qb, read last): its goals' own and those of the
// goal params it names (THUG2's Goal_Comp_GenericParams...). Give a converter's levels folder - not its careers\\<game>_scripts,
// the source game's own files the game never loads.
//
// Each argument is read in order; a later definition of a script replaces an earlier one (as the game loads them:
// THUG2's, then the data overlay's, then a career's set). The report lists every goal script that waits on time
// (and how: the chain to the wait).
import * as fs from "node:fs";
import * as path from "node:path";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import type { Expr, Field, ModuleIR, Statement } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

// The goal's own scripts goal_life.cpp runs at once (its launch_script calls: kInit, kUninit, kActivate,
// kDeactivate, kDestroy, kExpireScript, kSuccess, kFail).
export const GOAL_SCRIPT_KEYS = ["init", "uninit", "activate", "deactivate", "destroy", "expire", "success", "fail"];
// Wait's units (script_cfuncs.cpp cfunc_wait): game frames count Updates; one_per_frame Updates one script a frame;
// every other form (seconds, frames, a bare number of ms) is a timed wait.
const UPDATE_UNITS = ["gameframe", "gameframes", "game"].map(qb.checksum);
const ONE_PER_FRAME = qb.checksum("one_per_frame");
const WAIT = qb.checksum("wait");

export type WaitKind = "timed" | "updates" | "one_per_frame";
export interface ScriptInfo {
    calls: Set<number>; // scripts (or commands) called, by name
    waits: Set<WaitKind>;
}

// A name as a value: a checksum literal (type 13), or a bare name read as a global.
const nameValue = (e: Expr): number | null =>
    e.kind === "literal" && e.value.type === 13 ? e.value.bits >>> 0 : e.kind === "global" ? e.name >>> 0 : null;
const bareNames = (fields: Field[]): number[] =>
    fields.flatMap((f) => {
        const n = "value" in f && f.name === 0 ? nameValue(f.value) : null;
        return n === null ? [] : [n];
    });

function waitKind(fields: Field[]): WaitKind {
    const bare = bareNames(fields);
    if (bare.some((n) => UPDATE_UNITS.includes(n))) return "updates";
    if (bare.includes(ONE_PER_FRAME)) return "one_per_frame";
    return "timed";
}

// The goal scripts named in a structure (a goal's params): key -> script name.
function goalScriptsIn(e: Expr | undefined, out: Set<number>, keys: Set<number>): void {
    if (!e) return;
    if (e.kind === "structure") {
        for (const f of e.fields) {
            if (!("value" in f)) continue;
            const script = keys.has(f.name) ? nameValue(f.value) : null;
            if (script !== null) out.add(script);
            goalScriptsIn(f.value, out, keys);
        }
    } else if (e.kind === "array") {
        for (const i of e.items) goalScriptsIn(i, out, keys);
    }
}

function walkStatements(body: Statement[], info: ScriptInfo, roots: Set<number>, keys: Set<number>): void {
    for (const s of body) {
        switch (s.kind) {
            case "call":
                if (s.name === WAIT && !s.on && !s.onExpr) info.waits.add(waitKind(s.fields));
                else if (s.name) info.calls.add(s.name >>> 0);
                for (const f of s.fields) if ("value" in f) goalScriptsIn(f.value, roots, keys);
                break;
            case "loop":
                walkStatements(s.body, info, roots, keys);
                break;
            case "randomBlock":
                for (const b of s.branches) walkStatements(b, info, roots, keys);
                break;
            case "switch":
                for (const c of s.cases) walkStatements(c.body, info, roots, keys);
                if (s.fallback) walkStatements(s.fallback, info, roots, keys);
                break;
            case "if":
                if (s.condition.kind === "call" && s.condition.name) info.calls.add(s.condition.name >>> 0);
                walkStatements(s.yes, info, roots, keys);
                walkStatements(s.no, info, roots, keys);
                break;
            default:
                break;
        }
    }
}

export interface Model {
    scripts: Map<number, ScriptInfo>;
    roots: Set<number>; // goal scripts run at once (every module's)
    globalRoots: Map<number, Set<number>>; // a global (a goal's params) -> the goal scripts it names
    scopeRoots: Set<number>; // the career's: named in its modules, or by a global they name
    mentioned: Set<number>; // every name the career's modules mention
    names: Map<number, string>;
}

export const newModel = (): Model => ({
    scripts: new Map(),
    roots: new Set(),
    globalRoots: new Map(),
    scopeRoots: new Set(),
    mentioned: new Set(),
    names: new Map(),
});

// Every name a definition mentions (checksum literals, globals, calls).
function mentions(v: unknown, out: Set<number>): void {
    if (Array.isArray(v)) {
        for (const i of v) mentions(i, out);
    } else if (v && typeof v === "object") {
        const o = v as { kind?: string; type?: number; bits?: number; name?: number };
        if (o.type === 13 && typeof o.bits === "number") out.add(o.bits >>> 0);
        if ((o.kind === "global" || o.kind === "call" || o.kind === "functionCall") && typeof o.name === "number")
            out.add(o.name >>> 0);
        for (const x of Object.values(v)) mentions(x, out);
    }
}

// inScope: a module of the career audited (--career) - its goals' scripts and the globals it names are its roots.
export function addModule(model: Model, ir: ModuleIR, inScope = false): void {
    const keys = new Set(GOAL_SCRIPT_KEYS.map(qb.checksum));
    for (const [k, v] of Object.entries(ir.names ?? {})) model.names.set(Number(k) >>> 0, v);
    for (const d of ir.definitions) {
        const found = new Set<number>();
        if (d.kind === "global") {
            goalScriptsIn(d.value, found, keys);
            if (found.size) model.globalRoots.set(d.name >>> 0, found);
        } else {
            const info: ScriptInfo = { calls: new Set(), waits: new Set() };
            walkStatements(d.body, info, found, keys);
            model.scripts.set(d.name >>> 0, info);
        }
        for (const r of found) model.roots.add(r);
        if (inScope) {
            for (const r of found) model.scopeRoots.add(r);
            mentions(d, model.mentioned);
        }
    }
}

// The career's goal scripts: its own, and those of the goal params it names (Goal_Comp_GenericParams...).
export function careerRoots(model: Model): Set<number> {
    const out = new Set(model.scopeRoots);
    for (const m of model.mentioned) for (const r of model.globalRoots.get(m) ?? []) out.add(r);
    return out;
}

// The chain from `root` to a script that waits `kind` (root first), or null.
export function chainTo(model: Model, root: number, kind: WaitKind): number[] | null {
    const seen = new Set<number>([root]);
    const back = new Map<number, number>();
    const queue = [root];
    while (queue.length) {
        const n = queue.shift() as number;
        const info = model.scripts.get(n);
        if (!info) continue;
        if (info.waits.has(kind)) {
            const chain = [n];
            for (let at = n; back.has(at); at = back.get(at) as number) chain.unshift(back.get(at) as number);
            return chain;
        }
        for (const c of info.calls) {
            if (seen.has(c) || !model.scripts.has(c)) continue;
            seen.add(c);
            back.set(c, n);
            queue.push(c);
        }
    }
    return null;
}

const walk = (d: string): string[] =>
    fs
        .readdirSync(d, { withFileTypes: true })
        .sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0))
        .flatMap((e) =>
            e.isDirectory()
                ? walk(path.join(d, e.name))
                : e.name.toLowerCase().endsWith(".qb")
                  ? [path.join(d, e.name)]
                  : [],
        );

function* modules(arg: string): Generator<[string, Uint8Array]> {
    if (fs.statSync(arg).isDirectory()) {
        for (const f of walk(arg)) yield [f, fs.readFileSync(f)];
    } else if (arg.toLowerCase().endsWith(".prx")) {
        yield* prx.entries(arg, (n) => n.toLowerCase().endsWith(".qb"));
    } else {
        yield [arg, fs.readFileSync(arg)];
    }
}

const main = (): number => {
    const args = process.argv.slice(2);
    const at = args.indexOf("--career");
    const career = at >= 0 ? args.splice(at, 2)[1] : undefined;
    if (!args.length) throw new RangeError("usage: see the file's head");
    const model = newModel();
    let files = 0;
    let failed = 0;
    for (const a of career ? [...args, career] : args) {
        for (const [name, bytes] of modules(a)) {
            try {
                addModule(model, readIR(bytes, name), a === career);
                files++;
            } catch (e) {
                failed++;
                console.error(`not read: ${name} (${e instanceof Error ? e.message : String(e)})`);
            }
        }
    }
    const nameOf = (n: number): string => model.names.get(n) ?? `0x${n.toString(16).padStart(8, "0")}`;
    const roots = [...(career ? careerRoots(model) : model.roots)]
        .filter((r) => model.scripts.has(r))
        .sort((a, b) => nameOf(a).localeCompare(nameOf(b)));
    console.log(
        `${files} .qb read (${failed} not), ${model.scripts.size} scripts, ${roots.length} goal scripts run at once` +
            (career ? ` (the career's: ${career})` : ""),
    );
    for (const kind of ["timed", "one_per_frame", "updates"] as WaitKind[]) {
        const hits = roots.flatMap((r) => {
            const chain = chainTo(model, r, kind);
            return chain ? [chain] : [];
        });
        console.log(`${kind} waits reached: ${hits.length}`);
        for (const chain of hits) console.log(`  ${chain.map(nameOf).join(" -> ")}`);
    }
    return 0;
};

if (isMain(import.meta.url)) await runMain(() => main());
