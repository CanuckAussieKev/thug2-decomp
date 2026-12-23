// NOT ORIGINAL - (round BUGSCAN) the ported careers' defects that can be proven from the converted data alone, without
// playing: every check reads a converted game folder (the converters' staging folders and the overlay) and reports what
// a career's goals, chapters and scripts name that the game can't find or can't reach.
//
//   node tools/career_bugscan.ts --game C:\Games\THUG2-2 [--career <id>]... [--check <name>]... [--json] [--list]
//
// --game: a game folder with the converted careers (an unpacked game is read from its thug2-decomp-backup, where
// unpack_game.ts keeps the .qb); --check: only these checks (default: all - CHECKS below); --list: every finding (the
// default prints the counts and the first findings of each check); --json: the findings as JSON.
//
// The checks (each over every converted career, THPS3 / THPS4 / THUG1, in the levels its careers/<id>.json lists):
//   goal_list     the goals the level's career goals script adds (walked as the game runs it: the goals script, the
//                 AddGoal wrappers it calls, GoalManager_CreateGoalName's id) against careers/<id>.json's goals list -
//                 a listed goal no script adds (its menu row, cash, points and chapter can never complete), an added goal
//                 the list lacks.
//   goal_refs     every name a goal's parameters give the engine resolves in the level: nodes (trigger_obj_id,
//                 start_pad_id, restart_node, *_obj_id, goal_cast, race waypoints...), scripts (init / activate /
//                 success ... and every *_script), cameras (*_cam_anim: a .ska the level loads), goals (reward_goal...).
//   goal_flags    each flag in a goal's goal_flags is named somewhere a script could set it (any script or data of the
//                 career and the game other than goal_flags lists themselves): a flag nothing names can never be set, so
//                 the goal can't be won.
//   chapters      (story careers - THUG1) every chapter stage's goal is a goal its level adds, its completion script
//                 exists, and its level is a career level.
//   hooks         the goal scripts the engine starts by name in a career with a script_prefix
//                 (ported_career::hook_script, src/game/skate/ported_career.cpp): when the source game defines the
//                 script, the career brings `<prefix><name>` (else THUG2's runs).
//   calls         names called as commands in the career's reached scripts that are no script, no THUG2 command
//                 (core thug2_cfuncs) and no name the engine knows (src: `0x........ // Name`, hash_from_text) -
//                 the statement does nothing in the game.
//   ids           (the arrows / proximity class) a screen element created with an id that is also a node's name in the
//                 level (a look-up by id can find the wrong kind), and a Kill / Create / Shatter by prefix in a node's
//                 own TriggerScript whose prefix takes in that node.
// (round SRCDEFS2) A name a career's layer installs (`<id>_skater_layer` / `_source_layer` / `_front_end_layer`) is
// defined while it runs; a level global a career's set installs over (`<id>_source_globals`...) isn't read from the level.
// Nothing is keyed on a level, goal or script name: every rule reads the data.

