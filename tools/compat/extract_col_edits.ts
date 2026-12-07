// NOT ORIGINAL - THUGPRO's per-face collision edits of its ports, as register data (round TPPASS2-GEO). Reads what a
// converter wrote with THUG2_NO_COL_EDITS=1 (its own rules applied, no per-face edits) and THUGPRO's collision of the
// same level, and writes the differences in thug2-thugpro-compat's hand_edits.ts form (TP-37 face_values: flag bits set
// / cleared and terrain per face, TP-39 collision_reshaped: vertices moved, TP-38 collision_removed: faces THUGPRO's
// object lacks) into a register file's `hand_edits` section, by level (the converter's staging folder name). An
// object only we have (our moving-ride collision, PC-THPS3-15...) is left alone; an object only THUGPRO has is
// THUGPRO's own content (thugpro_new), not an edit.
//
//   THUG2_NO_COL_EDITS=1 node tools/pipeline/run.ts thps3_levels/thps3_levels.ts convert <levels> --out <scratch>
//   node tools/compat/extract_col_edits.ts --staging <scratch> --register <thugpro/thps3_levels.json>
//        [--levels foun,rio] [--thugpro <THUG Pro folder>] [--thugpro-base <game folder>] [--tolerance 0.001]
//
// Never typed in: running it again on the same input gives the same data. Read only apart from the register file.

import * as fs from "node:fs";
import * as path from "node:path";
import * as thug2Col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { isMain, parseCli, print } from "thug2-level-converter-core/lib/cli.ts";
import { type LevelEdits, nameText } from "thug2-thugpro-compat/hand_edits.ts";
import { defaultRoots, loadThugpro, readThugproCatalogue } from "./level_parity_load.ts";

const USAGE =
    "usage: extract_col_edits.ts --staging <folder> --register <json> [--levels a,b] [--thugpro dir] [--thugpro-base dir] [--tolerance n]";

interface Theirs {
    faceList: readonly (readonly number[])[];
    vertices: readonly (readonly number[])[];
}

const MASK = 0xffff;

function addTo(map: Record<string, number[]>, key: string, face: number): void {
    const list = map[key] ?? [];
    list.push(face);
    map[key] = list;
}

function bitKey(bit: number): string {
    return `0x${bit.toString(16).padStart(4, "0")}`;
}

/** Edits turning `ours` (a converter's own collision) into THUGPRO's, per object. */
export function colEditsOf(
    ours: thug2Col.ColFile,
    theirs: ReadonlyMap<number, Theirs>,
    names: ReadonlyMap<number, string>,
    tolerance: number,
    notes: string[],
): LevelEdits {
    const label = (c: number): string => nameText(c, names);
    const near = (a: readonly number[], b: readonly number[]): boolean =>
        a.every((x, k) => Math.abs(x - b[k]!) <= tolerance);
    const faceValues: NonNullable<LevelEdits["face_values"]> = {};
    const removed: NonNullable<LevelEdits["collision_removed"]> = {};
    const reshaped: NonNullable<LevelEdits["collision_reshaped"]> = {};
    for (const o of ours.objects) {
        const t = theirs.get(o.checksum);
        if (t === undefined || !o.faces.length) continue;
        const name = label(o.checksum);
        const pairs: [number, number][] = []; // [our face, their face]
        const indexed =
            o.faces.length === t.faceList.length &&
            o.verts.length === t.vertices.length &&
            o.faces.every(
                (f, i) => f[2] === t.faceList[i]![2] && f[3] === t.faceList[i]![3] && f[4] === t.faceList[i]![4],
            );
        if (indexed) {
            for (let i = 0; i < o.faces.length; i++) pairs.push([i, i]);
            const verts: [number, number, number, number][] = [];
            o.verts.forEach((v, i) => {
                const w = t.vertices[i]!;
                if (!near(v, w)) verts.push([i, w[0]!, w[1]!, w[2]!]);
            });
            if (verts.length) reshaped[name] = { faces: o.faces.length, verts };
        } else {
            // (faces by their corners' places)
            const corners = (verts: readonly (readonly number[])[], f: readonly number[]): number[][] =>
                [f[2]!, f[3]!, f[4]!].map((i) => [...verts[i]!]);
            const same = (a: number[][], b: number[][]): boolean => {
                const used = new Set<number>();
                return a.every((v) => {
                    const j = b.findIndex((w, k) => !used.has(k) && near(v, w));
                    if (j < 0) return false;
                    used.add(j);
                    return true;
                });
            };
            const used = new Set<number>();
            const ourCorners = o.faces.map((f) => corners(o.verts, f));
            t.faceList.forEach((f, j) => {
                const c = corners(t.vertices, f);
                const i = ourCorners.findIndex((x, k) => !used.has(k) && same(x, c));
                if (i < 0) notes.push(`${name}: THUGPRO's face ${j} is in no face of ours (not expressible)`);
                else {
                    used.add(i);
                    pairs.push([i, j]);
                }
            });
            const gone = o.faces.map((_, i) => i).filter((i) => !used.has(i));
            if (gone.length && gone.length < o.faces.length) removed[name] = { faces: o.faces.length, remove: gone };
            else if (gone.length) notes.push(`${name}: no face of ours is in THUGPRO's object (left alone)`);
        }
        const set: Record<string, number[]> = {};
        const clear: Record<string, number[]> = {};
        const terrain: [number, number][] = [];
        for (const [i, j] of pairs) {
            const a = o.faces[i]![0] & MASK;
            const b = t.faceList[j]![0]! & MASK;
            for (let bit = 1; bit <= MASK; bit <<= 1) {
                if (b & bit && !(a & bit)) addTo(set, bitKey(bit), i);
                if (a & bit && !(b & bit)) addTo(clear, bitKey(bit), i);
            }
            if (o.faces[i]![1] !== t.faceList[j]![1]) terrain.push([i, t.faceList[j]![1]!]);
        }
        if (Object.keys(set).length || Object.keys(clear).length || terrain.length) {
            const e: NonNullable<LevelEdits["face_values"]>[string] = { faces: o.faces.length };
            if (Object.keys(set).length) e.set = set;
            if (Object.keys(clear).length) e.clear = clear;
            if (terrain.length) e.terrain = terrain;
            faceValues[name] = e;
        }
    }
    const edits: LevelEdits = {};
    if (Object.keys(faceValues).length) edits.face_values = faceValues;
    if (Object.keys(removed).length) edits.collision_removed = removed;
    if (Object.keys(reshaped).length) edits.collision_reshaped = reshaped;
    return edits;
}

