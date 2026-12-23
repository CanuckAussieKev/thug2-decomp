// NOT ORIGINAL - the loading half of tools/compat/level_parity.ts: a level as OUR game plays it (the main install: its
// Data\ and the overlay thug2-decomp-data\, unpacked to .json / .ts) and as THUGPRO's install has it (its .prx
// archives: data\pre in the user's THUGPRO folder, the stock game's under the THUGPRO game folder). Read only.

import { createHash } from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";
import {
    archiveExists,
    findArchive,
    archiveAt as readArchiveAt,
} from "thug2-level-converter-core/level_port/archive_files.ts";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import { checksum, Name, QbFile, type QbValue, Struct, tokens } from "thug2-level-converter-core/level_port/qb.ts";
import { dataGlobals, qbValue } from "thug2-level-converter-core/level_port/qb_data_values.ts";
import { scriptSpans } from "thug2-level-converter-core/level_port/qb_write.ts";
import { moduleGlobals } from "thug2-level-converter-core/level_port/qbts/emit_data.ts";
import { emitTS } from "thug2-level-converter-core/level_port/qbts/emit_ts.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { readCol } from "thug2-level-converter-core/level_port/thug2_col.ts";
import {
    type ColSummary,
    ck,
    findNodeArray,
    type LevelSide,
    readNodes,
    type ScriptRec,
    splitScripts,
} from "./level_parity_compare.ts";

export interface Roots {
    ours: string; // the main install's game folder (Data\ and thug2-decomp-data\ in it)
    thugpro: string; // %LOCALAPPDATA%\THUG Pro (data\pre in it)
    thugproBase: string; // the game folder THUGPRO runs on (Data\pre: the stock archives)
}

export function defaultRoots(env: NodeJS.ProcessEnv = process.env): Roots {
    return {
        ours: env.PARITY_OURS ?? "C:/Games/THUG2/Game", // (PARITY_OURS: another game folder as "ours", e.g. the before-state workspace)
        thugpro: path.join(env.LOCALAPPDATA ?? "", "THUG Pro"),
        thugproBase: "C:/Games/THUGPRO/Game",
    };
}

// --- files ------------------------------------------------------------------------------------------------------------

/** A path in `dir` ignoring case (the games' files are found so), or null. */
export function findCaseless(dir: string, rel: string): string | null {
    let at = dir;
    for (const part of rel.split(/[\\/]/).filter(Boolean)) {
        let next: string | null = null;
        if (fs.existsSync(path.join(at, part))) next = path.join(at, part);
        else {
            let list: string[] = [];
            try {
                list = fs.readdirSync(at);
            } catch {
                return null;
            }
            const hit = list.find((n) => n.toLowerCase() === part.toLowerCase());
            if (hit) next = path.join(at, hit);
        }
        if (!next) return null;
        at = next;
    }
    return at;
}

const sha = (data: Uint8Array) => createHash("sha1").update(data).digest("hex");

// --- level structures -------------------------------------------------------------------------------------------------

export interface LevelDef {
    structName: string;
    loadScript: string; // as spelled
    strings: Map<string, string>; // key (lower case) -> string value
    list: Map<string, string[]>; // key (lower case) -> strings of an array
    names: Map<string, string>; // key (lower case) -> a name's text
    flags: Set<string>; // unnamed names, lower case
}

function textOf(names: ReadonlyMap<number, string>, v: QbValue | undefined): string {
    if (v instanceof Name) return names.get(v.value) ?? `_0x${v.value.toString(16)}`;
    return typeof v === "string" ? v : "";
}

