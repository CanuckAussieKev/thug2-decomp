// NOT ORIGINAL - a game folder run from loose files, its .qb scripts and their TypeScript side by side: [features]
// ts_scripts= picks the engine - 0 the .qb files, 1 their .ts - on the same folder (docs/qb-ts.md "Unpacked"). Every
// .qb (Data's, the data overlay's, the ported levels' overlays) stays where it is and gets a .ts beside it: its
// TypeScript (emit_ts.ts), which the game runs as it loads the file in TypeScript mode (src/script_qb/ts_bridge.cpp
// load_standalone), and a .json: its globals (emit_data.ts, qb_data.ts - read by the game straight into its cells).
// Every file of the archives in Data\pre goes loose where its name says in Data (Data\levels\bo\BO.scn.xbx,
// Data\levels\bo\BO_scripts.qb and .ts...), the archive's copy over a loose one that differs (that one to the backup).
// An archive whose every file is then loose as it has it is soft-deleted: moved to <game>\thug2-decomp-backup at the
// same path, where nothing loads or reads it - it is there only for --restore -, and a list of what it held left in
// Data\pre (<archive>.files.json: archiveFileList); one that isn't wholly redundant stays in Data\pre (logged, with
// why). The French and German archives (.prf / .prd, their patches .ppf / .ppd) aren't unpacked: their scripts are the
// English ones with other text, so the scripts' text becomes tokens with a table per language - Data\lang\en.json,
// fr.json, de.json (localize.ts) - and every other file is English's; such an archive is redundant when that holds for
// all of it. --check keeps every archive in its folder (Data\pre\<archive>\), its text in the scripts - the script
// check runs each version of a file. The .ts's last line - `// qb-file {...}` - is its manifest: the file's source
// name, the hash of the .qb it was made from (the game checks it against the .qb beside it), how many globals and
// scripts' trigger data its .json holds and the file's checksum names. A script's trigger data - what it does when a
// node's TriggerScript runs it: its gaps, kills, teleports... - is declared in the .json too (trigger_data.ts): the
// engine reads that, never script code. A cutscene's own script file (an asset of its .cut, loaded from memory as
// "<checksum of its name>.qb") becomes "<that checksum>.ts" at its folder's root (Data, an overlay) - cutsceneScript.
//
//   node tools/qbjs/unpack_game.ts --game <folder>            unpack (the game folder as installed)
//   node tools/qbjs/unpack_game.ts --game <folder> --refresh  put back, then unpack again (after make_menu_level.ts or
//                                                             a converter rewrote an overlay, or a new emitter)
//   node tools/qbjs/unpack_game.ts --game <folder> --restore  everything put back as it was, the made files removed
//   [--check]  the script check's translation (emit_ts.ts check) - for its runs only, never the game's
//   [--pbr-maps classical|none]  (NOT ORIGINAL - [Graphics] rt_pbr) surface maps made beside the level texture
//              dictionaries and the character models' (rt_characters) (tools/pbr_maps/pbr_maps.ts), recorded with the made
//              files so --restore removes them; none (the default) makes none
//
// A .qb that doesn't translate is an error (listed; the exit code 1): TypeScript mode won't load that file.
// <game>\thug2-decomp-backup\unpacked.json lists what was moved and made, for --restore (and the archives kept).
import { existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from "node:fs";
import { basename, dirname, join, relative, sep } from "node:path";
import { pathToFileURL } from "node:url";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { addTriggers, type QbDataValue } from "thug2-level-converter-core/level_port/qb_data.ts";
import type { ModuleIR } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { Localizer, notLocalised } from "thug2-level-converter-core/level_port/qbts/localize.ts";
import { translateQb } from "thug2-level-converter-core/level_port/qbts/qb_to_ts.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import {
    TextTokens,
    type TriggerData,
    triggersValue,
} from "thug2-level-converter-core/level_port/qbts/trigger_data.ts";
import { make as makeSurfaceMaps } from "../pbr_maps/pbr_maps.ts";
import { gameRoot, gameTriggerData, scriptBytes } from "./game_scripts.ts";

