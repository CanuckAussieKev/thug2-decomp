// Audit (round CAREERGLOBALS): the shared-name globals a ported game's converted scripts read or change.
// A source game's scripts see the SOURCE game's value of every global they read (as per the original); a global that
// both games have under one name must be the career's / port's own copy (`<game>_global_<name>`), not THUG2's. This
// counts, in the converter's .qb output, the references (a name in an expression - the reader's `global` nodes -, and
// `change name = ...`) to a name that THUG2 has, that the source game has, and that differs: a different value, or one
// the source's scripts change.
//
//   node tools/game/global_scope_audit.ts <source scripts dir> <THUG2 qb_scripts.prx> <output folder>...
//
// Before the fix every such reference is a THUG2 global read by the port; after it, 0.
import * as fs from "node:fs";
import * as path from "node:path";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import type { ModuleIR } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";

const walk = (d: string): string[] =>
    fs
        .readdirSync(d, { withFileTypes: true })
        .flatMap((e) =>
            e.isDirectory()
                ? walk(path.join(d, e.name))
                : e.name.toLowerCase().endsWith(".qb")
                  ? [path.join(d, e.name)]
                  : [],
        );

const valueText = (v: qb.QbValue): string => {
    try {
        return qb.toNs(v, new Map());
    } catch {
        return "?";
    }
};

export interface Counts {
    reads: Map<string, number>; // global name -> references in output scripts
    writes: Map<string, number>;
}

const main = (): void => {
    const [sourceDir, thug2Prx, ...outputs] = process.argv.slice(2);
    if (!sourceDir || !thug2Prx || !outputs.length) throw new RangeError("usage: see the file's head");
    const t2Value = new Map<number, string>();
    const names = new Map<number, string>();
    for (const [name, data] of prx.entries(thug2Prx, (n) => n.toLowerCase().endsWith(".qb"))) {
        try {
            const q = new qb.QbFile(data, name, true);
            for (const [k, v] of q.globals) t2Value.set(k.value, valueText(v));
            for (const [k, v] of q.names) names.set(k, v);
        } catch {}
    }
    const srcValue = new Map<number, string>();
    const changedBySource = new Set<number>();
    const change = qb.checksum("change");
    for (const f of walk(sourceDir)) {
        let q: qb.QbFile;
        try {
            q = new qb.QbFile(fs.readFileSync(f), f);
        } catch {
            continue;
        }
        for (const [k, v] of q.names) names.set(k, v);
        for (const [k, v] of q.globals) srcValue.set(k.value, valueText(v));
        for (const sts of q.scripts.values())
            for (const st of sts)
                st.forEach(([t, p], i) => {
                    if (
                        t === 0x16 &&
                        p.readUInt32LE(0) === change &&
                        st[i + 1]?.[0] === 0x16 &&
                        st[i + 2]?.[0] === 0x07
                    )
                        changedBySource.add(st[i + 1]![1].readUInt32LE(0));
                });
    }
    const scoped = (n: number): boolean =>
        t2Value.has(n) && srcValue.has(n) && (srcValue.get(n) !== t2Value.get(n) || changedBySource.has(n));
    const kinds = new Map<string, Counts>();
    const declared = new Set<number>();
    const files: [string, string][] = [];
    for (const o of outputs)
        for (const f of walk(o)) if (!/[\\/]careers[\\/][^\\/]*_scripts[\\/]/i.test(f)) files.push([o, f]);
    for (const [, f] of files) {
        try {
            for (const [k] of new qb.QbFile(fs.readFileSync(f), f, true).globals) declared.add(k.value);
        } catch {}
    }
    let unreadable = 0;
    let sharedReads = 0; // (reads of a name both games have, equal or not)
    let broughtReads = 0; // (reads of a source global THUG2 hasn't: brought as it is)
    for (const [o, f] of files) {
        const kind = `${path.basename(o)} ${/career/i.test(f) ? "career" : "level"}`;
        const c = kinds.get(kind) ?? { reads: new Map(), writes: new Map() };
        kinds.set(kind, c);
        let ir: ModuleIR;
        try {
            ir = readIR(fs.readFileSync(f), f);
        } catch {
            unreadable++;
            continue;
        }
        const count = (map: Map<string, number>, n: number): void => {
            if (!scoped(n) || declared.has(n)) return;
            const nm = names.get(n) ?? `#${n}`;
            map.set(nm, (map.get(nm) ?? 0) + 1);
        };
        // (a name in an expression is a global's read - the reader's `global` nodes; `change name = ...` is a write)
        const walkIr = (o: unknown): void => {
            if (o === null || typeof o !== "object") return;
            if (Array.isArray(o)) {
                for (const v of o) walkIr(v);
                return;
            }
            const node = o as Record<string, unknown>;
            if (node.kind === "global" && typeof node.name === "number") {
                count(c.reads, node.name);
                if (t2Value.has(node.name) && srcValue.has(node.name)) sharedReads++;
                else if (srcValue.has(node.name)) broughtReads++;
            }
            if (node.kind === "call" && node.name === change && Array.isArray(node.fields))
                for (const field of node.fields as { name?: number }[])
                    if (typeof field.name === "number") count(c.writes, field.name);
            for (const v of Object.values(node)) walkIr(v);
        };
        walkIr(ir.definitions);
    }
    if (unreadable) console.log(`(${unreadable} files the reader could not take)`);
    console.log(
        `global reads in the output: ${sharedReads} of a name both games have, ${broughtReads} of the source's own`,
    );
    let total = 0;
    for (const [kind, c] of kinds) {
        const r = [...c.reads.values()].reduce((a, b) => a + b, 0);
        const w = [...c.writes.values()].reduce((a, b) => a + b, 0);
        total += r + w;
        console.log(`${kind}: ${c.reads.size} globals read (${r} refs), ${c.writes.size} changed (${w} refs)`);
        console.log(`  read: ${[...c.reads].map(([k, v]) => `${k}x${v}`).join(", ")}`);
        console.log(`  changed: ${[...c.writes].map(([k, v]) => `${k}x${v}`).join(", ")}`);
    }
    console.log(`TOTAL shared-name references: ${total}`);
};
main();