import * as fs from "node:fs";
import * as path from "node:path";
import { archiveExists } from "thug2-level-converter-core/level_port/archive_files.ts";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { Name, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { CFUNC_NAMES, ENGINE_CFUNC_NAMES } from "thug2-level-converter-core/level_port/thug2_cfuncs.ts";
import { NAMED_MEMBERS, TABLE_MEMBERS } from "thug2-level-converter-core/level_port/thug2_members.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { engineNames } from "./career_audit.ts";
import { engineStarted } from "./engine_started_scripts.ts";
import {
    careerGame,
    readSource,
    readThug2,
    sourceWeights,
    stagedScripts,
} from "./pipeline/menu_level/career_resolution.ts";
import {
    checksum,
    isName,
    type Params,
    parseArguments,
    parseValue,
    type Symbols,
    scriptsIn,
    skipStatement,
    skipToken,
    u32,
    type WalkValue,
    walkScript,
} from "./pipeline/menu_level/qb_walk.ts";

process.stdout.on("error", () => process.exit(0));

export const DEFAULT_GAME = "C:\\Games\\THUG2-2";
const ROOT = path.join(import.meta.dirname, "..");

// --- the model the checks read ---------------------------------------------------------------------------------------

export interface Goal {
    id: number;
    level: string;
    adder: number; // the AddGoal wrapper (or the goals script, for a direct GoalManager_AddGoal)
    params: Params;
    origin: Map<number, Origin>; // where each parameter came from
}

// A goal parameter's origin: the call (generic null) or a generic structure - the level's own, or THUG2's / the
// overlay's (`shared`: a THUG2 goal type's defaults, the same in THUG2's own levels).
export interface Origin {
    generic: number | null;
    shared: boolean;
}

export interface Level {
    level: string; // the folder
    nodes: Map<number, Params>; // by name
    cameras: Set<number>; // the .ska the level folder holds (by file name, without extensions)
    scripts: Set<number>; // the level's own scripts (its .qb and career .qb)
    goals: Goal[];
    listed: string[]; // careers/<id>.json levels[].goals
    triggerScripts: Map<number, number[]>; // script -> the nodes naming it as TriggerScript
    sourceNodes: Map<number, string> | null; // the source game's level's nodes and their Class (null: not read)
    sourceScripts: Set<number> | null; // the source game's level's scripts
    mentioned: Set<number>; // every name its files' scripts and globals name (keys left out)
}

export interface Career {
    id: string;
    prefix: string | null; // script_prefix
    levels: Level[];
    scripts: Set<number>; // every script defined anywhere the career can run: its levels, the overlay, THUG2
    globals: Set<number>;
    mentioned: Set<number>; // every name any script or global names, goal_flags lists left out
    names: Map<number, string>;
    sourceScripts: Set<number>; // the source game's own (staged) scripts
    sourceNames: Map<number, string>;
    chapters: Chapter[];
    calls: Call[]; // the commands its reached scripts call
    elementIds: ElementId[];
    prefixKills: PrefixKill[];
    installed: Set<number>; // the THUG2 names its layers install the career's own script over while it runs
}

export interface Chapter {
    title: string;
    level: string | null;
    stage: number;
    goals: string[];
    completion: string | null;
}

export interface Call {
    name: number;
    script: number;
    level: string;
}

export interface ElementId {
    id: number;
    script: number;
    level: string;
    command: string;
}

export interface PrefixKill {
    node: number;
    script: number;
    command: string;
    prefix: string;
    level: string;
}

export interface Finding {
    check: string;
    career: string;
    level: string;
    what: string;
}

// --- reading .qb ------------------------------------------------------------------------------------------------------

const ADD_GOAL = checksum("GoalManager_AddGoal");
const CREATE_GOAL_NAME = checksum("GoalManager_CreateGoalName");
const GOAL_TYPE = checksum("Goal_Type");
const NAME = checksum("name");
const PARAMS = checksum("params");
const GOAL_ID = checksum("goal_id");
const GOAL_FLAGS = checksum("goal_flags");
const TRIGGER_SCRIPT = checksum("TriggerScript");
const CLASSIC_MODE_GOAL = checksum("classic_mode_goal");
const FORMAT_TEXT = checksum("FormatText");
const TEXT_NAME = checksum("TextName");
const CHECKSUM_NAME = checksum("ChecksumName");

const GOT_PARAM = checksum("GotParam");

// An `if`'s condition when it is `GotParam <name>` or `not GotParam <name>`: whether `args` has the name; else null.
export function gotParamCondition(d: Buffer, i: number, args: Params): boolean | null {
    let negate = false;
    if (d[i] === 0x39) {
        negate = true;
        i += 1;
    }
    if (d[i] !== 0x16 || u32(d, i + 1) !== GOT_PARAM || d[i + 5] !== 0x16) return null;
    const after = d[i + 10];
    if (after !== 0x01 && after !== 0x02) return null;
    return args.has(u32(d, i + 6)) !== negate;
}

// FormatText's TextName= / ChecksumName= into the script's parameters: the statement's string with each %<key> the
// parameter <key>'s value (a number, a string or a name's text) - the goal wrappers' `version` ids.
export function formatText(d: Buffer, after: number, args: Params, names: ReadonlyMap<number, string>): void {
    const [p] = parseArguments(d, after, args);
    const end = skipStatement(d, after);
    let format: string | null = null;
    for (let j = after; j < end; ) {
        if (d[j] === 0x1b || d[j] === 0x1c) {
            format = (parseValue(d, j, null)[0] as string) ?? null;
            break;
        }
        const n = skipToken(d, j);
        if (n === j) break;
        j = n;
    }
    if (format === null) return;
    let unknown = false;
    const text = format.replace(/%([A-Za-z0-9_])/g, (_m, k: string) => {
        const v = p.get(checksum(k));
        if (typeof v === "number" || typeof v === "string") return String(v);
        if (isName(v) && names.has(v.value)) return names.get(v.value)!;
        unknown = true;
        return "";
    });
    if (unknown) return;
    const asText = p.get(TEXT_NAME);
    const asName = p.get(CHECKSUM_NAME);
    if (isName(asText)) args.set(asText.value, text);
    if (isName(asName)) args.set(asName.value, { kind: "name", value: checksum(text) });
}

// A game folder's files are read from the folder itself, packed or unpacked (an unpack keeps every .qb beside its .ts
// and leaves each soft-deleted archive's list in Data\pre: core archive_files).
export function gameRoot(game: string): string {
    return game;
}

// The tokens of a script body from `start` to its `endscript`: [type, offset].
export function* tokensOf(d: Buffer, start: number): Generator<[number, number]> {
    let i = start;
    while (i < d.length) {
        const t = d[i]!;
        if (t === 0x24 || t === 0x00) return;
        yield [t, i];
        const next = skipToken(d, i);
        if (next === i) return;
        i = next;
    }
}

// The names a script body holds (every 0x16 token's checksum), keys left out when `keys` is false.
export function bodyNames(d: Buffer, start: number, keys = false): number[] {
    const out: number[] = [];
    for (const [t, i] of tokensOf(d, start)) {
        if (t !== 0x16) continue;
        if (!keys && d[i + 5] === 0x07) continue;
        out.push(u32(d, i + 1));
    }
    return out;
}

// The statements of a script body: offset of each statement's first token (after its end of line).
export function* statementsOf(d: Buffer, start: number): Generator<number> {
    let i = skipStatement(d, start); // (the first line: the script's default parameters)
    while (i < d.length && d[i] !== 0x24 && d[i] !== 0x00) {
        yield i;
        const next = skipStatement(d, i);
        if (next === i) return;
        i = next;
    }
}

// The first name of the statement at `i` (past `if` / `not` / an object's `name:`), and the offset after it.
export function commandOf(d: Buffer, i: number): [number, number, number | null] | null {
    // (`if` 0x47 carries a 2-byte offset; `not` 0x39; `name:` is 0x16 + 0x42)
    for (;;) {
        const t = d[i];
        if (t === 0x47) i = skipToken(d, i);
        else if (t === 0x39) i = skipToken(d, i);
        else break;
    }
    if (d[i] !== 0x16) return null;
    let object: number | null = null;
    if (d[i + 5] === 0x42) {
        object = u32(d, i + 1);
        i += 6;
        if (d[i] !== 0x16) return null;
    }
    return [u32(d, i + 1), i + 5, object];
}

function toParams(v: WalkValue): Params | null {
    return v instanceof Map ? v : null;
}

// A global's value in the first of `files` defining it.
export function globalIn(files: readonly Buffer[], name: number): WalkValue {
    for (const d of files) {
        const v = globalValueSafe(d, name);
        if (v !== null) return v;
    }
    return null;
}

const globalCache = new WeakMap<Buffer, Map<number, number>>();
// (the top-level `name = value` offsets of a file, once)
function globalOffsets(d: Buffer): Map<number, number> {
    let m = globalCache.get(d);
    if (m) return m;
    m = new Map();
    let i = 0;
    let lineStart = true;
    while (i < d.length && d[i] !== 0x00) {
        const t = d[i]!;
        if (t === 0x23) {
            while (i < d.length && d[i] !== 0x24) {
                const n = skipToken(d, i);
                if (n === i) break;
                i = n;
            }
            i += 1;
            lineStart = true;
            continue;
        }
        if (t === 0x16 && lineStart) {
            let j = i + 5;
            while (d[j] === 0x01 || d[j] === 0x02) j = skipToken(d, j);
            if (d[j] === 0x07) {
                const name = u32(d, i + 1);
                if (!m.has(name)) m.set(name, j + 1);
                // step over the value
                let k = j + 1;
                while (d[k] === 0x01 || d[k] === 0x02) k = skipToken(d, k);
                try {
                    const [, next] = parseValue(d, k, null);
                    i = next;
                } catch {
                    i = skipToken(d, i);
                }
                lineStart = false;
                continue;
            }
        }
        lineStart = t === 0x01 || t === 0x02;
        const n = skipToken(d, i);
        if (n === i) break;
        i = n;
    }
    globalCache.set(d, m);
    return m;
}

function globalValueSafe(d: Buffer, name: number): WalkValue {
    const at = globalOffsets(d).get(name);
    if (at === undefined) return null;
    let k = at;
    while (d[k] === 0x01 || d[k] === 0x02) k = skipToken(d, k);
    try {
        return parseValue(d, k, null)[0];
    } catch {
        return null;
    }
}

// The structure names written bare inside the `params = { ... }` of the statement at `i` (an AddGoal's generic
// parameters: `params = { <generic> <...> }`).
export function bareStructNames(d: Buffer, i: number, key: number): number[] {
    const end = skipStatement(d, i);
    const out: number[] = [];
    let j = i;
    while (j < end) {
        if (d[j] === 0x16 && u32(d, j + 1) === key && d[j + 5] === 0x07) {
            let k = j + 6;
            while (d[k] === 0x01 || d[k] === 0x02) k = skipToken(d, k);
            if (d[k] !== 0x03) break;
            let depth = 0;
            while (k < end) {
                const t = d[k]!;
                if (t === 0x03 || t === 0x05) depth++;
                else if (t === 0x04 || t === 0x06) {
                    depth--;
                    if (depth === 0) break;
                } else if (t === 0x16 && depth === 1) {
                    let n = k + 5;
                    while (d[n] === 0x01 || d[n] === 0x02) n = skipToken(d, n);
                    if (d[n] !== 0x07) out.push(u32(d, k + 1));
                }
                k = skipToken(d, k);
            }
            break;
        }
        const n = skipToken(d, j);
        if (n === j) break;
        j = n;
    }
    return out;
}

// The goals a career level's goals script adds: walked as SkateScript's ForEachScriptCall walks a script (both ways of
// every `if`, each call followed with its parameters), every AddGoal wrapper (a script calling GoalManager_AddGoal)
// found with the call's parameters; the goal's id from GoalManager_CreateGoalName (the level's name, `_classic` for a
// classic goal, `_goal_`, Goal_Type - goal_manager_cfuncs2.cpp) or the call's goal_id, its parameters the wrapper's
// generic structures with the call's over them.
export function goalsAdded(
    symbols: Symbols,
    files: readonly Buffer[],
    goalsScript: number,
    levelName: string,
    classic: boolean,
    levelFiles = files.length,
    names: ReadonlyMap<number, string> = new Map(),
): Goal[] {
    const wrappers: number[] = [];
    for (const [k, [d, start]] of symbols) if (bodyNames(d, start, true).includes(ADD_GOAL)) wrappers.push(k);
    const goals: Goal[] = [];
    const add = (adder: number, call: Params): void => {
        const [d, start] = symbols.get(adder)!;
        const args: Params = new Map(call);
        // (an `if GotParam <name>` / `if not GotParam <name>` taken one way, as the call's parameters decide; any other
        // condition both ways)
        const branches: (boolean | null)[] = [];
        for (const i of statementsOf(d, start)) {
            const t = d[i];
            if (t === 0x25 || t === 0x47) {
                branches.push(gotParamCondition(d, skipToken(d, i), args));
                continue;
            }
            if (t === 0x26 || t === 0x48) {
                const top = branches.pop();
                branches.push(top === undefined || top === null ? null : !top);
                continue;
            }
            if (t === 0x28) {
                branches.pop();
                continue;
            }
            if (branches.includes(false)) continue;
            // (`<name> = value`: a parameter set in the script)
            const c = d[i] === 0x2d && d[i + 1] === 0x16 ? ([u32(d, i + 2), i + 6, null] as const) : commandOf(d, i);
            if (c === null) continue;
            const [cmd, after] = c;
            if (d[after] === 0x07) {
                // (`name = value`: the script's own parameter - a goal_type set on one way of an `if`)
                try {
                    const [v] = parseValue(d, after + 1, args);
                    if (v !== null) args.set(cmd, v);
                } catch {
                    // (a value the walker doesn't read)
                }
            } else if (cmd === FORMAT_TEXT) {
                formatText(d, after, args, names);
            } else if (cmd === CREATE_GOAL_NAME) {
                const [p] = parseArguments(d, after, args);
                const type = p.get(GOAL_TYPE);
                if (typeof type === "string") {
                    const classicGoal = classic || bareFlag(d, after, CLASSIC_MODE_GOAL);
                    args.set(GOAL_ID, {
                        kind: "name",
                        value: checksum(`${levelName}${classicGoal ? "_classic" : ""}_goal_${type}`),
                    });
                }
            } else if (cmd === ADD_GOAL) {
                const [p] = parseArguments(d, after, args);
                const id = p.get(NAME);
                const params: Params = new Map();
                const origin = new Map<number, Origin>();
                for (const g of bareStructNames(d, i, PARAMS)) {
                    const at = files.findIndex((f) => globalValueSafe(f, g) !== null);
                    const v = at < 0 ? null : toParams(globalValueSafe(files[at]!, g));
                    if (v)
                        for (const [k, x] of v) {
                            params.set(k, x);
                            origin.set(k, { generic: g, shared: at >= levelFiles });
                        }
                }
                const own = toParams(p.get(PARAMS) ?? null);
                if (own)
                    for (const [k, x] of own) {
                        params.set(k, x);
                        origin.set(k, { generic: null, shared: false });
                    }
                if (isName(id)) goals.push({ id: id.value, level: levelName, adder, params, origin });
            }
        }
    };
    for (const w of wrappers) {
        if (w === goalsScript) add(w, new Map());
        else walkScript(symbols, goalsScript, w, (p) => add(w, p), null, 0);
    }
    // (one goal per id: the first found - a goal added again replaces nothing in the game's manager)
    const seen = new Set<number>();
    return goals.filter((g) => {
        if (seen.has(g.id)) return false;
        seen.add(g.id);
        return true;
    });
}

function bareFlag(d: Buffer, i: number, flag: number): boolean {
    const end = skipStatement(d, i);
    for (let j = i; j < end; ) {
        if (d[j] === 0x16 && u32(d, j + 1) === flag && d[j + 5] !== 0x07) return true;
        const n = skipToken(d, j);
        if (n === j) break;
        j = n;
    }
    return false;
}

// --- reading a career ------------------------------------------------------------------------------------------------

interface CareerEntry {
    id: string;
    flow?: string;
    script_prefix?: string;
    levels: { level: string; goals_script?: string; load_script?: string; goals?: string[]; career_nodes?: string }[];
    story?: {
        chapters: {
            title: string;
            level: string | null;
            stages?: { completion_script?: string; goals?: { goal?: string }[] }[];
        }[];
    };
    source_scripts?: { scripts: string };
    trick_set?: { scripts: string };
}

function readJson<T>(file: string): T {
    return JSON.parse(fs.readFileSync(file, "utf-8")) as T;
}

function listFiles(dir: string, ext: RegExp, out: string[] = []): string[] {
    if (!fs.existsSync(dir)) return out;
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) listFiles(p, ext, out);
        else if (ext.test(e.name)) out.push(p);
    }
    return out;
}

