// NOT ORIGINAL - counts the two-sided faces of collision files: a pair of solid faces on the same three vertex positions
// with opposite winding (a rail's curtain, a fence, a thin wall - the skater is stopped from both sides). Round
// RAILFACES (the user, 2026-12-12: THUGPRO's removal of one side of such pairs is empirically wrong; where conversion
// drops a side the source game had, it is a defect).
//
//   node tools/compat/col_two_sided_audit.ts <folder> [<folder>...] [--json <file>]
//   node tools/compat/col_two_sided_audit.ts --compare <before folder> <after folder> [--objects]
//   node tools/compat/col_two_sided_audit.ts --sides <source folder> <port folder> [--objects] [--json <file>]
//
// A folder is a converter's staging output (levels\<x>\<x>.col.xbx, plus <x>_network.col.xbx / <x>_outside_career.col.xbx
// variants, counted on their own) or any folder holding such level folders (THUG2's Data\levels). Per file: collidable
// faces and two-sided pairs. --compare: per level the pairs that exist before and not after (an object's pair lost a
// side), with the objects named under --objects. --sides (round ONESIDED): every surface the source has two-sided (both
// windings collidable, found across the whole file by position - corners within 0.1, the port's whole-level move taken
// out) and what the port made of it - kept, one-sided
// (one winding left: the skater passes one way) or gone; the source is the same converter's `--compat none` output (face
// for face THPS4's / THUG1's ... own), a port's scoped variants (_network, _outside_career) are compared with its main
// file's source. Read only.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as thug2Col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { cycleKey } from "thug2-thugpro-compat/hand_edits.ts";

export interface ObjectCount {
    solid: number;
    pairs: number; // two-sided pairs (each counted once)
}

/** Per object (checksum): its solid faces and its two-sided pairs. */
export function countObjects(col: thug2Col.ColFile): Map<number, ObjectCount> {
    const out = new Map<number, ObjectCount>();
    for (const o of col.objects) {
        const forward = new Map<string, number>();
        let solid = 0;
        for (const f of o.faces) {
            // (every face: a surface's two sides, whatever the flags - a converter's flag translation moves a face
            // between solid and trigger without losing it)
            if (!(f[0] & 0x10)) solid++;
            const key = cycleKey(o, f, false);
            forward.set(key, (forward.get(key) ?? 0) + 1);
        }
        // (distinct pairs: a surface's face twice, or its back twice, is still one pair)
        let pairs = 0;
        for (const key of forward.keys()) {
            const winding = key.split(";").reverse();
            const at = winding.indexOf([...winding].sort()[0]!);
            const back = [...winding.slice(at), ...winding.slice(0, at)].join(";");
            if (forward.has(back)) pairs++;
        }
        out.set(o.checksum, { solid, pairs: pairs / 2 });
    }
    return out;
}

/** Every collision file under `folder`: relative name (levels\x\x.col.xbx) -> path. */
export function colFiles(folder: string): Map<string, string> {
    const found = new Map<string, string>();
    const walk = (dir: string): void => {
        for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
            const full = path.join(dir, e.name);
            if (e.isDirectory()) walk(full);
            else if (/\.col\.xbx$/i.test(e.name)) found.set(path.relative(folder, full).toLowerCase(), full);
        }
    };
    walk(folder);
    return found;
}

// --- --sides: what became of the source's two-sided surfaces (round ONESIDED) ------------------------------------------
// The game's line test meets a face only from its front (render::ray_hits_triangle 0x0040B420; THPS4's 0x0041CFA0 is the
// same test - a determinant below 1e-5 is no hit - and its loader 0x0046C750 adds no faces), so a surface stops the
// skater from both sides only when both windings are there and collidable (0x10 not set: every feeler skips 0x10).
// The pair is looked for in the whole file, world positions, across objects: a curtain's back may be another object.

const BLOCKS = (flags: number): boolean => (flags & thug2Col.FACE_NON_COLLIDABLE) === 0;
// Corners this close are the same (two conversions of one face may round to the fixed-point grid differently).
const NEAR = 0.1;

export interface SideFace {
    object: number;
    face: number;
    flags: number;
    corners: number[][];
}

