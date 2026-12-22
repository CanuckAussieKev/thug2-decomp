// NOT ORIGINAL - (round CAREERAUDIT) where a ported career (THPS3, THPS4) still runs THUG2's behaviour where its source
// game had its own. A read-only count, so each round can prove before / after:
//
//   node tools/career_audit.ts [--game <folder>] [--career <id>] [--list <what>] [--json <file>]
//
// --game: the game folder whose staging folders hold the converted careers (default: the main install, read only);
// --list: one of the classes below, or files (each source file by class), reached, held, tables, datarefs, physics,
// anims, tricks, thug2tricks, movetables, lacked, savekeys, bindings (the measures below); --json: everything, for a before / after diff.
//
// The career's script namespace is rebuilt as the game holds it while the career runs:
//   THUG2's scripts (Data\pre\qb_scripts.prx), the overlay's script files over them (thug2-decomp-data\scripts - a
//   file of the same path replaces THUG2's), then the career's own layer: its trick set's fields (installed over the
//   globals of their names - src/game/skate/career_moves.h; round CAREERSKATER: and its skater layer, the source game's
//   skater scripts installed over THUG2's by name), its HUD profile's scripts (career_hud.h: the THUG2 script
//   runs the profile's), its levels' .qb and <level>_career.qb (the staging folder's), and its physics profile
//   (career_physics.h: the source game's physics.qb values).
// The archives are read either way they are there (core archive_files: an unpacked game's by the lists in Data\\pre).
//
// Then every global (script or data) the source game defines (the converter's staged copy of its data\scripts,
// careers/<trick_set.scripts>) is classed by what answers to its name in the career:
//   own        the career's layer (or a source-only name the overlay brings: Levels.qb's translated trick scripts)
//   physics    the source's physics.qb (the career's physics profile)
//   prefixed   THUG2's, but the career brings the source's under its prefix (<id>_<name>: THPS4's goal files,
//              pro_anims) - the career's goals call those; THUG2's own still answers anything else that calls the name
//   same       THUG2's, and its body is the source's (true 1:1: tokens equal after the compilers' differences)
//   thug2      THUG2's, and its body differs - a substitution
//   missing    nothing: the source's global isn't brought and THUG2 has none
// and, separately, whether the career reaches the name: from its own layer's code (`career`) or from the engine
// (`engine`: a name the C++ looks up - every `0x........ // Name` / hash_from_text("Name") in src whose checksum is the
// name's), following every name a reached script or data global holds through the career's namespace.
// `reached THUG2-only` lists the THUG2 globals reached from the career's own code that the source game has no global
// of (THUG2 systems a career's code calls into - a source counterpart by role, if any, is the reader's to name).
// Converter tables that map or keep names (core script_port RENAMES; the converters' KEPT_IN / CAREER_KEPT lists of
// THUG2 commands kept in the source's scripts) are classed the same way by their THUG2 name (`command`: a C function).
// Besides the globals:
//   datarefs  the scripts the career's trick set and profile name (a trick's Scr, a grind's Prefix scripts), by class
//   anims     the animations the career's tricks play that aren't brought as the source's (THUG2's skater set's, by name)
//   tricks    (round TRICKSALL) every trick the source game defines that the career lacks or breaks - present,
//             triggered, scored, its own clips, offered by Edit Tricks (tools/career_trick_inventory.ts); and the trick
//             lists its scripts / the set's data name that resolve to nothing
//   thug2tricks THUG2's trick structures the set has no stand-in for (still resolvable by name in the career)
//   movetables THUG2's move tables (career_tricks.ts isMoveTable) the career doesn't stand in for - pad inputs that start a
//             THUG2 move in it (round CAREERTRICKS); the entry's trick_set_lacks are absent
//   physics   THUG2's physics.qb values the source's hasn't (kept as THUG2's), by the move class they tune
//   lacked    THUG2's trick structures the entry's trick_set_lacks sets aside (absent while the career runs)
//   savekeys  the source-only globals the entry's save_import names: save field / flag keys, counted apart from the
//             career's code (round BATCH10B - from SAVEIMPORT on they had inflated `missing` reached-career)
//   bindings  (round GRINDMAP) the key combos Edit Tricks offers to bind (EDIT_TRICKS_SLOTS) that no trick list the
//             career reaches reads (a list entry's trickslot): a binding the skater would never use
//
// Nothing is decided per name: the classes come from the files and the file classes (CATEGORIES) from file names.

import * as fs from "node:fs";
import * as path from "node:path";
import { archiveExists } from "thug2-level-converter-core/level_port/archive_files.ts";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { Name, type QbValue, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { isScriptGlobals } from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import * as scriptPort from "thug2-level-converter-core/level_port/script_port.ts";
import { exitWith, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { type InventoryInput, inventory, inventoryLines } from "./career_trick_inventory.ts";
import { MOVES } from "./pipeline/menu_level/career_moves.ts";
import { isMoveTable, isTrick, padButtons } from "./pipeline/menu_level/career_tricks.ts";

// (a pipe closed early - `| head` - ends the output quietly)
process.stdout.on("error", () => process.exit(0));
const print = (line: string): void => {
    process.stdout.write(`${line}\n`);
};

export const DEFAULT_GAME = "C:\\Games\\THUG2\\Game";
const ROOT = path.join(import.meta.dirname, "..");

export type Kind = "script" | "data";
export interface Global {
    name: string;
    kind: Kind;
    file: string;
    body: string; // normalised: equal bodies are the same code
    refs: Set<number>; // every name it holds
    trick?: boolean; // a trick structure (career_tricks.ts isTrick)
    slots?: Set<number>; // the key combos its trick list entries read (their trickslot)
}
export type Class = "own" | "physics" | "prefixed" | "same" | "thug2" | "missing";
export interface Row {
    name: string;
    file: string; // the source game's file
    kind: Kind;
    cls: Class;
    thug2File?: string;
    career: boolean; // reached from the career's own code
    engine: boolean; // reached from a C++ lookup
    cpp: boolean; // the C++ looks the name itself up
    category: string;
}

// --- reading ---------------------------------------------------------------------------------------------------------

// `rel` in the game folder (an archive either way it is there - its file, or the list an unpack left in its place:
// core archive_files; prx.entries reads it either way).
function locate(game: string, rel: string): string | undefined {
    const p = path.join(game, rel);
    return fs.existsSync(p) || archiveExists(p) ? p : undefined;
}

// Every .qb under `rel` in the game folder, by its path under `rel`.
function qbFiles(game: string, rel: string): Map<string, string> {
    const out = new Map<string, string>();
    const dir = path.join(game, rel);
    for (const p of walk(dir)) {
        const key = path.relative(dir, p).toLowerCase().replaceAll("/", "\\");
        if (!out.has(key)) out.set(key, p);
    }
    return out;
}

function walk(dir: string, out: string[] = []): string[] {
    if (!fs.existsSync(dir)) return out;
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) walk(p, out);
        else if (e.name.toLowerCase().endsWith(".qb")) out.push(p);
    }
    return out;
}

