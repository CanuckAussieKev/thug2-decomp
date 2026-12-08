// NOT ORIGINAL - level parity: script differences that do the same thing in a network game, written another way.
//
// A script rewritten by one side's converter can differ in form only. Each rule here turns a statement into what it
// does (a canonical statement), on both sides, so that two scripts doing the same compare equal. Rules (round
// TPSCRIPTS, each read from both sides' scripts and the game's own):
//
// - kill: a call that kills the skater - THUG2's SK3_KillSkater / _Water / _Pungee (game/misc/SK4_Scripts.qb), the
//   skater's KillSkater member, or a level script that makes one of those calls (RU_KillSkater, HI_KillSkater_LittleDogs,
//   JS_KillSkater_Tok, NY_KillWater...) - is what it does to the skater: how (water: SK3_Killskater_Finish's splash, the
//   skater hidden and 0.5 s more before the respawn; instant: the KillSkater member alone, no fade) and where it puts the
//   skater back. The place: `nodename=` / `node=`; none: KillSkater's own choice - the first restart linked from the node
//   whose script runs it (game/rider/rider.cpp kKillSkater, the script's list_link), read from that side's trigger nodes
//   that run the script. The messages, sounds, death fade colour and `Bail` (the bail animation during the same 0.25 s)
//   are each machine's own: not compared.
// - create / kill: THUGPRO's THUGPRO_SafeKill (Kill if alive), THUGPRO_SafeCreate (Create if not alive) and
//   THUGPRO_ForceCreate (Create, or Kill then Create when alive) - thugpro_utils.q - leave the node killed / created as
//   Kill / Create do (THUG2's Kill of a dead node and Create of a live one change nothing in what exists).

import { nameChecksum as ck } from "thug2-level-converter-core/level_port/qb_data.ts";
import type { LevelSide, NodeRec, ScriptRec } from "./level_parity_compare.ts";
import { scriptRec } from "./level_parity_compare.ts";

const KILLERS = new Map<string, string>([
    ["sk3_killskater", "normal"],
    ["sk3_killskater_pungee", "normal"],
    ["sk3_killskater_finish", "normal"],
    ["sk3_killskater_water", "water"],
    ["killskater", "instant"],
]);
const RESTART = ck("Restart");
// (a level script followed as a kill wrapper: its name says kill - RU_KillSkater, NY_KillWater, ALF_SI_KillSkater_Shark -;
// not the object / script commands that kill something else)
const WRAPPER = /kill/i;
const NOT_WRAPPER =
    /^(?:kill|obj_?kill\w*|killspawnedscript|killskatercamanim|killskaterbail\w*|safekill|thugpro_safekill)$/i;

/** The text between the parenthesis at `open` and its match (strings skipped), and the index after the match. */
function balanced(text: string, open: number): [string, number] | null {
    let depth = 0;
    let quote = false;
    for (let i = open; i < text.length; i++) {
        const c = text[i]!;
        if (quote) {
            if (c === "\\") i++;
            else if (c === '"') quote = false;
            continue;
        }
        if (c === '"') quote = true;
        else if (c === "(" || c === "[" || c === "{") depth++;
        else if (c === ")" || c === "]" || c === "}") {
            depth--;
            if (depth === 0) return [text.slice(open + 1, i), i + 1];
        }
    }
    return null;
}

interface Kill {
    how: string; // normal | water | instant
    node: string | null; // the restart's name (lower case); null: KillSkater's own choice
}

/** What a call passes: its flags (`N.X` alone, lower case) and keyed values (`key: N.Y`, lower case), the caller's
 * own put in for `p.<x>` values and for `all(p)`. */
interface Args {
    flags: Set<string>;
    values: Map<string, string>;
}

function parseArgs(text: string, caller: Args): Args {
    const out: Args = { flags: new Set(), values: new Map() };
    if (/\ball\(p\)/.test(text)) {
        for (const f of caller.flags) out.flags.add(f);
        for (const [k, v] of caller.values) out.values.set(k, v);
    }
    // (the values first, then the flags: a value's N.Y is not a flag)
    const rest = text.replace(/\b(\w+)\s*:\s*(N\.\w+|p\.\w+|"[^"]*"|[-\d.]+)/g, (_m, k: string, v: string) => {
        const key = k.toLowerCase();
        if (v.startsWith("N.")) out.values.set(key, v.slice(2).toLowerCase());
        else if (v.startsWith("p.")) {
            const from = caller.values.get(v.slice(2).toLowerCase());
            if (from !== undefined) out.values.set(key, from);
        } else out.values.set(key, v);
        return "";
    });
    for (const m of rest.matchAll(/\bN\.(\w+)/g)) out.flags.add(m[1]!.toLowerCase());
    return out;
}

/** The statements of a script body that run for these arguments: the branches of `if (GotParam X)` / `if
 * (!(GotParam X))` the arguments decide are followed, any other condition's branches all are. */
