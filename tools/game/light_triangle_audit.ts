// NOT ORIGINAL - lights that lost their surface: a light file names a lamp's triangles by their centres
// (docs/design/lights-data.md), so a light whose triangles the level no longer draws gives no light. This finds them
// from the level's own geometry, without running the game.
//
//   node tools/game/light_triangle_audit.ts --game <game folder> [--level <name>]... [--fix]
//
// --fix: a centre with no triangle of its own is replaced by the triangle of its sector and material it lies on (within
// ON_TRIANGLE of it): the files drafted while curved surfaces were cut into smaller triangles named the pieces, and the
// level draws the whole ones. A triangle two lights' centres lie on goes to the light with more of them there. A centre
// on no triangle is left and told; so is a light all of whose centres are on other lights' triangles - a corner sends
// one light -, which doesn't count as lost. Lights on a model (no sector) aren't looked at: their mesh isn't in the level's
// scene -, nor are those whose surface the scene doesn't have (told: the main menu's lamps are in the skate shop's
// scene). The levels are the light files' (data/lights/index.json); their scenes from the game folder: the overlay's
// (thug2-decomp-data/levels) first, then Data/levels. Exit 1 when a light set by hand ("by": "hand") names triangles the
// level doesn't draw; a draft's is only told. After --fix look at each draft it changed: a draft may have taken a piece
// of a window or a wall for a lamp, and the whole triangle shows it (its drawn area against its emitting_m2 tells).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { readScene, type Scene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { hex8 } from "thug2-level-converter-core/lib/text.ts";
import { type Triangle, trianglesOf } from "./gltf_scene.ts";

export type V3 = readonly [number, number, number];
export type Corners = readonly [V3, V3, V3];

const NAMED_WITHIN = 2; // (units: a listed centre to its triangle's - light_file.h kLightTriangleMatch)
const ON_TRIANGLE = 4; // (units: a curved piece's centre off the flat triangle it was cut from)

const axes = [0, 1, 2] as const;
const minus = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const dot = (a: V3, b: V3): number => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const along = (a: V3, d: V3, t: number): V3 => [a[0] + d[0] * t, a[1] + d[1] * t, a[2] + d[2] * t];
const distance = (a: V3, b: V3): number => Math.hypot(...minus(a, b));
export const centreOf = (t: Corners): V3 => axes.map((k) => (t[0][k] + t[1][k] + t[2][k]) / 3) as unknown as V3;

function toSegment(p: V3, a: V3, b: V3): number {
    const ab = minus(b, a);
    const length2 = dot(ab, ab);
    const t = length2 > 0 ? Math.min(Math.max(dot(minus(p, a), ab) / length2, 0), 1) : 0;
    return distance(p, along(a, ab, t));
}

// How far a point is from a triangle.
export function toTriangle(p: V3, [a, b, c]: Corners): number {
    const ab = minus(b, a);
    const ac = minus(c, a);
    const ap = minus(p, a);
    const [bb, bc, cc, pb, pc] = [dot(ab, ab), dot(ab, ac), dot(ac, ac), dot(ap, ab), dot(ap, ac)];
    const area2 = bb * cc - bc * bc;
    if (area2 > 0) {
        const v = (cc * pb - bc * pc) / area2;
        const w = (bb * pc - bc * pb) / area2;
        if (v >= 0 && w >= 0 && v + w <= 1) return distance(p, along(along(a, ab, v), ac, w));
    }
    return Math.min(toSegment(p, a, b), toSegment(p, b, c), toSegment(p, c, a));
}

// Each listed centre's triangle: the nearest centre within NAMED_WITHIN, no triangle twice (light_file.h
// match_light_triangles); -1 for none.
export function matchCentres(listed: readonly V3[], centres: readonly V3[]): number[] {
    const pairs: [number, number, number][] = [];
    listed.forEach((at, i) => {
        centres.forEach((c, j) => {
            const d = distance(at, c);
            if (d <= NAMED_WITHIN) pairs.push([d, i, j]);
        });
    });
    pairs.sort((a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2]);
    const out = listed.map(() => -1);
    const taken = new Set<number>();
    for (const [, i, j] of pairs) {
        if (out[i] !== -1 || taken.has(j)) continue;
        out[i] = j;
        taken.add(j);
    }
    return out;
}

