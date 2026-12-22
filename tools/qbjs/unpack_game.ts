// NOT ORIGINAL - a game folder run from loose files, its .qb scripts and their TypeScript side by side: [features]
// ts_scripts= picks the engine - 0 the .qb files, 1 their .ts - on the same folder (docs/qb-ts.md "Unpacked").
// Every file of the archives in Data\pre goes loose where its name says in Data (Data\levels\bo\BO.scn.xbx,
// Data\levels\bo\BO_scripts.qb...), the archive's copy over a loose one that differs (that one to the backup, and a
// copy beside it as <name>.loose, which the game never reads: the installed game's file, for the tools); a French
// or German archive's (.prf / .prd, a patch .ppf / .ppd for the English one) files that aren't English's - its
// scripts, their text - go beside English's as <name>.fr / <name>.de (Data\levels\bo\BO_scripts.qb.fr), which the
// game reads in their place in that language (QB mode: src/engine/file/language_copy.h). Then every .qb (Data's, the
// data overlay's, the ported levels' overlays) gets its TypeScript beside it - thug2-level-converter-core's
// qbts/sync.ts, the one way a folder's .qb and .ts are brought into step (a .ts, and a .json of its globals and
// trigger data; the scripts' text as tokens with a table per language, Data\lang\en.json, fr.json, de.json - paired
// with the language copies). An archive whose every file is then loose as it has it is soft-deleted: moved to
// <game>\thug2-decomp-backup at the same path, where nothing loads or reads it - it is there only for --restore -,
// and a list of what it held left in Data\pre (<archive>.files.json: core's archive_files.ts reads the archive
// either way); one that isn't wholly redundant stays in Data\pre (logged, with why). --check keeps every archive in
// its folder (Data\pre\<archive>\), its text in the scripts - the script check runs each version of a file.
//
//   node tools/qbjs/unpack_game.ts --game <folder>            unpack (the game folder as installed)
//   node tools/qbjs/unpack_game.ts --game <folder> --refresh  put back, then unpack again (a new emitter, a new layout)
//   node tools/qbjs/unpack_game.ts --game <folder> --restore  everything put back as it was, the made files removed
//   [--check]  the script check's translation (emit_ts.ts check) - for its runs only, never the game's
//   [--pbr-maps classical|none]  (NOT ORIGINAL - [Graphics] rt_pbr) surface maps made beside the level texture
//              dictionaries and the character models' (rt_characters) (tools/pbr_maps/pbr_maps.ts), recorded with the made
//              files so --restore removes them; none (the default) makes none
// After an overlay or a script was changed (make_menu_level.ts, a converter, a hand edit of a .ts or a .qb):
// tools/qbjs/sync_scripts.ts - no need to unpack again.
//
// A .qb that doesn't translate is an error (listed; the exit code 1): TypeScript mode won't load that file.
// <game>\thug2-decomp-backup\unpacked.json lists what was moved and made, for --restore (and the archives kept).
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { basename, dirname, join, relative } from "node:path";
import { pathToFileURL } from "node:url";
import {
    type ArchiveFileList,
    applyPatch,
    archiveFileList,
    FILE_LIST_SUFFIX,
    fileListOf,
    isUnpacked,
    LOOSE_SUFFIX,
} from "thug2-level-converter-core/level_port/archive_files.ts";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import { addTriggers } from "thug2-level-converter-core/level_port/qb_data.ts";
import {
    ARCHIVE_LANGUAGES,
    BACKUP,
    careerSourceScripts,
    cutsceneLabel,
    cutsceneScript,
    folderScripts,
    gameName,
    languageCopy,
    scriptFolders,
    walkFiles,
} from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import { syncScripts, translateScript } from "thug2-level-converter-core/level_port/qbts/sync.ts";
import type { TriggerData } from "thug2-level-converter-core/level_port/qbts/trigger_data.ts";
import { make as makeSurfaceMaps } from "../pbr_maps/pbr_maps.ts";
import { gameRoot, gameTriggerData, scriptPatches } from "./game_scripts.ts";

export type { ArchiveFileList };
export { archiveFileList, careerSourceScripts, cutsceneLabel, cutsceneScript, FILE_LIST_SUFFIX, isUnpacked };

