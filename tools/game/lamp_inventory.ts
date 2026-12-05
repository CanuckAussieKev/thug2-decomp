// NOT ORIGINAL - the lamp inventory's table (round LAMPS): which of a level's 3D objects are lamps, as the game's
// [debug] lamp_inventory=1 lists them (src/render_pc/draft/lamp_inventory.h - the rule and the evidence) in
// thug2-decomp-lamps\<scene>.json beside the exe once a level with relit data is up.
//
//   node tools/game/lamp_inventory.ts <file.json>... [--out <folder>] [--level <name>]
//   node tools/game/lamp_inventory.ts --game <folder> [--out <folder>]   every inventory the game folder holds
//
// For each inventory: a Markdown page (<out>/lamps-<level or scene>.md; printed when --out is not given) and a TSV of
// every lamp (<out>/lamps-<level or scene>.tsv): the counts by class, confidence and fixture; the lamps (a surface and a
// light) with their surface (emitting - the bake confirmed it - or the candidate triangles it was found from), its
// measured shape, size and area, the objects it is on (sector, material, texture, light card), the light node, colour,
// colour temperature, flux, confidence and flags; the glows with no light; the lights with no fixture (with the
// nearest surface); the dark lights; the light nodes the data doesn't list.
//
// Making the files: a workspace (game_lock.ps1, deploy_build.ps1 -NoEditorTools), [debug] lamp_inventory=1 in its ini,
// run_game.ps1 -Level <level> -WaitReady (the log's "lamp inventory:" line says where it wrote).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export type Vec3 = [number, number, number];

export interface SurfaceObject {
    sector: string;
    object: boolean;
    material: string;
    texture: string;
    blend: number;
    card: boolean;
    triangles: number;
}

export interface LightNode {
    name: string;
    position?: Vec3;
    colour?: Vec3;
    radius?: number;
    brightness?: number;
}

export interface Lamp {
    index: number;
    category: "lamp" | "glow, no light" | "light, no fixture" | "dark light";
    confidence: number;
    kind: string;
    source: string;
    fixture: string;
    shape: string;
    half_length: number;
    core: number;
    reach: number;
    light_position: Vec3;
    colour: Vec3;
    kelvin: number;
    lumens: number;
    candela: number;
    luminous_area_m2: number;
    luminance: number;
    solved: boolean;
    switch_sky: number;
    node: LightNode | null;
    surface: "emitting" | "candidate" | "none";
    surface_triangles: number;
    surface_area_m2: number;
    surface_centre: Vec3;
    surface_extent: Vec3;
    surface_shape: string;
    offset: number;
    away: boolean;
    objects: SurfaceObject[];
    nearest: { lamp: number; distance: number } | null;
    flags: string[];
}

export interface Inventory {
    scene: string;
    scene_name: string;
    lamps_in_data: number;
    lent: number;
    orphan_candidate_triangles: number;
    counts: { lamp: number; glow_only: number; light_only: number; dark_light: number };
    lamps: Lamp[];
    unlisted_nodes: LightNode[];
}

export function readInventory(text: string): Inventory {
    return JSON.parse(text) as Inventory;
}

export const HIGH = 2.5;
export const MEDIUM = 1.5;

export function confidenceName(c: number): "high" | "medium" | "low" {
    return c >= HIGH ? "high" : c >= MEDIUM ? "medium" : "low";
}

const v = (p: Vec3 | undefined, digits = 0): string => (p ? p.map((x) => x.toFixed(digits)).join(", ") : "-");

// What the lamp's surface is on, shortest first: "sector / material / texture [card]" per object, a count after
// the first three.
export function objectsText(objects: readonly SurfaceObject[]): string {
    const parts = objects.map((o) => {
        const where = o.object ? "object" : o.sector || "?";
        return `${where} / ${o.material || "?"} / ${o.texture || "-"}${o.card ? " [card]" : ""} (${o.triangles})`;
    });
    return parts.length <= 3 ? parts.join("; ") : `${parts.slice(0, 3).join("; ")}; +${parts.length - 3} more`;
}

export function surfaceText(l: Lamp): string {
    if (l.surface === "none") return "none";
    const [a, b, c] = l.surface_extent;
    return `${l.surface} ${l.surface_triangles} tris, ${l.surface_shape} ${a.toFixed(0)} x ${b.toFixed(0)} x ${c.toFixed(0)}, ${l.surface_area_m2.toFixed(3)} m2`;
}

