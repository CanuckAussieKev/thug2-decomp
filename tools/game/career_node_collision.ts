// NOT ORIGINAL - which ported careers' nodes get their model's collision. A model's own collision (its .col) is loaded
// only by the level's PreloadModels (src/game/skate/preload_cfuncs.cpp preload_node_model): every Vehicle and
// GameObject node with a model, unless NoCollision. A ported career adds its nodes to the level's node array later
// (PortedCareer_AddNodes, src/game/skate/ported_career.cpp); until round FLOATS they were not preloaded, so a career
// node whose model no level node used was made without collision (College's parade floats: the skater fell through).
//
//   node tools/game/career_node_collision.ts [<overlay folder>] [--json]
//
// <overlay folder>: a thug2-decomp-data folder (default C:\Games\THUG2-2\thug2-decomp-data). For every
// levels\<L>\<L>_career.json with a career node array, its level's node array (levels\<L>\<L>.json): the career's
// Vehicle / GameObject nodes with a model (not "none", no NoCollision), and of them the ones that collide - a Vehicle
// always (car_add_components: CollisionMode=Geometry unless NoCollision), a GameObject with a CollisionMode other than
// none (gameobj_add_components) - whose model has a .col in the overlay. "before": those whose model no level node
// preloaded (no collision before round FLOATS); "after": the same count with the career's nodes preloaded too (0).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

type Json = unknown;
type Node = Record<string, Json>;

// A key of a node, its case ignored (the game's keys are checksums).
function get(node: Node, key: string): Json {
    const wanted = key.toLowerCase();
    for (const [k, v] of Object.entries(node)) if (k.toLowerCase() === wanted) return v;
    return undefined;
}

// A name or string value as text (a name is written "Name" or {"$name": ...}, a string {"$string": ...}).
function text(value: Json): string | null {
    if (typeof value === "string") return value;
    if (value !== null && typeof value === "object") {
        for (const k of ["$string", "$name", "$tr"]) {
            const v = (value as Record<string, Json>)[k];
            if (typeof v === "string") return v;
        }
    }
    return null;
}

export interface ModelNode {
    name: string;
    cls: "vehicle" | "gameobject";
    model: string; // lower case, \ separated
    collides: boolean; // what the components ask: a Vehicle always, a GameObject with a CollisionMode not none
}

// PreloadModels' choice: a Vehicle / GameObject node with a model that isn't "none" (nocollision: no collision loaded).
export function modelNode(node: Node): ModelNode | null {
    const cls = text(get(node, "Class"))?.toLowerCase();
    if (cls !== "vehicle" && cls !== "gameobject") return null;
    const model = text(get(node, "model"));
    if (model === null || model.toLowerCase() === "none") return null;
    if (get(node, "NoCollision") !== undefined) return null;
    const mode = text(get(node, "CollisionMode"))?.toLowerCase();
    const collides = cls === "vehicle" || (mode !== undefined && mode !== "none");
    return {
        name: text(get(node, "Name")) ?? "?",
        cls,
        model: model.toLowerCase().replaceAll("/", "\\"),
        collides,
    };
}

// The model's collision file in an overlay: models\<model without its extension>.col.xbx.
export function colFile(overlay: string, model: string): string {
    const slash = model.lastIndexOf("\\");
    const dot = model.lastIndexOf(".");
    const base = dot > slash ? model.slice(0, dot) : model;
    return path.join(overlay, "models", ...base.split("\\")) + ".col.xbx";
}

export interface LevelCount {
    level: string;
    careerModelNodes: number; // career Vehicle / GameObject nodes with a model
    colliding: number; // of them, those whose components ask for collision and whose model has a .col
    before: string[]; // colliding ones whose model no level node preloaded: no collision before round FLOATS
    after: string[]; // the same with the career's nodes preloaded (none)
}

function nodeArray(file: string, suffix: string): Node[] | null {
    if (!fs.existsSync(file)) return null;
    const globals = (JSON.parse(fs.readFileSync(file, "utf8")) as { globals?: Record<string, Json> }).globals ?? {};
    for (const [k, v] of Object.entries(globals)) {
        if (k.toLowerCase().endsWith(suffix) && Array.isArray(v)) return v as Node[];
    }
    return null;
}

export function countLevel(
    level: string,
    levelNodes: readonly Node[],
    careerNodes: readonly Node[],
    hasCol: (model: string) => boolean,
): LevelCount {
    const preloaded = new Set<string>();
    for (const n of levelNodes) {
        const m = modelNode(n);
        if (m !== null) preloaded.add(m.model);
    }
    const afterPreloaded = new Set(preloaded);
    const models = careerNodes.map(modelNode).filter((m): m is ModelNode => m !== null);
    for (const m of models) afterPreloaded.add(m.model);
    const colliding = models.filter((m) => m.collides && hasCol(m.model));
    return {
        level,
        careerModelNodes: models.length,
        colliding: colliding.length,
        before: colliding.filter((m) => !preloaded.has(m.model)).map((m) => `${m.name} (${m.cls}, ${m.model})`),
        after: colliding.filter((m) => !afterPreloaded.has(m.model)).map((m) => `${m.name} (${m.cls}, ${m.model})`),
    };
}

export function countOverlay(overlay: string): LevelCount[] {
    const out: LevelCount[] = [];
    const levels = path.join(overlay, "levels");
    for (const level of fs.readdirSync(levels).sort()) {
        const career = nodeArray(path.join(levels, level, `${level}_career.json`), "_career_nodes");
        if (career === null) continue;
        const own = nodeArray(path.join(levels, level, `${level}.json`), "_nodearray") ?? [];
        out.push(countLevel(level, own, career, (m) => fs.existsSync(colFile(overlay, m))));
    }
    return out;
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        options: { json: { type: "boolean" } },
        allowPositionals: true,
    });
    const overlay = positionals[0] ?? "C:/Games/THUG2-2/thug2-decomp-data";
    const counts = countOverlay(overlay);
    if (values.json) {
        console.log(JSON.stringify(counts, null, 2));
        return 0;
    }
    let before = 0;
    let after = 0;
    for (const c of counts) {
        before += c.before.length;
        after += c.after.length;
        console.log(
            `${c.level}: ${c.careerModelNodes} career model nodes, ${c.colliding} colliding; without collision before ${c.before.length}, after ${c.after.length}`,
        );
        for (const b of c.before) console.log(`    ${b}`);
    }
    console.log(`all careers: without collision before ${before}, after ${after}`);
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