type Record = {
    moved: string[];
    made: string[];
    folders: string[];
    dirs?: string[]; // (the folders the made files needed that weren't there: removed by --restore once empty)
    kept?: { archive: string; why: string }[];
};

function readRecord(root: string): Record | null {
    const path = join(root, BACKUP, "unpacked.json");
    return existsSync(path) ? (JSON.parse(readFileSync(path, "utf8")) as Record) : null;
}

export function restore(game: string): { moved: number; removed: number } {
    const root = gameRoot(game);
    const record = readRecord(root);
    if (!record) throw Error(`${root}: not unpacked (no ${BACKUP}\\unpacked.json)`);
    for (const made of record.made) rmSync(join(root, made), { force: true });
    for (const folder of record.folders) rmSync(join(root, folder), { recursive: true, force: true });
    let moved = 0;
    for (const file of record.moved) {
        const from = join(root, BACKUP, file);
        const to = join(root, file);
        if (!existsSync(from)) continue;
        // (an overlay remade since - make_menu_level.ts, a converter -: its new file kept, the old one dropped)
        if (existsSync(to)) rmSync(from);
        else {
            mkdirSync(dirname(to), { recursive: true });
            renameSync(from, to);
            moved++;
        }
    }
    // (the folders the unpack made, deepest first, when nothing else is in them)
    for (const dir of [...(record.dirs ?? [])].sort((a, b) => b.length - a.length)) {
        const path = join(root, dir);
        if (existsSync(path) && readdirSync(path).length === 0) rmSync(path, { recursive: true });
    }
    rmSync(join(root, BACKUP), { recursive: true, force: true });
    return { moved, removed: record.made.length + record.folders.length };
}

// The surface maps' generator (--pbr-maps): none or the classical one.
export type PbrMaps = { generator: "none" | "classical" };