// The names (checksum -> text) a file's 0x2B table holds.
function fileNames(d: Buffer, into: Map<number, string>): void {
    let i = 0;
    for (;;) {
        const at = d.indexOf(0x2b, i);
        if (at < 0) return;
        // (0x2B entries sit after the file's end token; a 0x2B byte inside a value is skipped by the shape check)
        const end = d.indexOf(0, at + 5);
        if (end > at + 5 && end - at < 200) {
            const text = d.subarray(at + 5, end).toString("latin1");
            if (/^[\x20-\x7e]+$/.test(text) && checksum(text) === u32(d, at + 1)) into.set(u32(d, at + 1), text);
        }
        i = at + 1;
    }
}

// The shared script namespace a career runs in: THUG2's script files and the overlay's (by name: definitions only, for
// existence), with the names and the names they mention.
export interface Shared {
    files: Buffer[]; // THUG2's and the overlay's .qb
    scripts: Set<number>;
    globals: Set<number>;
    names: Map<number, string>;
    mentioned: Set<number>;
    levelsQb: Buffer;
    symbols: Symbols; // (the overlay's and THUG2's scripts, overlay first)
}

function readQbFolder(dir: string): Buffer[] {
    return listFiles(dir, /\.qb$/i)
        .sort()
        .map((f) => fs.readFileSync(f));
}

