// NOT ORIGINAL - counts the two-sided faces of collision files: a pair of solid faces on the same three vertex positions
// with opposite winding (a rail's curtain, a fence, a thin wall - the skater is stopped from both sides). Round
// RAILFACES (the user, 2026-12-12: THUGPRO's removal of one side of such pairs is empirically wrong; where conversion
// drops a side the source game had, it is a defect).
//
//   node tools/compat/col_two_sided_audit.ts <folder> [<folder>...] [--json <file>]
//   node tools/compat/col_two_sided_audit.ts --compare <before folder> <after folder> [--objects]
//
// A folder is a converter's staging output (levels\<x>\<x>.col.xbx, plus <x>_network.col.xbx / <x>_outside_career.col.xbx
// variants, counted on their own) or any folder holding such level folders (THUG2's Data\levels). Per file: collidable
// faces and two-sided pairs. --compare: per level the pairs that exist before and not after (an object's pair lost a
// side), with the objects named under --objects. Read only.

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

const total = (m: Map<number, ObjectCount>): ObjectCount =>
    [...m.values()].reduce((a, c) => ({ solid: a.solid + c.solid, pairs: a.pairs + c.pairs }), { solid: 0, pairs: 0 });

export function main(argv: readonly string[] = process.argv.slice(2)): number {
    const { values, positionals } = parseArgs({
        args: [...argv],
        allowPositionals: true,
        options: { compare: { type: "boolean" }, objects: { type: "boolean" }, json: { type: "string" } },
    });
    const read = (file: string): thug2Col.ColFile => thug2Col.readCol(fs.readFileSync(file), file);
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