// The faces of a collision file in cells of one unit by their centre.
class FaceIndex {
    readonly cells = new Map<string, SideFace[]>();
    readonly all: SideFace[] = [];
    constructor(col: thug2Col.ColFile, shift: readonly number[] = [0, 0, 0]) {
        for (const o of col.objects) {
            o.faces.forEach((f, i) => {
                const corners = [f[2], f[3], f[4]].map((v) => [0, 1, 2].map((k) => (o.verts[v]?.[k] ?? 0) - shift[k]!));
                if (corners.some((c, k) => corners.some((d, m) => m > k && same(c, d)))) return; // (degenerate: no side)
                const s: SideFace = { object: o.checksum, face: i, flags: f[0], corners };
                this.all.push(s);
                const key = cell(centre(corners)).join(",");
                const list = this.cells.get(key) ?? [];
                list.push(s);
                this.cells.set(key, list);
            });
        }
    }

    // The faces on these corners in this cyclic order (any corner first).
    find(corners: number[][]): SideFace[] {
        const [x, y, z] = cell(centre(corners));
        const out: SideFace[] = [];
        for (let i = -1; i <= 1; i++)
            for (let j = -1; j <= 1; j++)
                for (let k = -1; k <= 1; k++)
                    for (const s of this.cells.get(`${x! + i},${y! + j},${z! + k}`) ?? [])
                        if ([0, 1, 2].some((r) => [0, 1, 2].every((n) => same(s.corners[(n + r) % 3]!, corners[n]!))))
                            out.push(s);
        return out;
    }
}

const same = (a: number[], b: number[]): boolean => a.every((x, k) => Math.abs(x - b[k]!) <= NEAR);
const centre = (c: number[][]): number[] => [0, 1, 2].map((k) => (c[0]![k]! + c[1]![k]! + c[2]![k]!) / 3);
const cell = (p: number[]): number[] => p.map((x) => Math.floor(x));
const blocking = (list: readonly SideFace[]): boolean => list.some((s) => BLOCKS(s.flags));

export interface SidesResult {
    twoSided: number; // the source's two-sided surfaces (both windings collidable)
    kept: number; // ... still two-sided in the port
    oneSided: number; // ... with one side left: a skater passes one way
    gone: number; // ... with neither side collidable (no collision there at all)
    rows: { corners: number[][]; objects: number[]; left: "front" | "back"; flags: number[] }[]; // one-sided ones
    goneObjects: number[]; // the source objects of the gone ones
}

/** The source's two-sided surfaces and what the port made of them. */
// Where the port's level lies against the source's: the move most objects of the same name made (a port may place the
// level elsewhere - THAW's ports in THUGPRO's frame); none when they don't agree.
export function levelShift(source: thug2Col.ColFile, port: thug2Col.ColFile): number[] {
    const theirs = new Map(port.objects.map((o) => [o.checksum, o]));
    const votes = new Map<string, number>();
    for (const o of source.objects) {
        const p = theirs.get(o.checksum);
        if (!p || !o.verts.length || p.verts.length !== o.verts.length) continue;
        const d = [0, 1, 2].map((k) => (p.verts[0]![k]! - o.verts[0]![k]!).toFixed(1)).join(",");
        votes.set(d, (votes.get(d) ?? 0) + 1);
    }
    const [best] = [...votes].sort((x, y) => y[1] - x[1]);
    return best === undefined ? [0, 0, 0] : best[0].split(",").map(Number);
}

export function compareSides(source: thug2Col.ColFile, port: thug2Col.ColFile): SidesResult {
    const a = new FaceIndex(source);
    const b = new FaceIndex(port, levelShift(source, port));
    const r: SidesResult = { twoSided: 0, kept: 0, oneSided: 0, gone: 0, rows: [], goneObjects: [] };
    const seen = new Set<SideFace>();
    for (const t of a.all) {
        if (seen.has(t)) continue;
        const reverse = [...t.corners].reverse();
        const front = a.find(t.corners);
        const back = a.find(reverse);
        for (const s of [...front, ...back]) seen.add(s);
        if (!blocking(front) || !blocking(back)) continue;
        r.twoSided++;
        const portFront = b.find(t.corners);
        const portBack = b.find(reverse);
        const f = blocking(portFront);
        const k = blocking(portBack);
        if (f && k) r.kept++;
        else if (f || k) {
            r.oneSided++;
            r.rows.push({
                corners: t.corners,
                objects: [...new Set([...front, ...back, ...portFront, ...portBack].map((s) => s.object))],
                left: f ? "front" : "back",
                flags: [...portFront, ...portBack].map((s) => s.flags),
            });
        } else {
            r.gone++;
            r.goneObjects.push(...new Set([...front, ...back].map((s) => s.object)));
        }
    }
    return r;
}