export function levelDefs(
    globals: readonly [Name, QbValue][],
    names: ReadonlyMap<number, string>,
): Map<string, LevelDef> {
    const out = new Map<string, LevelDef>();
    for (const [key, value] of globals) {
        const structName = names.get(key.value) ?? "";
        if (!/^level_/i.test(structName) || !(value instanceof Struct)) continue;
        const def: LevelDef = {
            structName,
            loadScript: "",
            strings: new Map(),
            list: new Map(),
            names: new Map(),
            flags: new Set(),
        };
        for (const [k, v] of value.entries) {
            if (k === null) {
                if (v instanceof Name) def.flags.add((names.get(v.value) ?? "").toLowerCase());
                continue;
            }
            const kn = (names.get(k.value) ?? "").toLowerCase();
            if (typeof v === "string") def.strings.set(kn, v);
            else if (v instanceof Name) def.names.set(kn, textOf(names, v));
            else if (Array.isArray(v)) def.list.set(kn, v.filter((x) => typeof x === "string") as string[]);
        }
        def.loadScript = def.names.get("load_script") ?? "";
        if (def.loadScript) out.set(def.loadScript.toLowerCase(), def);
    }
    return out;
}

/** Which qb files a level structure names, in the order the game loads them (particle data is no network matter). */
export function qbPaths(def: LevelDef): string[] {
    const out: string[] = [];
    for (const key of ["qb", "level_qb", "level_sfx_qb"]) {
        const p = def.strings.get(key);
        if (p) out.push(p);
    }
    for (const p of def.list.get("more_level_qbs") ?? []) if (!/particle_data/i.test(p)) out.push(p);
    return out;
}

function levelDirOf(def: LevelDef): string {
    const q = def.strings.get("qb") ?? "";
    return q.split("\\")[1] ?? def.strings.get("level") ?? "";
}

// --- collision summary ------------------------------------------------------------------------------------------------

export function summariseCol(data: Uint8Array, file: string): ColSummary {
    try {
        return parseCol(data, file);
    } catch (e) {
        return {
            file,
            bytes: data.length,
            digest: sha(data),
            objects: new Map(),
            min: [0, 0, 0],
            max: [0, 0, 0],
            ground: () => null,
            unparsed: (e as Error).message.slice(0, 100),
        };
    }
}

function parseCol(data: Uint8Array, file: string): ColSummary {
    // Only the geometry is compared, so the BSP trees are not read: some of THUGPRO's files (alc) have one shared leaf
    // for every object, past the end of the face indices, which the reader cannot take apart.
    let col: ReturnType<typeof readCol>;
    try {
        col = readCol(data, file, [10], { tree: false });
    } catch {
        // (a version-10 header on a file without the reach arrays - THUG1's layout: read as version 9)
        const copy = Buffer.from(data);
        copy.writeInt32LE(9, 0);
        col = readCol(copy, file, [9], { tree: false });
    }
    const objects: ColSummary["objects"] = new Map();
    const min: [number, number, number] = [Infinity, Infinity, Infinity];
    const max: [number, number, number] = [-Infinity, -Infinity, -Infinity];
    for (const o of col.objects) {
        const h = createHash("sha1");
        const verts = new Float32Array(o.verts.flat());
        h.update(new Uint8Array(verts.buffer));
        h.update(new Uint8Array(new Int32Array(o.faces.flat()).buffer));
        let trigger = 0;
        for (const f of o.faces) if (f[0] & 0x0040) trigger++;
        objects.set(o.checksum, {
            bbox: o.bbox,
            faces: o.faces.length,
            verts: o.verts.length,
            digest: h.digest("hex"),
            triggerFaces: trigger,
            vertices: o.verts,
            faceList: o.faces,
        });
        if (o.faces.length === 0) continue;
        for (let i = 0; i < 3; i++) {
            min[i] = Math.min(min[i]!, o.bbox[i]!);
            max[i] = Math.max(max[i]!, o.bbox[4 + i]!);
        }
    }
    const ground = (px: number, py: number, pz: number, only?: (object: number) => boolean): number | null => {
        let best: number | null = null;
        for (const o of col.objects) {
            if (only && !only(o.checksum)) continue;
            const b = o.bbox;
            if (!(b[0]! - 1 <= px && px <= b[4]! + 1 && b[2]! - 1 <= pz && pz <= b[6]! + 1)) continue;
            const vs = o.verts;
            for (const f of o.faces) {
                if (f[0] & 0x0010) continue; // non-collidable
                const a = vs[f[2]]!;
                const bb = vs[f[3]]!;
                const c = vs[f[4]]!;
                const den = (bb[2]! - c[2]!) * (a[0]! - c[0]!) + (c[0]! - bb[0]!) * (a[2]! - c[2]!);
                if (Math.abs(den) < 1e-9) continue;
                const l1 = ((bb[2]! - c[2]!) * (px - c[0]!) + (c[0]! - bb[0]!) * (pz - c[2]!)) / den;
                const l2 = ((c[2]! - a[2]!) * (px - c[0]!) + (a[0]! - c[0]!) * (pz - c[2]!)) / den;
                if (l1 < 0 || l2 < 0 || l1 + l2 > 1) continue;
                const y = l1 * a[1]! + l2 * bb[1]! + (1 - l1 - l2) * c[1]!;
                if (y <= py + 30 && (best === null || y > best)) best = y;
            }
        }
        return best;
    };
    return { file, bytes: data.length, digest: sha(data), objects, min, max, ground };
}

