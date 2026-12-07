// NOT ORIGINAL - level parity for online play: every level our game and THUGPRO's both have, compared item by item for
// what a network game refers to inside a level (restart slots, crown / CTF nodes, NetEnabled triggers, graffiti
// objects, absent nodes, server options, position scale, collision). Read only: the main install and THUGPRO's
// install are never written, nothing is converted or run. See level_parity_compare.ts for what each item is and the
// code that makes it travel.
//
//   node tools/compat/level_parity.ts [--level load_no,load_nj] [--list] [--summary] [--full] [--json out.json]
//        [--ours <game folder>] [--thugpro <THUG Pro folder>] [--thugpro-base <game folder THUGPRO runs on>]
//
// Prints, per level: plays the same / desyncs / can't play together, and per item match / benign (why it does not
// matter online) / DESYNC or CANT-PLAY (what the players see). Defaults: C:/Games/THUG2/Game,
// %LOCALAPPDATA%/THUG Pro, C:/Games/THUGPRO/Game.

import * as fs from "node:fs";
import { isMain, parseCli, print } from "thug2-level-converter-core/lib/cli.ts";
import { type Check, compareLevel, reportLevel, verdictOf } from "./level_parity_compare.ts";
import {
    defaultRoots,
    loadOurs,
    loadThugpro,
    readOursCatalogue,
    readThugproCatalogue,
    sharedLevels,
} from "./level_parity_load.ts";

const USAGE =
    "usage: level_parity.ts [--level load_a,load_b] [--list] [--summary] [--full] [--json file] [--ours dir] [--thugpro dir] [--thugpro-base dir]";

export function main(argv: string[] = process.argv.slice(2)): void {
    const { values } = parseCli(USAGE, {
        args: argv,
        options: {
            level: { type: "string" },
            list: { type: "boolean" },
            summary: { type: "boolean" },
            full: { type: "boolean" },
            json: { type: "string" },
            ours: { type: "string" },
            thugpro: { type: "string" },
            "thugpro-base": { type: "string" },
        },
    });
    const roots = defaultRoots();
    if (values.ours) roots.ours = values.ours;
    if (values.thugpro) roots.thugpro = values.thugpro;
    if (values["thugpro-base"]) roots.thugproBase = values["thugpro-base"];
    const ours = readOursCatalogue(roots.ours);
    const theirs = readThugproCatalogue(roots);
    let keys = sharedLevels(ours.defs, theirs.defs);
    if (values.list) {
        print(keys.join("\n"));
        return;
    }
    if (values.level) {
        const want = values.level.toLowerCase().split(",");
        keys = keys.filter((k) => want.includes(k) || want.includes(k.replace(/^load_/, "")));
    }
    const results: Record<string, { verdict: string; checks: Check[] }> = {};
    for (const key of keys) {
        const o = loadOurs(roots.ours, ours, key);
        const t = loadThugpro(theirs, key);
        if (!o || !t) continue;
        const checks = compareLevel(o, t);
        results[key] = { verdict: verdictOf(checks), checks };
        if (values.summary) {
            const bad = checks.filter((c) => c.status === "desync" || c.status === "cant-play");
            print(
                `${key.padEnd(24)} ${verdictOf(checks).padEnd(20)} ${bad.map((c) => c.item.split(" (")[0]).join("; ")}`,
            );
        } else print(`${reportLevel(key, checks, values.full ?? false)}\n`);
    }
    if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(results, null, 1)}\n`);
}

if (isMain(import.meta.url)) main();
