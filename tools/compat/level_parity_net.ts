// NOT ORIGINAL - what exists and runs in a NETWORK game, for tools/compat/level_parity.ts: the level as a network game
// plays it, on one side (ours or THUGPRO's), from its node array and its level scripts. Pure functions over the
// emitted TypeScript of the scripts (tools/qbjs emit_ts.ts) and the node records; no file is read here.
//
// The engine rules it follows (src/ of this repository):
//   absent           Skate::should_be_absent (game/skate/skate_module_state.cpp): a node with AbsentInNetGames is left out
//                    in a network game - ParseNodeArray skips it (game/commands/node_object_cfuncs.cpp: no object, no
//                    rail - engine/objects/rail_manager.cpp add_from_node_array -, no trick object, its LevelObject /
//                    LevelGeometry sector switched off), a script's Create / Kill / Show / Hide of it does nothing
//                    (node_command: false in a network game for a skipped node), its TriggerScript never runs
//                    (engine/objects/trigger_component.cpp). Restart and crown nodes are NOT filtered (engine/objects/
//                    proximity.cpp get_restart_nodes, gamenet_game_handlers.cpp handle_crown_spawn walk every node).
//   created          a LevelGeometry sector is live (drawn, collided with) only when its node is CreatedAtStart or a
//                    script creates it; a LevelObject's sector is switched off at ParseNodeArray and lives only as the
//                    object a CreatedAtStart / Create makes (set_up_level_geometry, create_from_node); a rail is active
//                    only when CreatedAtStart or created (rail_manager kRailFlagActive). A sector no node names stays as
//                    loaded (live).
//   scripts          a network game runs the level structure's startup_script, setup_script and goals_script (Levels
//                    load_level: goals_script unconditionally, then InitialiseCreatedGoals DoNotCreateGoalPeds), the
//                    TriggerScripts of the nodes it has, the host's option toggles, goal scripts in Goal Attack.
//                    Branches on InNetGame / InMultiplayerGame (true), InSplitScreenGame (false) and GameModeEquals of a
//                    mode no network game has (is_career, is_classic, is_singlesession, is_creategoals, is_parkeditor,
//                    is_freeskate: false; is_net true - gamemodes/gamemode.qb, every net mode has is_net) are resolved;
//                    any other test keeps both branches.
//   options          THUGPRO runs every <prefix>_LEVEL_CHANGE_0n with `off` at each game's start (HandleLevelOptionObjects,
//                    thugpro_server.q - by GameFlow, every mode); ours runs the defaults from the level's own setup
//                    (game/online/thugpro_peer.cpp apply_server_info: only options switched on are run there).
//   pro sets         THPS4's levels and New York: every Proset1-7 / G_COMP set killed and its NOT set created at the
//                    start on both sides (THUGPRO's HandleProtrickObjects; ours thugpro_peer.cpp apply_pro_set).

import { nameChecksum } from "thug2-level-converter-core/level_port/qb_data.ts";

const ck = nameChecksum;

// --- conditions --------------------------------------------------------------------------------------------------------

/** true / false / null (the test depends on something a network game does not decide). */
import { NEVER } from "thug2-level-converter-core/level_port/script_port.ts";

export type Tri = boolean | null;

/** Values the caller fixes for this pass: `gotparam:on` -> false etc. (lower case). */
export type Assume = ReadonlyMap<string, boolean>;

const NOT_NET_MODES = new Set([
    "is_career",
    "is_classic",
    "is_singlesession",
    "is_creategoals",
    "is_parkeditor",
    "is_freeskate",
]);

function atom(name: string, args: string, assume?: Assume): Tri {
    const n = name.toLowerCase();
    const arg = /N\.(\w+)/.exec(args)?.[1]?.toLowerCase() ?? "";
    if (n === "innetgame" || n === "inmultiplayergame") return true;
    if (n === "insplitscreengame") return false;
    // IsCareerMode: game_mode_is_true(is_career) (game/skate/career_cfuncs.cpp) - never in a network mode
    if (n === "iscareermode") return false;
    if (n === "gamemodeequals") {
        if (NOT_NET_MODES.has(arg)) return false;
        if (arg === "is_net") return true;
        return null;
    }
    if (n === "gotparam" && assume?.has(`gotparam:${arg}`)) return assume.get(`gotparam:${arg}`)!;
    // the converters' "never" parameter: no caller passes it (core level_port/script_port.ts NEVER) - the branch is dead
    if (n === "gotparam" && arg === NEVER.toLowerCase()) return false;
    return null;
}

