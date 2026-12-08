// NOT ORIGINAL - usage: node tools/compat/level_parity_where.ts <items.json> <out.json> (items: tools/compat/level_parity_where_items.json)
// Where each THUGPRO-vs-ours difference is: node positions / collision boxes on both sides and a standing spot beside
// it for tools/game/try_spot.ts. Reads the main install (ours) and THUGPRO's install (read only).
import * as fs from "node:fs";
import type { LevelSide } from "./level_parity_compare.ts";
import { defaultRoots, loadOurs, loadThugpro, readOursCatalogue, readThugproCatalogue } from "./level_parity_load.ts";

type Item = { level: string; group: string; re: RegExp; note: string };
const items: Item[] = JSON.parse(fs.readFileSync(process.argv[2]!, "utf8")).map(
    (i: { level: string; group: string; re: string; note: string }) => ({
        ...i,
        re: new RegExp(i.re, "i"),
    }),
);
const roots = defaultRoots();
const oc = readOursCatalogue(roots.ours);
const tc = readThugproCatalogue(roots);
const cache = new Map<string, [LevelSide | null, LevelSide | null]>();
const sides = (l: string) => {
    if (!cache.has(l)) cache.set(l, [loadOurs(roots.ours, oc, "load_" + l), loadThugpro(tc, "load_" + l)]);
    return cache.get(l)!;
};
const r1 = (v: number) => Math.round(v * 10) / 10;
type Found = { name: string; pos: number[] | null; bbox: number[] | null; faces: number; flags: string[]; cls: string };
function find(side: LevelSide | null, re: RegExp): Found[] {
    if (!side) return [];
    const out: Found[] = [];
    const seen = new Set<number>();
    for (const n of side.nodes ?? []) {
        const nm = side.names.get(n.name);
        if (!nm || !re.test(nm)) continue;
        seen.add(n.name);
        const o = side.col?.objects.get(n.name);
        const bb = o?.faces ? [...o.bbox] : null;
        const cname = side.names.get(n.cls) ?? "";
        // a moving object's collision is its own (around its origin): placed at the node's position
        if (bb && n.pos && /^(LevelObject|GameObject|Vehicle)$/i.test(cname))
            for (let i = 0; i < 3; i++) {
                bb[i]! += n.pos[i]!;
                bb[4 + i]! += n.pos[i]!;
            }
        out.push({
            name: nm,
            pos: n.pos,
            bbox: bb,
            faces: o?.faces ?? 0,
            flags: [...n.flags].map((f) => side.names.get(f) ?? String(f)),
            cls: side.names.get(n.cls) ?? "",
        });
    }
    for (const [ck, o] of side.col?.objects ?? []) {
        const nm = side.names.get(ck);
        if (seen.has(ck) || !nm || !re.test(nm) || !o.faces) continue;
        out.push({
            name: nm,
            pos: null,
            bbox: [...o.bbox],
            faces: o.faces,
            flags: ["(collision only, no node)"],
            cls: "",
        });
    }
    return out;
}
function box(fs_: Found[]): number[] | null {
    let b: number[] | null = null;
    for (const f of fs_) {
        const bb = f.bbox ?? (f.pos ? [f.pos[0]!, f.pos[1]!, f.pos[2]!, 0, f.pos[0]!, f.pos[1]!, f.pos[2]!] : null);
        if (!bb) continue;
        if (!b) b = [...bb];
        else
            for (let i = 0; i < 3; i++) {
                b[i] = Math.min(b[i]!, bb[i]!);
                b[4 + i] = Math.max(b[4 + i]!, bb[4 + i]!);
            }
    }
    return b;
}
function spot(b: number[], grounds: LevelSide[]): number[] | null {
    const c = [(b[0]! + b[4]!) / 2, (b[1]! + b[5]!) / 2, (b[2]! + b[6]!) / 2];
    const half = Math.max(b[4]! - b[0]!, b[6]! - b[2]!) / 2;
    let best = null as { d: number; at: number[] } | null;
    for (const r of [half + 150, half + 300, half + 600]) {
        for (let k = 0; k < 16; k++) {
            const a = (k / 16) * 2 * Math.PI;
            const x = c[0]! + Math.sin(a) * r,
                z = c[2]! + Math.cos(a) * r;
            for (const s of grounds) {
                const g = s.col?.ground(x, b[5]! + 200, z);
                if (g == null) continue;
                const d = Math.abs(g - b[1]!) + r * 0.2;
                const heading = (Math.atan2(c[0]! - x, c[2]! - z) * 180) / Math.PI;
                if (!best || d < best.d) best = { d, at: [r1(x), r1(g + 2), r1(z), Math.round(heading)] };
            }
        }
        if (best && best.d < 400 + r * 0.2) break;
    }
    return best?.at ?? null;
}
const result: unknown[] = [];
for (const it of items) {
    const [ours, tp] = sides(it.level);
    const o = find(ours, it.re),
        t = find(tp, it.re);
    const b = box([...o, ...t]);
    const grounds = [ours, tp].filter((s): s is LevelSide => !!s?.col);
    const at = b ? spot(b, grounds) : null;
    // spread out: a spot per object too
    const each: { name: string; at: number[] | null }[] = [];
    if (b && Math.max(b[4]! - b[0]!, b[6]! - b[2]!) > 1500) {
        const byName = new Map<string, Found[]>();
        for (const f of [...o, ...t])
            byName.set(f.name.toLowerCase(), [...(byName.get(f.name.toLowerCase()) ?? []), f]);
        for (const [, fs2] of byName) {
            const bb = box(fs2);
            if (bb) each.push({ name: fs2[0]!.name, at: spot(bb, grounds) });
        }
    }
    result.push({
        each,
        level: it.level,
        group: it.group,
        note: it.note,
        box: b ? { min: b.slice(0, 3).map(r1), max: b.slice(4, 7).map(r1) } : null,
        at,
        ours: o.map((f) => ({ ...f, pos: f.pos?.map(r1) ?? null, bbox: f.bbox?.map(r1) })),
        thugpro: t.map((f) => ({ ...f, pos: f.pos?.map(r1) ?? null, bbox: f.bbox?.map(r1) })),
    });
    console.error(`${it.level} ${it.group}: ours ${o.length}, thugpro ${t.length}, at ${at?.join(",") ?? "-"}`);
}
fs.writeFileSync(process.argv[3]!, JSON.stringify(result, null, 1));
