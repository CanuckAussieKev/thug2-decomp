// NOT ORIGINAL - (round TRICKSALL) every trick a ported career's source game defines, and how each fares in the career
// as the game holds it (tools/career_audit.ts `--list tricks`).
//
// A trick is what the source game's own data and skater scripts make one - a named, scored move:
//   - data: a trick structure (career_tricks.ts isTrick: Params naming it, Scr / Scripts / Template saying what runs) -
//     a global (Trick_Kickflip) or held in a list's entry (DoubleKickFlip's {Trigger Scr=FlipTrick Params=...});
//   - code: a statement of one of the skater layer's scripts (career_tricks.ts SKATER_LAYER_FILES) whose structure has a
//     name and a score (THPS3's grind scripts: `Grind {name=<name score=100 ...}`).
// Its kind is what runs it (the data's Scr / the statement's command), with the source's own IsSpecial / IsExtra.
// For each, in the career (the overlay's Levels.qb entry: trick set, skater layer, translated scripts, the trick clips):
//   present    the career holds the source's trick: the set's field at the same place, or the layer's / overlay's
//              translated script with the trick's statement;
//   triggered  a trick-list entry the career has names it with a trigger kind THUG2's engine reads, whole - inline, by
//              its global, its script (Scripts arrays, Prefix + Template), through a key map's slot (the career profile's
//              bindings) or as an extra-trick list's entry;
//   scored     its score is kept;
//   animated   each clip it names (the source's animation keys) is the source game's clip, loaded by the career (or the
//              source game's skater set has no clip of the name - counted apart);
//   assignable a trick the source's Edit Tricks list (ConfigurableTricks) offers is offered by the career's.
// Besides: every trick list a source skater script or the set's data names (SetExtraTricks lists and their aliases)
// that resolves to nothing in the career.
// Nothing is decided per name: tricks, kinds and lists come from the files.