// --- numeric flags ----------------------------------------------------------------------------------------------------

function intGlobals(globals: Map<number, QbValue>, into: Map<number, number>): void {
    for (const [k, v] of globals) if (typeof v === "number" && Number.isInteger(v)) into.set(k, v);
}

/** The level-select entries' flags: load script (lower) -> flag names (lower). */
function selectFlags(
    globals: ReadonlyMap<number, QbValue>,
    names: ReadonlyMap<number, string>,
): Map<string, Set<string>> {
    const out = new Map<string, Set<string>>();
    for (const value of globals.values()) {
        if (!Array.isArray(value)) continue;
        for (const entry of value) {
            if (!(entry instanceof Struct)) continue;
            const level = entry.get("level");
            if (!(level instanceof Name)) continue;
            const load = (names.get(level.value) ?? "").toLowerCase();
            if (!load.startsWith("load_")) continue;
            const flags = out.get(load) ?? new Set<string>();
            for (const [k, v] of entry.entries)
                if (k === null && v instanceof Name) flags.add((names.get(v.value) ?? "").toLowerCase());
            out.set(load, flags);
        }
    }
    return out;
}

// --- OUR game ---------------------------------------------------------------------------------------------------------

export interface OursCatalogue {
    defs: Map<string, LevelDef>;
    selectFlags: Map<string, Set<string>>;
    flagValues: Map<number, number>;
    dirs: string[]; // overlay first, then Data
}

const OUR_FLAG_FILES = ["scripts/game/misc/level_flags.json", "scripts/game/misc/cheats.json"];

export function readOursCatalogue(root: string): OursCatalogue {
    const dirs = [path.join(root, "thug2-decomp-data"), path.join(root, "Data")];
    const find = (rel: string) => {
        for (const d of dirs) {
            const f = findCaseless(d, rel);
            if (f) return f;
        }
        return null;
    };
    const levels = find("scripts/game/Levels.json");
    if (!levels) throw new Error(`no scripts/game/Levels.json under ${root}`);
    // (a translated string - {"$tr": token} - read as the game reads it: English's text, Data\lang\en.json; the level
    // structures' `level` is one: "levels.nj" -> "nj")
    const lang = find("lang/en.json");
    const texts = lang ? (JSON.parse(fs.readFileSync(lang, "utf8")) as Record<string, string>) : {};
    const data = dataGlobals(fs.readFileSync(levels, "utf8"), (token) => texts[token]);
    const defs = levelDefs(data.globals, data.names);
    const select = new Map<string, Set<string>>();
    const flagValues = new Map<number, number>();
    for (const d of dirs) {
        for (const rel of ["scripts/game/menu/gamemenu_levelselect.json"]) {
            const f = findCaseless(d, rel);
            if (!f) continue;
            const g = dataGlobals(fs.readFileSync(f, "utf8"));
            for (const [k, v] of selectFlags(new Map(g.globals.map(([n, x]) => [n.value, x])), g.names)) {
                const have = select.get(k) ?? new Set<string>();
                for (const x of v) have.add(x);
                select.set(k, have);
            }
        }
        // (level_flags: THUG2's level-option flags; cheats: where the overlay defines THUGPRO's host flags - TP-R17,
        // SERVER_LEVEL_CHANGE_nn_ON and the others - beside the scripts that act on them)
        for (const rel of OUR_FLAG_FILES) {
            const lf = findCaseless(d, rel);
            if (lf)
                intGlobals(
                    new Map(dataGlobals(fs.readFileSync(lf, "utf8")).globals.map(([n, x]) => [n.value, x])),
                    flagValues,
                );
        }
    }
    return { defs, selectFlags: select, flagValues, dirs };
}