// The tokens of a script with the two compilers' differences taken out: THUG2's short-jump ifs / elses (0x47 / 0x48,
// their offsets) as the older games' plain ones (0x25 / 0x26), jumps' offsets and randoms' weights dropped.
function scriptBody(statements: qb.Statement[]): string {
    const parts: string[] = [];
    for (const line of statements) {
        for (const [t, p] of line) {
            if (t === 0x47) parts.push("25");
            else if (t === 0x48) parts.push("26");
            else if (t === 0x49 || t === 0x2e) parts.push("j");
            else if (scriptPort.RANDOMS.includes(t)) parts.push(`${t.toString(16)}:${p.readUInt32LE(0)}`);
            else parts.push(`${t.toString(16)}${p.length ? `:${p.toString("hex")}` : ""}`);
        }
        parts.push(";");
    }
    return parts.join(" ");
}

function scriptRefs(statements: qb.Statement[]): Set<number> {
    const out = new Set<number>();
    for (const line of statements)
        for (const [t, p] of line) if (t === 0x16 && p.length === 4) out.add(p.readUInt32LE(0));
    return out;
}

// The key combos a trick list's entries read: every name under a trickslot key (MoveExecutor's TrickSlot,
// src/game/rider/trick_queue.cpp).
const TRICKSLOT = qb.checksum("trickslot");
export function slotRefs(v: QbValue, out: Set<number>): Set<number> {
    if (v instanceof Struct) {
        for (const [k, x] of v.entries) {
            if (k?.value === TRICKSLOT && x instanceof Name) out.add(x.value);
            else slotRefs(x, out);
        }
    } else if (Array.isArray(v)) for (const x of v) slotRefs(x, out);
    return out;
}

function valueRefs(v: QbValue, out: Set<number>): Set<number> {
    if (v instanceof Name) out.add(v.value);
    else if (v instanceof qb.StructScript) for (const k of scriptRefs(v.statements)) out.add(k);
    else if (v instanceof Struct) for (const [, x] of v.entries) valueRefs(x, out);
    else if (Array.isArray(v)) for (const x of v) valueRefs(x, out);
    return out;
}

const NO_NAMES = new Map<number, string>();

// A global's value as text for comparing bodies: its NeverScript, a script held in a structure (a Create-a-Skater
// part's disqualify_script) by its statements.
function valueBody(v: QbValue): string {
    if (v instanceof qb.StructScript) return `script {${scriptBody(v.statements)}}`;
    if (!qb.holdsScript(v)) return qb.toNs(v, NO_NAMES);
    if (Array.isArray(v)) return `[${v.map(valueBody).join(" ")}]`;
    const entries = (v as Struct).entries;
    return `{${entries.map(([k, x]) => (k === null ? valueBody(x) : `${qb.nameText(k.value, NO_NAMES)}=${valueBody(x)}`)).join(" ")}}`;
}

// Every global of a .qb file, by checksum. `names` collects the file's checksum texts.
export function readGlobals(
    data: Uint8Array,
    file: string,
    weights: boolean,
    names: Map<number, string>,
): Map<number, Global> {
    const out = new Map<number, Global>();
    let f: qb.QbFile;
    try {
        f = new qb.QbFile(data, file, weights);
    } catch {
        return out;
    }
    for (const [k, v] of f.names) if (!names.has(k)) names.set(k, v);
    const text = (k: number): string => f.names.get(k) ?? names.get(k) ?? `#${k.toString(16).padStart(8, "0")}`;
    for (const [k, v] of f.globals)
        out.set(k.value, {
            name: text(k.value),
            kind: "data",
            file,
            body: valueBody(v),
            refs: valueRefs(v, new Set()),
            slots: slotRefs(v, new Set()),
            ...(isTrick(v) ? { trick: true } : {}),
        });
    for (const [k, st] of f.scripts)
        out.set(k, { name: text(k), kind: "script", file, body: scriptBody(st), refs: scriptRefs(st) });
    return out;
}

// THUG2's namespace in every mode: its scripts with the overlay's files over them.
// `base` gets the names THUG2's own scripts define.
export function thug2Namespace(game: string, names: Map<number, string>, base: Set<number>): Map<number, Global> {
    const prxPath = locate(game, path.join("Data", "pre", "qb_scripts.prx"));
    if (!prxPath) exitWith(`no Data\\pre\\qb_scripts.prx in ${game}`);
    const byFile = new Map<string, Map<number, Global>>();
    for (const [name, data] of prx.entries(prxPath, (n) => n.toLowerCase().endsWith(".qb"))) {
        const globals = readGlobals(data, name, true, names);
        for (const k of globals.keys()) base.add(k);
        byFile.set(name.toLowerCase().replaceAll("/", "\\"), globals);
    }
    for (const [sub, p] of qbFiles(game, path.join("thug2-decomp-data", "scripts"))) {
        const rel = `scripts\\${sub}`;
        byFile.set(rel, readGlobals(fs.readFileSync(p), `overlay:${rel}`, true, names));
    }
    const out = new Map<number, Global>();
    for (const globals of byFile.values()) for (const [k, g] of globals) out.set(k, g);
    return out;
}