// THUG2's script files (Data\\pre\\qb_scripts.prx).
function prxQbs(file: string): Buffer[] {
    if (!archiveExists(file)) return [];
    return [...prx.entries(file, (n) => n.toLowerCase().endsWith(".qb"))].map(([, data]) => Buffer.from(data));
}

// (`replaced`: the globals a career's set installs in the file's names' place while it runs - their values here aren't
// what the career reads, so their names aren't counted)
function addMentions(
    d: Buffer,
    scripts: Set<number>,
    globals: Set<number>,
    mentioned: Set<number>,
    replaced: ReadonlySet<number> = new Set(),
): void {
    let syms: Symbols;
    try {
        syms = scriptsIn(d);
    } catch {
        return;
    }
    for (const [k, [b, start]] of syms) {
        scripts.add(k);
        for (const n of bodyNamesSafe(b, start)) mentioned.add(n);
    }
    for (const [k, at] of globalOffsets(d)) {
        globals.add(k);
        if (replaced.has(k)) continue;
        let j = at;
        while (d[j] === 0x01 || d[j] === 0x02) j = skipToken(d, j);
        try {
            const [v] = parseValue(d, j, null);
            valueNames(v, mentioned, true);
        } catch {
            // (a value the walker doesn't read)
        }
    }
}

function bodyNamesSafe(d: Buffer, start: number): number[] {
    try {
        return bodyNames(d, start);
    } catch {
        return [];
    }
}

// The names a value holds; goal_flags lists left out when `skipFlags`.
export function valueNames(v: WalkValue, out: Set<number>, skipFlags: boolean): void {
    if (isName(v)) out.add(v.value);
    else if (v instanceof Map) {
        for (const [k, x] of v) if (!(skipFlags && k === GOAL_FLAGS)) valueNames(x, out, skipFlags);
    } else if (Array.isArray(v)) for (const x of v) valueNames(x, out, skipFlags);
}

export function readShared(root: string, game: string): Shared {
    const overlay = path.join(root, "thug2-decomp-data", "scripts");
    const files = [...readQbFolder(overlay), ...prxQbs(path.join(root, "Data", "pre", "qb_scripts.prx"))];
    const scripts = new Set<number>();
    const globals = new Set<number>();
    const names = new Map<number, string>();
    const mentioned = new Set<number>();
    const symbols: Symbols = new Map();
    for (const d of files) {
        fileNames(d, names);
        addMentions(d, scripts, globals, mentioned);
        try {
            for (const [k, v] of scriptsIn(d)) if (!symbols.has(k)) symbols.set(k, v);
        } catch {
            // (a file the walker can't read)
        }
    }
    void game;
    const levelsQb = fs.readFileSync(path.join(overlay, "game", "levels.qb"));
    return { files, scripts, globals, names, mentioned, levelsQb, symbols };
}

function stagedFolder(game: string, entry: CareerEntry): string | null {
    const folder = entry.source_scripts?.scripts ?? entry.trick_set?.scripts;
    if (folder === undefined) return null;
    const full = path.join(game, `thug2-decomp-${entry.id}`, "careers", folder);
    return fs.existsSync(full) ? full : null;
}

// The level structure's `level` text of a level folder (levels.qb's Level_* whose qb is levels\<l>\<l>.qb).
function levelNames(levelsQb: Buffer): Map<string, string> {
    const out = new Map<string, string>();
    const q = new qb.QbFile(levelsQb, "levels.qb", true);
    for (const [, v] of q.globals) {
        if (!(v instanceof Struct)) continue;
        const file = v.get("qb");
        const level = v.get("level");
        if (typeof file !== "string" || typeof level !== "string") continue;
        const m = /levels\\([^\\]+)\\/i.exec(file);
        if (m) out.set(m[1]!.toLowerCase(), level);
    }
    return out;
}

// The source games' installs (their level .qb files: what the source game itself had - a reference the converted level
// lacks but the source has is the port's loss; one the source lacks too is the source game's own).
export const SOURCE_INSTALLS: Readonly<Record<string, string>> = {
    thps3: "C:/Games/THPS3",
    thps4: "C:/Games/THPS4",
    thug1: "C:/Games/THUG1",
};

// A source game's level .qb files for a converted level folder (the converter's `<id>_` prefix dropped; folder names
// matched without regard to case): THPS3 Data\Levels\<L>, THPS4 Game\data\levels\<L>, THUG1 Game\Data\pre\<L>.pre's
// Levels\<L>\*.qb. Null: no such level.
export function sourceLevelFiles(
    id: string,
    install: string,
    level: string,
): { folder: string; files: Buffer[] } | null {
    const want = level.toLowerCase().replace(new RegExp(`^${id}_`), "");
    const pick = (dir: string, re: RegExp): string | null =>
        fs.existsSync(dir)
            ? (fs.readdirSync(dir).find((f) => re.test(f) && f.toLowerCase().replace(re, "$1") === want) ?? null)
            : null;
    if (id === "thug1") {
        const pre = path.join(install, "Game", "Data", "pre");
        const f = pick(pre, /^([a-z0-9_]+)\.pre$/i);
        if (f === null) return null;
        const files = [...prx.entries(path.join(pre, f), (n) => /^levels\\[^\\]+\\[^\\]+\.qb$/i.test(n))].map(([, d]) =>
            Buffer.from(d),
        );
        return files.length ? { folder: f.replace(/\.pre$/i, ""), files } : null;
    }
    const dir = id === "thps3" ? path.join(install, "Data", "Levels") : path.join(install, "Game", "data", "levels");
    const f = pick(dir, /^([a-z0-9_]+)$/i);
    if (f === null) return null;
    const files = fs
        .readdirSync(path.join(dir, f))
        .filter((x) => /\.qb$/i.test(x))
        .sort()
        .map((x) => fs.readFileSync(path.join(dir, f, x)));
    return { folder: f, files };
}