function emptySide(label: string, key: string, def: LevelDef): LevelSide {
    return {
        label,
        key,
        loadScript: def.loadScript,
        names: new Map(),
        nodeArrayName: null,
        nodes: null,
        scripts: new Map(),
        globals: new Map(),
        bigLevel: false,
        tallLevel: false,
        levelPrefix: (def.strings.get("level") ?? "").toLowerCase(),
        levelScripts: ["startup_script", "goals_script", "setup_script"].flatMap((k) => {
            const n = def.names.get(k);
            return n ? [ck(n)] : [];
        }),
        goalsScript: def.names.get("goals_script") ? ck(def.names.get("goals_script")!) : 0,
        flagValues: new Map(),
        col: null,
        scn: null,
        sources: [],
        problems: [],
    };
}

function finish(side: LevelSide): LevelSide {
    const found = findNodeArray(side.globals, side.names);
    if (found) {
        side.nodeArrayName = found.name;
        side.nodes = readNodes(found.array, side.globals);
        for (const n of side.nodes) {
            const to = side.triggerAlias?.get(n.trigger);
            if (to !== undefined && /^thug2decomp_career_/i.test(side.names.get(n.trigger) ?? "")) n.trigger = to;
        }
    } else side.problems.push("no node array among the level's globals");
    return side;
}

export function loadOurs(root: string, cat: OursCatalogue, loadKey: string): LevelSide | null {
    const def = cat.defs.get(loadKey);
    if (!def) return null;
    const side = emptySide("ours", loadKey, def);
    const select = cat.selectFlags.get(loadKey) ?? new Set<string>();
    side.bigLevel = def.flags.has("isbiglevel") || select.has("isbiglevel");
    side.tallLevel = def.flags.has("istalllevel") || select.has("istalllevel");
    side.flagValues = cat.flagValues;
    for (const p of qbPaths(def)) {
        const rel = p.replaceAll("\\", "/").replace(/\.qb$/i, "");
        let any = false;
        for (const d of cat.dirs) {
            const json = findCaseless(d, `${rel}.json`);
            const ts = findCaseless(d, `${rel}.ts`);
            if (!json && !ts) continue;
            any = true;
            if (json) {
                const g = dataGlobals(fs.readFileSync(json, "utf8"));
                for (const [k, v] of g.globals) side.globals.set(k.value, v);
                for (const [k, v] of g.names) side.names.set(k, v);
                intGlobals(new Map(g.globals.map(([n, x]) => [n.value, x])), side.flagValues);
            }
            if (ts) {
                for (const [k, v] of splitScripts(fs.readFileSync(ts, "utf8"), path.relative(root, ts)))
                    side.scripts.set(k, v);
            }
            side.sources.push(path.relative(root, ts ?? json!).replaceAll("\\", "/"));
            break; // the overlay's file shadows Data's
        }
        if (!any) side.problems.push(`ours: ${p} is not an unpacked file (no .json / .ts in the overlay or Data)`);
    }
    const dir = levelDirOf(def);
    for (const d of cat.dirs) {
        const extra =
            findCaseless(d, `levels/${dir}/${dir}_thugpro.json`) ?? findCaseless(d, `levels/${dir}/${dir}_thugpro.ts`);
        const named = qbPaths(def).some((p) => /_thugpro\.qb$/i.test(p));
        if (extra && !named)
            side.problems.push(
                `ours: ${path.relative(root, extra).replaceAll("\\", "/")} is in the install but no qb list of the level's structure names it - nothing loads it`,
            );
    }
    for (const [ext, field] of [
        ["col.xbx", "col"],
        ["scn.xbx", "scn"],
    ] as const) {
        for (const d of cat.dirs) {
            const f = findCaseless(d, `levels/${dir}/${dir}.${ext}`);
            if (!f) continue;
            const data = fs.readFileSync(f);
            const file = path.relative(root, f).replaceAll("\\", "/");
            if (field === "col") side.col = summariseCol(data, file);
            else side.scn = { file, bytes: data.length, digest: sha(data) };
            break;
        }
    }
    // the collision a network game loads: a level with entries scoped to some modes has a second file for them
    // (thug2_levels/thugpro_apply.ts; the base file is the one the other modes load)
    for (const suffix of ["_network", "_outside_career"]) {
        for (const d of cat.dirs) {
            const f = findCaseless(d, `levels/${dir}/${dir}${suffix}.col.xbx`);
            if (!f) continue;
            side.col = summariseCol(fs.readFileSync(f), path.relative(root, f).replaceAll("\\", "/"));
            break;
        }
    }
    resolveNetworkBranch(side);
    return finish(side);
}