const or3 = (a: Tri, b: Tri): Tri => (a === true || b === true ? true : a === false && b === false ? false : null);
const and3 = (a: Tri, b: Tri): Tri => (a === false || b === false ? false : a === true && b === true ? true : null);
const not3 = (a: Tri): Tri => (a === null ? null : !a);

const COND_TOKEN = /\s+|&&|\|\||"(?:[^"\\]|\\.)*"|[A-Za-z_$][\w$]*|\d+(?:\.\d+)?|./g;

/** The value of an `if (...)` condition in a network game (null: not decided). */
export function evalCondition(text: string, assume?: Assume): Tri {
    const toks = [...text.matchAll(COND_TOKEN)].map((m) => m[0]).filter((t) => !/^\s+$/.test(t));
    let i = 0;
    const peek = () => toks[i];
    const take = () => toks[i++];
    // the text of a balanced (...) at i (i at "("), returned without the parentheses
    const group = (): string => {
        if (peek() !== "(") return "";
        let depth = 0;
        const start = i;
        do {
            const t = take();
            if (t === "(") depth++;
            else if (t === ")") depth--;
        } while (depth > 0 && i < toks.length);
        return toks.slice(start + 1, i - 1).join("");
    };
    // an operand this reader does not know: skipped up to the next operator / closing bracket at its depth
    const skip = (): Tri => {
        let depth = 0;
        while (i < toks.length) {
            const t = peek()!;
            if (depth === 0 && (t === "&&" || t === "||" || t === ")" || t === ",")) break;
            if (t === "(" || t === "[" || t === "{") depth++;
            if (t === ")" || t === "]" || t === "}") depth--;
            i++;
        }
        return null;
    };
    const fnValue = (): Tri => {
        const t = peek();
        if ((t === "or" || t === "and" || t === "not") && toks[i + 1] === "(") {
            take();
            take();
            const vals: Tri[] = [fnValue()];
            while (peek() === ",") {
                take();
                vals.push(fnValue());
            }
            if (peek() === ")") take();
            if (t === "not") return not3(vals[0] ?? null);
            return vals.reduce((a, b) => (t === "or" ? or3(a, b) : and3(a, b)));
        }
        if ((t === "fn" || t === "G") && toks[i + 1] === ".") {
            take();
            take();
            const name = take() ?? "";
            const args = t === "fn" ? group() : "";
            const v = atom(name, args, assume);
            if (peek() !== "," && peek() !== ")" && i < toks.length) return skip(); // (part of a bigger expression)
            return v;
        }
        return skip();
    };
    const primary = (): Tri => {
        const t = peek();
        if (t === "(") {
            take();
            const v = orExpr();
            if (peek() === ")") take();
            return v;
        }
        if (t === "yield" && toks[i + 1] === "*") {
            take();
            take();
            const name = take() ?? "";
            if (peek() === ".") return skip(); // (on(x).Foo(): another object's test)
            const args = group();
            return atom(name, args, assume);
        }
        if (t === "test" && toks[i + 1] === "(") {
            take();
            take();
            const v = fnValue();
            if (peek() === ")") take();
            return v;
        }
        return skip();
    };
    const unary = (): Tri => {
        if (peek() === "!") {
            take();
            return not3(unary());
        }
        return primary();
    };
    const andExpr = (): Tri => {
        let v = unary();
        while (peek() === "&&") {
            take();
            v = and3(v, unary());
        }
        return v;
    };
    const orExpr = (): Tri => {
        let v = andExpr();
        while (peek() === "||") {
            take();
            v = or3(v, andExpr());
        }
        return v;
    };
    try {
        const v = orExpr();
        return i >= toks.length ? v : null;
    } catch {
        return null;
    }
}

// --- a script as a network game runs it ------------------------------------------------------------------------------