export interface Career {
    id: string;
    staging: string;
    json: {
        trick_set?: { scripts: string };
        // (round SRCDEFS: a career without a trick set names its staged scripts so - THUG1's)
        source_scripts?: { scripts: string };
        physics?: { qb: string };
        script_prefix?: string;
        skater_anims?: string[];
        game?: string;
        skater_profile?: InventoryInput["profile"];
        levels: { level: string }[];
    };
}

export function readCareersOf(game: string): Career[] {
    const out: Career[] = [];
    for (const dir of fs.readdirSync(game)) {
        if (!/^thug2-decomp-/i.test(dir)) continue;
        const folder = path.join(game, dir, "careers");
        if (!fs.existsSync(folder)) continue;
        for (const f of fs.readdirSync(folder))
            if (f.endsWith(".json") && !isScriptGlobals(path.join(folder, f)))
                out.push({
                    id: f.slice(0, -5),
                    staging: dir,
                    json: JSON.parse(fs.readFileSync(path.join(folder, f), "utf8")) as Career["json"],
                });
    }
    return out;
}

// The source game's globals (its staged data\scripts).
function sourceNamespace(game: string, c: Career, names: Map<number, string>): Map<number, Global> {
    const sub = c.json.source_scripts?.scripts ?? c.json.trick_set?.scripts ?? `${c.id}_scripts`;
    const files = qbFiles(game, path.join(c.staging, "careers", sub));
    if (!files.size) exitWith(`no staged source scripts for ${c.id} (${c.staging}\\careers\\${sub})`);
    const out = new Map<number, Global>();
    for (const [rel, p] of files) {
        for (const [k, g] of readGlobals(fs.readFileSync(p), rel, false, names)) if (!out.has(k)) out.set(k, g);
    }
    return out;
}

const cs = qb.checksum;

// The career's own layer: what answers to a name only while the career runs.
function careerLayer(
    game: string,
    c: Career,
    names: Map<number, string>,
    thug2: Map<number, Global>,
): {
    layer: Map<number, Global>;
    hudOver: Set<number>;
    trickSetFields: number;
    moves: Map<string, number>;
    trickAnims: Set<string>;
    lacked: Set<number>;
    saveKeys: Set<number>;
} {
    const lacked = new Set<number>();
    const saveKeys = new Set<number>();
    const moves = new Map<string, number>();
    const trickAnims = new Set<string>();
    const layer = new Map<number, Global>();
    const hudOver = new Set<number>();
    // its levels' .qb and career .qb
    const wanted = new Set(c.json.levels.map((l) => l.level.toLowerCase()));
    for (const [rel, p] of qbFiles(game, path.join(c.staging, "levels"))) {
        if (!wanted.has(rel.split("\\")[0]!)) continue;
        for (const [k, g] of readGlobals(fs.readFileSync(p), `${c.staging}/levels/${rel}`, true, names))
            layer.set(k, g);
    }
    // Levels.qb's ported_careers entry: the trick set and the HUD profile
    let trickSetFields = 0;
    const levelsQb = locate(game, path.join("thug2-decomp-data", "scripts", "game", "Levels.qb"));
    if (levelsQb) {
        const f = new qb.QbFile(fs.readFileSync(levelsQb), "Levels.qb", true);
        for (const [k, v] of f.names) if (!names.has(k)) names.set(k, v);
        const entries = (f.get("ported_careers") as QbValue[] | undefined) ?? [];
        for (const e of entries) {
            if (!(e instanceof Struct)) continue;
            const id = e.get(cs("career"));
            if (!(id instanceof Name) || id.value !== cs(c.id)) continue;
            const ts = e.get(cs("trick_set"));
            const set = ts instanceof Name ? f.globals.find(([k]) => k.value === ts.value)?.[1] : undefined;
            if (set instanceof Struct) animNames(set, "", trickAnims, names);
            if (set instanceof Struct)
                for (const [k, v] of set.entries) {
                    if (!k) continue;
                    trickSetFields++;
                    layer.set(k.value, {
                        name: names.get(k.value) ?? `#${k.value.toString(16)}`,
                        kind: "data",
                        file: "trick_set",
                        body: valueBody(v),
                        refs: valueRefs(v, new Set()),
                        slots: slotRefs(v, new Set()),
                    });
                }
            // (round CAREERTRICKS) THUG2's trick structures set aside while the career runs: absent
            const lacks = e.get(cs("trick_set_lacks"));
            const list = lacks instanceof Name ? f.globals.find(([k]) => k.value === lacks.value)?.[1] : undefined;
            if (Array.isArray(list)) for (const x of list) if (x instanceof Name) lacked.add(x.value);
            // (round CAREERSKATER) the source game's skater layer: each name installed as the set's script of it
            const sl = e.get(cs("skater_layer"));
            const skater = sl instanceof Name ? f.globals.find(([k]) => k.value === sl.value)?.[1] : undefined;
            if (skater instanceof Struct)
                for (const [k, v] of skater.entries)
                    if (k && v instanceof Name)
                        layer.set(k.value, {
                            name: names.get(k.value) ?? `#${k.value.toString(16)}`,
                            kind: "script",
                            file: "skater_layer",
                            body: thug2.get(v.value)?.body ?? "",
                            refs: new Set([v.value]),
                        });
            const mv = e.get(cs("moves"));
            if (mv instanceof Struct)
                for (const m of MOVES) {
                    const v = mv.get(cs(m.move));
                    if (typeof v === "number") moves.set(m.move, v);
                }
            const hud = e.get(cs("hud"));
            const scripts = hud instanceof Struct ? hud.get(cs("Scripts")) : undefined;
            if (scripts instanceof Struct)
                for (const [k, v] of scripts.entries)
                    if (k && v instanceof Name) {
                        hudOver.add(k.value);
                        const own = thug2.get(v.value);
                        layer.set(k.value, {
                            name: names.get(k.value) ?? "",
                            kind: "script",
                            file: "hud",
                            body: own?.body ?? "",
                            refs: new Set([v.value]),
                        });
                    }
            // (round BATCH10B) the entry's save_import names the source save's fields and flags: keys the engine
            // matches in the save and in the career's flags (career_import.h), never globals it looks up - counted
            // apart, not as the career's code
            const refs = new Set<number>();
            for (const [k, v] of e.entries)
                if (k?.value === cs("save_import")) valueRefs(v, saveKeys);
                else valueRefs(v, refs);
            // the entry's other names (pause items...) are roots of the career's code
            layer.set(cs(`${c.id}_career_entry`), {
                name: `${c.id}_career_entry`,
                kind: "data",
                file: "ported_careers",
                body: "",
                refs,
            });
        }
    }
    return { layer, hudOver, trickSetFields, moves, trickAnims, lacked, saveKeys };
}