// Scripts the register scoped to some modes are written as a split (`if GameModeEquals is_career { vanilla } else if
// is_classic { vanilla } else { THUGPRO's }`, or `if InNetGame { THUGPRO's } else { vanilla }`): a network game takes the
// branch THUGPRO's players run, so that is the script (and the node's TriggerScript) this side is compared by.
const SPLIT =
    /^\s*(?:\} else )?if \(yield\* (?:GameModeEquals\(N\.is_career\)|GameModeEquals\(N\.is_classic\)|InNetGame\(\))\)/i;
function networkBranch(rec: ScriptRec): string | null | undefined {
    // undefined: not a split; null: the branch does nothing; else the script the branch calls
    const lines = rec.raw.split("\n");
    const first = lines.findIndex((l) => SPLIT.test(l));
    if (first < 0) return undefined;
    const text = lines.slice(first).join("\n");
    const call = (block: string): string | null => /yield\* (\w+)\(all\(p\)\)/.exec(block)?.[1] ?? null;
    if (/InNetGame\(\)/i.test(lines[first]!)) {
        const inNet = text.split(/\} else \{/)[0]!;
        return call(inNet);
    }
    const parts = text.split(/\} else \{/);
    return parts.length > 1 ? call(parts[parts.length - 1]!) : null;
}

// A script that is only the split: its statements are the `if`s and the calls that pass the caller's params on.
function splitOnly(rec: ScriptRec): boolean {
    const body = rec.raw
        .split("\n")
        .slice(1, -1)
        .map((l) => l.trim())
        .filter((l) => l !== "" && !l.startsWith("//"));
    return (
        body.length > 0 &&
        SPLIT.test(body[0]!) &&
        body.every((l) => /^(\} else )?if \(yield\* .*\) \{$|^\} else \{$|^\}$|^yield\* \w+\(all\(p\)\);$/.test(l))
    );
}

function resolveNetworkBranch(side: LevelSide): void {
    const alias = new Map<number, number>(); // script (checksum) -> the one a network game runs (0: none)
    for (const [k, rec] of side.scripts) {
        if (!splitOnly(rec)) continue;
        const to = networkBranch(rec);
        if (to === undefined) continue;
        alias.set(k, to === null ? 0 : checksum(to));
    }
    for (const [k, to] of alias) {
        const name = side.names.get(k) ?? "";
        if (/^thug2decomp_career_/i.test(name)) continue; // (a node's dispatcher: resolved below)
        const target = side.scripts.get(to);
        if (target) side.scripts.set(k, { ...target });
        else if (to === 0) side.scripts.delete(k);
    }
    side.triggerAlias = alias;
}

// --- THUGPRO's install ------------------------------------------------------------------------------------------------