export function unpack(
    game: string,
    check = false,
    pbr: PbrMaps = { generator: "none" },
): { record: Record; failed: string[]; different: string[] } {
    const root = gameRoot(game);
    if (readRecord(root)) throw Error(`${root}: already unpacked (--refresh to do it again, --restore to put it back)`);
    // (unpacked with its record gone - the backup folder moved away: unpacking again would take the made files for
    // originals)
    if (isUnpacked(root))
        throw Error(
            `${root}: already unpacked, without ${BACKUP}\\unpacked.json (moved away?) - put that folder back first`,
        );
    // (the scripts' trigger data is made against the boot files and every level's TriggerScripts: read first, from
    // the game as installed)
    const triggers = gameTriggerData(root);
    const record: Record = { moved: [], made: [], folders: [] };
    const failed: string[] = [];
    const different: string[] = []; // (translated, but not compiled back to their bytes: a compiler fault)
    const rel = (path: string) => relative(root, path);
    const backup = (path: string) => join(root, BACKUP, rel(path));
    const move = (path: string) => {
        mkdirSync(dirname(backup(path)), { recursive: true });
        renameSync(path, backup(path));
        record.moved.push(rel(path));
    };
    const dirs: string[] = [];
    const make = (path: string, data: string | Buffer) => {
        for (let dir = dirname(path); !existsSync(dir); dir = dirname(dir)) dirs.push(rel(dir));
        mkdirSync(dirname(path), { recursive: true });
        writeFileSync(path, data);
        record.made.push(rel(path));
    };
    record.dirs = dirs;
    const save = () => writeFileSync(join(root, BACKUP, "unpacked.json"), `${JSON.stringify(record, null, 1)}\n`);
    mkdirSync(join(root, BACKUP), { recursive: true });
    save(); // (first: a stopped run can still be put back)

    // The archives, read where they are (moved only at the end, and only those wholly redundant by then).
    const pre = join(root, "Data", "pre");
    const archives = existsSync(pre)
        ? readdirSync(pre).filter((name) => /\.(prx|pre|prf|prd|ppf|ppd)$/i.test(name))
        : [];
    const lower = new Map(archives.map((name) => [name.toLowerCase(), name]));
    const stemOf = (name: string) => name.replace(/\.[^.]+$/, "");
    const englishOf = (name: string) =>
        lower.get(`${stemOf(name)}.prx`.toLowerCase()) ?? lower.get(`${stemOf(name)}.pre`.toLowerCase());
    const languageOf = (name: string) => ARCHIVE_LANGUAGES[name.slice(-4).toLowerCase()];
    // A French / German archive's bytes (a patch: the English archive patched - used only when there's no complete
    // localised archive, as the game does); null for a patch the game never applies.
    const languageArchive = (name: string): Buffer | null => {
        const kind = name.slice(-4).toLowerCase();
        if (kind === ".prf" || kind === ".prd") return readFileSync(join(pre, name));
        const english = englishOf(name);
        if (lower.has(`${stemOf(name)}${kind === ".ppf" ? ".prf" : ".prd"}`.toLowerCase()) || !english) return null;
        return applyPatch(readFileSync(join(pre, english)), readFileSync(join(pre, name)));
    };
    const english = archives.filter((name) => /\.(prx|pre)$/i.test(name));
    // An archive's file that isn't loose as the archive has it (another archive's copy of that name took its place):
    // that archive isn't redundant - it stays (by archive name, the first such file).
    const notLoose = new Map<string, string>();
    if (check) checkLayout(root, english, pre, triggers, record, failed, save);
    else {
        // Every file of the archives loose where its name says in Data (levels\bo\BO.scn.xbx, sounds\pcm\...,
        // scripts\...): the game reads a loaded archive's copy of a file before the loose one and loads each archive
        // before its files - qb_scripts at boot, a level's archives as the level loads -, so the archive's copy goes over
        // a loose one that differs (the loose scripts' debug prints, two of Training's textures; that one to the
        // backup, and a copy beside the archive's as <name>.loose - core archive_files.ts LOOSE_SUFFIX). With an
        // archive file gone and no folder for it, both loaders load nothing (archive.cpp, packs.cpp) and the game - either script engine - reads the files loose. A name an earlier archive holds differently
        // keeps the earlier one's copy loose (that archive stays).
        const placed = new Map<string, Buffer>(); // (by name in Data, lower case; a language's: "<name>.<language>")
        for (const name of english) {
            for (const entry of prx.readArchive(readFileSync(join(pre, name))).entries) {
                const data = prx.entryData(entry);
                const inData = join(...entry.name.split(/[\\/]/));
                const key = inData.toLowerCase();
                const before = placed.get(key);
                if (before) {
                    if (!before.equals(data) && !notLoose.has(name)) notLoose.set(name, entry.name);
                    continue;
                }
                placed.set(key, data);
                const target = join(root, "Data", inData);
                if (!existsSync(target)) make(target, data);
                else {
                    const installed = readFileSync(target);
                    if (!installed.equals(data)) {
                        // (the installed one also kept beside it, <name>.loose: a tool working from the installed
                        // game's loose files - the Anteara Mod's install - reads it there, never in the backup)
                        move(target);
                        make(target, data);
                        make(`${target}${LOOSE_SUFFIX}`, installed);
                    }
                }
            }
            save();
        }
        // A French / German archive's files that aren't English's loose copies (its scripts: their text) beside them as
        // <name>.<language> - the game reads that one in its place in the language, as it read the localised archive's
        // copy (language_copy.h); its other files are English's.
        for (const name of archives) {
            const language = languageOf(name);
            const bytes = language ? languageArchive(name) : null;
            if (!language || !bytes) continue;
            for (const entry of prx.readArchive(bytes).entries) {
                const data = prx.entryData(entry);
                const inData = join(...entry.name.split(/[\\/]/));
                const target = join(root, "Data", inData);
                if (existsSync(target) && readFileSync(target).equals(data)) continue;
                const key = `${inData.toLowerCase()}.${language}`;
                const before = placed.get(key);
                if (before) {
                    if (!before.equals(data) && !notLoose.has(name)) notLoose.set(name, entry.name);
                    continue;
                }
                placed.set(key, data);
                make(languageCopy(target, language), data);
            }
            save();
        }
        // Every .qb's TypeScript beside it: core's sync (each .qb with no .ts made - localised with its language
        // copies -, the text tables, the cutscenes' script files)
        const report = syncScripts(root, { patches: scriptPatches(), triggers, localise: true });
        const already = new Set(record.made.map((m) => m.toLowerCase()));
        for (const path of report.made) if (!already.has(path.toLowerCase())) record.made.push(path);
        dirs.push(...report.dirs);
        failed.push(...report.failed, ...report.errors);
        different.push(...report.different);
        for (const left of report.leftOut) console.log(`text not localised (not the same code as English's): ${left}`);
        save();
    }

    // The archives soft-deleted: each wholly redundant one moved to the backup (where nothing loads or reads it - only
    // --restore, to put the game back as it was), its list of files left in Data\pre. --check: all of them (the
    // script check reads every archive from its folder). An archive is redundant when every file of it is loose as it
    // has it - an English archive's at Data\<name>, a French / German one's there or at its language copy - and a
    // patch only when its English archive goes too (it patches that one). One kept for a reason above is listed.
    const kept = new Map<string, string>(); // archive -> why it stays
    const files = new Map<string, ArchiveFileList>();
    if (!check) {
        const looseAs = (entry: prx.ArchiveEntry, language: string | undefined) => {
            const target = join(root, "Data", ...entry.name.split(/[\\/]/));
            const data = prx.entryData(entry);
            const at = (path: string) => existsSync(path) && readFileSync(path).equals(data);
            return at(target) || (language !== undefined && at(languageCopy(target, language)));
        };
        for (const name of archives) {
            const language = languageOf(name);
            const bytes = language ? languageArchive(name) : readFileSync(join(pre, name));
            const base = englishOf(name);
            if (!bytes) {
                // (a patch the game never applies - a complete localised archive is there - or one with no English
                // archive: it is redundant only if what it would patch is)
                if (base && kept.has(base)) kept.set(name, `a patch for ${base}, which stays`);
                continue;
            }
            const archive = prx.readArchive(bytes);
            const why =
                notLoose.get(name) !== undefined
                    ? `${notLoose.get(name)} is loose as another archive has it`
                    : archive.entries
                          .map((entry) =>
                              looseAs(entry, language) ? null : `${entry.name} isn't loose as the archive has it`,
                          )
                          .find((w) => w !== null);
            const patch = /\.pp[fd]$/i.test(name);
            if (why) kept.set(name, why);
            else if (patch && base && kept.has(base)) kept.set(name, `a patch for ${base}, which stays`);
            files.set(name, fileListOf(name, language ?? "en", patch, archive));
        }
        // (a patch kept keeps the English archive it patches)
        for (const name of archives)
            if (/\.pp[fd]$/i.test(name) && kept.has(name)) {
                const base = englishOf(name);
                if (base && !kept.has(base)) kept.set(base, `${name}, which stays, patches it`);
            }
    }
    for (const name of archives) {
        if (kept.has(name)) continue;
        const list = files.get(name);
        if (list) make(join(pre, `${name}${FILE_LIST_SUFFIX}`), `${JSON.stringify(list, null, 1)}\n`);
        move(join(pre, name));
    }
    record.kept = [...kept].map(([archive, why]) => ({ archive, why }));
    save();
    for (const [archive, why] of kept) console.log(`archive kept in Data\\pre: ${archive} - ${why}`);
    if (pbr.generator !== "none") {
        const maps = makeSurfaceMaps(root, {
            models: "also", // (added for the characters: their maps too - used only with [Graphics] rt_characters)
        });
        record.made.push(...maps.made);
        save();
    }
    writeFileSync(
        join(root, BACKUP, "README.txt"),
        "The game's archives that its loose files now hold in full (and the loose files the archives' copies\r\n" +
            "replaced), moved here by tools/qbjs/unpack_game.ts: the game runs from loose files - its .qb and .ts\r\n" +
            "scripts side by side, [features] ts_scripts= choosing the engine. Nothing loads or reads this folder;\r\n" +
            "it is only for putting the game back as it was installed:\r\n" +
            "node tools/qbjs/unpack_game.ts --game <this game folder> --restore\r\n",
    );
    for (const script of triggers.failed) console.log(`trigger data not made (not declared): ${script}`);
    for (const script of triggers.randomDependent) console.log(`WARNING - trigger data depends on a Random: ${script}`);
    return { record, failed, different };
}

