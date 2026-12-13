// NOT ORIGINAL - which ported careers' goal objects are made without a model to draw. A ported career's GameObject nodes
// (levels\<L>\<L>_career.json, the converters' career node arrays) are its pick-ups and markers: counter goals'
// geo_prefix items (Alcatraz's keys, its escape tools), letters, cash, race arrows. A node whose model is "none" (or has
// none) is created, runs its trigger script, collects - and draws nothing (round GOALITEMS: THPS4 Alcatraz's "Find the
// Guard's Keys!" counted the keys with no key to be seen). A model path the ported folders don't hold is THUG2's own
// (Data\models), not checked here. Type Ghost nodes are THUG2's script controllers (model "none" by design): counted apart.
//
//   node tools/game/career_object_models.ts [<game folder>] [--json]
//
// <game folder>: a THUG2 game folder (default C:\Games\THUG2\Game) holding the ported games' folders
// (thug2-decomp-thps3, -thps4, ...) and the data overlay (thug2-decomp-data). Read only.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

type Json = unknown;
type Node = Record<string, Json>;

export interface LevelCount {
    game: string;
    level: string;
    objects: number; // GameObjects other than ghosts
    ghosts: number;
    withoutModel: string[]; // "<name> (<Type>)": model "none" or none at all
    fileMissing: string[]; // "<name>: <model>": a ported model path no folder holds
    byType: Record<string, { drawn: number; invisible: number }>;
}

function get(node: Node, key: string): Json {
    const wanted = key.toLowerCase();
    for (const [k, v] of Object.entries(node)) if (k.toLowerCase() === wanted) return v;
    return undefined;
}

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

// A model value is no model: absent, "none", or a translated string whose key is <file>.none (the converters' text
// table holds the string "none" once per level - au_sky.none).
export function isNoModel(value: Json): boolean {
    const t = text(value);
    if (t === null) return true;
    const last = t.split(".").at(-1)!.toLowerCase();
    return t.toLowerCase() === "none" || (typeof value === "object" && "$tr" in (value as object) && last === "none");
}

// The files a model path may be: <root>\<path>.xbx, case ignored (a bare name is <name>\<name>, the engine's
// make_model_file_name).
export function modelFileExists(model: string, roots: readonly string[]): boolean {
    let p = model.replaceAll("\\", "/");
    if (!p.includes("/")) p = `${p}/${p}.mdl`;
    if (!/\.mdl$/i.test(p)) p += ".mdl";
    for (const root of roots) {
        let dir = root;
        const parts = `${p}.xbx`.split("/");
        let ok = true;
        for (const part of parts) {
            if (!fs.existsSync(dir)) {
                ok = false;
                break;
            }
            const found = fs.readdirSync(dir).find((e) => e.toLowerCase() === part.toLowerCase());
            if (found === undefined) {
                ok = false;
                break;
            }
            dir = path.join(dir, found);
        }
        if (ok) return true;
    }
    return false;
}

// Every GameObject of a career node array (anywhere in the file's globals).
export function careerObjects(json: Json): Node[] {
    const out: Node[] = [];
    const walk = (v: Json): void => {
        if (Array.isArray(v)) v.forEach(walk);
        else if (v !== null && typeof v === "object") {
            const n = v as Node;
            if (text(get(n, "Class"))?.toLowerCase() === "gameobject") out.push(n);
            else Object.values(n).forEach(walk);
        }
    };
    walk(json);
    return out;
}

export function countLevel(game: string, level: string, json: Json, roots: readonly string[]): LevelCount {
    const c: LevelCount = { game, level, objects: 0, ghosts: 0, withoutModel: [], fileMissing: [], byType: {} };
    for (const n of careerObjects(json)) {
        const type = text(get(n, "Type")) ?? "(no Type)";
        if (type.toLowerCase() === "ghost") {
            c.ghosts++;
            continue;
        }
        c.objects++;
        const name = text(get(n, "Name")) ?? "?";
        const model = get(n, "model");
        c.byType[type] ??= { drawn: 0, invisible: 0 };
        const row = c.byType[type];
        if (isNoModel(model)) {
            c.withoutModel.push(`${name} (${type})`);
            row.invisible++;
            continue;
        }
        const m = text(model)!;
        // (a path under a ported game's folder - thps4\..., THPS3_Goals\... - is ours to check; others are THUG2's)
        const ported = roots.some((r) => modelFileExists(m, [r]));
        const ours = /^(thps\d|thug1|thaw|thp8|thpg)[\\/]|^THPS\d_/i.test(m);
        if (!ported && ours) {
            c.fileMissing.push(`${name}: ${m}`);
            row.invisible++;
        } else row.drawn++;
    }
    return c;
}

export function countGame(gameFolder: string): LevelCount[] {
    const out: LevelCount[] = [];
    const overlayModels = path.join(gameFolder, "thug2-decomp-data", "models");
    for (const g of fs.readdirSync(gameFolder).sort()) {
        if (!/^thug2-decomp-th/i.test(g)) continue;
        const levels = path.join(gameFolder, g, "levels");
        if (!fs.existsSync(levels)) continue;
        const roots = [path.join(gameFolder, g, "models"), overlayModels];
        for (const level of fs.readdirSync(levels).sort()) {
            const file = path.join(levels, level, `${level}_career.json`);
            if (!fs.existsSync(file)) continue;
            out.push(countLevel(g, level, JSON.parse(fs.readFileSync(file, "utf8")), roots));
        }
    }
    return out;
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        options: { json: { type: "boolean" } },
        allowPositionals: true,
    });
    const counts = countGame(positionals[0] ?? "C:/Games/THUG2/Game");
    if (values.json) {
        console.log(JSON.stringify(counts, null, 2));
        return 0;
    }
    let objects = 0;
    let invisible = 0;
    for (const c of counts) {
        objects += c.objects;
        invisible += c.withoutModel.length + c.fileMissing.length;
        const types = Object.entries(c.byType)
            .map(([t, r]) => `${t} ${r.drawn}/${r.drawn + r.invisible}`)
            .join(", ");
        console.log(
            `${c.game} ${c.level}: ${c.objects} goal objects, ${c.withoutModel.length} without a model, ${c.fileMissing.length} model file missing (${c.ghosts} ghosts)${types ? ` - drawn by Type: ${types}` : ""}`,
        );
        for (const m of c.withoutModel) console.log(`  no model:     ${m}`);
        for (const m of c.fileMissing) console.log(`  file missing: ${m}`);
    }
    console.log(`all careers (${counts.length} levels): ${objects} goal objects, ${invisible} drawing nothing`);
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