const archives = new Map<string, prx.Archive | null>();
function archiveAt(file: string): prx.Archive | null {
    if (!archives.has(file)) {
        archives.set(file, archiveExists(file) ? readArchiveAt(file) : null);
    }
    return archives.get(file) ?? null;
}

export interface ThugproCatalogue {
    defs: Map<string, LevelDef>;
    names: Map<number, string>;
    selectFlags: Map<string, Set<string>>;
    flagValues: Map<number, number>;
    pre: string[]; // archive folders, THUGPRO's first
    globalScripts?: Map<number, ScriptRec>; // filled by thugproGlobalScripts
}

/** Where a compiled file's name table (its 0x2B entries) starts: the end of its code. */
function nameTableAt(data: Buffer): number {
    for (const [at, type] of tokens(data, true)) if (type === 0x2b) return at;
    return data.length;
}

/**
 * The scripts of one compiled file, as TypeScript records. A file the reader stops on as a whole is read script by
 * script: the file with every other script's bytes cut out (the scripts that cannot be read are left out).
 */
export function scriptsOfFile(data: Buffer, source: string, from: string): Map<number, ScriptRec> {
    const read = (bytes: Buffer): Map<number, ScriptRec> =>
        splitScripts(emitTS(readIR(bytes, source), {}, { data: "x.json" }), from);
    try {
        return read(data);
    } catch {
        const out = new Map<number, ScriptRec>();
        const spans = scriptSpans(data);
        for (const [name, [start, end]] of spans) {
            const pieces: Buffer[] = [];
            let at = 0;
            for (const [other, [s, e]] of [...spans].sort((a, b) => a[1][0] - b[1][0])) {
                if (other === name) continue;
                pieces.push(data.subarray(at, s));
                at = e;
            }
            pieces.push(data.subarray(at));
            try {
                const one = read(Buffer.concat(pieces)).get(name);
                if (one && start < end) out.set(name, one);
            } catch {
                // (a global the reader stops on - a random in a global's value - stops every such piece: the script
                // alone with the file's name table)
                try {
                    const table = nameTableAt(data);
                    const one = read(Buffer.concat([data.subarray(start, end), data.subarray(table)])).get(name);
                    if (one && start < end) out.set(name, one);
                } catch {
                    // (this script is one the reader stops on: not looked up)
                }
            }
        }
        return out;
    }
}

/**
 * The scripts of THUGPRO's always-loaded global qb files (everything in thugpro_qb.prx: thugpro_utils.qb, the net and
 * server files, the stock game's own files it replaces...), by name - the first file that defines a name wins. The
 * level files' scripts are not looked up here: a level's own file shadows them (see adoptGlobals).
 */
export function thugproGlobalScripts(cat: ThugproCatalogue): Map<number, ScriptRec> {
    if (cat.globalScripts) return cat.globalScripts;
    const out = new Map<number, ScriptRec>();
    cat.globalScripts = out;
    for (const dir of cat.pre) {
        const f = findArchive(dir, "thugpro_qb.prx");
        const a = f ? archiveAt(f) : null;
        if (!a) continue;
        for (const e of a.entries) {
            if (!/\.qb$/i.test(e.name)) continue;
            const data = Buffer.from(prx.entryData(e));
            const from = `${path.basename(f!)}:${e.name}`;
            for (const [k, v] of scriptsOfFile(data, e.name, from)) if (!out.has(k)) out.set(k, v);
        }
        break;
    }
    return out;
}

/** One file (any case, either slash) from the first of `archiveNames` (a name with .pre / .prx) in `pre` that holds it. */
export function fromArchives(
    pre: readonly string[],
    archiveNames: readonly string[],
    file: string,
): { data: Buffer; from: string } | null {
    const want = file.toLowerCase().replaceAll("/", "\\");
    for (const name of archiveNames) {
        const prxName = name.replace(/\.pre$/i, ".prx");
        for (const dir of pre) {
            const f = findArchive(dir, prxName);
            if (!f) continue;
            const a = archiveAt(f);
            const e = a?.entries.find((x) => x.name.toLowerCase().replaceAll("/", "\\") === want);
            if (e) return { data: prx.entryData(e), from: `${path.basename(f)}:${e.name}` };
        }
    }
    return null;
}

