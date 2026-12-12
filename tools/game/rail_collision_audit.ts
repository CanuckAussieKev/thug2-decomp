// NOT ORIGINAL - which rails a skater riding into them on the ground would pass through: every rail segment of a
// level (two linked RailNodes) checked against the level's collision as the skater's forward feeler sees it.
//
//   node tools/game/rail_collision_audit.ts <level folder>... [--json] [--list]
//
// A level folder holds <name>.col.xbx and <name>.json (the node array as qb-data: THUG2's own Data\levels\<X>, or a
// converter's thug2-decomp-<game>\levels\<x>). Each rail segment is sampled at a quarter, half and three quarters of
// its length. At each sample, on both sides of the rail (14 inches out, square to it) a ray down finds the ground
// (faces flagged non-collidable 0x10 skipped, as the skater's feelers skip them); a side whose ground is 10 - 70
// inches below the rail is one a skater can ride up to the rail from at body height (a handrail, a fence top - not a
// ledge's edge, whose box is the ground). From such a side a ray across the rail at the skater's forward feeler height
// (8.1 inches over the ground: physics.qb Skater_First_Forward_Collision_Height) and at 24 and 40 inches says whether
// the feeler meets a face (not flagged 0x10) under the rail: "blocked" - the skater bounces off; "open" - nothing
// under the rail at feeler height, the skater rolls through it (THUG2's skater has no body collision: only its
// feelers). A segment counts as open when most of its riding-height samples are open. The faces met are summarised
// by their flags (0x1000: THUG2 rails' curtains carry it - a grind isn't knocked off by it, core_rail.cpp).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as col from "thug2-level-converter-core/level_port/thug2_col.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export type Vec3 = [number, number, number];

const NON_COLLIDABLE = 0x10;
export const FEELER_HEIGHT = 8.1; // physics.qb Skater_First_Forward_Collision_Height
const SIDE = 14; // how far out from the rail a side is looked at
const MIN_RISE = 10; // the rail at least this far over a side's ground: a skater rides up to it there
const MAX_RISE = 70; // ... and at most this far (else over his head)
const CELL = 64;

export interface Tri {
    v: [Vec3, Vec3, Vec3];
    flags: number;
}

// The triangles of a collision file in a grid of CELL x CELL columns (x, z).
export class TriGrid {
    readonly cells = new Map<string, Tri[]>();
    constructor(tris: readonly Tri[]) {
        for (const t of tris) {
            const xs = t.v.map((p) => p[0]);
            const zs = t.v.map((p) => p[2]);
            const x0 = Math.floor(Math.min(...xs) / CELL);
            const x1 = Math.floor(Math.max(...xs) / CELL);
            const z0 = Math.floor(Math.min(...zs) / CELL);
            const z1 = Math.floor(Math.max(...zs) / CELL);
            if ((x1 - x0 + 1) * (z1 - z0 + 1) > 4096) continue; // (a huge face: no rail's concern)
            for (let x = x0; x <= x1; x++) {
                for (let z = z0; z <= z1; z++) {
                    const key = `${x},${z}`;
                    let list = this.cells.get(key);
                    if (!list) {
                        list = [];
                        this.cells.set(key, list);
                    }
                    list.push(t);
                }
            }
        }
    }

    // The nearest face a segment from `a` to `b` crosses, not flagged `ignore` (null: none) - [fraction, face].
    cast(a: Vec3, b: Vec3, ignore = NON_COLLIDABLE, frontOnly = true): [number, Tri] | null {
        const seen = new Set<Tri>();
        let best: [number, Tri] | null = null;
        const x0 = Math.floor(Math.min(a[0], b[0]) / CELL);
        const x1 = Math.floor(Math.max(a[0], b[0]) / CELL);
        const z0 = Math.floor(Math.min(a[2], b[2]) / CELL);
        const z1 = Math.floor(Math.max(a[2], b[2]) / CELL);
        for (let x = x0; x <= x1; x++) {
            for (let z = z0; z <= z1; z++) {
                for (const t of this.cells.get(`${x},${z}`) ?? []) {
                    if (seen.has(t) || t.flags & ignore) continue;
                    seen.add(t);
                    const f = segmentTriangle(a, b, t.v, frontOnly);
                    if (f !== null && (best === null || f < best[0])) best = [f, t];
                }
            }
        }
        return best;
    }
}

