// NOT ORIGINAL - start the game straight into the level editor (src/game/front_end/start_level.h: `-edit <level>`).
//
//   node tools/game/edit_level.ts                     the installed levels, by game (as --list)
//   node tools/game/edit_level.ts --list              the same - prints only
//   node tools/game/edit_level.ts <level>             THUG2 started with -edit <level>: the editor mode, the level
//                                                     editor opened in that level once it is up
//   [--game <folder>]                                 default C:\Games\THUG2 (a stock install: its Game folder)
//
// <level>: a level's load script without Load_ (foun, z_ma, BO, TR...) or with it, as the list shows it. The levels
// are the ones the game knows: the data overlay's Levels.qb (tools/pipeline/menu_level/make_menu_level.ts: THUG2's own, the
// skate shop, TEST LEVEL and the ported levels), else the game's own Data\scripts\game\Levels.qb; the ported levels'
// games come from the converters' levels.json files (thug2-level-converter-core/level_port/ported_levels.ts). A level whose scene file
// isn't there (Default: the PC release ships only its scripts) is left out - the game would refuse it too.
//
// Refuses when a game is already running from that folder (the user may be playing) - it never closes or kills one.
// The game reads nothing from this tool but its command line (-edit starts the game's editor mode: the level editor's
// window, as thug2-editor.exe -edit <level>), and nothing here goes online.