export function main(argv: string[] = process.argv.slice(2)): void {
    const { values } = parseCli(USAGE, {
        args: argv,
        options: {
            staging: { type: "string" },
            register: { type: "string" },
            levels: { type: "string" },
            thugpro: { type: "string" },
            "thugpro-base": { type: "string" },
            tolerance: { type: "string" },
        },
    });
    if (!values.staging || !values.register) throw new Error(USAGE);
    const roots = defaultRoots();
    if (values.thugpro) roots.thugpro = values.thugpro;
    if (values["thugpro-base"]) roots.thugproBase = values["thugpro-base"];
    const tolerance = Number(values.tolerance ?? "0.001");
    const theirsCat = readThugproCatalogue(roots);
    const levelsDir = path.join(values.staging, "levels");
    const wanted = values.levels
        ? values.levels.split(",").map((l) => l.trim().toLowerCase())
        : fs.readdirSync(levelsDir).map((l) => l.toLowerCase());
    const register = JSON.parse(fs.readFileSync(values.register, "utf-8")) as Record<string, unknown>;
    const section: Record<string, unknown> = {
        _register: "TP-37 / TP-38 / TP-39 (hand_edits.ts)",
        _source:
            "THUGPRO's installed data\\pre\\<level>col.prx against the converter's own collision of the level (made with THUG2_NO_COL_EDITS=1): per face the flag bits and terrain THUGPRO has otherwise (face_values), the vertices it moved (collision_reshaped) and the faces its object lacks (collision_removed). Extracted by tools/compat/extract_col_edits.ts; never typed in.",
    };
    for (const lv of wanted.sort()) {
        const dir = fs.readdirSync(levelsDir).find((d) => d.toLowerCase() === lv);
        if (dir === undefined) continue;
        const file = path.join(levelsDir, dir, `${dir}.col.xbx`);
        if (!fs.existsSync(file)) continue;
        const t = loadThugpro(theirsCat, `load_${lv}`);
        if (t === null || t.col === null) {
            print(`${lv}: no THUGPRO collision`);
            continue;
        }
        let col: thug2Col.ColFile;
        const data = fs.readFileSync(file);
        try {
            col = thug2Col.readCol(data, lv, [10]);
        } catch {
            const copy = Buffer.from(data);
            copy.writeInt32LE(9, 0);
            col = thug2Col.readCol(copy, lv, [9]);
        }
        const names = new Map<number, string>(t.names);
        const notes: string[] = [];
        const edits = colEditsOf(col, t.col.objects, names, tolerance, notes);
        const n = (x: object | undefined): number => Object.keys(x ?? {}).length;
        print(
            `${lv}: ${n(edits.face_values)} objects with face edits, ${n(edits.collision_reshaped)} reshaped, ${n(edits.collision_removed)} with faces out` +
                (notes.length ? `; ${notes.length} not expressible (${notes.slice(0, 3).join("; ")})` : ""),
        );
        if (Object.keys(edits).length) section[lv] = edits;
    }
    register.hand_edits = section;
    fs.writeFileSync(values.register, `${JSON.stringify(register, null, 2)}\n`);
}

if (isMain(import.meta.url)) main();