const sub = (a: Vec3, b: Vec3): Vec3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const cross = (a: Vec3, b: Vec3): Vec3 => [
    a[1] * b[2] - a[2] * b[1],
    a[2] * b[0] - a[0] * b[2],
    a[0] * b[1] - a[1] * b[0],
];
const dot = (a: Vec3, b: Vec3): number => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];

// Where along a -> b (0 - 1) the segment crosses the triangle (either side), or null.
// The game's own test is one-sided (render/coll_tests.h ray_hits_triangle, 0x0040B420): only a segment coming from
// the side (v1 - v0) x (v2 - v0) points to hits - `frontOnly`.
export function segmentTriangle(a: Vec3, b: Vec3, v: readonly [Vec3, Vec3, Vec3], frontOnly = true): number | null {
    const d = sub(b, a);
    const e1 = sub(v[1], v[0]);
    const e2 = sub(v[2], v[0]);
    const p = cross(d, e2);
    const det = dot(e1, p);
    if (frontOnly ? det < 1e-9 : Math.abs(det) < 1e-9) return null;
    const inv = 1 / det;
    const s = sub(a, v[0]);
    const u = dot(s, p) * inv;
    if (u < 0 || u > 1) return null;
    const q = cross(s, e1);
    const w = dot(d, q) * inv;
    if (w < 0 || u + w > 1) return null;
    const t = dot(e2, q) * inv;
    return t >= 0 && t <= 1 ? t : null;
}

export function readTris(file: string): Tri[] {
    const c = col.readCol(fs.readFileSync(file), file, [col.VERSION], { tree: false });
    const tris: Tri[] = [];
    for (const o of c.objects) {
        for (const [flags, , a, b, cc] of o.faces) {
            tris.push({ v: [o.verts[a] as Vec3, o.verts[b] as Vec3, o.verts[cc] as Vec3], flags });
        }
    }
    return tris;
}

interface RailNode {
    index: number;
    name: string;
    pos: Vec3;
    links: number[];
}

// The rail nodes of a level's qb-data node array (THUG2's own spell the keys Pos / Name / Class; the converters'
// Position (z negated) / name / class; shared fields come from the globals a node names with `true`).
export function readRails(file: string): RailNode[] {
    const j = JSON.parse(fs.readFileSync(file, "utf8")) as { globals: Record<string, unknown> };
    const g = j.globals;
    const array = Object.entries(g).find(([k, v]) => /nodearray$/i.test(k) && Array.isArray(v))?.[1] as
        | Record<string, unknown>[]
        | undefined;
    if (!array) return [];
    const nodes = array.map((n) => {
        const o: Record<string, unknown> = {};
        for (const [k, v] of Object.entries(n)) {
            const shared = g[k];
            if (v === true && shared && typeof shared === "object" && !Array.isArray(shared)) Object.assign(o, shared);
        }
        return Object.assign(o, n);
    });
    const field = (o: Record<string, unknown>, name: string): unknown =>
        o[name] ?? o[name.toLowerCase()] ?? o[name[0]!.toUpperCase() + name.slice(1)];
    const out: RailNode[] = [];
    nodes.forEach((o, index) => {
        const kind = String(field(o, "Class") ?? "");
        if (kind.toLowerCase() !== "railnode") return;
        // (the legacy Position is Pos with z negated: the game makes it so as it reads the node array -
        // src/game/skate/ported_career.h)
        const pos = field(o, "Pos") as { $vec?: number[] } | undefined;
        const legacy = field(o, "Position") as { $vec?: number[] } | undefined;
        const v = pos?.$vec ?? legacy?.$vec;
        if (!v) return;
        out.push({
            index,
            name: String(field(o, "Name") ?? index),
            pos: [v[0]!, v[1]!, pos?.$vec ? v[2]! : -v[2]!],
            links: ((field(o, "Links") as number[] | undefined) ?? []).filter((l) => typeof l === "number"),
        });
    });
    return out;
}