// The animation names a value holds (a name under a key with "anim" in it: Anim=, OutAnim=, Anims=[...]).
function animNames(v: QbValue, key: string, out: Set<string>, names: Map<number, string>): void {
    if (v instanceof Name) {
        if (/anim/i.test(key)) out.add((names.get(v.value) ?? `#${v.value.toString(16)}`).toLowerCase());
    } else if (v instanceof Struct)
        for (const [k, x] of v.entries) animNames(x, k ? (names.get(k.value) ?? "") : key, out, names);
    else if (Array.isArray(v)) for (const x of v) animNames(x, key, out, names);
}

// Every name the engine looks up: `0x........ // Name` and hash_from_text("Name") in src whose checksum is the name's.
export function engineNames(src = path.join(ROOT, "src")): Set<number> {
    const out = new Set<number>();
    const files: string[] = [];
    const list = (d: string): void => {
        for (const e of fs.readdirSync(d, { withFileTypes: true })) {
            const p = path.join(d, e.name);
            if (e.isDirectory()) list(p);
            else if (/\.(cpp|h|hpp)$/.test(e.name)) files.push(p);
        }
    };
    if (!fs.existsSync(src)) return out;
    list(src);
    const hexComment = /0x([0-9A-Fa-f]{8})u?\b[^\n/]*\/\/\s*([A-Za-z_][A-Za-z0-9_]*)/g;
    const fromText = /hash_from_text\(\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*\)/g;
    for (const f of files) {
        const text = fs.readFileSync(f, "utf8");
        for (const m of text.matchAll(hexComment)) {
            const v = Number.parseInt(m[1]!, 16) >>> 0;
            if (cs(m[2]!) === v) out.add(v);
        }
        for (const m of text.matchAll(fromText)) out.add(cs(m[1]!));
    }
    return out;
}

// Names reachable from `roots` through `resolve`.
function reach(roots: Iterable<number>, resolve: (k: number) => Global | undefined): Set<number> {
    const seen = new Set<number>();
    const todo = [...roots];
    while (todo.length) {
        const k = todo.pop()!;
        if (seen.has(k)) continue;
        const g = resolve(k);
        if (!g) continue;
        seen.add(k);
        for (const r of g.refs) if (!seen.has(r)) todo.push(r);
    }
    return seen;
}

// --- categories ------------------------------------------------------------------------------------------------------

// What a source file is, as the report's rows (the classes of out/careeraudit.md): by its name - the source games' own
// file names (THPS3's and THPS4's data\scripts). The first match decides.
export const CATEGORIES: readonly [string, RegExp][] = [
    ["physics", /^physics\.qb$/i],
    [
        "not career play",
        /^(net.*|ctf|king|horse|goalattack|trick_attack|scorechallenge|slap|graffiti|combo_mambo|park_?ed.*|parkedmenu|edpieces.*|nscustomparks|debug.*|autotest|iviewer|xbox_scripts|gamecube|compress|menutest|soundtest|rebuildlevels|minigame_.*|betting_guy|mapguy|eventlog|warppoint|lights|teamcheat|replay|blue_flg|red_flg)\.qb$/i,
    ],
    ["goals", /^(goal_.*|pro_anims|comp_scripts|judges|cash_icons)\.qb$/i],
    [
        "skater: tricks & states",
        /^(tricks|airtricks|groundtricks|manualtricks|liptricks|walltricks|looptricks|grindscripts|grindlist|alltricks|protricks|skater_misc|skater_procanim)\.qb$/i,
    ],
    ["skater: bails", /^(bails|skater_m_bails)\.qb$/i],
    ["skater: animations", /^(allanims|anim|skater|skater_m(_.*)?|skeleton)\.qb$/i],
    ["special items", /^(specialitems.*|skater_shoppingcart)\.qb$/i],
    ["sounds & terrain", /^(terrain|skater_sfx|sfx.*|menusounds|reverb)\.qb$/i],
    ["particles", /^skater_particlesys\.qb$/i],
    ["HUD & messages", /^(panel.*|consolemessage|helper_text|helper|scaling)\.qb$/i],
    ["camera", /^(camera|frontendcamanims)\.qb$/i],
    [
        "peds",
        /^(ped.*|sk[34]_ped.*|profile_ped|cas_ped_.*|bdj_pedscripts|crowd_.*|bird_.*|girl_.*|shark_.*|terrorist_.*)\.qb$/i,
    ],
    [
        "profile, CAS & save",
        /^(cas.*|skater_profile|decks|boardselect|boardshop|memcard.*|records|proset|iniskater.*|skateshop)\.qb$/i,
    ],
    [
        "level scripts (shared)",
        /^(skutils|sk[34]_scripts|ajc_scripts|alf_scripts|bdj_scripts|cjr_scripts|cpf_scripts|js_scripts|jku_scripts|global_flags|level_flags|flags|object)\.qb$/i,
    ],
    [
        "menus",
        /menu|^(frontend|dialogbox|keyboard|optionsmenu|gameoptions|credits|cheats|levelmenu|secrets_menu|statsmenu|tutorials|trickmenu|edit_tricks_menu|high_scores_menu|colormenu|compmenu|sliderbar|buttonscripts|movies)\.qb$/i,
    ],
    ["game flow", /^(game|gameflow|gamemode|levels|startup|models|strings)\.qb$/i],
];