// A source level file's nodes (its NodeArray - THPS3 / THPS4 call it so, THUG1 <level>_NodeArray) and scripts: read with
// core's reader (the older games' files), else with the walker (THUG1's, which core's reader doesn't take).
export function readSourceLevelFile(
    d: Buffer,
    arrayName: string,
    nodes: Map<number, string>,
    scripts: Set<number>,
    names: Map<number, string>,
): void {
    fileNames(d, names);
    const arrays = new Set([checksum("NodeArray"), checksum(arrayName)]);
    try {
        const q = new qb.QbFile(d, "source", false);
        for (const [k, v] of q.names) if (!names.has(k)) names.set(k, v);
        for (const k of q.scripts.keys()) scripts.add(k);
        for (const [k, v] of q.globals)
            if (arrays.has(k.value) && Array.isArray(v))
                for (const n of v) {
                    const nm = n instanceof Struct ? n.get("name") : undefined;
                    const cls = n instanceof Struct ? n.get("Class") : undefined;
                    if (nm instanceof Name)
                        nodes.set(
                            nm.value,
                            cls instanceof Name ? (q.names.get(cls.value) ?? names.get(cls.value) ?? "?") : "?",
                        );
                }
        return;
    } catch {
        // (THUG1's files: the walker below)
    }
    try {
        for (const k of scriptsIn(d).keys()) scripts.add(k);
    } catch {
        // (a file the walker can't read)
    }
    for (const a of arrays) {
        const arr = globalIn([d], a);
        if (Array.isArray(arr))
            for (const n of arr) {
                const nm = toParams(n)?.get(NAME);
                const cls = toParams(n)?.get(CLASS);
                if (isName(nm)) nodes.set(nm.value, isName(cls) ? (names.get(cls.value) ?? "?") : "?");
            }
    }
}

export function readCareer(game: string, id: string, shared: Shared, engine: Set<number>): Career {
    const root = gameRoot(game);
    const entry = readJson<CareerEntry>(path.join(game, `thug2-decomp-${id}`, "careers", `${id}.json`));
    const names = new Map(shared.names);
    const scripts = new Set(shared.scripts);
    const globals = new Set(shared.globals);
    const mentioned = new Set(shared.mentioned);
    const levelText = levelNames(shared.levelsQb);
    const setGlobals = installedGlobals(shared.levelsQb, id);
    const levels: Level[] = [];
    const calls: Call[] = [];
    const elementIds: ElementId[] = [];
    const prefixKills: PrefixKill[] = [];
    const levelFiles: [string, Buffer[], Symbols][] = [];
    for (const l of entry.levels) {
        const dir = path.join(root, "thug2-decomp-data", "levels", l.level);
        const files = [`${l.level}_career.qb`, `${l.level}.qb`]
            .map((f) => path.join(dir, f))
            .filter((f) => fs.existsSync(f))
            .map((f) => fs.readFileSync(f));
        const symbols: Symbols = new Map();
        const own = new Set<number>();
        const levelMentioned = new Set<number>();
        for (const d of files) {
            fileNames(d, names);
            addMentions(d, scripts, globals, mentioned, setGlobals);
            addMentions(d, new Set(), new Set(), levelMentioned, setGlobals);
            for (const [k, v] of scriptsIn(d)) {
                own.add(k);
                if (!symbols.has(k)) symbols.set(k, v);
            }
        }
        for (const [k, v] of shared.symbols) if (!symbols.has(k)) symbols.set(k, v);
        const nodes = new Map<number, Params>();
        const triggerScripts = new Map<number, number[]>();
        // (the level's nodes and the career's own - <level>_career_nodes, which the career adds when it loads)
        const arrays = [`${l.level}_NodeArray`, l.career_nodes ?? `${l.level}_career_nodes`].map((a) =>
            globalIn(files, checksum(a)),
        );
        for (const array of arrays)
            if (Array.isArray(array))
                for (const n of array) {
                    const p = toParams(n);
                    const nm = p?.get(NAME);
                    if (p && isName(nm)) {
                        nodes.set(nm.value, p);
                        const ts = p.get(TRIGGER_SCRIPT);
                        if (isName(ts))
                            triggerScripts.set(ts.value, [...(triggerScripts.get(ts.value) ?? []), nm.value]);
                    }
                }
        const cameras = new Set<number>();
        for (const f of listFiles(path.join(game, "thug2-decomp-data", "levels", l.level), /\.ska(\.xbx)?$/i))
            cameras.add(checksum(path.basename(f).replace(/\.ska(\.xbx)?$/i, "")));
        const levelName = levelText.get(l.level.toLowerCase()) ?? l.level;
        const all = [...files, ...shared.files];
        let goals: Goal[] = [];
        if (l.goals_script !== undefined) {
            const gs = checksum(l.goals_script);
            goals = goalsAdded(symbols, all, gs, levelName, false, files.length, names);
            // (a classic career's goals: the `_classic` ids, when the list names them so)
            if ((l.goals ?? []).some((g) => /_classic_goal_/i.test(g)))
                goals = goalsAdded(symbols, all, gs, levelName, true, files.length, names);
        }
        // the source game's level: its nodes and scripts
        let sourceNodes: Map<number, string> | null = null;
        let sourceLevelScripts: Set<number> | null = null;
        const install = SOURCE_INSTALLS[id];
        const src = install === undefined ? null : sourceLevelFiles(id, install, l.level);
        if (src) {
            sourceNodes = new Map();
            sourceLevelScripts = new Set();
            for (const d of src.files)
                readSourceLevelFile(d, `${src.folder}_NodeArray`, sourceNodes, sourceLevelScripts, names);
        }
        levels.push({
            level: l.level,
            sourceNodes,
            sourceScripts: sourceLevelScripts,
            mentioned: levelMentioned,
            nodes,
            cameras,
            scripts: own,
            goals,
            listed: l.goals ?? [],
            triggerScripts,
        });
        levelFiles.push([l.level, files, symbols]);
    }
    // the commands the career levels' scripts call, the screen elements they make, their prefix kills
    for (const [level, files, symbols] of levelFiles) {
        for (const d of files) {
            let syms: Symbols;
            try {
                syms = scriptsIn(d);
            } catch {
                continue;
            }
            for (const [script, [b, start]] of syms)
                scanScript(b, start, script, level, calls, elementIds, prefixKills, levels);
        }
        void symbols;
    }
    void engine;
    // source scripts
    const sourceScripts = new Set<number>();
    const sourceNames = new Map<number, string>();
    const staged = stagedFolder(game, entry);
    if (staged)
        for (const d of readQbFolder(staged)) {
            fileNames(d, sourceNames);
            try {
                for (const k of scriptsIn(d).keys()) sourceScripts.add(k);
            } catch {
                // (a source file the walker can't read)
            }
        }
    const chapters: Chapter[] = [];
    for (const c of entry.story?.chapters ?? [])
        for (const [k, s] of (c.stages ?? []).entries())
            chapters.push({
                title: c.title,
                level: c.level,
                stage: k,
                goals: (s.goals ?? []).flatMap((g) => (g.goal === undefined ? [] : [g.goal])), // (a menu row - a sponsor, a pro - has none)
                completion: s.completion_script ?? null,
            });
    return {
        id,
        prefix: entry.script_prefix ?? null,
        levels,
        scripts,
        globals,
        mentioned,
        names,
        sourceScripts,
        sourceNames,
        chapters,
        calls,
        elementIds,
        prefixKills,
        installed: installedNames(shared.levelsQb, id),
    };
}

