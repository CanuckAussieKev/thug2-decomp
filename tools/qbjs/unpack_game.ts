// NOT ORIGINAL - a game folder without archives or .qb files: the game run from loose files and TypeScript
// ([features] ts_scripts=1, docs/qb-ts.md "Unpacked"). Every archive in Data\pre (.prx, the French and German .prf /
// .prd and their patches .ppf / .ppd) and every .qb (Data's, the data overlay's, the ported levels' overlays) is moved
// to <game>\thug2-decomp-backup at the same path; each .qb becomes a .ts: its TypeScript (emit_ts.ts), which the game
// runs as it loads the file (src/script_qb/ts_bridge.cpp load_standalone), and a .json beside it: its globals
// (emit_data.ts, qb_data.ts - read by the game straight into its cells); and every file of the archives goes loose
// where its name says in Data (Data\levels\bo\BO.scn.xbx, Data\levels\bo\BO_scripts.ts...), the archive's copy over a
// loose one that differs (that one backed up too) - the game loads no archive and reads it all loose. The French and
// German archives aren't unpacked: their scripts are the English ones with other text, so the scripts' text becomes
// tokens with a table per language - Data\lang\en.json, fr.json, de.json (localize.ts). --check keeps every archive in
// its folder, its text in the scripts - the script check runs each version of a file. The .ts's last line -
// `// qb-file {...}` - is its manifest: the file's source name, the hash of the .qb it was made from, how many globals
// and scripts' trigger data its .json holds and the file's checksum names. A script's trigger data - what it does when
// a node's TriggerScript runs it: its gaps, kills, teleports... - is declared in the .json too (trigger_data.ts): the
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
// A .qb that doesn't translate is an error (listed; the exit code 1): the game reads no .qb - that file isn't loaded. <game>\thug2-decomp-backup\
// unpacked.json lists what was moved and made, for --restore.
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
type Record = { moved: string[]; made: string[]; folders: string[] };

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
    // (unpacked with its record gone - the backup folder moved away: the boot scripts' archive missing, its .ts there -
    // unpacking again would take the made files for originals)
    if (
        !existsSync(join(root, "Data", "pre", "qb_scripts.prx")) &&
        existsSync(join(root, "Data", "scripts", "game", "levels.ts"))
    )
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
    const make = (path: string, data: string | Buffer) => {
        mkdirSync(dirname(path), { recursive: true });
        writeFileSync(path, data);
        record.made.push(rel(path));
    };
    const save = () => writeFileSync(join(root, BACKUP, "unpacked.json"), `${JSON.stringify(record, null, 1)}\n`);
    mkdirSync(join(root, BACKUP), { recursive: true });
    save(); // (first: a stopped run can still be put back)

    // The archives: moved, then unpacked into their folders from the backup.
    const pre = join(root, "Data", "pre");
    const archives = existsSync(pre)
        ? readdirSync(pre).filter((name) => /\.(prx|pre|prf|prd|ppf|ppd)$/i.test(name))
        : [];
    for (const name of archives) move(join(pre, name));
    const backedUp = (name: string) => join(root, BACKUP, "Data", "pre", name);
    const lower = new Map(archives.map((name) => [name.toLowerCase(), name]));
    // The French and German archives (complete, or a patch for the English one): their scripts by archive and name -
    // the text tables are made from them (localize.ts). They aren't unpacked: the rest of their files are English's,
    // and the English scripts with a language's table are that language's.
    const LANGUAGES: { [kind: string]: string } = { ".prf": "fr", ".ppf": "fr", ".prd": "de", ".ppd": "de" };
    const localized = new Map<string, { [language: string]: Buffer }>(); // ("<archive stem>|<name>", lower case)
    for (const name of archives) {
        const kind = name.slice(-4).toLowerCase();
        const language = LANGUAGES[kind];
        if (!language) continue;
        const stem = name.replace(/\.[^.]+$/, "");
        let bytes: Buffer;
        if (kind === ".prf" || kind === ".prd") bytes = readFileSync(backedUp(name));
        else {
            // (a patch: used only when there's no complete localised archive)
            const english = lower.get(`${stem}.prx`.toLowerCase());
            if (lower.has(`${stem}${kind === ".ppf" ? ".prf" : ".prd"}`.toLowerCase()) || !english) continue;
            bytes = applyPatch(readFileSync(backedUp(english)), readFileSync(backedUp(name)));
        }
        for (const entry of prx.readArchive(bytes).entries) {
            if (!/\.qb$/i.test(entry.name)) continue;
            const key = `${stem}|${entry.name}`.toLowerCase();
            localized.set(key, { ...localized.get(key), [language]: prx.entryData(entry) });
        }
    }
    const localizer = new Localizer();
    const archiveScripts = new Set<string>(); // (the archives' scripts' names, lower case)
    const unpackInto = (bytes: Buffer, folder: string, stem: string) => {
        record.folders.push(rel(folder));
        for (const entry of prx.readArchive(bytes).entries) {
            const data = prx.entryData(entry);
            const path = join(folder, ...entry.name.split(/[\\/]/));
            if (/\.qb$/i.test(entry.name)) {
                const source = `Data\\${entry.name.replace(/\//g, "\\").toLowerCase()}`;
                const languages = check ? undefined : localized.get(`${stem}|${entry.name}`.toLowerCase());
                const localize = (ir: ModuleIR) => {
                    const versions = Object.entries(languages ?? {}).map(([language, version]) => [
                        language,
                        readIR(scriptBytes(entry.name, version), source),
                    ]);
                    // (a file the game patches - keyboard.qb -: the languages paired with the unpatched one)
                    const patched = scriptBytes(entry.name, data) !== data;
                    const unpatched = patched ? readIR(data, source) : undefined;
                    localizer.localize(source, ir, Object.fromEntries(versions), unpatched);
                };
                archiveScripts.add(entry.name.replace(/\//g, "\\").toLowerCase());
                const made = scriptTS(source, entry.name, data, triggers, check, check ? undefined : localize);
                if (made !== null) {
                    mkdirSync(dirname(path), { recursive: true });
                    writeFileSync(path.replace(/\.qb$/i, ".ts"), made.ts);
                    if (made.json !== null) writeFileSync(path.replace(/\.qb$/i, ".json"), made.json);
                    declare(path.replace(/\.qb$/i, ".json"), made, !source.toLowerCase().startsWith("data\\levels\\"));
                    continue;
                }
                failed.push(`${rel(folder)}\\${entry.name}`);
                continue; // (no .qb: the game reads none - the file isn't loaded, an error in its log)
            }
            mkdirSync(dirname(path), { recursive: true });
            writeFileSync(path, data);
        }
    };
    for (const name of archives) {
        if (!/\.(prx|pre)$/i.test(name)) continue;
        const stem = name.replace(/\.[^.]+$/, "");
        unpackInto(readFileSync(backedUp(name)), join(pre, stem), stem);
        save();
    }

    // The loose .qb files: Data's and the overlays', each a .ts where it was - its text as tokens too (but a loose
    // file an archive's copy replaces below, and the check's).
    for (const folder of scriptFolders(root)) {
        const sources = careerSourceScripts(join(root, folder));
        for (const path of walk(join(root, folder))) {
            if (!/\.qb$/i.test(path) || path.toLowerCase().startsWith(pre.toLowerCase())) continue;
            if (sources.some((s) => path.toLowerCase().startsWith(s))) continue; // (a source game's, left as it is)
            const name = relative(join(root, folder), path).replace(/\//g, "\\").toLowerCase();
            const source = `${folder}\\${name}`;
            // (Anteara Mod - the overlay's anteara folder - is English only: its text stays in its scripts)
            const english = folder.toLowerCase() === "thug2-decomp-data" && name.startsWith("anteara\\");
            const plain = (folder === "Data" && archiveScripts.has(name)) || notLocalised(name) || english;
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
            move(path); // (one that doesn't translate too: the game reads no .qb)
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
    for (const left of localizer.leftOut) console.log(`text not localised (not the same code as English's): ${left}`);

    // No archive at all (not --check: the check runs every version, each archive's in its folder). The game reads a
    // loaded archive's copy of a file before the loose one and loads each archive before its files - qb_scripts at boot,
    // a level's archives as the level loads -, so every file goes where its name says in Data (levels\bo\BO.scn.xbx,
    // sounds\pcm\..., scripts\...), the archive's copy over a loose one that differs (the loose scripts' debug prints,
    // two of Training's textures); the archive folders go. A name two archives hold differently stays in its folder.
    // With no archive file and no folder, both loaders load nothing
    // (archive.cpp, packs.cpp) and the game reads the files loose.
    if (!check) {
        const made = new Set(record.made.map((m) => m.toLowerCase()));
        const placed = new Map<string, Buffer>(); // (by name in Data, lower case)
        for (const folder of record.folders) {
            if (/.(fr|de)$/i.test(folder)) continue;
            for (const path of walk(join(root, folder))) {
                const inData = relative(join(root, folder), path);
                const key = inData.toLowerCase();
                const data = readFileSync(path);
                const before = placed.get(key);
                if (before) {
                    if (before.equals(data)) rmSync(path);
                    continue;
                }
                placed.set(key, data);
                const target = join(root, "Data", inData);
                if (!existsSync(target)) make(target, data);
                else if (made.has(rel(target).toLowerCase())) writeFileSync(target, data);
                else if (!readFileSync(target).equals(data)) {
                    move(target);
                    make(target, data);
                }
                rmSync(path);
            }
            save();
        }
        // (the folders left empty)
        const prune = (path: string): boolean => {
            const empty = readdirSync(path).every((n) => statSync(join(path, n)).isDirectory() && prune(join(path, n)));
            if (empty) rmSync(path, { recursive: true });
            return empty;
        };
        for (const folder of record.folders) if (existsSync(join(root, folder))) prune(join(root, folder));
        save();
    }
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
    if (pbr.generator !== "none") {
        const maps = makeSurfaceMaps(root, {
            models: "also", // (added for the characters: their maps too - used only with [Graphics] rt_characters)
        });
        record.made.push(...maps.made);
        save();
    }
    writeFileSync(
        join(root, BACKUP, "README.txt"),
        "The game's archives and .qb scripts (and the loose files the archives' copies replaced), moved here by\r\n" +
            "tools/qbjs/unpack_game.ts: the game runs from loose files and .ts scripts (ts_scripts=1).\r\n" +
            "To put everything back: node tools/qbjs/unpack_game.ts --game <this game folder> --restore\r\n",
    );
    for (const script of triggers.failed) console.log(`trigger data not made (not declared): ${script}`);
    for (const script of triggers.randomDependent) console.log(`WARNING - trigger data depends on a Random: ${script}`);
    return { record, failed, different };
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
            `unpacked: ${record.moved.length} files moved to ${BACKUP}, ${record.made.length} files made (the .ts and the ` +
                `archives' files, loose)`,
        );
        if (failed.length) process.exitCode = 1;
    }
}