export function category(file: string): string {
    const base = path.basename(file);
    for (const [cat, re] of CATEGORIES) if (re.test(base)) return cat;
    return "other";
}

// --- the audit -------------------------------------------------------------------------------------------------------

export interface Audit {
    career: string;
    rows: Row[];
    reachedThug2Only: { name: string; file: string; kind: Kind }[];
    missingFromCareer: { name: string; file: string; kind: Kind }[];
    trickSetFields: number;
    tables: { table: string; name: string; cls: Class | "command" }[];
    // the source globals the career's data names directly (its trick set's fields, its ported_careers entry - skater
    // profile, key map, specials), by class: what a trick / special / key binding of the career runs
    dataRefs: { from: string; name: string; cls: Class }[];
    // THUG2's physics.qb values the source's physics.qb hasn't: kept as THUG2's in the career (career_physics.ts) -
    // the tuning of a move the source game lacked, unless that move is refused
    physicsKept: { name: string; move?: string }[];
    moves: Map<string, number>; // the career's `moves` (1: its game had the move)
    // the animations the career's tricks play: brought as the source game's (the career's skater_anims, retargeted by
    // the pipeline's thps4_skater) or, any other, looked up by name in THUG2's skater set
    anims: { all: number; source: number; thug2: string[] };
    // THUG2's trick structures the career's set doesn't stand in for (the source game has no trick of the name): still
    // resolvable by name while the career runs - a saved binding, a goal or a script naming one gets THUG2's trick
    thug2Tricks: string[];
    // (round CAREERTRICKS) THUG2's move tables (career_tricks.ts isMoveTable) the career's layer doesn't stand in for,
    // with their entries: moves of THUG2's a pad input still starts in the career
    thug2Tables: { name: string; entries: number }[];
    // (round BATCH10B) THUG2's trick structures the career's trick_set_lacks sets aside while it runs (absent there)
    lacked: string[];
    // (round BATCH10B) the names the career's save_import matches in the source save (its short names, flags, goals):
    // keys, not references - `missing` are the source globals among them nothing answers to (the career's flags are
    // keyed by name, so they need none)
    saveImportKeys: { all: number; missing: string[] };
    // (round GRINDMAP) each of Edit Tricks' key combo lists: how many it offers, and the ones no trick list the career
    // reaches reads - their binding does nothing
    bindings: { list: string; offered: number; unread: string[] }[];
    // (round TRICKSALL) the key combos the source game's skaters bind (the career profile's key maps and specials) and
    // its own menus offered that none of the career's Edit Tricks lists offers - a binding the player can't change there
    unoffered: string[];
}

// The key combo lists Edit Tricks offers to bind, a fact of THUG2's edit_tricks_menu.qb: create_edit_tricks_sub_menu's
// key_combo_array for the grab / flip / lip lists, special_tricks_menu_create_menu_3's for each special type. (The
// career's own Edit Tricks is THUG2's menu - the overlay changes only who may edit, career_pause.ts.)
export const EDIT_TRICKS_SLOTS: readonly string[] = [
    "edit_tricks_menu_grab_key_combos",
    "edit_tricks_menu_flip_key_combos",
    "edit_tricks_menu_lip_key_combos",
    "special_trick_air_key_combos",
    "special_trick_grind_key_combos",
    "special_trick_lip_key_combos",
    "special_trick_manual_key_combos",
];

// The move class a THUG2 physics value tunes, by its name holding the move's own word (acid_drop's "acid", skitch's
// "skitch", walking's "walk"...) - the value of a move a career refuses is never read there.
function moveOf(value: string): string | undefined {
    const v = value.toLowerCase();
    for (const m of MOVES) {
        const word = m.move.toLowerCase().split("_")[0]!;
        if (word.length >= 4 && v.includes(word)) return m.move;
    }
    return undefined;
}

function convertersTables(): { table: string; names: string[] }[] {
    const out: { table: string; names: string[] }[] = [
        { table: "core RENAMES", names: Object.values(scriptPort.RENAMES) },
    ];
    const lists: [string, string, string][] = [
        ["thug2-thps4-level-converter", "thps4_levels/thps4_career.ts", "KEPT_IN"],
        ["thug2-thps4-level-converter", "thps4_levels/thps4_scripts.ts", "KEPT_IN"],
        ["thug2-thps3-level-converter", "thps3_levels/thps3_career_scripts.ts", "CAREER_KEPT"],
        ["thug2-thps3-level-converter", "thps3_levels/thps3_career_scripts.ts", "CAMERA_COMMANDS"],
        ["thug2-thps3-level-converter", "thps3_levels/thps3_career_scripts.ts", "MESSAGE_COMMANDS"],
        ["thug2-thps3-level-converter", "thps3_levels/thps3_career_scripts.ts", "PED_ANIM_COMMANDS"],
    ];
    for (const [pkg, file, constant] of lists) {
        const p = path.join(ROOT, "node_modules", pkg, file);
        if (!fs.existsSync(p)) continue;
        const text = fs.readFileSync(p, "utf8");
        const m = new RegExp(`export const ${constant}[^=]*=\\s*\\[([\\s\\S]*?)\\]`).exec(text);
        if (!m) continue;
        const names = [...m[1]!.replace(/\/\/.*$/gm, "").matchAll(/"([A-Za-z_][A-Za-z0-9_]*)"/g)].map((x) => x[1]!);
        out.push({
            table: `${pkg.replace("thug2-", "").replace("-level-converter", "")} ${constant} (${path.basename(file)})`,
            names,
        });
    }
    return out;
}