const BACKUP = "thug2-decomp-backup";
type Record = {
    moved: string[];
    made: string[];
    folders: string[];
    dirs?: string[]; // (the folders the made files needed that weren't there: removed by --restore once empty)
    kept?: { archive: string; why: string }[];
};

const walk = (path: string): string[] =>
    !existsSync(path)
        ? []
        : statSync(path).isDirectory()
          ? readdirSync(path).flatMap((name) => walk(join(path, name)))
          : [path];

// The script folders: Data and the overlays the game reads .qb from (thug2-decomp-data and the ported levels'),
// not ours that hold no game files.
function scriptFolders(root: string): string[] {
    const skip = new Set([
        BACKUP,
        "thug2-decomp-ts",
        "thug2-decomp-layouts",
        "thug2-decomp-previous",
        "thug2-decomp-props",
    ]);
    return [
        "Data",
        ...readdirSync(root).filter(
            (name) =>
                name.toLowerCase().startsWith("thug2-decomp-") &&
                !skip.has(name.toLowerCase()) &&
                !name.toLowerCase().startsWith("thug2-decomp-check") &&
                statSync(join(root, name)).isDirectory(),
        ),
    ];
}

// (round BATCH7) The folders of a source game's own scripts a converter stages in its folder's careers for the content
// pipeline (each careers/<id>.json's source_scripts.scripts or trick_set.scripts - menu_level/career_tricks.ts makes the
// career's trick set from them, career_definitions.ts its source layer): another game's .qb files the game never loads, so not THUG2 scripts to unpack. Lower case, each ending in the
// path separator.
export function careerSourceScripts(folder: string): string[] {
    const careers = join(folder, "careers");
    if (!existsSync(careers) || !statSync(careers).isDirectory()) return [];
    const out: string[] = [];
    for (const name of readdirSync(careers)) {
        if (!/\.json$/i.test(name)) continue;
        let scripts: unknown;
        try {
            const entry = JSON.parse(readFileSync(join(careers, name), "utf8")) as {
                trick_set?: { scripts?: unknown };
                source_scripts?: { scripts?: unknown };
            };
            // (round SRCDEFS: or its source_scripts - a career without a trick set, THUG1's - career_definitions.ts)
            scripts = entry.source_scripts?.scripts ?? entry.trick_set?.scripts;
        } catch {
            continue; // (not a career's json)
        }
        if (typeof scripts === "string" && scripts) out.push(`${join(careers, scripts).toLowerCase()}${sep}`);
    }
    return out;
}

// A .cut's script file (type 0x2BBEA5C3 in its asset table: a version, a count, then {offset, size, name, type} each),
// null when it has none.
export function cutsceneScript(bundle: Buffer): Buffer | null {
    if (bundle.length < 8) return null;
    const count = bundle.readUInt32LE(4);
    for (let i = 0; i < count && 8 + i * 16 + 16 <= bundle.length; i++) {
        const at = 8 + i * 16;
        if (bundle.readUInt32LE(at + 12) !== CUTSCENE_QB) continue;
        const offset = bundle.readUInt32LE(at);
        return bundle.subarray(offset, offset + bundle.readUInt32LE(at + 4));
    }
    return null;
}
const CUTSCENE_QB = 0x2bbea5c3;
// The cutscene's name's checksum (the game's, case-blind): the name of its script file.
export function cutsceneLabel(name: string): number {
    return qb.checksum(name);
}