export interface Named {
    light: string;
    triangles: readonly V3[];
}
export interface Found {
    lost: number; // centres with no triangle of their own
    off: number; // ... and on no triangle either
    shared: number; // ... or on one that is another light's
    triangles: number[]; // the surface's triangles, whole ones for the lost centres
}

// The lights that name triangles of one surface (a sector's material), each with the triangles the level draws for it.
export function findTriangles(named: readonly Named[], surface: readonly Corners[]): Found[] {
    const centres = surface.map(centreOf);
    const votes = new Map<number, Map<number, number>>(); // triangle -> light -> its lost centres there
    const own = new Map<number, number>(); // triangle -> the light that names it
    const found = named.map(({ triangles }, li) => {
        const out: Found = { lost: 0, off: 0, shared: 0, triangles: [] };
        matchCentres(triangles, centres).forEach((ti, k) => {
            if (ti >= 0) {
                own.set(ti, li);
                out.triangles.push(ti);
                return;
            }
            out.lost++;
            const at = triangles[k] as V3;
            let nearest = -1;
            let least = ON_TRIANGLE;
            surface.forEach((t, j) => {
                const d = toTriangle(at, t);
                if (d < least) {
                    least = d;
                    nearest = j;
                }
            });
            if (nearest < 0) {
                out.off++;
                return;
            }
            const at_ = votes.get(nearest) ?? new Map<number, number>();
            at_.set(li, (at_.get(li) ?? 0) + 1);
            votes.set(nearest, at_);
        });
        return out;
    });
    for (const [ti, lights] of votes) {
        const [most] = [...lights].sort((a, b) => b[1] - a[1] || a[0] - b[0]);
        const whose = own.get(ti) ?? most?.[0];
        for (const [li, lost] of lights) {
            const f = found[li];
            if (!f) continue;
            if (li !== whose) f.shared += lost;
            else if (!own.has(ti)) f.triangles.push(ti);
        }
    }
    for (const f of found) f.triangles.sort((a, b) => a - b);
    return found;
}

interface Surface {
    sector?: string;
    material: string;
    triangles?: [number, number, number][];
}
interface Light {
    id: string;
    by?: string;
    surface?: Surface;
    surfaces?: Surface[];
}

const surfacesOf = (l: Light): Surface[] => l.surfaces ?? (l.surface ? [l.surface] : []);
const number1 = (n: number): string => String(Number(n.toFixed(1)) + 0);
const listText = (list: readonly V3[]): string => `[${list.map((c) => `[${c.map(number1).join(", ")}]`).join(", ")}]`;

// A light file's text with one surface's list changed (the files are written by hand and by the editor: nothing else of
// them moves). `nth`: which of the light's lists.
export function withTriangles(text: string, light: string, nth: number, list: readonly V3[]): string {
    const from = text.indexOf(`"id": ${JSON.stringify(light)}`);
    if (from < 0) throw new Error(`no light ${light}`);
    const next = text.indexOf(`"id": "`, from + 6);
    const end = next < 0 ? text.length : next;
    let at = from;
    for (let i = 0; i <= nth; i++) {
        at = text.indexOf(`"triangles": [`, at + 1);
        if (at < 0 || at >= end) throw new Error(`light ${light} has no list ${nth}`);
    }
    const open = at + `"triangles": `.length;
    const close = /\]\s*\]/g;
    close.lastIndex = open;
    const last = close.exec(text);
    if (!last) throw new Error(`light ${light}: its list isn't closed`);
    return text.slice(0, open) + listText(list) + text.slice(last.index + last[0].length);
}