export function readThugproCatalogue(roots: Roots): ThugproCatalogue {
    const pre = [path.join(roots.thugpro, "data", "pre"), path.join(roots.thugproBase, "Data", "pre")];
    const get = (file: string) => fromArchives(pre, ["thugpro_qb.prx"], file);
    const levels = get("qb\\game\\Levels.qb");
    if (!levels) throw new Error(`no qb\\game\\Levels.qb in ${pre[0]}\\thugpro_qb.prx`);
    const q = new QbFile(levels.data, "Levels");
    const defs = levelDefs(q.globals, q.names);
    const names = new Map(q.names);
    const flagValues = new Map<number, number>();
    const select = new Map<string, Set<string>>();
    for (const file of [
        "qb\\game\\misc\\level_flags.qb",
        "qb\\thugpro\\thugpro_globals.qb",
        "qb\\thugpro\\thugpro_levelselect.qb",
        "qb\\game\\menu\\gamemenu_levelselect.qb",
    ]) {
        const f = get(file);
        if (!f) continue;
        const g = new QbFile(f.data, file);
        for (const [k, v] of g.names) names.set(k, v);
        intGlobals(new Map(g.globals.map(([n, x]) => [n.value, x])), flagValues);
        for (const [k, v] of selectFlags(new Map(g.globals.map(([n, x]) => [n.value, x])), g.names)) {
            const have = select.get(k) ?? new Set<string>();
            for (const x of v) have.add(x);
            select.set(k, have);
        }
    }
    return { defs, names, selectFlags: select, flagValues, pre };
}

/**
 * One of THUGPRO's level .qb files into `side`: its globals, names and scripts. The parts are read apart, so one the
 * readers stop on costs only itself: a node array the TypeScript path's data reader can't hold (an expression in a
 * global's value: THAW levels' node arrays) takes the plain reader's globals and keeps the scripts; a file the
 * TypeScript reader stops on as a whole is read script by script (scriptsOfFile). Scripts the file defines that still
 * can't be read go in `side.unreadScripts` (only those are "unread" in the comparison); a file whose script list can't
 * be found sets `side.unreadAll`.
 */
export function readThugproFile(side: LevelSide, data: Buffer, p: string, from: string): void {
    let ir: ReturnType<typeof readIR> | null = null;
    let why = "";
    try {
        ir = readIR(data, p);
    } catch (e) {
        why = (e as Error).message.slice(0, 90);
    }
    let globalsRead = false;
    if (ir) {
        try {
            for (const [k, v] of moduleGlobals(ir)) side.globals.set(k, qbValue(v));
            globalsRead = true;
        } catch (e) {
            why = (e as Error).message.slice(0, 90);
        }
        for (const [k, v] of Object.entries(ir.names ?? {})) side.names.set(Number(k), v);
    }
    if (!globalsRead) {
        try {
            const qb = new QbFile(data, p);
            for (const [k, v] of qb.globals) if (!side.globals.has(k.value)) side.globals.set(k.value, v);
            for (const [k, v] of qb.names) side.names.set(k, v);
        } catch (e) {
            side.problems.push(`theirs: globals of ${p} not read (${why}; ${(e as Error).message.slice(0, 50)})`);
        }
    }
    let scripts: Map<number, ScriptRec> | null = null;
    if (ir) {
        try {
            scripts = splitScripts(emitTS(ir, {}, { data: "x.json" }), from);
        } catch (e) {
            why = (e as Error).message.slice(0, 90);
        }
    }
    let spans: Map<number, [number, number]> | null = null;
    try {
        spans = scriptSpans(data);
    } catch {
        spans = null;
    }
    if (!scripts) {
        try {
            scripts = scriptsOfFile(data, p, from);
        } catch {
            scripts = new Map();
        }
    }
    for (const [k, v] of scripts) side.scripts.set(k, v);
    if (spans === null) {
        if (scripts.size === 0) {
            side.unreadAll = true;
            side.problems.push(`theirs: scripts of ${p} not compared (${why})`);
        }
        return;
    }
    const missing = [...spans.keys()].filter((k) => !scripts.has(k));
    if (missing.length) {
        side.unreadScripts ??= new Set();
        for (const k of missing) side.unreadScripts.add(k);
        side.problems.push(
            `theirs: ${missing.length} of ${spans.size} scripts of ${p} could not be read (${why}): ${missing
                .slice(0, 6)
                .map((k) => side.names.get(k) ?? `_0x${k.toString(16)}`)
                .join(", ")}`,
        );
    }
}