// A .qb's TypeScript with its trailing records (core's qbts/qb_to_ts.ts: its layout - compile_qb.ts gives the .qb's
// bytes back from it - and its manifest); null when it doesn't translate. `source`: its name in the runtime
// ("Data\\levels\\bo\\bo_scripts.qb", lower case - as game_scripts.ts qbVersions names them), `name` its game path.
// localize: the IR's text given tokens before it's written (localize.ts).
// The globals are the module's data (`json`, null when it has none: emit_data.ts, docs/qb-ts.md "Data") - the file's
// <name>.json beside its <name>.ts -, and its scripts' trigger data (`triggers`: trigger_data.ts, docs/qb-ts.md
// "Trigger data" - added to the .json once every file's text has its tokens: addTriggers); the manifest's `globals`
// and `triggers` count them (the game wants the .json when they aren't 0). `identical`: whether its .ts and .json
// compile back to the bytes the game runs (a fault of the compiler when not - reported, the translation still used).
export function scriptTS(
    source: string,
    name: string,
    read: Buffer,
    triggers: TriggerData,
    check = false,
    localize?: (ir: ModuleIR) => void,
): { ts: string; json: string | null; triggers: [number, QbDataValue][]; ir: ModuleIR; identical: boolean } | null {
    const bytes = scriptBytes(name, read);
    try {
        const declared = triggersValue(triggers.declarations({ bytes, ir: readIR(bytes, source) }));
        const data = basename(name).replace(/\.qb$/i, ".json");
        const made = translateQb(bytes, source, {
            ...(localize ? { localize } : {}),
            check,
            data,
            triggers: declared,
        });
        return { ts: made.ts, json: made.json, triggers: declared, ir: made.ir, identical: made.identical || check };
    } catch {
        return null;
    }
}

// A French / German patch (.ppf / .ppd) applied to the English archive's bytes (pre_format::apply_patch).
function applyPatch(archive: Buffer, patch: Buffer): Buffer {
    const patchedSize = patch.readUInt32LE(0);
    const count = patch.readUInt32LE(4);
    const out = Buffer.alloc(Math.max(patchedSize, archive.length));
    archive.copy(out);
    let at = 8;
    for (let k = 0; k < count; k++) {
        const offset = patch.readUInt32LE(at);
        const length = patch.readUInt32LE(at + 4);
        patch.copy(out, offset, at + 8, at + 8 + length);
        at += 8 + length;
    }
    return out.subarray(0, out.readUInt32LE(0));
}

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

// The list of what an archive held, written beside where it was: Data\pre\<archive file name>.files.json
// ("qb_scripts.prx.files.json") - for the tools that enumerate an archive once it's gone (archiveFileList).
export const FILE_LIST_SUFFIX = ".files.json";
export type ArchiveFileList = {
    format: "archive-files 1";
    archive: string; // its file name in Data\pre ("qb_scripts.prx")
    language: string; // "en", or the localised archive's ("fr", "de")
    patch: boolean; // a patch (.ppf / .ppd) for the English archive: its files are the patched archive's
    // (a localised archive's scripts are the English ones with its text: Data\lang\<language>.json - localize.ts)
    scripts: string | null;
    files: { name: string; size: number }[]; // in the archive's order; each at Data\<name>
};

// An archive's list (the archive soft-deleted by an unpack): null when there is none.
export function archiveFileList(game: string, archive: string): ArchiveFileList | null {
    const path = join(gameRoot(game), "Data", "pre", `${archive}${FILE_LIST_SUFFIX}`);
    return existsSync(path) ? (JSON.parse(readFileSync(path, "utf8")) as ArchiveFileList) : null;
}

