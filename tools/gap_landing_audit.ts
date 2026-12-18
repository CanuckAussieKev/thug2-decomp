// NOT ORIGINAL - (round ROOFGAP) which gaps of a ported level end on a trigger the skater passes through (a face
// flagged non-collidable + trigger, 0x50) rather than one it lands on. Such a trigger crossed in the frame the skater
// lands is felt after the frame's gap check: a gap that the ground cancels (CANCEL_GROUND, PURE_AIR) is gone by then in
// THUG2's engine, kept in THPS4's (career_physics.h kLandingFrameKeepsGroundGaps). Read only.
//
//   node tools/gap_landing_audit.ts <converter output> [--list]
//
// <converter output>: a converter's `--out` folder (its levels/<name>/<name>.qb, <name>_career.qb and <name>.col.xbx).
// Per level: the nodes whose TriggerScript reaches EndGap (through the scripts it calls, in the level's files), and of
// those the ones whose collision has pass-through trigger faces, flat ones (a landing plane) counted apart.

import * as fs from "node:fs";
import * as path from "node:path";
import { checksum, type Entry, Name, QbFile, type QbValue, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { readCol } from "thug2-level-converter-core/level_port/thug2_col.ts";
import { exitWith, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

const END_GAP = checksum("EndGap");
const PASS_THROUGH = 0x10 | 0x40; // non-collidable + trigger
const FLAT = 0.9; // a face whose normal's height is at least this: one the skater comes down through

function readQb(file: string): QbFile | null {
    const data = fs.readFileSync(file);
    for (const weights of [true, false]) {
        try {
            return new QbFile(data, file, weights);
        } catch {}
    }
    return null;
}

// Each node with the fields of the structures it names (the port's shared node fields) in it.
function nodesOf(q: QbFile): Struct[] {
    const structs = new Map(q.globals.flatMap(([k, v]) => (v instanceof Struct ? [[k.value, v] as const] : [])));
    const arrays = q.globals.flatMap(([, v]) => (Array.isArray(v) && v[0] instanceof Struct ? [v] : []));
    return arrays.flatMap((a: readonly QbValue[]) =>
        a.flatMap((node) =>
            node instanceof Struct
                ? [
                      new Struct(
                          node.entries.flatMap(([key, value]): Entry[] => {
                              const shared =
                                  key === null && value instanceof Name ? structs.get(value.value) : undefined;
                              return shared === undefined ? [[key, value]] : shared.entries;
                          }),
                      ),
                  ]
                : [],
        ),
    );
}

// Whether `script` reaches EndGap through the scripts it calls (any of `files`).
function reachesEndGap(script: number, files: readonly QbFile[], seen = new Set<number>()): boolean {
    if (seen.has(script)) return false;
    seen.add(script);
    for (const q of files) {
        if (!q.scripts.has(script)) continue;
        for (const [head] of q.calls(script)) {
            if (head === END_GAP || reachesEndGap(head, files, seen)) return true;
        }
    }
    return false;
}

export interface LevelCounts {
    endGapNodes: number;
    passThrough: number;
    flatPassThrough: number;
    names: string[];
}

export function auditLevel(folder: string, level: string): LevelCounts | null {
    const files = [`${level}.qb`, `${level}_career.qb`]
        .map((f) => path.join(folder, f))
        .filter((f) => fs.existsSync(f))
        .map(readQb)
        .filter((q): q is QbFile => q !== null);
    const colFile = path.join(folder, `${level}.col.xbx`);
    if (!files.length || !fs.existsSync(colFile)) return null;
    // per collision object: [pass-through trigger faces, flat ones]
    const faces = new Map<number, [number, number]>();
    for (const o of readCol(fs.readFileSync(colFile), colFile).objects) {
        let all = 0;
        let flat = 0;
        for (const [flags, , a, b, c] of o.faces) {
            if ((flags & PASS_THROUGH) !== PASS_THROUGH) continue;
            all++;
            const [p, q, r] = [a, b, c].map((i) => o.verts[i] ?? [0, 0, 0]) as [number[], number[], number[]];
            const u = [0, 1, 2].map((k) => (q[k] ?? 0) - (p[k] ?? 0));
            const v = [0, 1, 2].map((k) => (r[k] ?? 0) - (p[k] ?? 0));
            const n = [
                (u[1] ?? 0) * (v[2] ?? 0) - (u[2] ?? 0) * (v[1] ?? 0),
                (u[2] ?? 0) * (v[0] ?? 0) - (u[0] ?? 0) * (v[2] ?? 0),
                (u[0] ?? 0) * (v[1] ?? 0) - (u[1] ?? 0) * (v[0] ?? 0),
            ];
            const len = Math.hypot(...n);
            if (len > 0 && Math.abs(n[1] ?? 0) / len >= FLAT) flat++;
        }
        if (all) faces.set(o.checksum >>> 0, [all, flat]);
    }
    const out: LevelCounts = { endGapNodes: 0, passThrough: 0, flatPassThrough: 0, names: [] };
    const names = new Map<number, string>(files.flatMap((q) => [...q.names]));
    const seen = new Set<number>();
    for (const node of files.flatMap(nodesOf)) {
        const name = node.get("Name") ?? node.get("name");
        const trigger = node.get("TriggerScript");
        if (!(name instanceof Name) || !(trigger instanceof Name) || seen.has(name.value)) continue;
        seen.add(name.value);
        if (!reachesEndGap(trigger.value, files)) continue;
        out.endGapNodes++;
        const counts = faces.get(name.value >>> 0);
        if (counts === undefined) continue;
        out.passThrough++;
        if (counts[1]) out.flatPassThrough++;
        out.names.push(
            `${names.get(name.value) ?? `#${name.value.toString(16)}`} (${counts[0]} faces, ${counts[1]} flat)`,
        );
    }
    return out;
}

export function main(argv: readonly string[]): number {
    const list = argv.includes("--list");
    const [output] = argv.filter((a) => a !== "--list");
    if (output === undefined) exitWith("node tools/gap_landing_audit.ts <converter output> [--list]");
    const levels = path.join(output, "levels");
    const total: LevelCounts = { endGapNodes: 0, passThrough: 0, flatPassThrough: 0, names: [] };
    for (const level of fs.readdirSync(levels).sort()) {
        const counts = auditLevel(path.join(levels, level), level);
        if (counts === null || !counts.endGapNodes) continue;
        console.log(
            `${level}: ${counts.endGapNodes} nodes end gaps, ${counts.passThrough} through pass-through trigger faces ` +
                `(${counts.flatPassThrough} with flat ones)`,
        );
        if (list) for (const n of counts.names) console.log(`  ${n}`);
        total.endGapNodes += counts.endGapNodes;
        total.passThrough += counts.passThrough;
        total.flatPassThrough += counts.flatPassThrough;
    }
    console.log(
        `ALL: ${total.endGapNodes} nodes end gaps, ${total.passThrough} through pass-through trigger faces ` +
            `(${total.flatPassThrough} with flat ones)`,
    );
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
