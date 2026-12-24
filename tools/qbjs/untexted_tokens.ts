// NOT ORIGINAL - an unpacked game's scripts checked against its text tables: every translation token a script's .ts or
// .json uses (tr("<token>") / {"$tr": "<token>"} - core's level_port/qbts/localize.ts) must have its text in
// Data\lang\en.json. One that hasn't is read as the token itself in TypeScript mode ([features] ts_scripts=1) - a level
// structure's level = tr("levels.bo_2") became the scene path levels\levels.bo_2\levels.bo_2.scn.Xbx and Boston's load
// crashed (round BOCRASH: an unpack redone after the overlay was made, which core's qbts/sync.ts now makes again from
// the .qb). Reads only.
//
//   node tools/qbjs/untexted_tokens.ts --game <folder> [-v]   -v: each file with its first tokens
// Exit code 1 when a token has no text.
import { existsSync, readFileSync } from "node:fs";
import { join, relative } from "node:path";
import { gameRoot, scriptFolders, walkFiles } from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";

export type Untexted = { file: string; tokens: string[] };

// The tokens a script's text (a .ts or its .json) names, as the emitters write them.
export function tokensIn(text: string): string[] {
    const found = [
        ...text.matchAll(/\btr\(\s*"((?:[^"\\]|\\.)*)"\s*\)/g),
        ...text.matchAll(/"\$tr"\s*:\s*"((?:[^"\\]|\\.)*)"/g),
    ];
    return [...new Set(found.map((m) => m[1]!))];
}

// Every script file of the game's script folders (Data and the overlays) whose tokens aren't all in en.json.
export function untextedTokens(game: string): { files: Untexted[]; tableSize: number } {
    const root = gameRoot(game);
    const tablePath = join(root, "Data", "lang", "en.json");
    if (!existsSync(tablePath)) return { files: [], tableSize: 0 };
    const en = JSON.parse(readFileSync(tablePath, "utf8")) as Record<string, string>;
    const lang = `${join(root, "Data", "lang").toLowerCase()}\\`;
    const files: Untexted[] = [];
    for (const folder of scriptFolders(root))
        for (const file of walkFiles(join(root, folder))) {
            if (!/\.(ts|json)$/i.test(file) || file.toLowerCase().replace(/\//g, "\\").startsWith(lang)) continue;
            const tokens = tokensIn(readFileSync(file, "utf8")).filter((t) => !Object.hasOwn(en, t));
            if (tokens.length) files.push({ file: relative(root, file), tokens });
        }
    return { files, tableSize: Object.keys(en).length };
}

if (isMain(import.meta.url)) {
    const args = process.argv.slice(2);
    const game = args[args.indexOf("--game") + 1];
    if (!args.includes("--game") || !game)
        throw Error("Usage: node tools/qbjs/untexted_tokens.ts --game <folder> [-v]");
    const { files, tableSize } = untextedTokens(game);
    if (args.includes("-v"))
        for (const f of files) console.log(`${f.file}: ${f.tokens.length} - ${f.tokens.slice(0, 4).join(", ")}`);
    const count = files.reduce((n, f) => n + f.tokens.length, 0);
    console.log(
        `${game}: ${count} tokens in ${files.length} script files with no text in Data\\lang\\en.json (${tableSize} tokens in it)` +
            (count
                ? " - bring the scripts into step: node node_modules/thug2-level-converter-core/level_port/qbts/sync.js --game <folder>"
                : ""),
    );
    if (count) process.exitCode = 1;
}