// (round CAREERTRICKS) THUG2's move tables no global of the career's layer stands in for.
function thug2Tables(game: string, layer: Map<number, Global>, names: Map<number, string>): Audit["thug2Tables"] {
    const prxPath = locate(game, path.join("Data", "pre", "qb_scripts.prx"));
    if (!prxPath) return [];
    const values = new Map<number, QbValue>();
    for (const [n, data] of prx.entries(prxPath, (x) => x.toLowerCase().endsWith(".qb"))) {
        try {
            for (const [k, v] of new qb.QbFile(data, n, true).globals) values.set(k.value, v);
        } catch {
            // (a file whose globals can't be read: as readGlobals)
        }
    }
    const buttons = padButtons(values);
    return [...values]
        .filter(([k, v]) => !layer.has(k) && isMoveTable(v, values, buttons))
        .map(([k, v]) => ({ name: names.get(k) ?? `#${k.toString(16)}`, entries: (v as QbValue[]).length }))
        .sort((a, b) => a.name.localeCompare(b.name));
}

export function audit(game: string, c: Career, engine: Set<number>): Audit {
    const names = new Map<number, string>();
    const base = new Set<number>();
    const thug2 = thug2Namespace(game, names, base);
    const source = sourceNamespace(game, c, names);
    const { layer, trickSetFields, moves, trickAnims, lacked, saveKeys } = careerLayer(game, c, names, thug2);
    const prefix = (c.json.script_prefix ?? `${c.id}_`).toLowerCase();
    const resolve = (k: number): Global | undefined => (lacked.has(k) ? undefined : (layer.get(k) ?? thug2.get(k)));
    const careerRoots = [...layer.keys()];
    const fromCareer = reach(careerRoots, resolve);
    const fromEngine = reach(engine, resolve);
    const physicsFile = /^physics\.qb$/i;
    const rows: Row[] = [];
    for (const [k, g] of source) {
        let cls: Class;
        const t = thug2.get(k);
        if (layer.has(k)) cls = "own";
        else if (physicsFile.test(path.basename(g.file)) && c.json.physics) cls = "physics";
        else if (!t) cls = "missing";
        else if (t.body === g.body) cls = "same";
        else if (!base.has(k))
            cls = "own"; // a source name only the overlay defines: brought for every mode
        else if (thug2.has(cs(prefix + g.name)) || layer.has(cs(prefix + g.name))) cls = "prefixed";
        else cls = "thug2";
        rows.push({
            name: g.name,
            file: g.file,
            kind: g.kind,
            cls,
            ...(t ? { thug2File: t.file } : {}),
            career: fromCareer.has(k) || (cls === "missing" && [...layer.values()].some((x) => x.refs.has(k))),
            engine: fromEngine.has(k),
            cpp: engine.has(k),
            category: category(g.file),
        });
    }
    const reachedThug2Only: Audit["reachedThug2Only"] = [];
    for (const k of fromCareer) {
        if (layer.has(k) || source.has(k)) continue;
        const g = thug2.get(k);
        if (g && !g.file.startsWith("overlay:")) reachedThug2Only.push({ name: g.name, file: g.file, kind: g.kind });
    }
    // names the career's own code holds that only the source game defines (its own, not brought)
    const missingFromCareer: Audit["missingFromCareer"] = [];
    const held = new Set<number>();
    for (const g of layer.values()) for (const r of g.refs) held.add(r);
    for (const k of held) {
        if (resolve(k)) continue;
        const s = source.get(k);
        if (s) missingFromCareer.push({ name: s.name, file: s.file, kind: s.kind });
    }
    const tables: Audit["tables"] = [];
    // (core's tables apply to every career; a converter's to its own game's)
    for (const { table, names: list } of convertersTables().filter(
        (t) => t.table.startsWith("core") || t.table.startsWith(c.id),
    ))
        for (const n of list) {
            const r = rows.find((x) => x.name.toLowerCase() === n.toLowerCase());
            tables.push({ table, name: n, cls: r ? r.cls : thug2.has(cs(n)) ? "thug2" : "command" });
        }
    const byKey = new Map(rows.map((r) => [cs(r.name), r]));
    const dataRefs: Audit["dataRefs"] = [];
    for (const g of layer.values()) {
        if (g.file !== "trick_set" && g.file !== "ported_careers") continue;
        for (const k of g.refs) {
            const r = byKey.get(k);
            if (r && r.kind === "script")
                dataRefs.push({
                    from: g.file === "trick_set" ? `trick_set.${g.name}` : g.name,
                    name: r.name,
                    cls: r.cls,
                });
        }
    }
    const brought = new Set((c.json.skater_anims ?? []).map((n) => n.toLowerCase()));
    const sourcePhysics = new Set(rows.filter((r) => r.cls === "physics").map((r) => cs(r.name)));
    const physicsKept = c.json.physics
        ? [...thug2.entries()]
              .filter(([k, g]) => /skater[\\/]physics\.qb$/i.test(g.file) && g.kind === "data" && !sourcePhysics.has(k))
              .map(([, g]) => {
                  const move = moveOf(g.name);
                  return move ? { name: g.name, move } : { name: g.name };
              })
        : [];
    return {
        career: c.id,
        rows,
        reachedThug2Only,
        missingFromCareer,
        trickSetFields,
        tables,
        dataRefs,
        physicsKept,
        moves,
        thug2Tricks: [...thug2]
            .filter(([k, g]) => g.trick && !layer.has(k) && !source.has(k) && !lacked.has(k))
            .map(([, g]) => g.name)
            .sort(),
        thug2Tables: thug2Tables(game, layer, names),
        lacked: [...lacked].map((k) => names.get(k) ?? `#${k.toString(16)}`).sort(),
        saveImportKeys: {
            all: saveKeys.size,
            missing: [...saveKeys]
                .filter((k) => source.has(k) && !resolve(k))
                .map((k) => source.get(k)!.name)
                .sort(),
        },
        anims: {
            all: trickAnims.size,
            source: [...trickAnims].filter((n) => brought.has(n)).length,
            thug2: [...trickAnims].filter((n) => !brought.has(n)).sort(),
        },
        unoffered: (() => {
            const offered = new Set<number>();
            for (const list of EDIT_TRICKS_SLOTS) for (const k of resolve(cs(list))?.refs ?? []) offered.add(k);
            const bound = new Set<string>();
            const p = c.json.skater_profile;
            for (const m of [p, ...Object.values(p?.skaters ?? {})]) {
                for (const slot of Object.keys(m?.trick_mapping ?? {})) bound.add(slot);
                for (const sp of m?.specials ?? []) if (sp.trickslot !== "Unassigned") bound.add(sp.trickslot);
            }
            // (the combos the source game's own menus offered: its menu files' globals name them)
            const menus = new Set<number>();
            for (const [, g] of source)
                if (g.kind === "data" && category(g.file) === "menus") for (const r of g.refs) menus.add(r);
            // (and every combo a source trick list reads that its menus offered, bound or not)
            for (const [, g] of source)
                for (const k of g.slots ?? []) if (menus.has(k)) bound.add(names.get(k) ?? `#${k.toString(16)}`);
            return [...bound].filter((s) => menus.has(cs(s)) && !offered.has(cs(s))).sort();
        })(),
        bindings: EDIT_TRICKS_SLOTS.map((list) => {
            const offered = [...(resolve(cs(list))?.refs ?? [])];
            const read = new Set<number>();
            for (const k of new Set([...fromCareer, ...fromEngine]))
                for (const s of resolve(k)?.slots ?? []) read.add(s);
            return {
                list,
                offered: offered.length,
                unread: offered.filter((k) => !read.has(k)).map((k) => names.get(k) ?? `#${k.toString(16)}`),
            };
        }),
    };
}

