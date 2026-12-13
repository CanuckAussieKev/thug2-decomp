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
// windings collidable, found across the whole file in world positions) and what the port made of it - kept, one-sided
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

const BLOCKS = (f: thug2Col.Face): boolean => (f[0] & thug2Col.FACE_NON_COLLIDABLE) === 0;

// A triangle's corners as a cyclic order of positions from its smallest corner on (`reverse`: the other winding).
function worldKey(corners: string[], reverse: boolean): string {
    const c = reverse ? [...corners].reverse() : corners;
    const start = c.indexOf([...c].sort()[0]!);
    return [...c.slice(start), ...c.slice(0, start)].join(";");
}

export interface SideFace {
    object: number;
    face: number;
    flags: number;
}

/** Every face of a collision file by its corners (one winding): where it is, and whether it blocks. */
export function facesByCorners(col: thug2Col.ColFile): Map<string, SideFace[]> {
    const out = new Map<string, SideFace[]>();
    for (const o of col.objects) {
        o.faces.forEach((f, i) => {
            const corners = [f[2], f[3], f[4]].map((v) => (o.verts[v] ?? []).map((x) => x.toFixed(3)).join(","));
            if (new Set(corners).size < 3) return; // (a degenerate face: no surface, no side)
            const key = worldKey(corners, false);
            const list = out.get(key) ?? [];
            list.push({ object: o.checksum, face: i, flags: f[0] });
            out.set(key, list);
        });
    }
    return out;
}

const reverseKey = (key: string): string => worldKey(key.split(";"), true);
const blocking = (list: SideFace[] | undefined): boolean =>
    (list ?? []).some((s) => BLOCKS([s.flags, 0, 0, 0, 0] as thug2Col.Face));

export interface SidesResult {
    twoSided: number; // the source's two-sided surfaces (both windings collidable)
    kept: number; // ... still two-sided in the port
    oneSided: number; // ... with one side left: a skater passes one way
    gone: number; // ... with neither side collidable (no collision there at all)
    rows: { key: string; objects: number[]; left: "front" | "back" | "none"; flags: number[] }[]; // one-sided ones
}

/** The source's two-sided surfaces and what the port made of them. */
export function compareSides(source: thug2Col.ColFile, port: thug2Col.ColFile): SidesResult {
    const a = facesByCorners(source);
    const b = facesByCorners(port);
    const r: SidesResult = { twoSided: 0, kept: 0, oneSided: 0, gone: 0, rows: [] };
    for (const [key, list] of a) {
        const back = reverseKey(key);
        if (back <= key && a.has(back) && back !== key) continue; // (each surface once: from its smaller key)
        if (!blocking(list) || !blocking(a.get(back))) continue;
        r.twoSided++;
        const front = blocking(b.get(key));
        const rear = blocking(b.get(back));
        if (front && rear) r.kept++;
        else if (front || rear) {
            r.oneSided++;
            const all = [...(b.get(key) ?? []), ...(b.get(back) ?? []), ...list, ...(a.get(back) ?? [])];
            r.rows.push({
                key,
                objects: [...new Set(all.map((s) => s.object))],
                left: front ? "front" : "back",
                flags: [...(b.get(key) ?? []), ...(b.get(back) ?? [])].map((s) => s.flags),
            });
        } else r.gone++;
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
        const table: Record<string, Omit<SidesResult, "rows"> & { objects: Record<string, number> }> = {};
        for (const [name, file] of colFiles(b)) {
            const src = source.get(sourceName(name));
            if (src === undefined) continue;
            const r = compareSides(read(src), read(file));
            const byObject: Record<string, number> = {};
            for (const row of r.rows) {
                const k = row.objects.map((o) => o.toString(16).padStart(8, "0")).join("+");
                byObject[k] = (byObject[k] ?? 0) + 1;
            }
            table[name] = { twoSided: r.twoSided, kept: r.kept, oneSided: r.oneSided, gone: r.gone, objects: byObject };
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
