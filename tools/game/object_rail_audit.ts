// NOT ORIGINAL - the rails that ride on moving objects: every model whose node array (models\<x>.qb, the object's
// "nodearray" component, read by its "railmanager") has RailNodes. A skater who grinds or lips on one of these rides the
// object (MovingSurfaceModule): the lip keeps the skater at a point stored against the object ridden
// (src/engine/objects/movable_contact.h, round CAMLIP) - this lists what that path serves.
//
//   node tools/game/object_rail_audit.ts <models folder>... [--list]
//
// A models folder holds the models' node arrays as qb-data (<model>.json beside <model>.qb.xbx): THUG2's own
// Data\models, a data overlay's models (thug2-decomp-data\models: the ported games' objects). Prints, per folder, the
// models with rails, their rail nodes and their rail segments (a rail node linked to another); --list names each model.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface ObjectRails {
    model: string; // the path below the folder, without .json
    nodes: number; // RailNodes
    segments: number; // RailNode -> linked RailNode
}

type Node = Record<string, unknown>;

// The rails of one qb-data document (null: not qb-data, or no node array with rails).
export function railsOf(document: unknown, model: string): ObjectRails | null {
    if (typeof document !== "object" || document === null) return null;
    const globals = (document as { globals?: unknown }).globals;
    if (typeof globals !== "object" || globals === null) return null;
    let nodes = 0;
    let segments = 0;
    for (const [name, value] of Object.entries(globals)) {
        if (!/_NodeArray$/i.test(name) || !Array.isArray(value)) continue;
        const array = value as Node[];
        const isRail = (n: Node | undefined): boolean =>
            typeof n === "object" && n !== null && String(n.Class ?? n.class ?? "").toLowerCase() === "railnode";
        for (const node of array) {
            if (!isRail(node)) continue;
            nodes++;
            const links = node.Links ?? node.links;
            if (Array.isArray(links)) {
                segments += links.filter((i) => typeof i === "number" && isRail(array[i])).length;
            }
        }
    }
    return nodes > 0 ? { model, nodes, segments } : null;
}

function* jsonFiles(folder: string): Generator<string> {
    for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
        const full = path.join(folder, entry.name);
        if (entry.isDirectory()) yield* jsonFiles(full);
        else if (entry.name.toLowerCase().endsWith(".json")) yield full;
    }
}

export function auditFolder(folder: string): ObjectRails[] {
    const found: ObjectRails[] = [];
    for (const file of jsonFiles(folder)) {
        let document: unknown;
        try {
            document = JSON.parse(fs.readFileSync(file, "utf8"));
        } catch {
            continue;
        }
        const model = path
            .relative(folder, file)
            .replace(/\.json$/i, "")
            .replaceAll("\\", "/");
        const rails = railsOf(document, model);
        if (rails) found.push(rails);
    }
    return found.sort((a, b) => a.model.localeCompare(b.model));
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        allowPositionals: true,
        options: { list: { type: "boolean", default: false } },
    });
    for (const folder of positionals) {
        const found = auditFolder(folder);
        const nodes = found.reduce((n, r) => n + r.nodes, 0);
        const segments = found.reduce((n, r) => n + r.segments, 0);
        process.stdout.write(
            `${folder}: ${found.length} models with rails, ${nodes} rail nodes, ${segments} segments\n`,
        );
        if (values.list) {
            for (const r of found) process.stdout.write(`    ${r.model}: ${r.nodes} nodes, ${r.segments} segments\n`);
        }
    }
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