const ID = checksum("id");
const CLASS = checksum("Class");
const PROXIM_ALWAYS_LIVE = checksum("ProximAlwaysLive");

// (the walker leaves bare flags out of a structure: a node's flag is looked for in its raw entries - none kept, so
// false; kept as a hook for a reader that keeps them)
function bareFlagIn(p: Params, flag: number): boolean {
    return p.get(flag) !== undefined;
}
const PREFIX = checksum("prefix");
const ELEMENT_MAKERS = new Map(["CreateScreenElement", "SetScreenElementProps"].map((c) => [checksum(c), c]));
const PREFIX_COMMANDS = new Map(["Kill", "Create", "Shatter", "Visible", "Invisible"].map((c) => [checksum(c), c]));

function scanScript(
    d: Buffer,
    start: number,
    script: number,
    level: string,
    calls: Call[],
    elementIds: ElementId[],
    prefixKills: PrefixKill[],
    levels: Level[],
): void {
    let statements: number[];
    try {
        statements = [...statementsOf(d, start)];
    } catch {
        return;
    }
    const lv = levels.find((x) => x.level === level);
    for (const i of statements) {
        const c = commandOf(d, i);
        if (c === null) continue;
        const [cmd, after] = c;
        // (a command - not `name = value`, the script setting its own parameter)
        if (d[after] !== 0x07) calls.push({ name: cmd, script, level });
        if (ELEMENT_MAKERS.has(cmd)) {
            let p: Params;
            try {
                [p] = parseArguments(d, after, null);
            } catch {
                continue;
            }
            const id = p.get(ID);
            if (isName(id)) elementIds.push({ id: id.value, script, level, command: ELEMENT_MAKERS.get(cmd)! });
        }
        const pc = PREFIX_COMMANDS.get(cmd);
        if (pc !== undefined && lv?.triggerScripts.has(script)) {
            let p: Params;
            try {
                [p] = parseArguments(d, after, null);
            } catch {
                continue;
            }
            const prefix = p.get(PREFIX);
            if (typeof prefix === "string")
                for (const node of lv.triggerScripts.get(script)!)
                    prefixKills.push({ node, script, command: pc, prefix, level });
        }
    }
}

// --- the checks ------------------------------------------------------------------------------------------------------

export function nameOf(c: { names: Map<number, string> }, n: number): string {
    return c.names.get(n) ?? `#${n.toString(16).padStart(8, "0")}`;
}

// A goal parameter's kind by its key (the engine's readers: goal_*.cpp read these keys as nodes / scripts / cameras /
// goals): null for a key whose value isn't a reference this check follows.
export function keyKind(key: string): "node" | "script" | "camera" | "goal" | null {
    const k = key.toLowerCase();
    if (k === "goal_id" || k === "goal_flags") return null;
    if (/(^|_)cam_anim(s)?$|_cam$|^cam_anim|_cameras$/.test(k)) return "camera";
    if (/^reward_goal(s)?$|^unlocked_by_goal|^required_goal|_goal_id$/.test(k)) return "goal";
    if (/^(init|active|activate|deactivate|fail|success|expire|uninit)$|_script$|_scripts$/.test(k)) return "script";
    if (
        /_obj_id$|_pad_id$|^restart_node$|_node$|_nodes$|^goal_cast$|^race_waypoints$|_waypoints$|_spots$|^trigger_obj$/.test(
            k,
        )
    )
        return "node";
    return null;
}

export function checkGoalList(c: Career, shared: ReadonlySet<number> = new Set()): Finding[] {
    const out: Finding[] = [];
    for (const l of c.levels) {
        const added = new Set(l.goals.map((g) => g.id));
        const listed = new Set(l.listed.map(checksum));
        for (const g of l.listed)
            if (!added.has(checksum(g)))
                out.push({
                    check: "goal_list",
                    career: c.id,
                    level: l.level,
                    what: `listed goal ${g}: no script adds it`,
                });
        // (an added goal the list lacks: only the level's own adders - THUG2's network-game goals, added in a net game,
        // aren't the career's)
        for (const g of l.goals)
            if (!listed.has(g.id) && !shared.has(g.adder))
                out.push({
                    check: "goal_list",
                    career: c.id,
                    level: l.level,
                    what: `added goal ${nameOf(c, g.id)} (by ${nameOf(c, g.adder)}): not in the career's goal list (a minigame or an extra?)`,
                });
    }
    return out;
}

const ANIM = checksum("anim");

// The camera animations a camera parameter names: a name, or each entry's - an entry structure's name= / Anim= (its
// other names - targetId, virtual_cam - are no animation).
export function cameraNames(v: WalkValue): number[] {
    if (isName(v)) return [v.value];
    if (Array.isArray(v)) return v.flatMap(cameraNames);
    if (v instanceof Map) {
        const n = v.get(NAME) ?? v.get(ANIM);
        return isName(n) ? [n.value] : [];
    }
    return [];
}

const NODE_ENTRY_KEYS = ["id", "name", "node"].map(checksum);

// The nodes a node parameter names: a name, or each entry's - a structure's id= / name= / node= (a race waypoint's
// other names - its scr, its flag - are no node).
export function nodeNames(v: WalkValue): number[] {
    if (isName(v)) return [v.value];
    if (Array.isArray(v)) return v.flatMap(nodeNames);
    if (v instanceof Map) {
        for (const k of NODE_ENTRY_KEYS) {
            const n = v.get(k);
            if (isName(n)) return [n.value];
        }
    }
    return [];
}

function namesIn(v: WalkValue): number[] {
    const s = new Set<number>();
    valueNames(v, s, false);
    return [...s];
}

export function checkGoalRefs(c: Career): Finding[] {
    const out: Finding[] = [];
    const allGoals = new Set(c.levels.flatMap((l) => l.goals.map((g) => g.id)));
    for (const l of c.levels)
        for (const g of l.goals)
            for (const [k, v] of g.params) {
                const key = c.names.get(k) ?? `#${k.toString(16)}`;
                const kind = keyKind(key);
                if (kind === null) continue;
                // (a THUG2 goal type's own defaults - its generic structure, not overridden - are THUG2's: its own
                // levels carry the same names; not a port's)
                const from = g.origin.get(k);
                if (from?.shared) continue;
                for (const n of kind === "camera" ? cameraNames(v) : kind === "node" ? nodeNames(v) : namesIn(v)) {
                    const ok =
                        kind === "node"
                            ? l.nodes.has(n)
                            : kind === "script"
                              ? c.scripts.has(n)
                              : kind === "camera"
                                ? l.cameras.has(n) || c.globals.has(n)
                                : allGoals.has(n);
                    if (ok) continue;
                    // (does the source game have it? A node / script its level defines that the converted level lacks
                    // is the port's loss; one the source lacks too is the source game's own reference)
                    const inSource =
                        kind === "node"
                            ? l.sourceNodes?.has(n)
                            : kind === "script"
                              ? l.sourceScripts?.has(n) || c.sourceScripts.has(n)
                              : undefined;
                    const verdict =
                        inSource === undefined
                            ? "source not read"
                            : inSource
                              ? "SOURCE HAS IT"
                              : "the source lacks it too";
                    if (!ok)
                        out.push({
                            check: "goal_refs",
                            career: c.id,
                            level: l.level,
                            what: `${nameOf(c, g.id)} ${key}=${nameOf(c, n)}: no ${kind} of that name (${from?.generic ? `from ${nameOf(c, from.generic)}` : "the call's"}; ${verdict})`,
                        });
                }
            }
    return out;
}