export interface SegmentResult {
    from: string;
    to: string;
    a: Vec3;
    b: Vec3;
    samples: number; // samples (a sample point and a side) a skater rides up to the rail from
    front: number; // ... where the feeler meets a face from its front: the skater bounces off
    backOnly: number; // ... where it meets only faces' backs: one-sided collision, the skater rolls through
    none: number; // ... where it meets nothing at all
    flags: number[]; // the flags of the faces met from the front
    freeStanding: boolean; // ground on both sides at about the same height (within 6): a handrail / fence over the floor
}

export interface LevelResult {
    level: string;
    segments: number;
    riding: number; // segments a skater can ride into from the ground
    blocked: number; // ... every riding sample blocked
    oneSided: number; // ... some riding sample meets only faces' backs (and none meets nothing)
    open: number; // ... some riding sample meets nothing
    free: { all: number; blocked: number; oneSided: number; open: number }; // the free-standing ones among them
    samples: { front: number; backOnly: number; none: number };
    flagCounts: Record<string, number>; // faces met from the front by their flags
    list: SegmentResult[]; // the segments not blocked
}

export function auditLevel(folder: string): LevelResult | null {
    const base = path.basename(folder);
    const files = fs.readdirSync(folder);
    const colName = files.find((f) => f.toLowerCase() === `${base.toLowerCase()}.col.xbx`);
    const jsonName = files.find((f) => f.toLowerCase() === `${base.toLowerCase()}.json`);
    if (!colName || !jsonName) return null;
    const rails = readRails(path.join(folder, jsonName));
    const grid = new TriGrid(readTris(path.join(folder, colName)));
    const byIndex = new Map(rails.map((r) => [r.index, r]));
    const result: LevelResult = {
        level: base,
        segments: 0,
        riding: 0,
        blocked: 0,
        oneSided: 0,
        open: 0,
        free: { all: 0, blocked: 0, oneSided: 0, open: 0 },
        samples: { front: 0, backOnly: 0, none: 0 },
        flagCounts: {},
        list: [],
    };
    for (const r of rails) {
        for (const l of r.links) {
            const m = byIndex.get(l);
            if (!m) continue;
            const d = sub(m.pos, r.pos);
            const flat = Math.hypot(d[0], d[2]);
            if (flat < 6) continue;
            result.segments++;
            const perp: Vec3 = [-d[2] / flat, 0, d[0] / flat];
            const seg: SegmentResult = {
                from: r.name,
                to: m.name,
                a: r.pos,
                b: m.pos,
                samples: 0,
                front: 0,
                backOnly: 0,
                none: 0,
                flags: [],
                freeStanding: false,
            };
            let level = 0; // sample points with both sides ridden from, the grounds within 6
            for (const f of [0.25, 0.5, 0.75]) {
                const p: Vec3 = [r.pos[0] + d[0] * f, r.pos[1] + d[1] * f, r.pos[2] + d[2] * f];
                const grounds: number[] = [];
                for (const side of [1, -1]) {
                    const out: Vec3 = [p[0] + perp[0] * SIDE * side, p[1], p[2] + perp[2] * SIDE * side];
                    const drop = MAX_RISE + 29;
                    const down = grid.cast(
                        [out[0], p[1] - 1, out[2]],
                        [out[0], p[1] - 1 - drop, out[2]],
                        NON_COLLIDABLE,
                        false,
                    );
                    if (!down) continue;
                    const groundY = p[1] - 1 - down[0] * drop;
                    const rise = p[1] - groundY;
                    if (rise < MIN_RISE || rise > MAX_RISE) continue;
                    seg.samples++;
                    grounds.push(groundY);
                    const y = groundY + FEELER_HEIGHT;
                    const near: Vec3 = [out[0], y, out[2]];
                    const far: Vec3 = [p[0] - perp[0] * SIDE * side, y, p[2] - perp[2] * SIDE * side];
                    const hit = grid.cast(near, far);
                    if (hit) {
                        seg.front++;
                        seg.flags.push(hit[1].flags);
                    } else if (grid.cast(near, far, NON_COLLIDABLE, false)) {
                        seg.backOnly++;
                    } else {
                        seg.none++;
                    }
                }
                if (grounds.length === 2 && Math.abs(grounds[0]! - grounds[1]!) < 6) level++;
            }
            seg.freeStanding = level >= 2;
            if (seg.samples === 0) continue;
            result.riding++;
            result.samples.front += seg.front;
            result.samples.backOnly += seg.backOnly;
            result.samples.none += seg.none;
            for (const fl of seg.flags) {
                const key = `0x${fl.toString(16).padStart(4, "0")}`;
                result.flagCounts[key] = (result.flagCounts[key] ?? 0) + 1;
            }
            const kind = seg.none ? "open" : seg.backOnly ? "oneSided" : "blocked";
            result[kind]++;
            if (seg.freeStanding) {
                result.free.all++;
                result.free[kind]++;
            }
            if (seg.none || seg.backOnly) result.list.push(seg);
        }
    }
    return result;
}