// --- report ----------------------------------------------------------------------------------------------------------

const CLASSES: Class[] = ["own", "physics", "prefixed", "same", "thug2", "missing"];

export function summary(a: Audit): string[] {
    const lines: string[] = [];
    const count = (f: (r: Row) => boolean): number => a.rows.filter(f).length;
    lines.push(`== ${a.career}: ${a.rows.length} source globals, trick set ${a.trickSetFields} fields`);
    lines.push(`   class      all  scripts  reached-career  reached-engine`);
    for (const cl of CLASSES)
        lines.push(
            `   ${cl.padEnd(9)} ${String(count((r) => r.cls === cl)).padStart(4)} ${String(count((r) => r.cls === cl && r.kind === "script")).padStart(8)} ${String(count((r) => r.cls === cl && r.career)).padStart(15)} ${String(count((r) => r.cls === cl && r.engine)).padStart(15)}`,
        );
    lines.push(`   thug2 (substituted) by category - all / reached from career / from engine:`);
    const cats = [...new Set(a.rows.map((r) => r.category))].sort();
    for (const cat of cats) {
        const sub = a.rows.filter((r) => r.category === cat && r.cls === "thug2");
        const mis = a.rows.filter((r) => r.category === cat && r.cls === "missing");
        if (!sub.length && !mis.length) continue;
        const ex = sub
            .filter((r) => r.career || r.engine)
            .slice(0, 6)
            .map((r) => r.name)
            .join(", ");
        lines.push(
            `     ${cat.padEnd(24)} thug2 ${String(sub.length).padStart(4)} (${String(sub.filter((r) => r.kind === "script").length).padStart(3)} scripts) / ${String(sub.filter((r) => r.career).length).padStart(3)} / ${String(sub.filter((r) => r.engine).length).padStart(3)}   missing ${String(mis.length).padStart(4)} (reached ${mis.filter((r) => r.career).length})   e.g. ${ex}`,
        );
    }
    const refNames = (cl: Class): string[] => [...new Set(a.dataRefs.filter((d) => d.cls === cl).map((d) => d.name))];
    lines.push(
        `   scripts the career's trick set / profile names: ${CLASSES.map((cl) => `${cl} ${refNames(cl).length}`).join(", ")}; THUG2's: ${refNames("thug2").slice(0, 12).join(", ")}`,
    );
    lines.push(`   THUG2 trick structures still resolvable by name (the set has no stand-in): ${a.thug2Tricks.length}`);
    lines.push(
        `   THUG2 move tables the set doesn't stand in for (moves a pad input starts): ${a.thug2Tables.length} ` +
            `(${a.thug2Tables.reduce((n, t) => n + t.entries, 0)} entries)` +
            (a.thug2Tables.length ? ` - ${a.thug2Tables.map((t) => t.name).join(" ")}` : ""),
    );
    lines.push(`   THUG2 trick structures set aside while the career runs (trick_set_lacks): ${a.lacked.length}`);
    lines.push(
        `   save_import keys (the source save's names, matched as keys - not the career's code): ${a.saveImportKeys.all}, ` +
            `source-only globals among them ${a.saveImportKeys.missing.length}`,
    );
    lines.push(
        `   animations the career's tricks play: ${a.anims.all} - the source's ${a.anims.source}, THUG2's skater set by name ${a.anims.thug2.length}`,
    );
    const refused = (m: string | undefined): boolean => m !== undefined && a.moves.get(m) === 0;
    lines.push(
        `   THUG2 physics values the source hasn't (kept as THUG2's): ${a.physicsKept.length} - of a refused move ${a.physicsKept.filter((p) => refused(p.move)).length}, of a move the career has ${a.physicsKept.filter((p) => p.move && !refused(p.move)).length}, of no move class ${a.physicsKept.filter((p) => !p.move).length}`,
    );
    lines.push(
        `   Edit Tricks key combos no trick list reads (a binding the skater never uses): ${a.bindings.reduce((n, b) => n + b.unread.length, 0)} of ${a.bindings.reduce((n, b) => n + b.offered, 0)} (${a.bindings.map((b) => `${b.list} ${b.unread.length}/${b.offered}`).join(", ")})`,
    );
    lines.push(
        `   key combos the source's menus offer and its skaters bind that the career's Edit Tricks doesn't offer: ${a.unoffered.length}${a.unoffered.length ? ` - ${a.unoffered.join(" ")}` : ""}`,
    );
    lines.push(`   reached THUG2-only globals from the career's code: ${a.reachedThug2Only.length}`);
    lines.push(`   source-only names the career's code holds, not brought: ${a.missingFromCareer.length}`);
    const byTable = new Map<string, Map<string, number>>();
    for (const t of a.tables) {
        const m = byTable.get(t.table) ?? new Map<string, number>();
        m.set(t.cls, (m.get(t.cls) ?? 0) + 1);
        byTable.set(t.table, m);
    }
    for (const [t, m] of byTable) lines.push(`   table ${t}: ${[...m].map(([k, v]) => `${k} ${v}`).join(", ")}`);
    return lines;
}