export function loadThugpro(cat: ThugproCatalogue, loadKey: string): LevelSide | null {
    const def = cat.defs.get(loadKey);
    if (!def) return null;
    const side = emptySide("thugpro", loadKey, def);
    const select = cat.selectFlags.get(loadKey) ?? new Set<string>();
    side.bigLevel = def.flags.has("isbiglevel") || select.has("isbiglevel");
    side.tallLevel = def.flags.has("istalllevel") || select.has("istalllevel");
    side.flagValues = cat.flagValues;
    side.globalScripts = thugproGlobalScripts(cat);
    const dir = levelDirOf(def);
    const scriptsPre = [
        def.strings.get("thugpro_prx") ?? "",
        def.strings.get("pre") ?? "",
        `${dir}_scripts.prx`,
        `thugpro_${dir}.prx`,
    ].filter(Boolean);
    for (const p of qbPaths(def)) {
        const f = fromArchives(cat.pre, scriptsPre, p);
        if (!f) {
            side.problems.push(`theirs: ${p} is in none of ${scriptsPre.join(", ")}`);
            continue;
        }
        side.sources.push(f.from);
        readThugproFile(side, f.data, p, f.from);
    }
    for (const [k, v] of cat.names) if (!side.names.has(k)) side.names.set(k, v);
    for (const [ext, field] of [
        ["col.xbx", "col"],
        ["scn.xbx", "scn"],
    ] as const) {
        const preKey = field === "col" ? "colpre" : "scnpre";
        const special = field === "col" ? "thugpro_col_pre" : "thugpro_scn_pre";
        const candidates = [
            ...(def.flags.has(special) ? [`${dir}${field}_thugpro.prx`] : []),
            def.strings.get(preKey) ?? "",
            `${dir}${field}.prx`,
        ].filter(Boolean);
        const f = fromArchives(cat.pre, candidates, `levels\\${dir}\\${dir}.${ext}`);
        if (!f) {
            side.problems.push(`theirs: levels\\${dir}\\${dir}.${ext} is in none of ${candidates.join(", ")}`);
            continue;
        }
        side.sources.push(f.from);
        if (field === "col") side.col = summariseCol(f.data, f.from);
        else side.scn = { file: f.from, bytes: f.data.length, digest: sha(f.data) };
    }
    return finish(side);
}

// --- the levels both games have ---------------------------------------------------------------------------------------

const NOT_LEVELS = new Set([
    "load_default",
    "load_emptydefault",
    "load_mainmenu",
    "load_testlevel",
    "load_test",
    "load_skprodefault",
]);
const THUG2_OWN = ["tr", "bo", "ba", "be", "au", "no", "st", "se", "se2", "sc", "ph", "dj", "la", "ca", "ap"].map(
    (x) => `load_${x}`,
);

export function sharedLevels(ours: ReadonlyMap<string, LevelDef>, theirs: ReadonlyMap<string, LevelDef>): string[] {
    const keys = [...theirs.keys()].filter((k) => ours.has(k) && !NOT_LEVELS.has(k) && !/^load_thug2_/.test(k));
    const own = THUG2_OWN.filter((k) => keys.includes(k));
    const rest = keys.filter((k) => !own.includes(k)).sort();
    return [...own, ...rest];
}