export function main(argv: readonly string[] = process.argv.slice(2)): number {
    const { values, positionals } = parseArgs({
        args: [...argv],
        options: { json: { type: "boolean" }, list: { type: "boolean" } },
        allowPositionals: true,
    });
    if (positionals.length === 0) {
        console.error("usage: rail_collision_audit.ts <level folder>... [--json] [--list]");
        return 2;
    }
    const results: LevelResult[] = [];
    for (const folder of positionals) {
        const r = auditLevel(folder);
        if (r) results.push(r);
    }
    if (values.json) {
        process.stdout.write(`${JSON.stringify(results, null, 1)}\n`);
        return 0;
    }
    const sum = { riding: 0, blocked: 0, oneSided: 0, open: 0, front: 0, backOnly: 0, none: 0 };
    const free = { all: 0, blocked: 0, oneSided: 0, open: 0 };
    for (const r of results) {
        sum.riding += r.riding;
        sum.blocked += r.blocked;
        sum.oneSided += r.oneSided;
        sum.open += r.open;
        sum.front += r.samples.front;
        sum.backOnly += r.samples.backOnly;
        sum.none += r.samples.none;
        for (const k of ["all", "blocked", "oneSided", "open"] as const) free[k] += r.free[k];
        const flags = Object.entries(r.flagCounts)
            .sort((a, b) => b[1] - a[1])
            .slice(0, 4)
            .map(([k, n]) => `${k}x${n}`)
            .join(" ");
        process.stdout.write(
            `${r.level.padEnd(18)} rails ${String(r.segments).padStart(5)}  ridden into ${String(r.riding).padStart(5)}: blocked ${String(r.blocked).padStart(5)}  one-sided ${String(r.oneSided).padStart(4)}  open ${String(r.open).padStart(4)}  free-standing ${r.free.all}: blocked ${r.free.blocked} one-sided ${r.free.oneSided} open ${r.free.open}  faces met ${flags}\n`,
        );
        if (values.list) {
            for (const s of r.list) {
                process.stdout.write(
                    `    ${s.none ? "open" : "one-sided"}${s.freeStanding ? " (free-standing)" : ""}: ${s.from} > ${s.to}  ${s.a.map((x) => x.toFixed(0)).join(",")} > ${s.b.map((x) => x.toFixed(0)).join(",")}  front ${s.front} / back only ${s.backOnly} / none ${s.none}\n`,
                );
            }
        }
    }
    process.stdout.write(
        `all: ridden into ${sum.riding}: blocked ${sum.blocked}, one-sided ${sum.oneSided}, open ${sum.open} (samples front ${sum.front} / back only ${sum.backOnly} / none ${sum.none}); free-standing ${free.all}: blocked ${free.blocked}, one-sided ${free.oneSided}, open ${free.open}\n`,
    );
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