export function colourText(l: Lamp): string {
    const k = l.kelvin > 0 ? `${l.kelvin.toFixed(0)} K` : "no CCT";
    return `${l.colour.map((x) => x.toFixed(2)).join(" ")} (${k})`;
}

const cell = (s: string): string => s.replaceAll("|", "/").replaceAll("\n", " ");

function mdTable(head: string[], rows: string[][]): string[] {
    return [
        `| ${head.join(" | ")} |`,
        `|${head.map(() => "---").join("|")}|`,
        ...rows.map((r) => `| ${r.map(cell).join(" | ")} |`),
    ];
}

export function countBy<T>(items: readonly T[], key: (t: T) => string): [string, number][] {
    const m = new Map<string, number>();
    for (const t of items) m.set(key(t), (m.get(key(t)) ?? 0) + 1);
    return [...m.entries()].sort((a, b) => b[1] - a[1]);
}

export function lampRows(lamps: readonly Lamp[]): string[][] {
    return lamps.map((l) => [
        String(l.index),
        `${confidenceName(l.confidence)} ${l.confidence.toFixed(1)}`,
        l.fixture,
        l.kind,
        l.source,
        surfaceText(l),
        v(l.light_position),
        l.surface === "none" ? "-" : l.offset.toFixed(0),
        l.node ? `${l.node.name}${l.node.radius !== undefined ? ` r${l.node.radius} b${l.node.brightness}` : ""}` : "-",
        colourText(l),
        l.lumens.toFixed(0),
        objectsText(l.objects),
        l.flags.join("; "),
    ]);
}

const LAMP_HEAD = [
    "#",
    "confidence",
    "fixture",
    "found as",
    "light from",
    "emitting surface",
    "light at",
    "offset",
    "light node",
    "colour",
    "lm",
    "objects (sector / material / texture)",
    "flags",
];

export function markdown(inv: Inventory, level: string): string[] {
    const lamps = inv.lamps.filter((l) => l.category === "lamp");
    const glows = inv.lamps.filter((l) => l.category === "glow, no light");
    const lights = inv.lamps.filter((l) => l.category === "light, no fixture");
    const dark = inv.lamps.filter((l) => l.category === "dark light");
    const shining = [...lamps, ...lights];
    const out: string[] = [
        `# Lamp inventory - ${level} (scene ${inv.scene})`,
        "",
        `${inv.lamps_in_data} lamps in the level's relit data: ${inv.counts.lamp} lamps (surface + light), ${inv.counts.glow_only} glows with no light, ${inv.counts.light_only} lights with no fixture, ${inv.counts.dark_light} dark lights; ${inv.unlisted_nodes.length} light nodes not listed; ${inv.orphan_candidate_triangles} candidate triangles of no lamp${inv.lent ? `; ${inv.lent} meshes lent to a trace (their surfaces missing)` : ""}.`,
        "",
        `Confidence (lamps and lights): ${countBy(shining, (l) => confidenceName(l.confidence))
            .map(([k, n]) => `${k} ${n}`)
            .join(", ")}. Lights away from their surface: ${inv.lamps.filter((l) => l.away).length}.`,
        "",
        `Fixtures (lamps and lights): ${countBy(shining, (l) => l.fixture)
            .map(([k, n]) => `${k} ${n}`)
            .join(", ")}.`,
        "",
        `Found as (lamps): ${countBy(lamps, (l) => `${l.kind}${l.node ? " + node" : ""}, ${l.surface}`)
            .map(([k, n]) => `${k} ${n}`)
            .join("; ")}.`,
        "",
        "## Lamps (an emitting surface and a light)",
        "",
        ...mdTable(LAMP_HEAD, lampRows([...lamps].sort((a, b) => b.confidence - a.confidence || a.index - b.index))),
        "",
        "## Lights with no fixture",
        "",
        ...mdTable(
            ["#", "light from", "fixture", "light at", "light node", "colour", "lm", "nearest surface"],
            lights.map((l) => [
                String(l.index),
                l.source,
                l.fixture,
                v(l.light_position),
                l.node
                    ? `${l.node.name}${l.node.radius !== undefined ? ` r${l.node.radius} b${l.node.brightness}` : ""}`
                    : "-",
                colourText(l),
                l.lumens.toFixed(0),
                l.nearest ? `#${l.nearest.lamp} at ${l.nearest.distance.toFixed(0)}` : "-",
            ]),
        ),
        "",
        "## Glows with no light (a surface the rule gives no light)",
        "",
        ...mdTable(
            ["#", "found as", "verdict", "fixture", "surface", "at", "objects", "flags"],
            glows.map((l) => [
                String(l.index),
                l.kind,
                l.source,
                l.fixture,
                surfaceText(l),
                v(l.surface_centre),
                objectsText(l.objects),
                l.flags.join("; "),
            ]),
        ),
        "",
        "## Dark lights (never on, no surface)",
        "",
        ...mdTable(
            ["#", "light node", "at", "nearest surface"],
            dark.map((l) => [
                String(l.index),
                l.node?.name ?? "-",
                v(l.light_position),
                l.nearest ? `#${l.nearest.lamp} at ${l.nearest.distance.toFixed(0)}` : "-",
            ]),
        ),
        "",
        "## Light nodes the data doesn't list",
        "",
        ...mdTable(
            ["node", "at", "colour", "radius", "brightness"],
            inv.unlisted_nodes.map((n) => [
                n.name,
                v(n.position),
                v(n.colour, 2),
                String(n.radius ?? "-"),
                String(n.brightness ?? "-"),
            ]),
        ),
        "",
    ];
    return out;
}

