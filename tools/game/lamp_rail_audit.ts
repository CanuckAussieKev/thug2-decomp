// NOT ORIGINAL - lamps that are really rails: a light file's light (data/lights/<scene>.json) whose emitting surface
// lies along one of the level's grind rails (its linked RailNodes). A painted rail's bright texture was taken for a
// lamp four times in Training; this finds the class.
//
//   node tools/game/lamp_rail_audit.ts --game <game folder> [--level <name>]... [--all]
//
// The levels are the light files' (data/lights/index.json); their scenes and node arrays from the game folder: the
// overlay's (thug2-decomp-data/levels) first, then Data/levels. A line a light with half its emitting area or more
// within a rail's thickness of a rail: its id, that share, its length, its material and texture. A grindable tube is a
// lamp all the same: whoever reads the list looks at each. --all: exit 0 even with some (else 1).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { readScene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { areaOf, type Triangle, trianglesOf } from "./gltf_scene.ts";
import { readRails } from "./rail_collision_audit.ts";

export type V3 = [number, number, number];
export type Segment = [V3, V3];

const NEAR = 8; // (units: a rail's own thickness round the line its nodes make)
const NAMED_WITHIN = 2; // (a listed centre to its triangle's)
const SHARE = 0.5;

export function distanceTo([a, b]: Segment, p: V3): number {
    const d: V3 = [b[0] - a[0], b[1] - a[1], b[2] - a[2]];
    const e: V3 = [p[0] - a[0], p[1] - a[1], p[2] - a[2]];
    const length2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    const t = length2 > 0 ? Math.min(1, Math.max(0, (e[0] * d[0] + e[1] * d[1] + e[2] * d[2]) / length2)) : 0;
    return Math.hypot(e[0] - t * d[0], e[1] - t * d[1], e[2] - t * d[2]);
}

// The share of the triangles' area that lies along a rail (each judged by its centre and the middles of its sides).
export function shareOnRails(triangles: Triangle[], rails: Segment[]): number {
    let on = 0;
    let all = 0;
    for (const t of triangles) {
        const [a, b, c] = t.p as unknown as [V3, V3, V3];
        const at = (u: number, v: number, w: number): V3 =>
            [0, 1, 2].map((i) => u * a[i]! + v * b[i]! + w * c[i]!) as V3;
        const points = [at(1 / 3, 1 / 3, 1 / 3), at(0.5, 0.5, 0), at(0, 0.5, 0.5), at(0.5, 0, 0.5)];
        const area = areaOf(t);
        all += area;
        on += (area * points.filter((p) => rails.some((r) => distanceTo(r, p) < NEAR)).length) / points.length;
    }
    return all > 0 ? on / all : 0;
}

interface LightFile {
    lights: { id: string; surface?: { sector?: string; material?: string; texture?: string; triangles?: V3[] } }[];
}

const hex = (n: number): string => (n >>> 0).toString(16).padStart(8, "0");

function levelFile(game: string, level: string, name: string): string | undefined {
    return ["thug2-decomp-data/levels", "Data/levels"]
        .map((folder) => path.join(game, folder, level, name))
        .find((file) => fs.existsSync(file));
}

function auditLevel(level: string, scenePath: string, nodesPath: string, file: LightFile): number {
    const scene = readScene(fs.readFileSync(scenePath), scenePath);
    const sectors = new Map(scene.sectors.map((s) => [hex(s.checksum), s]));
    const nodes = readRails(nodesPath);
    const byIndex = new Map(nodes.map((n) => [n.index, n]));
    const rails = nodes.flatMap((n) =>
        n.links.flatMap((l): Segment[] => {
            const to = byIndex.get(l);
            return to ? [[n.pos as V3, to.pos as V3]] : [];
        }),
    );
    const found: string[] = [];
    for (const light of file.lights) {
        const { sector = "", material = "", texture = "", triangles } = light.surface ?? {};
        const whole = (sectors.get(sector)?.meshes ?? [])
            .filter((m) => hex(m.material) === material)
            .flatMap(trianglesOf);
        const lit = triangles
            ? whole.filter((t) => {
                  const c = [0, 1, 2].map((i) => (t.p[0]![i]! + t.p[1]![i]! + t.p[2]![i]!) / 3);
                  return triangles.some((l) => Math.hypot(l[0] - c[0]!, l[1] - c[1]!, l[2] - c[2]!) < NAMED_WITHIN);
              })
            : whole;
        const share = shareOnRails(lit, rails);
        if (share < SHARE) continue;
        const corners = lit.flatMap((t) => t.p);
        const span = [0, 1, 2].map((i) => {
            const v = corners.map((p) => p[i]!);
            return Math.max(...v) - Math.min(...v);
        });
        found.push(
            `  ${light.id}: ${(100 * share).toFixed(0)} % along a rail, ${Math.hypot(...span).toFixed(0)} units long, ` +
                `material ${material}, texture ${texture}`,
        );
    }
    console.log(
        `${level}: ${file.lights.length} lights, ${rails.length} rail segments, ${found.length} lights along a rail`,
    );
    for (const line of found) console.log(line);
    return found.length;
}

function main(): number {
    const { values } = parseArgs({
        options: {
            game: { type: "string" },
            level: { type: "string", multiple: true },
            all: { type: "boolean", default: false },
        },
    });
    if (!values.game) {
        console.error("usage: lamp_rail_audit.ts --game <game folder> [--level <name>]... [--all]");
        return 2;
    }
    const folder = path.join(import.meta.dirname, "../../data/lights");
    const index = JSON.parse(fs.readFileSync(path.join(folder, "index.json"), "utf8")) as Record<string, string>;
    let found = 0;
    for (const [id, level] of Object.entries(index)) {
        if (values.level && !values.level.some((l) => l.toLowerCase() === level.toLowerCase())) continue;
        const scene = levelFile(values.game, level, `${level}.scn.xbx`);
        const nodes = levelFile(values.game, level, `${level}.json`);
        if (!scene || !nodes) {
            console.log(`${level}: no ${scene ? "node array" : "scene"} in ${values.game}`);
            continue;
        }
        const file = JSON.parse(fs.readFileSync(path.join(folder, `${id}.json`), "utf8")) as LightFile;
        found += auditLevel(level, scene, nodes, file);
    }
    return found > 0 && !values.all ? 1 : 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(main);
}
