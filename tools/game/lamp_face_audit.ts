// NOT ORIGINAL - lamps lit over only part of their face: a light file's light lists the triangles that emit
// (data/lights/<scene>.json, surface.triangles by their centres). This grows each list over the coplanar triangles joined
// to it by an edge, of the same sector and material, and reports the lights whose list leaves some of that out.
//
//   node tools/game/lamp_face_audit.ts --game <game folder> [--level <name>]... [--all]
//
// The levels are the light files' (data/lights/index.json); their scenes from the game folder: the overlay's
// (thug2-decomp-data/levels) first, then Data/levels. A line a light with a partial face: its id, triangles listed / in
// the face, the share of the area lit, the face's area. --all: exit 0 even with partial faces (else 1).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { readScene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { areaOf, cross, type Triangle, trianglesOf } from "./gltf_scene.ts";

type V3 = [number, number, number];

const SQUARE_METRES = 0.00064516; // (a square inch)
const NAMED_WITHIN = 2; // (units: a listed centre to its triangle's)
const SAME_CORNER = 0.1;
const COPLANAR = 0.99;
const LEAST_AREA = 1e-3;
const WHOLE = 1.05; // (a face up to 5 % larger than the list: whole)

const minus = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const apart = (a: V3, b: V3): number => Math.hypot(...minus(a, b));

function unitNormal(t: Triangle): V3 {
    const n = cross(minus(t.p[1], t.p[0]), minus(t.p[2], t.p[0]));
    const length = Math.hypot(...n) || 1;
    return [n[0] / length, n[1] / length, n[2] / length];
}

function centre(t: Triangle): V3 {
    const [a, b, c] = t.p;
    return [(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3, (a[2] + b[2] + c[2]) / 3];
}

export interface Face {
    listed: number; // (the list's triangles found in the mesh)
    whole: number; // (the face's)
    litArea: number;
    wholeArea: number;
}

// The face the triangles at `centres` belong to, among `triangles` (one sector's and material's).
export function faceOf(triangles: Triangle[], centres: V3[]): Face {
    const normals = triangles.map(unitNormal);
    const at = triangles.map(centre);
    const lit = triangles.flatMap((_, i) => (centres.some((c) => apart(c, at[i] as V3) <= NAMED_WITHIN) ? [i] : []));
    const face = new Set(lit);
    const queue = [...lit];
    for (let i = queue.pop(); i !== undefined; i = queue.pop()) {
        const from = triangles[i] as Triangle;
        const n = normals[i] as V3;
        triangles.forEach((t, j) => {
            if (face.has(j) || areaOf(t) < LEAST_AREA) return;
            const m = normals[j] as V3;
            if (n[0] * m[0] + n[1] * m[1] + n[2] * m[2] <= COPLANAR) return;
            if (from.p.filter((p) => t.p.some((q) => apart(p, q) < SAME_CORNER)).length < 2) return;
            face.add(j);
            queue.push(j);
        });
    }
    const area = (of: Iterable<number>): number =>
        [...of].reduce((sum, i) => sum + areaOf(triangles[i] as Triangle), 0);
    return { listed: lit.length, whole: face.size, litArea: area(lit), wholeArea: area(face) };
}

export const isPartial = (face: Face): boolean => face.wholeArea > face.litArea * WHOLE;

interface LightFile {
    lights: { id: string; surface?: { sector?: string; material?: string; triangles?: V3[] } }[];
}

const hex = (n: number): string => (n >>> 0).toString(16).padStart(8, "0");

function sceneFile(game: string, level: string): string | undefined {
    return ["thug2-decomp-data/levels", "Data/levels"]
        .map((folder) => path.join(game, folder, level, `${level}.scn.xbx`))
        .find((file) => fs.existsSync(file));
}

function auditLevel(level: string, scenePath: string, file: LightFile): number {
    const scene = readScene(fs.readFileSync(scenePath), scenePath);
    const sectors = new Map(scene.sectors.map((s) => [hex(s.checksum), s]));
    let listed = 0;
    let missing = 0;
    const partial: string[] = [];
    for (const light of file.lights) {
        const { sector = "", material = "", triangles } = light.surface ?? {};
        if (!triangles) continue;
        listed++;
        const meshes = (sectors.get(sector)?.meshes ?? []).filter((m) => hex(m.material) === material);
        const face = faceOf(meshes.flatMap(trianglesOf), triangles);
        if (face.listed === 0) missing++;
        else if (isPartial(face)) {
            const share = ((100 * face.litArea) / face.wholeArea).toFixed(0);
            const size = (face.wholeArea * SQUARE_METRES).toFixed(2);
            partial.push(`  ${light.id}: ${face.listed} of ${face.whole} triangles, ${share} % of ${size} m2`);
        }
    }
    console.log(
        `${level}: ${file.lights.length} lights, ${listed} with a triangle list, ${partial.length} lit over part of their face` +
            (missing > 0 ? `, ${missing} whose triangles aren't in the scene (another model's)` : ""),
    );
    for (const line of partial) console.log(line);
    return partial.length;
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
        console.error("usage: lamp_face_audit.ts --game <game folder> [--level <name>]... [--all]");
        return 2;
    }
    const folder = path.join(import.meta.dirname, "../../data/lights");
    const index = JSON.parse(fs.readFileSync(path.join(folder, "index.json"), "utf8")) as Record<string, string>;
    let partial = 0;
    for (const [id, level] of Object.entries(index)) {
        if (values.level && !values.level.some((l) => l.toLowerCase() === level.toLowerCase())) continue;
        const scene = sceneFile(values.game, level);
        if (!scene) {
            console.log(`${level}: no scene in ${values.game}`);
            continue;
        }
        partial += auditLevel(
            level,
            scene,
            JSON.parse(fs.readFileSync(path.join(folder, `${id}.json`), "utf8")) as LightFile,
        );
    }
    return partial > 0 && !values.all ? 1 : 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(main);
}
