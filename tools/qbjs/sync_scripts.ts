// NOT ORIGINAL - a game folder's .qb and .ts scripts brought into step: thug2-level-converter-core's qbts/sync.ts (the
// one way it is done - README "QB and TypeScript") with the game's script patches (game_scripts.ts: PartyMod's
// keyboard.qb). Run it after anything changed a script - a hand edit of a .ts or a .qb, make_menu_level.ts, a converter:
// the side that changed is the one the other is made from; both changed is an error naming the file.
//
//   node tools/qbjs/sync_scripts.ts --game <folder> [--folder <overlay>]... [--dry-run]
import { pathToFileURL } from "node:url";
import { syncScripts } from "thug2-level-converter-core/level_port/qbts/sync.ts";
import { scriptPatches } from "./game_scripts.ts";

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
    const args = process.argv.slice(2);
    const values = (flag: string) => args.flatMap((a, i) => (a === flag && args[i + 1] ? [args[i + 1]!] : []));
    const game = values("--game")[0];
    if (!game)
        throw Error("Usage: node tools/qbjs/sync_scripts.ts --game <folder> [--folder <overlay>]... [--dry-run]");
    const folders = values("--folder");
    const dryRun = args.includes("--dry-run");
    const report = syncScripts(game, { ...(folders.length ? { folders } : {}), patches: scriptPatches(), dryRun });
    for (const f of report.translated) console.log(`made from its .qb: ${f}`);
    for (const f of report.compiled) console.log(`compiled into its .qb: ${f}`);
    for (const f of report.failed) console.log(`ERROR - doesn't translate: ${f}`);
    for (const f of report.different) console.log(`WARNING - its .ts doesn't compile back to its .qb's bytes: ${f}`);
    for (const e of report.errors) console.log(`ERROR - ${e}`);
    console.log(
        `${dryRun ? "would be: " : ""}${report.translated.length} made from their .qb, ${report.compiled.length} ` +
            `compiled from their .ts, ${report.sealed.length} manifests brought up to date, ${report.unchanged} ` +
            `unchanged; ${report.made.length} files made, ${report.changed.length} written over`,
    );
    if (report.errors.length || report.failed.length) process.exitCode = 1;
}