export function tsv(inv: Inventory): string[] {
    const head = [
        "index",
        "category",
        "confidence",
        "kind",
        "source",
        "fixture",
        "shape",
        "light_x",
        "light_y",
        "light_z",
        "surface",
        "surface_triangles",
        "surface_shape",
        "extent",
        "area_m2",
        "centre",
        "offset",
        "away",
        "node",
        "colour",
        "kelvin",
        "lumens",
        "objects",
        "flags",
    ];
    return [
        head.join("\t"),
        ...inv.lamps.map((l) =>
            [
                l.index,
                l.category,
                l.confidence,
                l.kind,
                l.source,
                l.fixture,
                l.shape,
                ...l.light_position,
                l.surface,
                l.surface_triangles,
                l.surface_shape,
                v(l.surface_extent),
                l.surface_area_m2,
                v(l.surface_centre),
                l.offset,
                l.away,
                l.node?.name ?? "",
                v(l.colour, 3),
                l.kelvin,
                l.lumens,
                objectsText(l.objects),
                l.flags.join("; "),
            ]
                .map(String)
                .join("\t"),
        ),
    ];
}

// The inventories a game folder holds (its Game folder's when it has one).
export function inventoriesIn(game: string): string[] {
    const root = fs.existsSync(path.join(game, "Game")) ? path.join(game, "Game") : game;
    const folder = path.join(root, "thug2-decomp-lamps");
    if (!fs.existsSync(folder)) return [];
    return fs
        .readdirSync(folder)
        .filter((f) => f.toLowerCase().endsWith(".json"))
        .map((f) => path.join(folder, f));
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        allowPositionals: true,
        options: { out: { type: "string" }, game: { type: "string" }, level: { type: "string" } },
    });
    const files = [...positionals, ...(values.game ? inventoriesIn(values.game) : [])];
    if (files.length === 0) {
        console.error("usage: lamp_inventory.ts <file.json>... | --game <folder> [--out <folder>] [--level <name>]");
        return 2;
    }
    for (const file of files) {
        const inv = readInventory(fs.readFileSync(file, "utf-8"));
        const level = values.level ?? (inv.scene_name || inv.scene);
        const page = markdown(inv, level);
        if (values.out) {
            fs.mkdirSync(values.out, { recursive: true });
            const base = path.join(values.out, `lamps-${level}`);
            fs.writeFileSync(`${base}.md`, page.join("\n"), "utf-8");
            fs.writeFileSync(`${base}.tsv`, `${tsv(inv).join("\n")}\n`, "utf-8");
            console.log(`${file}: ${page[2]} -> ${base}.md, ${base}.tsv`);
        } else {
            console.log(page.join("\n"));
        }
    }
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
