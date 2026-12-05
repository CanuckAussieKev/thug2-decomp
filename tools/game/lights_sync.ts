// NOT ORIGINAL - bring a game folder's saved light files back into the repo (round LD4b, docs/design/lights-data.md
// "Where hand edits live and how they ship"). The editor saves every edit at once into
// <game>\thug2-decomp-lights\<scene>.json; the repo's data/lights is the source of truth that installs (and, later, the
// installer) put beside a game. Hand edits are permanent level data: they must reach the repo, and nothing may overwrite
// them on the way back.
//
//   node tools/game/lights_sync.ts status --game <folder> [--repo data/lights]
//     each file: same, game ahead (edited in the game since its install), repo ahead (the repo changed since), both
//     changed (mergeable, or a conflict), game only, repo only, or no base (the game's install record is missing).
//   node tools/game/lights_sync.ts pull --game <folder> [--into data/lights] [--dry-run]
//     the game's changes taken into the repo. Three-way against what install put there (.installed.json + the base copy
//     in .installed\): a file changed in the game only is taken, its changed lights marked "by": "hand" (a light the old
//     editor deleted comes back as a hand-marked "off" light); a file changed on both sides is merged per light (the hand
//     light wins; the game's "outside" wins) or, where both changed a light that isn't a hand edit, reported and left.
//     Running it twice changes nothing. Nothing is written to the game folder.
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { markHandEdits, threeWay, writeLightFile } from "./light_merge.ts";
import type { Installed } from "./lights_draft.ts";
import { gameRoot, hash, readLightFile } from "./lights_draft.ts";

export type SyncState =
    | "same"
    | "game ahead"
    | "repo ahead"
    | "both changed"
    | "conflict"
    | "game only"
    | "repo only"
    | "no base";

export interface FileSync {
    name: string;
    state: SyncState;
    note: string;
    result?: string; // (the text the repo's file becomes; absent: no change)
}

const names = (folder: string): string[] =>
    fs.existsSync(folder) ? fs.readdirSync(folder).filter((f) => /^[0-9a-f]{8}\.json$/.test(f)) : [];

const read = (file: string): string | undefined => (fs.existsSync(file) ? fs.readFileSync(file, "utf-8") : undefined);

// The structure of a file, without its layout: two texts that read the same are the same file.
const structure = (text: string): string => JSON.stringify(readLightFile(text));

function lightsChanged(a: string, b: string): number {
    const x = new Map(readLightFile(a).lights.map((l) => [l.id, JSON.stringify(l)]));
    const y = new Map(readLightFile(b).lights.map((l) => [l.id, JSON.stringify(l)]));
    let n = 0;
    for (const [id, v] of x) if (y.get(id) !== v) n++;
    for (const id of y.keys()) if (!x.has(id)) n++;
    return n;
}

export function syncFile(
    name: string,
    gameText: string | undefined,
    repoText: string | undefined,
    record: Installed,
    baseText: string | undefined,
): FileSync {
    if (gameText === undefined) return { name, state: "repo only", note: "not in the game folder" };
    if (repoText === undefined) return { name, state: "game only", note: "not in the repo", result: gameText };
    if (gameText === repoText || structure(gameText) === structure(repoText)) return { name, state: "same", note: "" };
    const recorded = record.files[name];
    const gameChanged = recorded === undefined || recorded !== hash(gameText);
    // the base: the text install put there - its copy, or (no copy yet) the repo's own file while that is what was installed
    let base = baseText !== undefined && recorded !== undefined && hash(baseText) === recorded ? baseText : undefined;
    if (base === undefined && recorded !== undefined && hash(repoText) === recorded) base = repoText;
    if (!gameChanged)
        return {
            name,
            state: "repo ahead",
            note: `${lightsChanged(gameText, repoText)} lights differ - install delivers them`,
        };
    if (base === undefined) {
        return {
            name,
            state: "no base",
            note: "changed in the game, and the repo's file isn't what was installed - no common version to merge from",
        };
    }
    const baseFile = readLightFile(base);
    const game = readLightFile(gameText);
    if (base === repoText) {
        const marked = markHandEdits(game, baseFile);
        // (a game file the editor saved already carries its marks: taken as it is, in the game's own layout)
        const text = JSON.stringify(marked) === JSON.stringify(game) ? gameText : writeLightFile(marked);
        return {
            name,
            state: "game ahead",
            note: `${lightsChanged(base, text)} lights changed in the game`,
            result: text,
        };
    }
    const merged = threeWay(baseFile, readLightFile(repoText), game);
    if (merged.conflicts.length) return { name, state: "conflict", note: merged.conflicts.join("; ") };
    const text = JSON.stringify(merged.file) === JSON.stringify(game) ? gameText : writeLightFile(merged.file);
    if (structure(text) === structure(repoText)) return { name, state: "same", note: "already pulled" };
    return {
        name,
        state: "both changed",
        note: `merged: ${merged.fromGame.length} lights from the game`,
        result: text,
    };
}

export interface Pull {
    files: FileSync[];
    written: string[];
}

export function sync(game: string, repo: string, write: boolean): Pull {
    const root = path.join(gameRoot(game), "thug2-decomp-lights");
    const recordFile = path.join(root, ".installed.json");
    const record: Installed = fs.existsSync(recordFile)
        ? (JSON.parse(fs.readFileSync(recordFile, "utf-8")) as Installed)
        : { files: {} };
    const all = [...new Set([...names(root), ...names(repo)])].sort();
    const files: FileSync[] = [];
    const written: string[] = [];
    for (const name of all) {
        const f = syncFile(
            name,
            read(path.join(root, name)),
            read(path.join(repo, name)),
            record,
            read(path.join(root, ".installed", name)),
        );
        files.push(f);
        if (
            write &&
            f.result !== undefined &&
            (f.state === "game ahead" || f.state === "both changed" || f.state === "game only")
        ) {
            fs.mkdirSync(repo, { recursive: true });
            fs.writeFileSync(path.join(repo, name), f.result, "utf-8");
            written.push(name);
        }
    }
    return { files, written };
}

function main(argv: string[]): number {
    const [command, ...rest] = argv;
    const { values } = parseArgs({
        args: rest,
        allowPositionals: true,
        options: {
            game: { type: "string" },
            repo: { type: "string" },
            into: { type: "string" },
            "dry-run": { type: "boolean" },
        },
    });
    const repoRoot = path.resolve(import.meta.dirname, "..", "..");
    if ((command === "status" || command === "pull") && values.game) {
        const repo = values.repo ?? values.into ?? path.join(repoRoot, "data", "lights");
        const r = sync(values.game, repo, command === "pull" && !values["dry-run"]);
        for (const f of r.files) console.log(`${f.name}  ${f.state}${f.note ? ` - ${f.note}` : ""}`);
        if (command === "pull")
            console.log(
                r.written.length
                    ? `lights: ${r.written.length} files pulled into ${repo}: ${r.written.join(", ")}`
                    : "lights: nothing to pull",
            );
        return r.files.some((f) => f.state === "conflict" || f.state === "no base") ? 1 : 0;
    }
    console.error(
        "usage: lights_sync.ts status --game <folder> [--repo data/lights]\n" +
            "       lights_sync.ts pull --game <folder> [--into data/lights] [--dry-run]",
    );
    return 2;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