import * as fs from "node:fs";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { Local, Name, type QbValue, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { animationKeys, animName, animSetRows, loadScript, SKATER_RIGS } from "./pipeline/menu_level/career_anims.ts";
import {
    EDIT_TRICKS_LIST,
    engineEntries,
    isTrick,
    isTrickList,
    SKATER_LAYER_FILES,
    TRIGGER_VALUES,
} from "./pipeline/menu_level/career_tricks.ts";
import { loadScriptName } from "./pipeline/thps4_skater/own_skeleton.ts";

const cs = qb.checksum;
const NAME = cs("name");
const SCORE = cs("score");
const PARAMS = cs("Params");
const SCR = cs("Scr");
const TRICKSLOT = cs("trickslot");
const PREFIX = cs("Prefix");
const TEMPLATE = cs("Template");
const IS_SPECIAL = cs("IsSpecial");
const IS_EXTRA = cs("IsExtra");
const TRIGGER_KEYS = new Set(["Trigger", "Alt_Trigger", "Xbox_Trigger", "NGC_Trigger"].map(cs));
const KINDS = new Map([...TRIGGER_VALUES].map(([k, v]) => [cs(k), v]));

export type Status = "ok" | "missing" | "broken";
export interface TrickRow {
    where: string; // global, global[i]..., or script:<name>
    file: string;
    name: string; // its on-screen name
    kind: string; // what runs it (+ special / extra)
    present: boolean;
    triggered: "yes" | "bad trigger" | "no";
    sourceTriggered: boolean; // the source game's own data triggers it (else: unreachable there too - counted apart)
    scored: boolean;
    // the clips it names: the career's own of the source's; the source game's skater set has none of the name; the
    // career names the source's name itself (no clip of its own loaded - THUG2's of the name, if any, plays: THPS3's
    // unreadable KickFlip, round CAREERANIMS's written-up exception); anything else (another career's clip...)
    anims: { own: number; noSourceClip: string[]; unloaded: string[]; notOwn: string[] };
    assignable: boolean | undefined; // undefined: the source's Edit Tricks doesn't offer it
    problems: string[];
}
export interface TrickInventory {
    career: string;
    rows: TrickRow[];
    lists: { named: number; unresolved: string[] }; // trick lists the source's skater scripts / set data name
    // the source's scripts the overlay defines under their own names more than once (another career's of the name may
    // answer in this one)
    shared: string[];
    editTricks: { source: number; career: number; missing: string[] };
}

type Step = number | { key: number };
interface Found {
    top: number;
    path: Step[];
    value: Struct;
    file: string;
}

// Every trick structure a value holds (itself included), with its path.
function dataTricks(top: number, v: QbValue, file: string, path: Step[], out: Found[]): void {
    if (v instanceof Struct) {
        if (isTrick(v)) out.push({ top, path, value: v, file });
        for (const [k, x] of v.entries) if (k !== null) dataTricks(top, x, file, [...path, { key: k.value }], out);
    } else if (Array.isArray(v)) for (const [i, x] of v.entries()) dataTricks(top, x, file, [...path, i], out);
}

function at(v: QbValue | undefined, path: readonly Step[]): QbValue | undefined {
    for (const s of path) {
        if (v === undefined) return undefined;
        if (typeof s === "number") v = Array.isArray(v) ? v[s] : undefined;
        else v = v instanceof Struct ? v.entries.find(([k]) => k?.value === s.key)?.[1] : undefined;
    }
    return v;
}

const text = (v: QbValue | undefined): string | undefined =>
    v instanceof Local ? v.text : typeof v === "string" ? v : undefined;
const params = (s: Struct): Struct | undefined => {
    const p = s.get(PARAMS);
    return p instanceof Struct ? p : undefined;
};
const has = (s: Struct | undefined, key: number): boolean => s?.entries.some(([k]) => k?.value === key) ?? false;

// Every name under an animation key (`keys`) in a value.
function animsIn(v: QbValue, keys: ReadonlySet<number>, under: boolean, out: Set<number>): void {
    if (v instanceof Name) {
        if (under) out.add(v.value);
    } else if (v instanceof Struct)
        for (const [k, x] of v.entries) animsIn(x, keys, k !== null && keys.has(k.value), out);
    else if (Array.isArray(v)) for (const x of v) animsIn(x, keys, under, out);
}

function namesIn(v: QbValue, out: Set<number>): void {
    if (v instanceof Name) out.add(v.value);
    else if (v instanceof Struct) for (const [, x] of v.entries) namesIn(x, out);
    else if (Array.isArray(v)) for (const x of v) namesIn(x, out);
}

// A script's trick statements: each statement whose first structure holds `name` and `score` at its top - the command
// it starts with, its keys and names under the structure (anims among them by key), and its name's text (the
// structure's own, or the script's `name = "..."` the structure hands on with <name).
interface CodeTrick {
    command: number;
    name: string;
    keys: Set<number>;
    anims: Set<number>;
    flags: Set<number>; // unnamed names (IsSpecial...) and keys
}
function codeTricks(statements: readonly qb.Statement[], animKeys: ReadonlySet<number>): CodeTrick[] {
    const out: CodeTrick[] = [];
    let assigned: string | undefined;
    for (const line of statements) {
        const t = line.filter(([x]) => x !== 0x01 && x !== 0x02);
        if (t[0]?.[0] === 0x16 && t[1]?.[0] === 0x07 && t[0][1].readUInt32LE(0) === NAME) {
            const [vt, vp] = t[2] ?? [0, Buffer.alloc(0)];
            if (vt === 0x1b || vt === 0x1c) assigned = qb.rstripNul(vp).toString("latin1");
        }
        const open = t.findIndex(([x]) => x === 0x03);
        if (open < 0 || t[0]?.[0] !== 0x16) continue;
        const keys = new Set<number>();
        const anims = new Set<number>();
        const flags = new Set<number>();
        let name: string | undefined;
        let depth = 0;
        for (let i = open; i < t.length; i++) {
            const [x, p] = t[i]!;
            if (x === 0x03 || x === 0x05) depth++;
            else if (x === 0x04 || x === 0x06) depth--;
            if (depth === 0) break;
            if (depth !== 1 || x !== 0x16) continue;
            const k = p.readUInt32LE(0);
            if (t[i + 1]?.[0] === 0x07) {
                keys.add(k);
                flags.add(k);
                const [vt, vp] = t[i + 2] ?? [0, Buffer.alloc(0)];
                if (k === NAME && (vt === 0x1b || vt === 0x1c)) name = qb.rstripNul(vp).toString("latin1");
                if (animKeys.has(k) && vt === 0x16) anims.add(vp.readUInt32LE(0));
            } else if (t[i - 1]?.[0] !== 0x07 && t[i - 1]?.[0] !== 0x2d) flags.add(k);
        }
        if (keys.has(NAME) && keys.has(SCORE))
            out.push({ command: t[0][1].readUInt32LE(0), name: name ?? assigned ?? "?", keys, anims, flags });
    }
    return out;
}

function readFiles(folder: string, weights: boolean): qb.QbFile[] {
    const out: qb.QbFile[] = [];
    for (const n of fs
        .readdirSync(folder)
        .filter((x) => x.toLowerCase().endsWith(".qb"))
        .sort()) {
        try {
            out.push(new qb.QbFile(fs.readFileSync(`${folder}/${n}`), n, weights));
        } catch {
            // (a file whose globals can't be read: the trick set skips it too)
        }
    }
    return out;
}

export interface InventoryInput {
    id: string;
    game: string; // the careers json's game (THPS3...)
    sourceFolder: string; // the staged source scripts
    levelsQb: Uint8Array; // the overlay's Levels.qb
    thug2Prx: string; // THUG2's Data\pre\qb_scripts.prx
    engine: ReadonlySet<number>; // the names the engine looks up (career_audit.ts engineNames)
    profile?: {
        trick_mapping?: Record<string, string>;
        specials?: { trickslot: string; trickname: string }[];
        skaters?: Record<
            string,
            { trick_mapping?: Record<string, string>; specials?: { trickslot: string; trickname: string }[] }
        >;
    };
}

export function inventory(input: InventoryInput): TrickInventory {
    const { id } = input;
    const names = new Map<number, string>();
    const src = readFiles(input.sourceFolder, false);
    for (const f of src) for (const [k, v] of f.names) names.set(k, v);
    const srcGlobals = new Map<number, QbValue>();
    const srcScripts = new Map<number, { st: qb.Statement[]; file: string }>();
    const fileOf = new Map<number, string>();
    for (const f of src) {
        for (const [k, v] of f.globals) {
            srcGlobals.set(k.value, v);
            fileOf.set(k.value, f.name);
        }
        for (const [k, st] of f.scripts) srcScripts.set(k, { st, file: f.name });
    }
    const nameOf = (k: number): string => names.get(k) ?? `#${k.toString(16).padStart(8, "0")}`;

    // THUG2's scripts and the overlay's Levels.qb
    const thug2Files: qb.QbFile[] = [];
    for (const [n, data] of prx.entries(input.thug2Prx, (x) => x.toLowerCase().endsWith(".qb")))
        try {
            thug2Files.push(new qb.QbFile(data, n, true));
        } catch {
            // (unread: as career_audit)
        }
    const thug2Values = new Map<number, QbValue>();
    for (const f of thug2Files) for (const [k, v] of f.globals) thug2Values.set(k.value, v);
    const levels = new qb.QbFile(input.levelsQb, "Levels.qb", true);
    for (const [k, v] of levels.names) if (!names.has(k)) names.set(k, v);
    const levelGlobal = (k: number): QbValue | undefined => levels.globals.find(([n]) => n.value === k)?.[1];
    const entry = ((levelGlobal(cs("ported_careers")) as QbValue[] | undefined) ?? []).find(
        (e) => e instanceof Struct && (e.get(cs("career")) as Name | undefined)?.value === cs(id),
    ) as Struct | undefined;
    const ref = (key: string): QbValue | undefined => {
        const v = entry?.get(cs(key));
        return v instanceof Name ? levelGlobal(v.value) : undefined;
    };
    const fields = new Map<number, QbValue>();
    const set = ref("trick_set");
    if (set instanceof Struct) for (const [k, v] of set.entries) if (k) fields.set(k.value, v);
    const layer = new Map<number, number>();
    const sl = ref("skater_layer");
    if (sl instanceof Struct) for (const [k, v] of sl.entries) if (k && v instanceof Name) layer.set(k.value, v.value);
    const lacked = new Set<number>();
    const lk = ref("trick_set_lacks");
    if (Array.isArray(lk)) for (const x of lk) if (x instanceof Name) lacked.add(x.value);

    // the career's clips (its load script's LoadAnim descChecksums) and the source skater set's
    // (round BATCH15) or, when the career's skater is on its game's own skeleton (round T4CAS3), that skeleton's load
    // script (own_skeleton.ts loadScriptName): its clips keep their own names, no per-career prefix
    const loaded = new Set<number>();
    const DESC = cs("descChecksum");
    const ownLoad = levels.scripts.get(cs(loadScriptName(id)));
    for (const line of [...(levels.scripts.get(cs(loadScript(id))) ?? []), ...(ownLoad ?? [])])
        for (let i = 0; i + 2 < line.length; i++)
            if (line[i]![0] === 0x16 && line[i]![1].readUInt32LE(0) === DESC && line[i + 2]![0] === 0x16)
                loaded.add(line[i + 2]![1].readUInt32LE(0));
    const rig = SKATER_RIGS[input.game];
    const sourceClips = new Set(rig ? animSetRows(src, rig.animSet).map((r) => cs(r.desc)) : []);
    const animKeys = animationKeys([...src, ...thug2Files]);

    // the set's own scripts' and prefixes' renames, back to the source's names
    const back = new Map<number, number>();
    for (const k of [...srcScripts.keys(), ...srcGlobals.keys()]) back.set(cs(`${id}_set_${nameOf(k)}`), k);
    const unset = (k: number): number => back.get(k) ?? k;
    const srcName = (k: number): number => unset(k);

    // the career's script of a source script's name: the layer's install, else the overlay's (a source-only script
    // brought under its own name) - its statements
    const careerScript = (k: number): qb.Statement[] | undefined => {
        const to = layer.get(k);
        if (to !== undefined) return levels.scripts.get(to);
        const own = levels.scripts.get(cs(`${id}_set_${nameOf(k)}`));
        return own ?? levels.scripts.get(k);
    };

    // the profile's bindings: slot -> tricks (every skater's, and the specials)
    const slotTricks = new Map<number, Set<number>>();
    const bind = (slot: string, trick: string): void => {
        const s = slotTricks.get(cs(slot)) ?? new Set<number>();
        s.add(cs(trick));
        slotTricks.set(cs(slot), s);
    };
    const profiles = [input.profile, ...Object.values(input.profile?.skaters ?? {})];
    for (const p of profiles) {
        for (const [slot, trick] of Object.entries(p?.trick_mapping ?? {})) bind(slot, trick);
        for (const sp of p?.specials ?? []) bind(sp.trickslot, sp.trickname);
    }

    // where the career names a name: its overlay scripts, THUG2's scripts it doesn't replace, the set's data
    const named = new Set<number>();
    const scriptNames = (st: Iterable<qb.Statement>): void => {
        for (const line of st)
            for (const [t, p] of line) if (t === 0x16 && p.length === 4) named.add(p.readUInt32LE(0));
    };
    for (const st of levels.scripts.values()) scriptNames(st);
    for (const f of thug2Files) for (const [k, st] of f.scripts) if (!layer.has(k)) scriptNames(st);
    for (const v of fields.values()) namesIn(v, named);

    // the triggered names: each list field's entries (a reached list: one the career names), by trigger
    const triggers = (
        fields: ReadonlyMap<number, QbValue>,
        named: ReadonlySet<number>,
        engineValue: (k: number) => QbValue | undefined,
        // (the source game's own engine read its triggers whole: THUG2's rule of a structure's repeated entries - the
        // career's set keys them, withKeyedRepeats - is the career's only)
        asThug2: boolean,
    ) => {
        const good = new Set<number>();
        const bad = new Set<number>();
        const goodInline = new Set<Struct>();
        const badInline = new Set<Struct>();
        const prefixScripts = (s: Struct): number[] => {
            const prefix = text(s.get(PREFIX));
            const tmpl = s.get(TEMPLATE);
            const suffixes = tmpl instanceof Name ? (fields.get(tmpl.value) ?? srcGlobals.get(tmpl.value)) : undefined;
            if (prefix === undefined || !Array.isArray(suffixes)) return [];
            return suffixes.flatMap((x) => (typeof x === "string" ? [cs(prefix + x)] : []));
        };
        const closure = (v: QbValue, out: Set<number>, inline: Set<Struct>): void => {
            const todo: QbValue[] = [v];
            const seen = new Set<number>();
            while (todo.length) {
                const x = todo.pop()!;
                if (x instanceof Struct) {
                    if (isTrick(x)) inline.add(x);
                    for (const s of prefixScripts(x)) out.add(srcName(s));
                    for (const [k, y] of x.entries) {
                        if (k?.value === TRICKSLOT && y instanceof Name)
                            for (const t of slotTricks.get(y.value) ?? []) todo.push(new Name(t));
                        todo.push(y);
                    }
                } else if (Array.isArray(x)) todo.push(...x);
                else if (x instanceof Name) {
                    const n = srcName(x.value);
                    out.add(n);
                    if (seen.has(x.value)) continue;
                    seen.add(x.value);
                    const g = fields.get(x.value) ?? fields.get(n);
                    if (g !== undefined && !isTrickList(g)) todo.push(g);
                    // (a list or an alias of one an entry hands on as extra tricks: its own entries are triggers of
                    // their own, walked as lists below)
                }
            }
        };
        const triggerOk = (t: QbValue | undefined): boolean => {
            let v = t;
            for (let i = 0; v instanceof Name && i < 8; i++) v = fields.get(v.value);
            if (!(v instanceof Struct)) return false;
            const kept = asThug2 ? engineEntries(v) : v.entries;
            const kind = kept[0]?.[1];
            const wanted = kind instanceof Name ? KINDS.get(kind.value) : undefined;
            return wanted !== undefined && kept.length - 1 >= wanted;
        };
        for (const [k, v] of fields) {
            if (!isTrickList(v) || !named.has(k)) continue;
            for (const e of v as Struct[]) {
                const trig = e.entries.find(([key]) => key !== null && TRIGGER_KEYS.has(key.value))?.[1];
                const ok = triggerOk(trig);
                if (isTrick(e)) (ok ? goodInline : badInline).add(e);
                const body = new Struct(e.entries.filter(([key]) => key === null || !TRIGGER_KEYS.has(key.value)));
                closure(body, ok ? good : bad, ok ? goodInline : badInline);
            }
        }
        // the tables the engine reads by name (GrindTrickList: a grind's scripts by rail and buttons) - the career's, else
        // THUG2's of the name - and the tricks the player binds: the profile's bindings and what Edit Tricks offers
        for (const k of input.engine) {
            const v = engineValue(k);
            if (v !== undefined && !(v instanceof Name) && !isTrickList(v)) closure(v, good, goodInline);
        }
        for (const s of slotTricks.values()) for (const t of s) good.add(t);
        const offered = fields.get(cs(EDIT_TRICKS_LIST));
        if (Array.isArray(offered))
            for (const x of offered) if (x instanceof Name && fields.has(x.value)) good.add(x.value);
        // (a trick's own scripts run by name - Goto / its 180 versions: a triggered script's calls are triggered)
        for (let grew = true; grew; ) {
            grew = false;
            for (const k of [...good]) {
                const st = srcScripts.get(k)?.st;
                if (!st) continue;
                for (const line of st)
                    for (const [t, p] of line)
                        if (
                            t === 0x16 &&
                            p.length === 4 &&
                            srcScripts.has(p.readUInt32LE(0)) &&
                            !good.has(p.readUInt32LE(0))
                        ) {
                            good.add(p.readUInt32LE(0));
                            grew = true;
                        }
            }
        }
        return { good, bad, goodInline, badInline };
    };
    const career = triggers(
        fields,
        named,
        (k) => (lacked.has(k) ? undefined : (fields.get(k) ?? thug2Values.get(k))),
        true,
    );
    const { good, bad, goodInline, badInline } = career;
    // (the source game's own, as baseline: a trick nothing triggers there is counted apart, not as the career's fault)
    const srcNamed = new Set<number>();
    for (const { st } of srcScripts.values())
        for (const line of st)
            for (const [t, p] of line) if (t === 0x16 && p.length === 4) srcNamed.add(p.readUInt32LE(0));
    for (const v of srcGlobals.values()) namesIn(v, srcNamed);
    const source = triggers(srcGlobals, srcNamed, (k) => srcGlobals.get(k) ?? thug2Values.get(k), false);

    const rows: TrickRow[] = [];
    const editList = cs(EDIT_TRICKS_LIST);
    const srcEdit = new Set<number>();
    const sel = srcGlobals.get(editList);
    if (Array.isArray(sel)) for (const x of sel) if (x instanceof Name) srcEdit.add(x.value);
    const carEdit = new Set<number>();
    const cel = fields.get(editList);
    if (Array.isArray(cel)) for (const x of cel) if (x instanceof Name) carEdit.add(x.value);

    const animStatus = (srcAnims: Set<number>, careerAnims: Set<number>): TrickRow["anims"] => {
        const out: TrickRow["anims"] = { own: 0, noSourceClip: [], unloaded: [], notOwn: [] };
        for (const a of srcAnims) {
            if (!sourceClips.has(a)) {
                out.noSourceClip.push(nameOf(a));
                continue;
            }
            const own = ownLoad ? a : cs(animName(id, nameOf(a)));
            if (careerAnims.has(own) && loaded.has(own)) out.own++;
            else if (careerAnims.has(a) && !loaded.has(own)) out.unloaded.push(nameOf(a));
            else out.notOwn.push(nameOf(a));
        }
        return out;
    };

    // (a trick runs: its Scr, its Scripts' names and its Prefix + Template scripts are scripts in the career)
    const thug2Scripts = new Set<number>();
    for (const f of thug2Files) for (const k of f.scripts.keys()) thug2Scripts.add(k);
    const isScript = (k: number): boolean => {
        const to = layer.get(k);
        if (to !== undefined) return levels.scripts.has(to);
        return levels.scripts.has(k) || thug2Scripts.has(k);
    };
    const runs = (trick: Struct): boolean => {
        const scr = trick.get(SCR);
        if (scr instanceof Name && !isScript(scr.value)) return false;
        const list = trick.get(cs("Scripts"));
        const arr = list instanceof Name ? fields.get(list.value) : list;
        if (Array.isArray(arr) && !arr.every((x) => !(x instanceof Name) || isScript(x.value))) return false;
        const prefix = text(trick.get(PREFIX));
        const tmpl = trick.get(TEMPLATE);
        const suffixes = tmpl instanceof Name ? fields.get(tmpl.value) : undefined;
        if (prefix === undefined || !Array.isArray(suffixes)) return true;
        return suffixes.every((x) => typeof x !== "string" || isScript(cs(prefix + x)));
    };
    // data tricks
    const found: Found[] = [];
    for (const [k, v] of srcGlobals) dataTricks(k, v, fileOf.get(k) ?? "", [], found);
    for (const t of found) {
        const p = params(t.value);
        const scr = t.value.get(SCR);
        const kind = [
            scr instanceof Name
                ? nameOf(scr.value)
                : has(t.value, cs("Scripts"))
                  ? "Scripts"
                  : has(t.value, TEMPLATE)
                    ? "Template"
                    : "?",
            ...(has(p, IS_SPECIAL) ||
            p?.entries.some(([k, x]) => k === null && x instanceof Name && x.value === IS_SPECIAL)
                ? ["special"]
                : []),
            ...(has(p, IS_EXTRA) || p?.entries.some(([k, x]) => k === null && x instanceof Name && x.value === IS_EXTRA)
                ? ["extra"]
                : []),
        ].join(" ");
        const installed = at(fields.get(t.top), t.path);
        const inst = installed instanceof Struct ? installed : undefined;
        const ip = inst ? params(inst) : undefined;
        const srcA = new Set<number>();
        animsIn(t.value, animKeys, false, srcA);
        const carA = new Set<number>();
        if (inst) animsIn(inst, animKeys, false, carA);
        const where = `${nameOf(t.top)}${t.path.map((s) => (typeof s === "number" ? `[${s}]` : `.${nameOf(s.key)}`)).join("")}`;
        const triggered =
            t.path.length === 0
                ? good.has(t.top)
                    ? "yes"
                    : bad.has(t.top)
                      ? "bad trigger"
                      : "no"
                : inst && goodInline.has(inst)
                  ? "yes"
                  : inst && badInline.has(inst)
                    ? "bad trigger"
                    : "no";
        const row: TrickRow = {
            where,
            file: t.file,
            name: text(p?.get(NAME)) ?? "?",
            kind,
            present: inst !== undefined && !lacked.has(t.top) && runs(inst),
            triggered,
            sourceTriggered: t.path.length === 0 ? source.good.has(t.top) : source.goodInline.has(t.value),
            scored: !has(p, SCORE) || has(ip, SCORE),
            anims: animStatus(srcA, carA),
            assignable: t.path.length === 0 && srcEdit.has(t.top) ? carEdit.has(t.top) : undefined,
            problems: [],
        };
        rows.push(row);
    }
    // code tricks (the skater layer's scripts)
    for (const [k, { st, file }] of srcScripts) {
        if (!SKATER_LAYER_FILES.test(file)) continue;
        const tricks = codeTricks(st, animKeys);
        if (!tricks.length) continue;
        const inst = careerScript(k);
        const instTricks = inst ? codeTricks(inst, animKeys) : [];
        tricks.forEach((t, i) => {
            const it = instTricks[i];
            const carA = new Set<number>(it?.anims ?? []);
            rows.push({
                where: `script:${nameOf(k)}`,
                file,
                name: t.name,
                kind: [
                    nameOf(t.command),
                    ...(t.flags.has(IS_SPECIAL) ? ["special"] : []),
                    ...(t.flags.has(IS_EXTRA) ? ["extra"] : []),
                ].join(" "),
                present: it !== undefined,
                triggered: good.has(k) ? "yes" : bad.has(k) ? "bad trigger" : "no",
                sourceTriggered: source.good.has(k),
                scored: it?.keys.has(SCORE) ?? false,
                anims: animStatus(t.anims, carA),
                assignable: undefined,
                problems: [],
            });
        });
    }
    for (const r of rows) {
        if (!r.present) r.problems.push("not in the career");
        if (r.triggered === "bad trigger") r.problems.push("only a trigger THUG2's engine can't read");
        if (r.triggered === "no" && r.sourceTriggered) r.problems.push("no trigger the career reaches");
        if (!r.scored) r.problems.push("score lost");
        if (r.anims.notOwn.length) r.problems.push(`not the source's clip: ${r.anims.notOwn.join(" ")}`);
        if (r.assignable === false) r.problems.push("Edit Tricks doesn't offer it");
    }

    // trick lists the source's skater scripts and the set's data name (aliases followed) that resolve to nothing
    const listNames = new Set<number>();
    const isListish = (k: number): boolean => {
        let v = srcGlobals.get(k);
        for (let i = 0; v instanceof Name && i < 8; i++) v = srcGlobals.get(v.value);
        return v !== undefined && isTrickList(v);
    };
    for (const { st, file } of srcScripts.values())
        if (SKATER_LAYER_FILES.test(file))
            for (const line of st)
                for (const [t, p] of line)
                    if (t === 0x16 && p.length === 4 && isListish(p.readUInt32LE(0))) listNames.add(p.readUInt32LE(0));
    for (const v of fields.values()) {
        const ns = new Set<number>();
        namesIn(v, ns);
        for (const n of ns) if (isListish(srcName(n))) listNames.add(srcName(n));
    }
    const thug2Globals = new Set<number>();
    for (const f of thug2Files) for (const [k] of f.globals) thug2Globals.add(k.value);
    const resolves = (k: number): boolean => fields.has(k) || (!lacked.has(k) && levelGlobal(k) !== undefined);
    const unresolved = [...listNames]
        .filter((k) => !resolves(k))
        .map((k) => `${nameOf(k)}${thug2Globals.has(k) ? " (THUG2's of the name answers)" : ""}`)
        .sort();

    // the overlay's scripts defined more than once, of the source's names
    const defs = new Map<number, number>();
    const toks = [...qb.tokens(input.levelsQb, true)];
    for (let i = 0; i + 1 < toks.length; i++)
        if (toks[i]![1] === 0x23 && toks[i + 1]![1] === 0x16) {
            const k = toks[i + 1]![2].readUInt32LE(0);
            defs.set(k, (defs.get(k) ?? 0) + 1);
        }
    const shared = [...defs]
        .filter(([k, n]) => n > 1 && srcScripts.has(k) && !layer.has(k))
        .map(([k]) => nameOf(k))
        .sort();

    return {
        career: id,
        rows,
        shared,
        lists: { named: listNames.size, unresolved },
        editTricks: {
            source: [...srcEdit].filter((k) => srcGlobals.has(k)).length,
            career: carEdit.size,
            missing: [...srcEdit]
                .filter((k) => srcGlobals.has(k) && (!carEdit.has(k) || !fields.has(k)))
                .map(nameOf)
                .sort(),
        },
    };
}

// The report: counts per kind and the problems.
export function inventoryLines(inv: TrickInventory, list: boolean): string[] {
    const lines: string[] = [];
    const kinds = new Map<string, TrickRow[]>();
    for (const r of inv.rows) kinds.set(r.kind, [...(kinds.get(r.kind) ?? []), r]);
    const bad = inv.rows.filter((r) => r.problems.length);
    lines.push(
        `   source tricks: ${inv.rows.length} - present ${inv.rows.filter((r) => r.present).length}, triggered ${inv.rows.filter((r) => r.triggered === "yes").length}, scored ${inv.rows.filter((r) => r.scored).length}, untriggered in the source game too ${inv.rows.filter((r) => !r.sourceTriggered).length}, own clips ${inv.rows.reduce((n, r) => n + r.anims.own, 0)} (no source clip ${inv.rows.reduce((n, r) => n + r.anims.noSourceClip.length, 0)}, not the source's ${inv.rows.reduce((n, r) => n + r.anims.notOwn.length, 0)}); missing / broken ${bad.length}`,
    );
    lines.push(`     kind                          all present triggered scored clips-own not-own problems`);
    for (const [k, rs] of [...kinds].sort((a, b) => b[1].length - a[1].length))
        lines.push(
            `     ${k.padEnd(28)} ${String(rs.length).padStart(4)} ${String(rs.filter((r) => r.present).length).padStart(7)} ${String(rs.filter((r) => r.triggered === "yes").length).padStart(9)} ${String(rs.filter((r) => r.scored).length).padStart(6)} ${String(rs.reduce((n, r) => n + r.anims.own, 0)).padStart(9)} ${String(rs.reduce((n, r) => n + r.anims.notOwn.length, 0)).padStart(7)} ${String(rs.filter((r) => r.problems.length).length).padStart(8)}`,
        );
    lines.push(
        `   Edit Tricks (the tricks it offers that the source defines): source ${inv.editTricks.source}, career ${inv.editTricks.career}, the source's not offered ${inv.editTricks.missing.length}${inv.editTricks.missing.length ? ` - ${inv.editTricks.missing.join(" ")}` : ""}`,
    );
    lines.push(
        `   trick lists the source's skater scripts / the set's data name: ${inv.lists.named}, resolving to nothing ${inv.lists.unresolved.length}${inv.lists.unresolved.length ? ` - ${inv.lists.unresolved.join(", ")}` : ""}`,
    );
    lines.push(
        `   clips the career doesn't load (its trick names the source's clip itself - an exception): ${inv.rows.reduce((n, r) => n + r.anims.unloaded.length, 0)}${inv.rows.some((r) => r.anims.unloaded.length) ? ` - ${[...new Set(inv.rows.flatMap((r) => r.anims.unloaded))].join(" ")}` : ""}`,
    );
    lines.push(
        `   its game's scripts the overlay defines more than once under their own names, not installed while it runs (another career's may answer): ${inv.shared.length}${inv.shared.length ? ` - ${inv.shared.join(" ")}` : ""}`,
    );
    if (list)
        for (const r of inv.rows.filter((x) => !x.sourceTriggered))
            lines.push(
                `   ${r.file}\t${r.where}\t${r.name}\t${r.kind}\t(nothing triggers it in the source game either)`,
            );
    if (list)
        for (const r of bad) lines.push(`   ${r.file}\t${r.where}\t${r.name}\t${r.kind}\t${r.problems.join("; ")}`);
    return lines;
}