import { execFileSync, spawn } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { readManifest, STAGINGS } from "thug2-level-converter-core/level_port/ported_levels.ts";
import { Name, QbFile, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { member, type QbDataValue, readQbData } from "thug2-level-converter-core/level_port/qb_data.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { GAME_EXE_NAMES, GAME_PROCESS_NAMES, LAUNCH_EXE_NAME } from "thug2-level-converter-core/lib/decomp.ts";
import { getCloseMatches } from "thug2-level-converter-core/lib/difflib.ts";
import { findInstall } from "thug2-level-converter-core/lib/install.ts";
import { ensureWorkspaceMuted } from "./workspace_ini.ts";

const USAGE = `usage: edit_level.ts [-h] [--game GAME] [--list] [level]

Start THUG2 straight into the level editor in a level (-edit <level>), or list the installed levels.

positional arguments:
  level        a level's load script, with or without Load_ (foun, z_ma, BO, Load_TR)

options:
  -h, --help   show this help message and exit
  --game GAME  the game folder (default C:\\Games\\THUG2): the install root or its Game folder
  --list       only list the installed levels`;

const EXE_NAMES = GAME_EXE_NAMES; // (tools/game/game_exe.ps1's order)
const OVERLAY = "thug2-decomp-data";
// Not editor levels: the front end, and the park editor's created park.
const SKIPPED = new Set(["load_mainmenu", "load_sk5ed"]);

export interface Level {
    load: string; // the load script's name without Load_ (what -edit takes)
    name: string; // the level structure's name= ("Boston", "Foundry")
    game: string; // "THUG2", or the ported level's game ("THPS3", "THPS4", "THUG1", "THAW")
    installed: boolean;
}

// The game folder: `folder` itself or its Game folder (a stock install) - thug2-level-converter-core/lib/install.ts; `folder` (without
// trailing separators) when neither holds THUG2.
export function resolveGameFolder(folder: string): string {
    return findInstall(folder, "thug2") ?? folder.replace(/[\\/]+$/, "");
}

export function findExe(folder: string, exists: (p: string) => boolean = fs.existsSync): string | null {
    for (const name of EXE_NAMES) {
        const exe = path.join(folder, name);
        if (exists(exe)) return exe;
    }
    return null;
}

// The exe to start in a game folder: the game built from the decomp's source (thug2-decomp.exe), or null.
export function findLaunchExe(folder: string, exists: (p: string) => boolean = fs.existsSync): string | null {
    const exe = path.join(folder, LAUNCH_EXE_NAME);
    return exists(exe) ? exe : null;
}

// The game folder's exe to start, or the reason there is none (for exitWith).
export function launchExeOrError(given: string, game: string): { exe: string } | { error: string } {
    if (!findExe(game))
        return { error: `no game exe (the reference build or THUG2.exe) in ${given} (nor in its Game folder)` };
    const exe = findLaunchExe(game);
    if (!exe)
        return {
            error: `no ${LAUNCH_EXE_NAME} in ${game}: build it and copy it in with its DLLs (the decomp's README, "Running")`,
        };
    return { exe };
}

function text(file: QbFile, value: unknown): string | null {
    if (typeof value === "string") return value;
    if (value instanceof Name) return file.names.get(value.value) ?? null;
    return null;
}

// The levels of a Levels.qb (structures with a load_script), in file order. `ported`: lower-case load name -> game;
// `sceneThere(level)`: whether levels\<level>\<level>.scn.xbx is installed (asked only for levels without a scene
// pre - as the game's begin_level::scene_installed).
export function levelsOf(
    file: QbFile,
    ported: ReadonlyMap<string, string>,
    sceneThere: (level: string) => boolean,
): Level[] {
    const levels: Level[] = [];
    const seen = new Set<string>();
    for (const [, value] of file.globals) {
        if (!(value instanceof Struct)) continue;
        const loadScript = text(file, value.get("load_script"));
        if (!loadScript || !/^load_/i.test(loadScript)) continue;
        const key = loadScript.toLowerCase();
        if (SKIPPED.has(key) || seen.has(key)) continue;
        seen.add(key);
        const load = loadScript.slice(5);
        const scene = text(file, value.get("level"));
        const installed = value.get("scnpre") !== undefined || (scene !== null && sceneThere(scene));
        const name = text(file, value.get("name")) ?? load;
        levels.push({ load, name, game: ported.get(load.toLowerCase()) ?? "THUG2", installed });
    }
    return levels;
}

// The level `wanted` names (with or without Load_, any case), or null.
export function findLevel(levels: readonly Level[], wanted: string): Level | null {
    const key = wanted.replace(/^load_/i, "").toLowerCase();
    return levels.find((l) => l.load.toLowerCase() === key) ?? null;
}

// The list as printed: THUG2's levels first, then each ported game's, the installed ones only.
export function formatList(levels: readonly Level[]): string[] {
    const games: string[] = [];
    for (const level of levels) if (!games.includes(level.game)) games.push(level.game);
    games.sort((a, b) => (a === "THUG2" ? -1 : b === "THUG2" ? 1 : 0));
    const lines: string[] = [];
    for (const game of games) {
        const mine = levels.filter((l) => l.game === game && l.installed);
        if (!mine.length) continue;
        lines.push(`${game === "THUG2" ? "THUG2 (its own, and the overlay's)" : `${game} (ported)`} - ${mine.length}:`);
        const width = Math.max(...mine.map((l) => l.load.length));
        for (const level of mine) lines.push(`  ${level.load.padEnd(width)}  ${level.name}`);
    }
    const missing = levels.filter((l) => !l.installed).map((l) => l.load);
    if (missing.length) lines.push(`(not installed - no scene file - left out: ${missing.join(", ")})`);
    return lines;
}

// The levels of a Levels.json (the script's data once the game runs TypeScript scripts - thug2-level-converter-core's level_port/qb_data.ts:
// `[features] ts_scripts=1` installs keep no Levels.qb): the same rule as levelsOf, its translated texts read through
// the language file (`text`).
export function levelsOfData(
    json: string,
    text: (token: string) => string | undefined,
    ported: ReadonlyMap<string, string>,
    sceneThere: (level: string) => boolean,
): Level[] {
    const data = readQbData(json, text);
    const str = (v: QbDataValue | undefined): string | null => {
        if (!v) return null;
        if (v.type === 3 || v.type === 4) return String.fromCharCode(...v.bytes);
        if (v.type === 13) return data.names.get(v.bits) ?? null;
        return null;
    };
    const levels: Level[] = [];
    const seen = new Set<string>();
    for (const [, value] of data.globals) {
        if (value.type !== 10) continue;
        const loadScript = str(member(value, "load_script"));
        if (!loadScript || !/^load_/i.test(loadScript)) continue;
        const key = loadScript.toLowerCase();
        if (SKIPPED.has(key) || seen.has(key)) continue;
        seen.add(key);
        const load = loadScript.slice(5);
        const scene = str(member(value, "level"));
        const installed = member(value, "scnpre") !== undefined || (scene !== null && sceneThere(scene));
        const name = str(member(value, "name")) ?? load;
        levels.push({ load, name, game: ported.get(load.toLowerCase()) ?? "THUG2", installed });
    }
    return levels;
}

export function readLevels(game: string): { levels: Level[]; source: string } {
    const overlayQb = path.join(game, OVERLAY, "scripts", "game", "Levels.qb");
    const ownQb = path.join(game, "Data", "scripts", "game", "Levels.qb");
    const overlayJson = path.join(game, OVERLAY, "scripts", "game", "Levels.json");
    const ownJson = path.join(game, "Data", "scripts", "game", "Levels.json");
    const qbSource = fs.existsSync(overlayQb) ? overlayQb : ownQb;
    const jsonSource = fs.existsSync(overlayJson) ? overlayJson : ownJson;
    const useJson = !fs.existsSync(qbSource) && fs.existsSync(jsonSource);
    const source = useJson ? jsonSource : qbSource;
    if (!fs.existsSync(source))
        exitWith(
            `no Levels.qb or Levels.json in ${game} (looked for ${overlayQb}, ${ownQb}, ${overlayJson}, ${ownJson})`,
        );
    const ported = new Map<string, string>();
    for (const staging of STAGINGS) {
        for (const entry of readManifest(path.join(game, staging, "levels.json"))?.levels ?? []) {
            ported.set(
                (entry.load ?? entry.level).toLowerCase(),
                entry.game ?? staging.replace("thug2-decomp-", "").toUpperCase(),
            );
        }
    }
    const sceneThere = (level: string): boolean =>
        [path.join(game, "Data"), path.join(game, OVERLAY)].some((root) =>
            fs.existsSync(path.join(root, "levels", level, `${level}.scn.xbx`)),
        );
    if (useJson) {
        const langFile = path.join(game, "Data", "lang", "en.json");
        const lang = fs.existsSync(langFile)
            ? (JSON.parse(fs.readFileSync(langFile, "utf8")) as Record<string, string>)
            : {};
        const text = (token: string): string | undefined => lang[token];
        return { levels: levelsOfData(fs.readFileSync(source, "utf8"), text, ported, sceneThere), source };
    }
    const file = new QbFile(fs.readFileSync(source), path.basename(source), true);
    return { levels: levelsOf(file, ported, sceneThere), source };
}

// Before a start: the last run's test-automation files gone (automation.ps1's Clear-AutomationFiles) - a game started
// here would otherwise run what an earlier run left in thug2-decomp-commands.txt (a `quit`, once anything is added).
export function clearAutomationFiles(game: string): void {
    for (const f of ["thug2-decomp-commands.txt", "thug2-decomp-status.json"])
        fs.rmSync(path.join(game, f), { force: true });
}

// The THUG2 processes' exe paths (null: one whose path can't be read). (`exit 0`: Get-Process finding none still
// fails the command, and execFileSync throws on that.)
export function runningGames(): (string | null)[] {
    const script =
        `Get-Process -Name ${GAME_PROCESS_NAMES.join(", ")} -ErrorAction SilentlyContinue | ` +
        "ForEach-Object { if ($_.Path) { $_.Path } else { '?' } }; exit 0";
    const out = execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", script], {
        encoding: "utf8",
    });
    return out
        .split(/\r?\n/)
        .map((l) => l.trim())
        .filter((l) => l)
        .map((l) => (l === "?" ? null : l));
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            game: { type: "string", default: "C:\\Games\\THUG2" },
            list: { type: "boolean", default: false },
        },
        allowPositionals: true,
    });
    if (positionals.length > 1) {
        process.stderr.write(`${USAGE}\nerror: one level at a time\n`);
        return 2;
    }
    const game = resolveGameFolder(values.game);
    const found = launchExeOrError(values.game, game);
    if ("error" in found) exitWith(found.error);
    const { exe } = found;
    const { levels, source } = readLevels(game);
    const wanted = positionals[0];
    if (values.list || wanted === undefined) {
        print(
            `Levels in ${game} (from ${path.relative(game, source)}) - edit one with: node tools/game/edit_level.ts <level>`,
        );
        for (const line of formatList(levels)) print(line);
        return 0;
    }
    const level = findLevel(levels, wanted);
    if (!level) {
        const close = getCloseMatches(
            wanted.replace(/^load_/i, "").toLowerCase(),
            levels.filter((l) => l.installed).map((l) => l.load.toLowerCase()),
        );
        exitWith(`no level ${wanted} in ${game}${close.length ? ` - did you mean ${close.join(", ")}?` : ""} (--list)`);
    }
    if (!level.installed) exitWith(`${level.load}: its scene file isn't installed - the game can't load it`);
    const here = path.resolve(game).toLowerCase();
    const running = runningGames().filter((p) => p === null || path.dirname(path.resolve(p)).toLowerCase() === here);
    if (running.length) {
        exitWith(
            `THUG2 IS ALREADY RUNNING FROM ${game}${running.includes(null) ? " (or a copy whose folder can't be read)" : ""} - ` +
                "not started (the user may be playing); close it first",
        );
    }
    if (ensureWorkspaceMuted(game)) print(`a workspace: [features] mute_audio=1 (its games always run muted)`);
    clearAutomationFiles(game);
    const child = spawn(exe, ["-edit", level.load], { cwd: game, detached: true, stdio: "ignore" });
    child.unref();
    print(`started ${exe} -edit ${level.load} (${level.name}, ${level.game}; pid ${child.pid ?? "?"})`);
    print(`the level editor opens once the level is up; ${path.join(game, "thug2-decomp.log")} says how it went`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
