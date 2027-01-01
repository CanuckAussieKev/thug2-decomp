// NOT ORIGINAL - lamps hidden with their glow: a light file hides the original's light cards (data/lights/<scene>.json,
// cards.hide), because the lit lamp under each makes its own glow. A hidden card none of the file's lights is under has
// switched its lamp off: the glow is gone and nothing took its place. This finds them from the level's own geometry.
//
//   node tools/game/lamp_card_audit.ts --game <game folder> [--level <name>]... [--all] [--list]
//
// Every hidden mesh is taken apart into its cards (the triangles joined at a corner). A card is one of:
//   lit         a light of the file has its surface in the card (its box, a fitting's depth round it)
//   drawn lamp  none has, and a surface of the card's own outline lies within a fitting's depth of it whose picture is
//               of lit lamps (half its drawn texels as bright as a lamp's): the lamp's face, drawn under its glow. A lamp
//               the file doesn't light - what this reports. Or a surface in the card's outline is drawn with the card's
//               own picture: the lamp under a larger sheet of its glow (Slam City Jam's EXIT signs). A candidate: bright marble or a painted panel with a
//               sheen passes too, so look at the surface before giving it a light
//   laid on     none has, and the card lies on a larger surface: light painted on a wall or a floor, or a halo on one
//   no fixture  neither: a glow with nothing drawn at it. No lamp, no light (docs/design/lights-data.md)
// The levels are the light files' (data/lights/index.json); their scenes from the game folder: the overlay's
// (thug2-decomp-data/levels) first, then Data/levels. --list: every card that isn't lit. Exit 1 with drawn lamps the
// file doesn't light, 0 with --all.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { readTex } from "thug2-level-converter-core/level_port/tex.ts";
import { readScene, type Scene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { textureRgba } from "../material_kinds/image.ts";
import { cross, type Triangle, trianglesOf } from "./gltf_scene.ts";

type V3 = [number, number, number];
export interface Box {
    lo: V3;
    hi: V3;
}

const SAME_CORNER = 0.1;
const FITTING_DEPTH = 20; // (units: half a metre - a lamp's face to its glow)
const LAID_ON = 20; // (units: a card's height over what it is laid on)
const PARALLEL = 0.95;
const SAME_OUTLINE = 0.1; // (of the card's size: how far the lamp's outline may be from the card's)
const LAMP_TEXEL = 191; // (of 255: lamp_fixtures.h kLeastLampTexel)
const DRAWN_ALPHA = 128;
const LAMP_PICTURE = 0.5; // (the share of its drawn texels that bright)
const NAMED_WITHIN = 2; // (units: a listed centre to its triangle's - light_file.h kLightTriangleMatch)

const axes = [0, 1, 2] as const;
const minus = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const dot = (a: V3, b: V3): number => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const centre = (t: Triangle): V3 => axes.map((k) => (t.p[0][k] + t.p[1][k] + t.p[2][k]) / 3) as V3;

function unitNormal(t: Triangle): V3 {
    const n = cross(minus(t.p[1], t.p[0]), minus(t.p[2], t.p[0]));
    const length = Math.hypot(...n) || 1;
    return [n[0] / length, n[1] / length, n[2] / length];
}

export function boxOf(triangles: readonly Triangle[]): Box {
    const corners = triangles.flatMap((t) => t.p);
    return {
        lo: axes.map((k) => corners.reduce((least, p) => Math.min(least, p[k]), Number.POSITIVE_INFINITY)) as V3,
        hi: axes.map((k) => corners.reduce((most, p) => Math.max(most, p[k]), Number.NEGATIVE_INFINITY)) as V3,
    };
}

const sizeOf = (box: Box): number => Math.hypot(...minus(box.hi, box.lo));

// The share of a picture's drawn texels that are as bright as a lit lamp's in every channel (RGBA, 8 bits each).
export function lampShare(rgba: Uint8Array): number {
    let drawn = 0;
    let bright = 0;
    for (let i = 0; i + 3 < rgba.length; i += 4) {
        if (rgba[i + 3]! < DRAWN_ALPHA) continue;
        drawn++;
        if (Math.min(rgba[i]!, rgba[i + 1]!, rgba[i + 2]!) >= LAMP_TEXEL) bright++;
    }
    return drawn > 0 ? bright / drawn : 0;
}

// How far a point is from a box (0 inside it).
export function pointToBox(p: V3, box: Box): number {
    return Math.hypot(...axes.map((k) => Math.max(box.lo[k] - p[k], 0, p[k] - box.hi[k])));
}

// The triangles of a mesh by what they are joined to at a corner: one group a card.
export function cardsOf(triangles: readonly Triangle[]): Triangle[][] {
    const key = (p: V3): string => p.map((v) => Math.round(v / SAME_CORNER)).join(",");
    const group = triangles.map((_, i) => i);
    const root = (i: number): number => {
        let at = i;
        while (group[at] !== at) at = group[at] as number;
        return at;
    };
    const first = new Map<string, number>();
    triangles.forEach((t, i) => {
        for (const p of t.p) {
            const met = first.get(key(p));
            if (met === undefined) first.set(key(p), i);
            else group[root(i)] = root(met);
        }
    });
    return [...Map.groupBy(triangles, (_, i) => root(i)).values()];
}

export interface Surface {
    name: string; // sector:material
    triangles: Triangle[];
    box: Box;
    lampShare: number; // (of its first picture: lampShare)
    picture?: number | undefined; // its first picture
}

export type Verdict = "lit" | "drawn lamp" | "laid on" | "no fixture";

// Whether `p` (in the triangle's plane or near it) lies over the triangle.
function over(p: V3, t: Triangle, n: V3): boolean {
    const side = (a: V3, b: V3): number => dot(cross(minus(b, a), minus(p, a)), n);
    const [a, b, c] = [side(t.p[0], t.p[1]), side(t.p[1], t.p[2]), side(t.p[2], t.p[0])];
    return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
}

// A card's verdict: `lights` - points of the file's emitting surfaces; `surfaces` - what the level draws but the cards.
export function verdictOf(
    card: readonly Triangle[],
    lights: readonly V3[],
    surfaces: readonly Surface[],
    picture?: number | undefined, // the card's own
): { verdict: Verdict; on?: string } {
    const box = boxOf(card);
    const size = sizeOf(box);
    if (lights.some((p) => pointToBox(p, box) <= FITTING_DEPTH)) return { verdict: "lit" };
    const normal = unitNormal(card[0] as Triangle);
    const middle = centre(card[0] as Triangle);
    let on: string | undefined;
    for (const surface of surfaces) {
        const near = axes.every(
            (k) => surface.box.lo[k] <= box.hi[k] + FITTING_DEPTH && surface.box.hi[k] >= box.lo[k] - FITTING_DEPTH,
        );
        if (!near) continue;
        for (const part of surface.lampShare >= LAMP_PICTURE ? cardsOf(surface.triangles) : []) {
            const outline = boxOf(part);
            const same = axes.every((k) => {
                const within = SAME_OUTLINE * size + FITTING_DEPTH * Math.abs(normal[k]);
                return Math.abs(outline.lo[k] - box.lo[k]) <= within && Math.abs(outline.hi[k] - box.hi[k]) <= within;
            });
            const facing = part.every((t) => Math.abs(dot(unitNormal(t), normal)) >= PARALLEL);
            if (same && facing) return { verdict: "drawn lamp", on: surface.name };
        }
        const inside = (part: readonly Triangle[]): boolean =>
            part.every((t) => t.p.every((p) => pointToBox(p, box) <= FITTING_DEPTH));
        if (picture && surface.picture === picture && cardsOf(surface.triangles).some(inside))
            return { verdict: "drawn lamp", on: surface.name };
        if (on !== undefined) continue;
        for (const t of surface.triangles) {
            const n = unitNormal(t);
            if (Math.abs(dot(n, normal)) < PARALLEL || Math.abs(dot(minus(middle, t.p[0]), n)) > LAID_ON) continue;
            if (over(middle, t, n)) {
                on = surface.name;
                break;
            }
        }
    }
    return on === undefined ? { verdict: "no fixture" } : { verdict: "laid on", on };
}

interface LightSurface {
    sector?: string;
    fixture?: string;
    material?: string;
    triangles?: V3[];
}

export interface LightFile {
    lights: { id: string; off?: boolean; surface?: LightSurface; surfaces?: LightSurface[] }[];
    fixtures?: { id: string; at: V3 }[];
    cards?: { hide?: string[]; show?: string[] };
}

const hex = (n: number): string => (n >>> 0).toString(16).padStart(8, "0");

export interface Card {
    key: string; // sector:material
    verdict: Verdict;
    on?: string;
    box: Box;
}

// `picture`: a texture's texels (null: none).
export function hiddenCards(scene: Scene, file: LightFile, picture: (texture: number) => Uint8Array | null): Card[] {
    const hide = new Set(file.cards?.hide ?? []);
    const show = new Set(file.cards?.show ?? []);
    const first = new Map(scene.materials.map((m) => [m.checksum, m.passes[0]?.texture ?? 0]));
    const shares = new Map<number, number>();
    const shareOf = (texture: number): number => {
        const known = shares.get(texture);
        if (known !== undefined) return known;
        const texels = picture(texture);
        const share = texels ? lampShare(texels) : 0;
        shares.set(texture, share);
        return share;
    };
    const all: Surface[] = [];
    const hidden: Surface[] = [];
    for (const sector of scene.sectors)
        for (const mesh of sector.meshes) {
            const triangles = trianglesOf(mesh);
            if (triangles.length === 0) continue;
            const material = hex(mesh.material);
            const name = `${hex(sector.checksum)}:${material}`;
            const shown = show.has(name) || show.has(material);
            const surface = {
                name,
                triangles,
                box: boxOf(triangles),
                lampShare: shareOf(first.get(mesh.material) ?? 0),
                picture: first.get(mesh.material),
            };
            (!shown && (hide.has(name) || hide.has(material)) ? hidden : all).push(surface);
        }
    const bySurface = Map.groupBy([...all, ...hidden], (s) => s.name);
    const lights: V3[] = [];
    for (const light of file.lights) {
        if (light.off) continue;
        for (const on of light.surfaces ?? (light.surface ? [light.surface] : [])) {
            if (on.fixture !== undefined) {
                const placed = file.fixtures?.find((f) => f.id === on.fixture);
                if (placed) lights.push(placed.at);
                continue;
            }
            const centres = (bySurface.get(`${on.sector}:${on.material}`) ?? []).flatMap((s) =>
                s.triangles.map(centre),
            );
            const named = on.triangles;
            lights.push(
                ...(named && on.sector
                    ? centres.filter((c) => named.some((p) => Math.hypot(...minus(p, c)) <= NAMED_WITHIN))
                    : (named ?? centres)),
            );
        }
    }
    return hidden.flatMap((surface) =>
        cardsOf(surface.triangles).map((card) => ({
            key: surface.name,
            box: boxOf(card),
            ...verdictOf(card, lights, all, surface.picture),
        })),
    );
}

const VERDICTS: Verdict[] = ["lit", "drawn lamp", "laid on", "no fixture"];

function sceneFile(game: string, level: string): string | undefined {
    return ["thug2-decomp-data/levels", "Data/levels"]
        .map((folder) => path.join(game, folder, level, `${level}.scn.xbx`))
        .find((file) => fs.existsSync(file));
}

function main(): number {
    const { values } = parseArgs({
        options: {
            game: { type: "string" },
            level: { type: "string", multiple: true },
            all: { type: "boolean", default: false },
            list: { type: "boolean", default: false },
        },
    });
    if (!values.game) {
        console.error("usage: lamp_card_audit.ts --game <game folder> [--level <name>]... [--all] [--list]");
        return 2;
    }
    const folder = path.join(import.meta.dirname, "../../data/lights");
    const index = JSON.parse(fs.readFileSync(path.join(folder, "index.json"), "utf8")) as Record<string, string>;
    let unlit = 0;
    for (const [id, level] of Object.entries(index)) {
        if (values.level && !values.level.some((l) => l.toLowerCase() === level.toLowerCase())) continue;
        const file = sceneFile(values.game, level);
        if (!file) {
            console.log(`${level}: no scene in ${values.game}`);
            continue;
        }
        const lights = JSON.parse(fs.readFileSync(path.join(folder, `${id}.json`), "utf8")) as LightFile;
        const pictures = new Map(
            readTex(fs.readFileSync(file.replace(/\.scn\.xbx$/, ".tex.xbx"))).textures.map((t) => [t.checksum, t]),
        );
        const cards = hiddenCards(readScene(fs.readFileSync(file), file), lights, (texture) => {
            const found = pictures.get(texture);
            return (found && textureRgba(found)?.data) ?? null;
        });
        const count = (verdict: Verdict): number => cards.filter((c) => c.verdict === verdict).length;
        unlit += count("drawn lamp");
        console.log(`${level}: ${cards.length} cards hidden - ${VERDICTS.map((v) => `${count(v)} ${v}`).join(", ")}`);
        for (const card of cards) {
            if (card.verdict === "lit" || (!values.list && card.verdict !== "drawn lamp")) continue;
            const at = axes.map((k) => ((card.box.lo[k] + card.box.hi[k]) / 2).toFixed(0)).join(" ");
            const size = axes.map((k) => (card.box.hi[k] - card.box.lo[k]).toFixed(0)).join(" x ");
            console.log(`  ${card.verdict}: ${card.key} at ${at}, ${size}${card.on ? ` - on ${card.on}` : ""}`);
        }
    }
    return unlit > 0 && !values.all ? 1 : 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(main);
}
