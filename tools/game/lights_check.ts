// NOT ORIGINAL - whether a game folder has the levels' light files (data/lights, tools/game/lights_draft.ts install):
// a level that has one and starts without it is lit by the sun, the moon and the sky alone - no lamp of its own, the
// exposure at its limit indoors - and nothing measured or looked at there is the game's picture. run_game.ps1 asks
// before it starts a game and reads the log after the run.
//
//   node tools/game/lights_check.ts before --game <folder> [--level <name>] [--from data/lights]
//     exit 1, naming them, when a light file of --from isn't in <folder>\thug2-decomp-lights\ (with --level only that
//     level's - its name as --from's index.json has it; a level without a file there is never refused).
//   node tools/game/lights_check.ts after --log <thug2-decomp.log> [--from data/lights]
//     exit 1 when the log says "no light file" for a level --from has a file for.
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { gameRoot, type Index, readIndex } from "./lights_draft.ts";

// The scenes (light files' names without .json) of `from`, with their levels' names where its index gives them.
export function scenesOf(from: string): Index {
    const index = readIndex(from);
    const names = fs.existsSync(from) ? fs.readdirSync(from).filter((f) => /^[0-9a-f]{8}\.json$/.test(f)) : [];
    return Object.fromEntries(names.sort().map((f) => [f.slice(0, 8), index[f.slice(0, 8)] ?? ""]));
}

// The scenes of `from` whose file the game folder lacks; with `level`, only that level's scene.
export function missingLightFiles(from: string, game: string, level = ""): string[] {
    const there = path.join(gameRoot(game), "thug2-decomp-lights");
    return Object.entries(scenesOf(from))
        .filter(([, name]) => level === "" || name.toLowerCase() === level.toLowerCase())
        .filter(([scene]) => !fs.existsSync(path.join(there, `${scene}.json`)))
        .map(([scene, name]) => (name ? `${scene} (${name})` : scene));
}

// The scenes of `from` a log says started without their light file.
export function unlitLevels(log: string, from: string): string[] {
    const scenes = scenesOf(from);
    const unlit = new Set<string>();
    for (const m of log.matchAll(/lights: level ([0-9a-f]{8}) - no light file/g)) {
        const scene = m[1]!;
        if (scene in scenes) unlit.add(scenes[scene] ? `${scene} (${scenes[scene]})` : scene);
    }
    return [...unlit].sort();
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        allowPositionals: true,
        options: {
            game: { type: "string" },
            level: { type: "string" },
            from: { type: "string" },
            log: { type: "string" },
        },
    });
    const from = values.from ?? path.resolve(import.meta.dirname, "..", "..", "data", "lights");
    if (positionals[0] === "before" && values.game) {
        const missing = missingLightFiles(from, values.game, values.level ?? "");
        if (missing.length === 0) return 0;
        console.log(
            `NO LIGHT FILE in ${values.game} for ${missing.join(", ")}: the level would be lit by the sun and the sky alone ` +
                "(install: node tools/game/lights_draft.ts install --game <folder>, under the lock)",
        );
        return 1;
    }
    if (positionals[0] === "after" && values.log) {
        const unlit = fs.existsSync(values.log) ? unlitLevels(fs.readFileSync(values.log, "utf-8"), from) : [];
        if (unlit.length === 0) return 0;
        console.log(
            `THIS RUN'S LEVEL HAD NO LIGHT FILE: ${unlit.join(", ")} - lit by the sun and the sky alone; its pictures and ` +
                "timings are not the game's",
        );
        return 1;
    }
    console.error(
        "lights_check.ts before --game <folder> [--level <name>] | after --log <file>   [--from data/lights]",
    );
    return 2;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