// --check: every English archive in its folder, Data\pre\<archive>\ (each version of a file for the script check: the
// game builds the archive from its folder - archive_folder.h - once the archive file is out of the way), every .qb
// with the script check's translation beside it (emit_ts.ts check: its text in the scripts), the cutscenes' too.
function checkLayout(
    root: string,
    english: string[],
    pre: string,
    triggers: TriggerData,
    record: Record,
    failed: string[],
    save: () => void,
): void {
    const patches = scriptPatches();
    const rel = (path: string) => relative(root, path);
    const translated = (source: string, name: string, data: Buffer, path: string, recordIt: boolean) => {
        const made = translateScript(source, name, data, triggers, { check: true, patches });
        if (made === null) {
            failed.push(rel(path));
            return;
        }
        const ts = path.replace(/\.qb$/i, ".ts");
        const json = path.replace(/\.qb$/i, ".json");
        writeFileSync(ts, made.ts);
        if (made.json !== null)
            writeFileSync(
                json,
                made.triggers.length
                    ? addTriggers(made.json, made.triggers, (n) => made.ir.names?.[n] ?? triggers.nameText(n))
                    : made.json,
            );
        if (recordIt) record.made.push(rel(ts), ...(made.json !== null ? [rel(json)] : []));
    };
    for (const name of english) {
        const folder = join(pre, name.replace(/\.[^.]+$/, ""));
        record.folders.push(rel(folder));
        for (const entry of prx.readArchive(readFileSync(join(pre, name))).entries) {
            const data = prx.entryData(entry);
            const path = join(folder, ...entry.name.split(/[\\/]/));
            mkdirSync(dirname(path), { recursive: true });
            writeFileSync(path, data);
            if (!/\.qb$/i.test(entry.name)) continue;
            translated(`Data\\${entry.name.replace(/\//g, "\\").toLowerCase()}`, entry.name, data, path, false);
        }
        save();
    }
    for (const folder of scriptFolders(root)) {
        for (const path of folderScripts(root, folder)) {
            const name = gameName(join(root, folder), path);
            translated(`${folder}\\${name}`, name, readFileSync(path), path, true);
        }
        for (const path of walkFiles(join(root, folder, "cutscenes"))) {
            if (!/\.cut\.xbx$/i.test(path)) continue;
            const qbData = cutsceneScript(readFileSync(path));
            if (qbData === null) continue;
            const name = `${cutsceneLabel(basename(path).replace(/\.cut\.xbx$/i, ""))
                .toString(16)
                .padStart(8, "0")}.qb`;
            const target = join(root, folder, name);
            if (existsSync(target.replace(/\.qb$/, ".ts"))) continue; // (two cutscenes of that name: the first's)
            translated(`${folder}\\${name}`, name, qbData, target, true);
        }
        save();
    }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
    const args = process.argv.slice(2);
    const at = args.indexOf("--game");
    const game = at >= 0 ? args[at + 1] : undefined;
    if (!game)
        throw Error(
            "Usage: node tools/qbjs/unpack_game.ts --game <folder> [--refresh | --restore] [--check] " +
                "[--pbr-maps classical|none]",
        );
    if (args.includes("--restore") || args.includes("--refresh")) {
        const put = restore(game);
        console.log(`put back: ${put.moved} files moved back, ${put.removed} made files / folders removed`);
    }
    const pbrAt = args.indexOf("--pbr-maps");
    const generator = pbrAt >= 0 ? args[pbrAt + 1] : "none";
    if (generator !== "none" && generator !== "classical") throw Error(`--pbr-maps ${generator}: classical or none`);
    if (!args.includes("--restore")) {
        const { record, failed, different } = unpack(game, args.includes("--check"), {
            generator,
        });
        for (const name of failed) console.log(`ERROR - doesn't translate (the game won't load it): ${name}`);
        for (const name of different) console.log(`WARNING - its .ts doesn't compile back to its .qb's bytes: ${name}`);
        console.log(
            `unpacked: ${record.moved.length} files moved to ${BACKUP}, ${record.made.length} files made (the .ts, the ` +
                `archives' files loose and their lists), ${record.kept?.length ?? 0} archives kept in Data\\pre`,
        );
        if (failed.length) process.exitCode = 1;
    }
}