// The source game's scripts (its level's, its game-wide ones) the converted level names - a goal's parameter, a call, a
// SpawnScript's, a node's TriggerScript - that nothing in the converted game defines: whatever starts them does nothing.
export function checkSourceScripts(c: Career, commands: ReadonlySet<number> = new Set()): Finding[] {
    const out: Finding[] = [];
    for (const l of c.levels) {
        const missing: number[] = [];
        for (const n of l.mentioned)
            if (
                !c.scripts.has(n) &&
                !c.installed.has(n) &&
                !commands.has(n) &&
                (l.sourceScripts?.has(n) || c.sourceScripts.has(n))
            )
                missing.push(n);
        for (const n of missing.sort((a, b) => nameOf(c, a).localeCompare(nameOf(c, b))))
            out.push({
                check: "source_scripts",
                career: c.id,
                level: l.level,
                what: `${nameOf(c, n)}: the source's script, named here, defined nowhere`,
            });
    }
    return out;
}

// The source level's nodes the converted level (its node array and the career's nodes) hasn't, by Class - what a port
// left out (ports drop nothing: each needs a register entry or is a defect).
export function checkNodes(c: Career): Finding[] {
    const out: Finding[] = [];
    for (const l of c.levels) {
        if (l.sourceNodes === null) continue;
        const byClass = new Map<string, string[]>();
        for (const [n, cls] of l.sourceNodes)
            if (!l.nodes.has(n)) byClass.set(cls, [...(byClass.get(cls) ?? []), nameOf(c, n)]);
        for (const [cls, list] of [...byClass].sort((a, b) => b[1].length - a[1].length))
            out.push({
                check: "nodes",
                career: c.id,
                level: l.level,
                what: `${list.length} ${cls} node(s) of the source level missing: ${list.slice(0, 8).join(" ")}${list.length > 8 ? " ..." : ""}`,
            });
    }
    return out;
}

export function checkGoalFlags(c: Career): Finding[] {
    const out: Finding[] = [];
    for (const l of c.levels)
        for (const g of l.goals) {
            const flags = g.params.get(GOAL_FLAGS);
            if (!Array.isArray(flags)) continue;
            for (const f of flags)
                if (isName(f) && !c.mentioned.has(f.value))
                    out.push({
                        check: "goal_flags",
                        career: c.id,
                        level: l.level,
                        what: `${nameOf(c, g.id)} flag ${nameOf(c, f.value)}: no script or data names it (it can't be set)`,
                    });
        }
    return out;
}

export function checkChapters(c: Career): Finding[] {
    const out: Finding[] = [];
    const everywhere = new Set(c.levels.flatMap((l) => l.goals.map((g) => g.id)));
    for (const ch of c.chapters) {
        // (a chapter without a level - the story's board-shop / team / video chapters - takes goals of any level)
        const l = ch.level === null ? null : c.levels.find((x) => x.level.toLowerCase() === ch.level!.toLowerCase());
        const where = `${ch.title} stage ${ch.stage}`;
        const level = ch.level ?? "-";
        if (l === undefined) {
            out.push({ check: "chapters", career: c.id, level, what: `${where}: level ${level} is no career level` });
            continue;
        }
        const added = l === null ? everywhere : new Set(l.goals.map((g) => g.id));
        for (const g of ch.goals)
            if (!added.has(checksum(g)))
                out.push({
                    check: "chapters",
                    career: c.id,
                    level,
                    what: `${where}: goal ${g} is not added by ${l === null ? "any career level" : "the level"}${everywhere.has(checksum(g)) ? " (another level adds it)" : ""}`,
                });
        if (ch.completion !== null && !c.scripts.has(checksum(ch.completion)))
            out.push({
                check: "chapters",
                career: c.id,
                level,
                what: `${where}: completion script ${ch.completion} is not defined`,
            });
    }
    return out;
}

// Every name a script can call that isn't a script: THUG2's C functions (core thug2_cfuncs), its member functions
// (core thug2_members: the tables' and the by-name ones) and the commands this project's command table adds
// (every command table in src: `.name = "..."` - src/app/command_table.cpp, the ported careers' own).
export function commandNames(src = path.join(ROOT, "src")): Set<number> {
    const out = new Set<number>([...CFUNC_NAMES, ...ENGINE_CFUNC_NAMES].map(checksum));
    for (const [k] of TABLE_MEMBERS) out.add(k >>> 0);
    for (const [n] of NAMED_MEMBERS) out.add(checksum(n));
    for (const f of listFiles(src, /\.(cpp|h)$/))
        for (const m of fs.readFileSync(f, "utf-8").matchAll(/\.name = "([A-Za-z0-9_]+)"/g)) out.add(checksum(m[1]!));
    return out;
}

// The engine's hook names (ported_career::hook_script's callers - tools/engine_started_scripts.ts reads them from src).
export function hookNames(src = path.join(ROOT, "src")): string[] {
    return engineStarted(src)
        .filter((s) => s.hook)
        .map((s) => s.name)
        .sort();
}

// The script names a career's layers (levels.qb `<id>_source_layer` / `_skater_layer` / `_front_end_layer`: name =
// the career's script) install over THUG2's while it runs (src/game/skate/career_moves.cpp).
export function installedNames(levelsQb: Buffer, id: string): Set<number> {
    const out = new Set<number>();
    const q = new qb.QbFile(levelsQb, "levels.qb", true);
    const layers = new Set(["source_layer", "skater_layer", "front_end_layer"].map((x) => qb.checksum(`${id}_${x}`)));
    for (const [k, v] of q.globals)
        if (layers.has(k.value) && v instanceof Struct) for (const [key] of v.entries) if (key) out.add(key.value);
    return out;
}

// The globals a career's sets (levels.qb `<id>_source_globals` / `_trick_set` / `_cas_set`) put in place while it runs.
export function installedGlobals(levelsQb: Buffer, id: string): Set<number> {
    const out = new Set<number>();
    const q = new qb.QbFile(levelsQb, "levels.qb", true);
    const sets = new Set(["source_globals", "trick_set", "cas_set"].map((x) => qb.checksum(`${id}_${x}`)));
    for (const [k, v] of q.globals)
        if (sets.has(k.value) && v instanceof Struct) for (const [key] of v.entries) if (key) out.add(key.value);
    return out;
}