function runningText(body: string, args: Args): string {
    const lines = body.split("\n");
    const stack: { take: boolean | null }[] = [];
    const out: string[] = [];
    const has = (x: string) => args.flags.has(x) || args.values.has(x);
    for (const line of lines) {
        const t = line.trim();
        const cond = /^(?:\} else )?if \((!\()?yield\* GotParam\(N\.(\w+)\)\)?\) \{$/i.exec(t);
        // (a goal's branch - `if (yield* GoalManager_GoalIsActive(...))` - runs only while that goal is on: not in free skate)
        const goal = /^(?:\} else )?if \((!\()?yield\* GoalManager_\w+\(/i.exec(t);
        const take = cond ? has(cond[2]!.toLowerCase()) !== Boolean(cond[1]) : goal ? Boolean(goal[1]) : null;
        if (t.startsWith("} else if")) {
            stack.pop();
            stack.push({ take });
            continue;
        }
        if (t === "} else {") {
            const top = stack.at(-1);
            if (top && top.take !== null) top.take = !top.take;
            continue;
        }
        if (/^if \(.*\) \{$/.test(t) || /^(?:while|for|do)\b.*\{$/.test(t)) {
            stack.push({ take });
            continue;
        }
        if (t === "}" || t === "} while (true);" || /^\}\s*while/.test(t)) {
            stack.pop();
            continue;
        }
        if (stack.every((b) => b.take !== false)) out.push(line);
    }
    return out.join("\n");
}

/** The kill a script makes when called with `args` (its first kill call that runs, followed a few calls deep). */
function killOf(
    rec: ScriptRec | undefined,
    args: Args,
    find: (name: string) => ScriptRec | undefined,
    depth: number,
    anyCall = false,
): Kill | null {
    if (!rec || depth > 4) return null;
    const body = runningText(rec.raw.replace(/^script\([^\n]*\n/, "").replace(/\n\}\);\s*$/, ""), args);
    for (const m of body.matchAll(/yield\*\s*(?:on\([^)]*\)\.)?(\w+)\(/g)) {
        const at = (m.index ?? 0) + m[0].length - 1;
        const k = callKill(m[1]!, balanced(body, at)?.[0] ?? "", args, find, depth, anyCall);
        if (k) return k;
    }
    return null;
}

function callKill(
    name: string,
    text: string,
    caller: Args,
    find: (name: string) => ScriptRec | undefined,
    depth: number,
    anyCall = false,
): Kill | null {
    const a = parseArgs(text, caller);
    const how = KILLERS.get(name.toLowerCase());
    if (how !== undefined)
        return {
            how: a.flags.has("water") && how === "normal" ? "water" : how,
            node: a.values.get("nodename") ?? a.values.get("node") ?? null,
        };
    if (NOT_WRAPPER.test(name) || (!anyCall && !WRAPPER.test(name))) return null;
    return killOf(find(name), a, find, depth + 1, anyCall);
}

const NO_ARGS: Args = { flags: new Set(), values: new Map() };

/** The restart KillSkater picks with no node for a script: the first restart linked from the nodes running it (all
 * the same), "?" when they differ, "none" when none links one (the skater is not put back). */
export function linkedRestart(side: LevelSide, script: number): string {
    const nodes = side.nodes ?? [];
    const byIndex = new Map<number, NodeRec>(nodes.map((n) => [n.index, n]));
    const found = new Set<string>();
    for (const n of nodes) {
        if (n.trigger !== script) continue;
        const links = n.struct.get("Links");
        let pick = "none";
        if (Array.isArray(links))
            for (const l of links) {
                const m = byIndex.get(Number(l));
                if (m && m.cls === RESTART) {
                    pick = (side.names.get(m.name) ?? `#${m.name}`).toLowerCase();
                    break;
                }
            }
        found.add(pick);
    }
    if (found.size === 1) return [...found][0]!;
    return found.size === 0 ? "none" : "?";
}

/**
 * `rec` with every kill call written as what it does (`yield* KILL_<how>_<node>();`). `script` is the script's name
 * checksum (its trigger nodes give KillSkater's own choice); `find` looks a called script up (this side's first).
 */
export function killCanonical(
    rec: ScriptRec,
    side: LevelSide,
    script: number,
    find: (name: string) => ScriptRec | undefined,
): ScriptRec {
    const raw = rec.raw;
    let out = "";
    let at = 0;
    let changed = false;
    for (const m of raw.matchAll(/yield\*\s*(?:on\([^)]*\)\.)?(\w+)\(/g)) {
        const start = m.index ?? 0;
        if (start < at) continue;
        const name = m[1]!;
        if (/^script$/.test(name)) continue;
        const open = start + m[0].length - 1;
        const b = balanced(raw, open);
        if (!b) continue;
        const k = callKill(name, b[0], NO_ARGS, find, 0);
        if (!k) continue;
        let end = b[1];
        if (raw[end] === ";") end++;
        const node = k.node ?? linkedRestart(side, script);
        out += `${raw.slice(at, start)}yield* KILL_${k.how}_${node.replace(/\W/g, "_")}();`;
        at = end;
        changed = true;
    }
    const text = (changed ? out + raw.slice(at) : raw).replace(
        /\bTHUGPRO_(?:SafeKill|SafeCreate|ForceCreate)\(/g,
        (m) => (/kill/i.test(m) ? "Kill(" : "Create("),
    );
    if (text === raw) return rec;
    return scriptRec(text, rec.file);
}

/** The kill a level script makes (its first kill call, wrappers followed): "<how> <restart>" - the restart KillSkater's
 * own choice when the call names none - or null when it kills nobody. */
export function scriptKill(
    rec: ScriptRec | undefined,
    side: LevelSide,
    script: number,
    find: (name: string) => ScriptRec | undefined,
): string | null {
    const k = killOf(rec, NO_ARGS, find, 0, true);
    return k ? `${k.how} ${(k.node ?? linkedRestart(side, script)).toLowerCase()}` : null;
}