const IF_LINE = /^(\s*)if \((.*)\) \{$/;

/**
 * A script's emitted text with the branches a network game cannot take left out (see evalCondition): an `if` whose
 * test is decided keeps only the branch taken, unwrapped. The text stays a script for scriptRec (tokens compared).
 */
export function pruneForNet(raw: string, assume?: Assume): string {
    const lines = raw.split("\n");
    const out: string[] = [];
    walk(lines, 0, lines.length, out, assume);
    return out.join("\n");
}

function walk(lines: readonly string[], from: number, to: number, out: string[], assume?: Assume): void {
    let i = from;
    while (i < to) {
        const line = lines[i]!;
        const m = IF_LINE.exec(line);
        if (!m) {
            out.push(line);
            i++;
            continue;
        }
        const indent = m[1]!;
        const branches: { cond: string | null; start: number; end: number }[] = [];
        let cond: string | null = m[2]!;
        let start = i + 1;
        let j = i + 1;
        let ok = false;
        while (j < to) {
            const l = lines[j]!;
            if (l.startsWith(`${indent}}`) && !l.startsWith(`${indent} `)) {
                const rest = l.slice(indent.length);
                branches.push({ cond, start, end: j });
                if (rest === "}") {
                    ok = true;
                    break;
                }
                const elseIf = /^\} else if \((.*)\) \{$/.exec(rest);
                if (elseIf) cond = elseIf[1]!;
                else if (rest === "} else {") cond = null;
                else break; // (not an if-chain closer: left as written)
                start = j + 1;
            }
            j++;
        }
        if (!ok) {
            out.push(line);
            i++;
            continue;
        }
        let opened = false;
        for (const b of branches) {
            const v = b.cond === null ? true : evalCondition(b.cond, assume);
            if (v === false) continue;
            if (v === true && !opened) {
                walk(lines, b.start, b.end, out, assume); // the branch taken, unwrapped
                break;
            }
            out.push(
                opened
                    ? v === true
                        ? `${indent}} else {`
                        : `${indent}} else if (${b.cond}) {`
                    : `${indent}if (${b.cond}) {`,
            );
            opened = true;
            walk(lines, b.start, b.end, out, assume);
            if (v === true) break;
        }
        if (opened) out.push(`${indent}}`);
        i = j + 1;
    }
}

// --- what scripts create and kill ------------------------------------------------------------------------------------

export interface NodeOps {
    create: Set<number>; // node names (checksums)
    kill: Set<number>;
    createPrefix: string[]; // lower case
    killPrefix: string[];
    unresolved: number; // Create / Kill of a name passed in (p.x): not followed
}

export const emptyOps = (): NodeOps => ({
    create: new Set(),
    kill: new Set(),
    createPrefix: [],
    killPrefix: [],
    unresolved: 0,
});

const OP_CALL =
    /yield\* (Create|Kill|THUGPRO_ForceCreate|THUGPRO_SafeKill|ForceCreate|SafeKill|SafeCreate)\(\s*(?:\{([^}]*)\}|N\.(\w+))/gi; // (QB names: any case)

/** The nodes a script's text creates and kills by name / prefix (Create, Kill and THUGPRO's helpers). */
export function nodeOps(text: string, into: NodeOps = emptyOps()): NodeOps {
    for (const m of text.matchAll(OP_CALL)) {
        const kill = /kill/i.test(m[1]!);
        if (m[3]) {
            (kill ? into.kill : into.create).add(ck(m[3]));
            continue;
        }
        const body = m[2] ?? "";
        const name = /\bname:\s*N\.(\w+)/i.exec(body)?.[1];
        const prefix = /\bprefix:\s*"([^"]*)"/i.exec(body)?.[1] ?? /\bprefix:\s*N\.(\w+)/i.exec(body)?.[1];
        if (name) (kill ? into.kill : into.create).add(ck(name));
        else if (prefix) (kill ? into.killPrefix : into.createPrefix).push(prefix.toLowerCase());
        else into.unresolved++;
    }
    return into;
}

// --- pro sets (THPS4's levels and New York) ---------------------------------------------------------------------------

export const PRO_SET_LEVELS = new Set([
    "load_practice",
    "load_sch",
    "load_alc",
    "load_sf2",
    "load_kon",
    "load_lon",
    "load_jnk",
    "load_zoo",
    "load_cnv",
    "load_hof",
    "load_ny",
]);
/** Pro sets switched off at a game's start: killed (geometry, triggers), their NOT sets killed then created. */
export function proSetsOff(): { kill: string[]; create: string[] } {
    const kill: string[] = [];
    const create: string[] = [];
    for (let n = 1; n <= 7; n++) {
        kill.push(`proset${n}`, `trg_proset${n}`);
        create.push(`proset${n}not`, `trg_proset${n}not`);
    }
    kill.push("g_comp", "trg_g_comp", "trg_comp");
    create.push("g_compnot", "trg_g_compnot");
    return { kill, create };
}