function surfacesIn(scene: Scene): Map<string, Corners[]> {
    const out = new Map<string, Corners[]>();
    for (const sector of scene.sectors)
        for (const mesh of sector.meshes) {
            const key = `${hex8(sector.checksum)}:${hex8(mesh.material)}`.toLowerCase();
            const list = out.get(key) ?? [];
            list.push(...trianglesOf(mesh).map((t: Triangle) => t.p as unknown as Corners));
            out.set(key, list);
        }
    return out;
}

function main(): number {
    const { values } = parseArgs({
        options: {
            game: { type: "string" },
            level: { type: "string", multiple: true },
            fix: { type: "boolean", default: false },
            help: { type: "boolean", short: "h", default: false },
        },
    });
    if (values.help || values.game === undefined) {
        console.log(helpFromHeader(import.meta.filename));
        return values.help ? 0 : 2;
    }
    const game = fs.existsSync(path.join(values.game, "Game")) ? path.join(values.game, "Game") : values.game;
    const lights = path.join(import.meta.dirname, "../../data/lights");
    const index = JSON.parse(fs.readFileSync(path.join(lights, "index.json"), "utf8")) as Record<string, string>;
    let bad = 0;
    for (const [id, level] of Object.entries(index)) {
        if (values.level && !values.level.some((l) => l.toLowerCase() === level.toLowerCase())) continue;
        const scenePath = ["thug2-decomp-data/levels", "Data/levels"]
            .map((f) => path.join(game, f, level, `${level}.scn.xbx`))
            .find((f) => fs.existsSync(f));
        if (scenePath === undefined) {
            console.log(`${level}: no scene in ${game}`);
            continue;
        }
        const world = surfacesIn(readScene(fs.readFileSync(scenePath), scenePath));
        const file = path.join(lights, `${id}.json`);
        let text = fs.readFileSync(file, "utf8");
        const all = (JSON.parse(text) as { lights: Light[] }).lights;
        // (each surface's lights together: two lights may share one)
        const named = new Map<string, (Named & { nth: number })[]>();
        for (const light of all) {
            let nth = -1;
            for (const s of surfacesOf(light)) {
                if (s.triangles === undefined) continue;
                nth++;
                if (s.sector === undefined || s.triangles.length === 0) continue;
                const key = `${s.sector}:${s.material}`.toLowerCase();
                const list = named.get(key) ?? [];
                list.push({ light: light.id, nth, triangles: s.triangles });
                named.set(key, list);
            }
        }
        const told: string[] = [];
        let elsewhere = 0;
        const byHand = new Set(all.filter((l) => l.by === "hand").map((l) => l.id));
        const lost = new Set<string>();
        for (const [key, list] of named) {
            const surface = world.get(key);
            if (surface === undefined) {
                elsewhere += list.length;
                continue;
            }
            findTriangles(list, surface).forEach((f, i) => {
                const n = list[i];
                if (!n || f.lost === 0) return;
                if (f.lost > f.shared) lost.add(n.light);
                told.push(
                    `  ${n.light} ${key}: ${f.lost} of ${n.triangles.length} triangles not drawn, ${f.off} on none, ${f.shared} on another light's; ${f.triangles.length} found`,
                );
                if (values.fix && f.triangles.length > 0)
                    text = withTriangles(
                        text,
                        n.light,
                        n.nth,
                        f.triangles.map((ti) => centreOf(surface[ti] as Corners)),
                    );
            });
        }
        console.log(
            `${level}: ${all.length} lights, ${lost.size} name triangles the level doesn't draw, ${[...lost].filter((l) => byHand.has(l)).length} of them set by hand${elsewhere > 0 ? ` (${elsewhere} surfaces not in this scene)` : ""}`,
        );
        for (const line of told) console.log(line);
        bad += [...lost].filter((l) => byHand.has(l)).length;
        if (values.fix) fs.writeFileSync(file, text);
    }
    return bad > 0 && !values.fix ? 1 : 0;
}

if (isMain(import.meta.url)) runMain(main);