// Whether the folder is unpacked - by what the unpack makes in the game's own folders (the boot scripts' .ts), never
// by the backup: nothing reads that but --restore.
export function isUnpacked(game: string): boolean {
    return existsSync(join(gameRoot(game), "Data", "scripts", "game", "levels.ts"));
}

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
    // (each file's trigger data, added to its .json at the end - once every file's text has its tokens)
    const tokens = new TextTokens();
    const declared: {
        json: string;
        triggers: [number, QbDataValue][];
        own: Map<string, string>;
        names: { [n: number]: string };
    }[] = [];
    const declare = (json: string, made: NonNullable<ReturnType<typeof scriptTS>>, boot: boolean) => {
        if (!made.identical) different.push(relative(root, json).replace(/\.json$/i, ".ts"));
        const own = tokens.of(made.ir, boot);
        if (made.triggers.length) declared.push({ json, triggers: made.triggers, own, names: made.ir.names ?? {} });
    };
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
    // The French and German archives (complete, or a patch for the English one): their scripts by archive and name -
    // the text tables are made from them (localize.ts). Their other files are English's, and the English scripts with
    // a language's table are that language's (checked below, before one is moved).
    const LANGUAGES: { [kind: string]: string } = { ".prf": "fr", ".ppf": "fr", ".prd": "de", ".ppd": "de" };
    const localized = new Map<string, { [language: string]: Buffer }>(); // ("<archive stem>|<name>", lower case)
    const languageArchive = (name: string): Buffer | null => {
        const kind = name.slice(-4).toLowerCase();
        if (kind === ".prf" || kind === ".prd") return readFileSync(join(pre, name));
        // (a patch: used only when there's no complete localised archive - as the game does)
        const english = englishOf(name);
        if (lower.has(`${stemOf(name)}${kind === ".ppf" ? ".prf" : ".prd"}`.toLowerCase()) || !english) return null;
        return applyPatch(readFileSync(join(pre, english)), readFileSync(join(pre, name)));
    };
    for (const name of archives) {
        const language = LANGUAGES[name.slice(-4).toLowerCase()];
        if (!language) continue;
        const bytes = languageArchive(name);
        if (!bytes) continue;
        for (const entry of prx.readArchive(bytes).entries) {
            if (!/\.qb$/i.test(entry.name)) continue;
            const key = `${stemOf(name)}|${entry.name}`.toLowerCase();
            localized.set(key, { ...localized.get(key), [language]: prx.entryData(entry) });
        }
    }
    const localizer = new Localizer();
    const archiveScripts = new Set<string>(); // (the archives' scripts' names, lower case)
    // One of an archive's scripts: its .ts (and .json) at `path` (its .qb's path) - localised with the archive's
    // languages' versions of it (not --check).
    const archiveScript = (entryName: string, data: Buffer, path: string, stem: string, makeFile: typeof make) => {
        const source = `Data\\${entryName.replace(/\//g, "\\").toLowerCase()}`;
        const languages = check ? undefined : localized.get(`${stem}|${entryName}`.toLowerCase());
        const localize = (ir: ModuleIR) => {
            const versions = Object.entries(languages ?? {}).map(([language, version]) => [
                language,
                readIR(scriptBytes(entryName, version), source),
            ]);
            // (a file the game patches - keyboard.qb -: the languages paired with the unpatched one)
            const patched = scriptBytes(entryName, data) !== data;
            const unpatched = patched ? readIR(data, source) : undefined;
            localizer.localize(source, ir, Object.fromEntries(versions), unpatched);
        };
        archiveScripts.add(entryName.replace(/\//g, "\\").toLowerCase());
        const made = scriptTS(source, entryName, data, triggers, check, check ? undefined : localize);
        if (made === null) {
            failed.push(rel(path));
            return; // (no .ts: in TypeScript mode the file isn't loaded, an error in its log)
        }
        makeFile(path.replace(/\.qb$/i, ".ts"), made.ts);
        if (made.json !== null) makeFile(path.replace(/\.qb$/i, ".json"), made.json);
        declare(path.replace(/\.qb$/i, ".json"), made, !source.toLowerCase().startsWith("data\\levels\\"));
    };
    const english = archives.filter((name) => /\.(prx|pre)$/i.test(name));
    // An archive's file that isn't loose as the archive has it (another archive's copy of that name took its place):
    // that archive isn't redundant - it stays (by archive name, the first such file).
    const notLoose = new Map<string, string>();
    if (check) {
        // --check: every archive in its folder, Data\pre\<archive>\ (each version of a file for the script check: the
        // game builds the archive from its folder - archive_folder.h - once the archive file is out of the way).
        for (const name of english) {
            const folder = join(pre, stemOf(name));
            record.folders.push(rel(folder));
            for (const entry of prx.readArchive(readFileSync(join(pre, name))).entries) {
                const data = prx.entryData(entry);
                const path = join(folder, ...entry.name.split(/[\\/]/));
                mkdirSync(dirname(path), { recursive: true });
                writeFileSync(path, data);
                if (/\.qb$/i.test(entry.name))
                    archiveScript(entry.name, data, path, stemOf(name), (p, d) => {
                        writeFileSync(p, d);
                    });
            }
            save();
        }
    } else {
        // Every file of the archives loose where its name says in Data (levels\bo\BO.scn.xbx, sounds\pcm\...,
        // scripts\...): the game reads a loaded archive's copy of a file before the loose one and loads each archive
        // before its files - qb_scripts at boot, a level's archives as the level loads -, so the archive's copy goes over
        // a loose one that differs (the loose scripts' debug prints, two of Training's textures; that one to the
        // backup). With an archive file gone and no folder for it, both loaders load nothing (archive.cpp, packs.cpp)
        // and the game - either script engine - reads the files loose. A name an earlier archive holds differently
        // keeps the earlier one's copy loose (that archive stays).
        const placed = new Map<string, Buffer>(); // (by name in Data, lower case)
        const scripts: { entryName: string; data: Buffer; path: string; stem: string }[] = [];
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
                else if (!readFileSync(target).equals(data)) {
                    move(target);
                    make(target, data);
                }
                if (/\.qb$/i.test(entry.name))
                    scripts.push({ entryName: entry.name, data, path: target, stem: stemOf(name) });
            }
            save();
        }
        // The archives' scripts' TypeScript beside their .qb, localised with their languages' versions
        for (const s of scripts) archiveScript(s.entryName, s.data, s.path, s.stem, make);
        save();
    }

    // The loose .qb files: Data's and the overlays', each with its .ts (and .json) beside it - its text as tokens too
    // (but an archive's, made above, and the check's).
    for (const folder of scriptFolders(root)) {
        const sources = careerSourceScripts(join(root, folder));
        for (const path of walk(join(root, folder))) {
            if (!/\.qb$/i.test(path) || path.toLowerCase().startsWith(pre.toLowerCase())) continue;
            if (sources.some((s) => path.toLowerCase().startsWith(s))) continue; // (a source game's, left as it is)
            const name = relative(join(root, folder), path).replace(/\//g, "\\").toLowerCase();
            const archived = folder === "Data" && archiveScripts.has(name);
            if (archived && !check) continue; // (made above, from the archive's copy - the one now loose)
            const source = `${folder}\\${name}`;
            // (Anteara Mod - the overlay's anteara folder - is English only: its text stays in its scripts)
            const englishOnly = folder.toLowerCase() === "thug2-decomp-data" && name.startsWith("anteara\\");
            const plain = archived || notLocalised(name) || englishOnly;
            const localize = (ir: ModuleIR) => {
                localizer.localize(source, ir, {});
            };
            const made = scriptTS(
                source,
                name,
                readFileSync(path),
                triggers,
                check,
                check || plain ? undefined : localize,
            );
            if (made === null) {
                failed.push(rel(path));
                continue;
            }
            make(path.replace(/\.qb$/i, ".ts"), made.ts);
            if (made.json !== null) make(path.replace(/\.qb$/i, ".json"), made.json);
            declare(path.replace(/\.qb$/i, ".json"), made, folder === "Data" && !name.startsWith("levels\\"));
        }
        save();
    }
    // The scripts' trigger data, its text given the tokens of the file's strings or the boot files'
    for (const d of declared)
        writeFileSync(
            d.json,
            addTriggers(
                readFileSync(d.json, "utf8"),
                tokens.tokenized(d.triggers, d.own),
                (n) => d.names[n] ?? triggers.nameText(n),
            ),
        );
    // (the text tables: en.json and each language's)
    if (Object.keys(localizer.tables.en ?? {}).length)
        for (const language of Object.keys(localizer.tables))
            make(join(root, "Data", "lang", `${language}.json`), localizer.json(language));
    const leftOut = new Set(localizer.leftOut.map((left) => left.toLowerCase()));
    for (const left of localizer.leftOut) console.log(`text not localised (not the same code as English's): ${left}`);

    // A cutscene's own script file (its CutKey event scripts, the people it makes): an asset of its .cut, loaded from
    // memory as "<checksum of the cutscene's name>.qb" (the decomp's cutscene_package.cpp load_from_bundle) - in
    // TypeScript mode as that name's .ts, read as the game reads a file (ts_bridge.cpp load_standalone). Each made at
    // its folder's root (Data, an overlay) from every .cut there, the archives' placed above.
    for (const folder of scriptFolders(root)) {
        for (const path of walk(join(root, folder, "cutscenes"))) {
            if (!/\.cut\.xbx$/i.test(path)) continue;
            const qbData = cutsceneScript(readFileSync(path));
            if (qbData === null) continue;
            const label = cutsceneLabel(basename(path).replace(/\.cut\.xbx$/i, ""));
            const name = `${label.toString(16).padStart(8, "0")}.qb`;
            const target = join(root, folder, name.replace(/\.qb$/, ".ts"));
            if (existsSync(target)) {
                console.log(`cutscene script ${rel(path)}: ${rel(target)} made already (two cutscenes of that name)`);
                continue;
            }
            const made = scriptTS(`${folder}\\${name}`, name, qbData, triggers, check);
            if (made === null) {
                failed.push(`${rel(path)} (its script file)`);
                continue;
            }
            make(target, made.ts);
            if (made.json !== null) make(target.replace(/\.ts$/, ".json"), made.json);
            declare(target.replace(/\.ts$/, ".json"), made, false);
        }
        save();
    }

    // The archives soft-deleted: each wholly redundant one moved to the backup (where nothing loads or reads it - only
    // --restore, to put the game back as it was), its list of files left in Data\pre. --check: all of them (the
    // script check reads every archive from its folder). An English archive is redundant when every file of it is loose
    // in Data as the archive has it; a French / German one (complete, or a patch) when every file but its scripts is
    // English's loose copy and each script is the English one with other text (its language's table, Data\lang) - and,
    // for a patch, when its English archive goes too (it patches that one). One kept for a reason above is listed.
    const kept = new Map<string, string>(); // archive -> why it stays
    const files = new Map<string, ArchiveFileList>();
    if (!check) {
        for (const name of english) {
            const archive = prx.readArchive(readFileSync(join(pre, name)));
            const why =
                notLoose.get(name) !== undefined
                    ? `${notLoose.get(name)} is loose as another archive has it`
                    : archive.entries
                          .map((entry) => {
                              const target = join(root, "Data", ...entry.name.split(/[\\/]/));
                              return existsSync(target) && readFileSync(target).equals(prx.entryData(entry))
                                  ? null
                                  : `${entry.name} isn't loose as the archive has it`;
                          })
                          .find((w) => w !== null);
            if (why) kept.set(name, why);
            files.set(name, fileList(name, "en", false, archive));
        }
        for (const name of archives) {
            const language = LANGUAGES[name.slice(-4).toLowerCase()];
            if (!language) continue;
            const patch = /\.pp[fd]$/i.test(name);
            const bytes = languageArchive(name);
            const base = englishOf(name);
            if (!bytes) {
                // (a patch the game never applies - a complete localised archive is there - or one with no English
                // archive: it is redundant only if what it would patch is)
                if (base && kept.has(base)) kept.set(name, `a patch for ${base}, which stays`);
                continue;
            }
            const archive = prx.readArchive(bytes);
            const why = archive.entries
                .map((entry) => {
                    const data = prx.entryData(entry);
                    const target = join(root, "Data", ...entry.name.split(/[\\/]/));
                    if (/\.qb$/i.test(entry.name)) {
                        const source = `Data\\${entry.name.replace(/\//g, "\\").toLowerCase()}`;
                        if (!archiveScripts.has(entry.name.replace(/\//g, "\\").toLowerCase()))
                            return `${entry.name}: no English script of that name`;
                        return leftOut.has(`${source} ${language}`) ? `${entry.name}: its text isn't in a table` : null;
                    }
                    return existsSync(target) && readFileSync(target).equals(data)
                        ? null
                        : `${entry.name} isn't loose as the archive has it`;
                })
                .find((w) => w !== null);
            if (why) kept.set(name, why);
            else if (patch && base && kept.has(base)) kept.set(name, `a patch for ${base}, which stays`);
            files.set(name, fileList(name, language, patch, archive));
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

// An archive's list of files (FILE_LIST_SUFFIX).
function fileList(archive: string, language: string, patch: boolean, read: prx.Archive): ArchiveFileList {
    return {
        format: "archive-files 1",
        archive,
        language,
        patch,
        scripts: language === "en" ? null : `Data\\lang\\${language}.json`,
        files: read.entries.map((entry) => ({
            name: entry.name.replace(/\//g, "\\"),
            size: prx.entryData(entry).length,
        })),
    };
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