// A port's collision file's source counterpart: a scoped variant (<x>_network, <x>_outside_career) is made from <x>.
export const sourceName = (name: string): string => name.replace(/_(network|outside_career)(\.col\.xbx)$/i, "$2");

const total = (m: Map<number, ObjectCount>): ObjectCount =>
    [...m.values()].reduce((a, c) => ({ solid: a.solid + c.solid, pairs: a.pairs + c.pairs }), { solid: 0, pairs: 0 });

export function main(argv: readonly string[] = process.argv.slice(2)): number {
    const { values, positionals } = parseArgs({
        args: [...argv],
        allowPositionals: true,
        options: {
            compare: { type: "boolean" },
            sides: { type: "boolean" },
            objects: { type: "boolean" },
            json: { type: "string" },
        },
    });
    const read = (file: string): thug2Col.ColFile => thug2Col.readCol(fs.readFileSync(file), file);
    if (values.sides) {
        const [a, b] = positionals;
        if (!a || !b) throw new Error("--sides <source> <port>");
        const source = colFiles(a);
        const sum = { twoSided: 0, kept: 0, oneSided: 0, gone: 0 };
        const table: Record<
            string,
            Omit<SidesResult, "rows" | "goneObjects"> & {
                objects: Record<string, number>;
                goneObjects: Record<string, number>;
            }
        > = {};
        for (const [name, file] of colFiles(b)) {
            const src = source.get(sourceName(name));
            if (src === undefined) continue;
            const r = compareSides(read(src), read(file));
            const byObject: Record<string, number> = {};
            for (const row of r.rows) {
                const k = row.objects.map((o) => o.toString(16).padStart(8, "0")).join("+");
                byObject[k] = (byObject[k] ?? 0) + 1;
            }
            const goneBy: Record<string, number> = {};
            for (const o of r.goneObjects) {
                const k = o.toString(16).padStart(8, "0");
                goneBy[k] = (goneBy[k] ?? 0) + 1;
            }
            table[name] = {
                twoSided: r.twoSided,
                kept: r.kept,
                oneSided: r.oneSided,
                gone: r.gone,
                objects: byObject,
                goneObjects: goneBy,
            };
            for (const k of ["twoSided", "kept", "oneSided", "gone"] as const) sum[k] += r[k];
            if (r.twoSided && (r.oneSided || r.gone || values.objects)) {
                console.log(
                    `${name}: ${r.twoSided} two-sided in the source - kept ${r.kept}, one-sided ${r.oneSided}, gone ${r.gone}`,
                );
                if (values.objects)
                    for (const [k, n] of Object.entries(byObject)) console.log(`    one-sided ${n}: ${k}`);
            }
        }
        console.log(
            `total: ${sum.twoSided} two-sided surfaces in the source - kept ${sum.kept}, one-sided ${sum.oneSided}, gone ${sum.gone}`,
        );
        if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(table, null, 1)}\n`);
        return 0;
    }
    if (values.compare) {
        const [a, b] = positionals;
        if (!a || !b) throw new Error("--compare <before> <after>");
        const before = colFiles(a);
        const after = colFiles(b);
        let lost = 0;
        let pairsBefore = 0;
        for (const [name, file] of before) {
            const other = after.get(name);
            const x = countObjects(read(file));
            pairsBefore += total(x).pairs;
            if (other === undefined) continue;
            const y = countObjects(read(other));
            const rows: string[] = [];
            let level = 0;
            for (const [k, c] of x) {
                const d = c.pairs - (y.get(k)?.pairs ?? 0);
                if (d > 0) {
                    level += d;
                    rows.push(`    ${k.toString(16)}: ${c.pairs} -> ${y.get(k)?.pairs ?? 0}`);
                }
            }
            if (level) {
                console.log(`${name}: ${level} pairs lost of ${total(x).pairs} (${rows.length} objects)`);
                if (values.objects) console.log(rows.join("\n"));
            }
            lost += level;
        }
        console.log(`total: ${lost} two-sided pairs lost of ${pairsBefore}`);
        return 0;
    }
    const table: Record<string, Record<string, ObjectCount>> = {};
    for (const folder of positionals) {
        for (const [name, file] of colFiles(folder)) {
            const c = total(countObjects(read(file)));
            console.log(`${path.basename(folder)}  ${name}: ${c.solid} solid faces, ${c.pairs} two-sided pairs`);
            const rows = table[folder] ?? {};
            rows[name] = c;
            table[folder] = rows;
        }
    }
    if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(table, null, 1)}\n`);
    return 0;
}

if (isMain(import.meta.url)) runMain(() => main());