// Per source file: its globals by class (mechanism 4: which files a career brings, which THUG2's replace).
export function fileTable(a: Audit): string[] {
    const files = new Map<string, Row[]>();
    for (const r of a.rows) files.set(r.file, [...(files.get(r.file) ?? []), r]);
    const lines = [`   file\tcategory\tglobals\t${CLASSES.join("\t")}\tthug2 reached (career/engine)\tverdict`];
    for (const [f, rows] of [...files].sort((x, y) => (x[0] < y[0] ? -1 : 1))) {
        const n = (cl: Class): number => rows.filter((r) => r.cls === cl).length;
        const sub = rows.filter((r) => r.cls === "thug2");
        const brought = n("own") + n("physics") + n("prefixed");
        const verdict =
            brought === 0 && sub.length === 0 && n("same") === 0
                ? "not brought"
                : brought === 0
                  ? "THUG2's"
                  : sub.length || n("missing")
                    ? "partly brought"
                    : "brought";
        lines.push(
            `   ${f}\t${category(f)}\t${rows.length}\t${CLASSES.map(n).join("\t")}\t${sub.filter((r) => r.career).length}/${sub.filter((r) => r.engine).length}\t${verdict}`,
        );
    }
    return lines;
}

function main(argv: readonly string[]): number {
    let game = DEFAULT_GAME;
    let only: string | undefined;
    let list: string | undefined;
    let json: string | undefined;
    for (let k = 0; k < argv.length; k++) {
        if (argv[k] === "--game") game = argv[++k] ?? exitWith("--game needs a folder");
        else if (argv[k] === "--career") only = argv[++k] ?? exitWith("--career needs an id");
        else if (argv[k] === "--list") list = argv[++k] ?? exitWith("--list needs a class");
        else if (argv[k] === "--json") json = argv[++k] ?? exitWith("--json needs a file");
        else
            exitWith(
                `usage: career_audit.ts [--game <folder>] [--career <id>] [--list <class|files|reached|held|tables|datarefs|physics|anims|tricks|thug2tricks|movetables|lacked|savekeys|bindings>] [--json <file>] (not ${argv[k]})`,
            );
    }
    const careers = readCareersOf(game).filter((c) => !only || c.id === only);
    if (!careers.length) exitWith(`no careers in ${game}'s staging folders`);
    const engine = engineNames();
    const all: Audit[] = [];
    for (const c of careers) {
        const a = audit(game, c, engine);
        all.push(a);
        for (const l of summary(a)) print(l);
        // (round TRICKSALL) every trick the source game defines, and how each fares in the career
        const levelsQb = locate(game, path.join("thug2-decomp-data", "scripts", "game", "Levels.qb"));
        const prxPath = locate(game, path.join("Data", "pre", "qb_scripts.prx"));
        const sub = c.json.trick_set?.scripts ?? `${c.id}_scripts`;
        const folder = locate(game, path.join(c.staging, "careers", sub));
        if (levelsQb && prxPath && folder) {
            const inv = inventory({
                id: c.id,
                game: c.json.game ?? c.id.toUpperCase(),
                sourceFolder: folder,
                levelsQb: fs.readFileSync(levelsQb),
                thug2Prx: prxPath,
                engine,
                ...(c.json.skater_profile ? { profile: c.json.skater_profile } : {}),
            });
            for (const l of inventoryLines(inv, list === "tricks")) print(l);
        }
        if (list === "files") for (const l of fileTable(a)) print(l);
        else if (list === "reached") for (const r of a.reachedThug2Only) print(`   ${r.file}\t${r.kind}\t${r.name}`);
        else if (list === "held") for (const r of a.missingFromCareer) print(`   ${r.file}\t${r.kind}\t${r.name}`);
        else if (list === "physics")
            for (const p of a.physicsKept)
                print(`   ${p.name}\t${p.move ?? "-"}\t${p.move ? a.moves.get(p.move) : ""}`);
        else if (list === "thug2tricks") for (const n of a.thug2Tricks) print(`   ${n}`);
        else if (list === "lacked") for (const n of a.lacked) print(`   ${n}`);
        else if (list === "savekeys") for (const n of a.saveImportKeys.missing) print(`   ${n}`);
        else if (list === "movetables") for (const t of a.thug2Tables) print(`   ${t.name} (${t.entries})`);
        else if (list === "bindings") for (const b of a.bindings) for (const n of b.unread) print(`   ${b.list}\t${n}`);
        else if (list === "anims") for (const n of a.anims.thug2) print(`   ${n}`);
        else if (list === "datarefs") for (const d of a.dataRefs) print(`   ${d.from}\t${d.name}\t${d.cls}`);
        else if (list === "tables") for (const t of a.tables) print(`   ${t.table}\t${t.name}\t${t.cls}`);
        else if (list)
            for (const r of a.rows.filter((x) => x.cls === list))
                print(
                    `   ${r.category}\t${r.file}\t${r.kind}\t${r.name}\t${r.thug2File ?? "-"}\t${r.career ? "career" : ""}${r.engine ? " engine" : ""}${r.cpp ? " cpp" : ""}`,
                );
    }
    if (json) fs.writeFileSync(json, `${JSON.stringify(all, (_k, v) => (v instanceof Set ? [...v] : v), 1)}\n`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