export function checkHooks(
    c: Career,
    hooks: readonly string[],
    alike: (name: number) => boolean = () => false,
): Finding[] {
    const out: Finding[] = [];
    if (c.prefix === null) return out;
    for (const h of hooks) {
        const brought = checksum(c.prefix + h);
        // (brought under the prefix, or the source's own installed over THUG2's name by a layer: the source's runs)
        // (and the source's differs from THUG2's - an alike one is the same code)
        if (
            c.sourceScripts.has(checksum(h)) &&
            !c.scripts.has(brought) &&
            !c.installed.has(checksum(h)) &&
            !alike(checksum(h))
        )
            out.push({
                check: "hooks",
                career: c.id,
                level: "-",
                what: `${h}: the source game defines it but the career has no ${c.prefix}${h} (THUG2's runs)`,
            });
    }
    return out;
}

export function checkCalls(c: Career, engine: ReadonlySet<number>, commands: ReadonlySet<number>): Finding[] {
    const out: Finding[] = [];
    const seen = new Set<string>();
    for (const call of c.calls) {
        const n = call.name;
        if (c.scripts.has(n) || c.installed.has(n) || commands.has(n) || engine.has(n)) continue;
        const key = `${call.level}:${n}`;
        if (seen.has(key)) continue;
        seen.add(key);
        const lv = c.levels.find((x) => x.level === call.level);
        const source =
            c.sourceScripts.has(n) || lv?.sourceScripts?.has(n) ? "a SOURCE script not brought" : "unknown to both";
        out.push({
            check: "calls",
            career: c.id,
            level: call.level,
            what: `${nameOf(c, n)} called (in ${nameOf(c, call.script)}): no script, command or engine name (${source})`,
        });
    }
    return out;
}

export function checkIds(c: Career): Finding[] {
    const out: Finding[] = [];
    const seen = new Set<string>();
    for (const e of c.elementIds) {
        const l = c.levels.find((x) => x.level === e.level);
        if (!l?.nodes.has(e.id)) continue;
        const key = `${e.level}:${e.id}:${e.script}`;
        if (seen.has(key)) continue;
        seen.add(key);
        out.push({
            check: "ids",
            career: c.id,
            level: e.level,
            what: `${e.command} id=${nameOf(c, e.id)} in ${nameOf(c, e.script)}: the same name as a node of the level`,
        });
    }
    const killSeen = new Set<string>();
    for (const k of c.prefixKills) {
        const node = nameOf(c, k.node);
        const key = `${k.level}:${k.node}:${k.script}:${k.command}`;
        if (killSeen.has(key)) continue;
        killSeen.add(key);
        const p = c.levels.find((x) => x.level === k.level)?.nodes.get(k.node);
        const cls = p?.get(CLASS);
        const kind = `${isName(cls) ? nameOf(c, cls.value) : "?"}${p && bareFlagIn(p, PROXIM_ALWAYS_LIVE) ? ", ProximAlwaysLive" : ""}`;
        if (node.toLowerCase().startsWith(k.prefix.toLowerCase()))
            out.push({
                check: "ids",
                career: c.id,
                level: k.level,
                what: `${k.command} prefix=${k.prefix} in ${nameOf(c, k.script)}, the TriggerScript of ${node} (${kind}): takes in its own node`,
            });
    }
    return out;
}

export const CHECKS = [
    "goal_list",
    "goal_refs",
    "goal_flags",
    "chapters",
    "hooks",
    "calls",
    "ids",
    "source_scripts",
    "nodes",
] as const;

export function scan(game: string, careers: readonly string[] = [], checks: readonly string[] = CHECKS): Finding[] {
    const root = gameRoot(game);
    const ids = careers.length
        ? careers
        : fs
              .readdirSync(game)
              .filter(
                  (f) =>
                      f.startsWith("thug2-decomp-") &&
                      fs.existsSync(path.join(game, f, "careers", `${f.slice(13)}.json`)),
              )
              .map((f) => f.slice(13))
              .sort();
    const shared = readShared(root, game);
    const engine = engineNames();
    const commands = commandNames();
    const hooks = hookNames();
    const thug2 = readThug2(root);
    const out: Finding[] = [];
    for (const id of ids) {
        const c = readCareer(game, id, shared, engine);
        if (checks.includes("goal_list")) out.push(...checkGoalList(c, shared.scripts));
        if (checks.includes("goal_refs")) out.push(...checkGoalRefs(c));
        if (checks.includes("goal_flags")) out.push(...checkGoalFlags(c));
        if (checks.includes("chapters")) out.push(...checkChapters(c));
        if (checks.includes("hooks")) {
            const folder = stagedScripts(game, id);
            const source =
                folder === null ? null : readSource(folder, sourceWeights(careerGame(game, id)), careerGame(game, id));
            const alike = (n: number): boolean =>
                source?.scripts.has(n) === true && source.scripts.get(n) === thug2.scripts.get(n);
            out.push(...checkHooks(c, hooks, alike));
        }
        if (checks.includes("calls")) out.push(...checkCalls(c, engine, commands));
        if (checks.includes("ids")) out.push(...checkIds(c));
        if (checks.includes("source_scripts")) out.push(...checkSourceScripts(c, commands));
        if (checks.includes("nodes")) out.push(...checkNodes(c));
        const goals = c.levels.reduce((a, l) => a + l.goals.length, 0);
        print(`== ${id}: ${c.levels.length} levels, ${goals} goals added, ${c.chapters.length} chapter stages`);
    }
    return out;
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values } = parseCli(
        "career_bugscan.ts --game <folder> [--career <id>]... [--check <name>]... [--json] [--list]",
        {
            args: argv,
            options: {
                game: { type: "string", default: DEFAULT_GAME },
                career: { type: "string", multiple: true },
                check: { type: "string", multiple: true },
                json: { type: "boolean", default: false },
                list: { type: "boolean", default: false },
            },
        },
    );
    const checks = values.check ?? [...CHECKS];
    for (const c of checks)
        if (!(CHECKS as readonly string[]).includes(c)) exitWith(`career_bugscan.ts: no check ${c}`);
    const findings = scan(values.game, values.career ?? [], checks);
    if (values.json) {
        print(JSON.stringify(findings, null, 2));
        return 0;
    }
    for (const check of checks) {
        const of = findings.filter((f) => f.check === check);
        const by = new Map<string, number>();
        for (const f of of) by.set(f.career, (by.get(f.career) ?? 0) + 1);
        print(`${check}: ${of.length} (${[...by].map(([k, v]) => `${k} ${v}`).join(", ") || "none"})`);
        for (const f of values.list ? of : of.slice(0, 15)) print(`  ${f.career} ${f.level}: ${f.what}`);
    }
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
