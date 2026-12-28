// NOT ORIGINAL - a twin session (tools/physrec/README.md "Twin sessions"): an original game - THUG1, THPS4 or THPS3
// (--game-side, round TWINTH4; THUG1 the default) - and our game started together, playing one pad - each sim frame's
// pad handed from ours to the original for the same frame, the random streams seeded the same on both, a trace from
// each for tools/physrec/twin_compare.ts. What is said of THUG1 below holds for each side (GAME_SIDES: its exe, copy,
// levels, skater career); only THUG1's profile flags are copied (THPS3 / THPS4 have none of THUG1's kind).
//
//   node tools/game/twin.ts [--game-side thug1|thps4|thps3] [--original <copy>] [--original-source <folder>]
//        [--original-level <load script>] [--original-sound] [--original-twin-ini k=v,k=v]
//   node tools/game/twin.ts [--game <folder>] [--thug1 <copy>] [--level nj] [--thug1-level load_nj] [--career]
//        [--session <name>] [--seed <n>] [--rng keyed|frame|epoch|off] [--calls <list>] [--record <file> | --no-record] [--replay <file>]
//        [--monitor N] [--size WxH] [--no-layout] [--shots <folder>] [--shot-seconds 5] [--shot-distance 100]
//        [--no-shots] [--thug1-sound] [--recorder <folder>] [--skater hawk] [--skater-career thug1] [--thug2-skater]
//        [--objects]
// (round TWINTH12) --objects: both sides write O lines - each object's position bits per sim frame (ours'
// -twin-objects, the original's [twin] objects=1) - for twin_bits.ts --objects.
//
// The windows (round T1TWIN2): side by side on one monitor (--monitor: 1, 2... in Windows' order; default the primary),
// THUG1 on the left, ours on the right, each client area 16:9 - both games draw a level at their window's aspect
// (PartyMod's THUG1 too; its front end alone is held at 4:3 with bars) - as large as both fit in the monitor's work
// area with their title bars and frames (measured: the monitor's DPI and Windows' metrics), none over the other.
// --size WxH sets the client areas' size instead. Ours gets -window-rect (this run only; its ini isn't written),
// THUG1 partymod.ini's resolution and the recorder's window_rect.
// The paired shots (--shots, default <game>\twin-shots\<date-time>): both games take a picture of the same sim frame -
// every --shot-seconds of sim frames (0: none), at each epoch's first frame, and when the skaters are more than
// --shot-distance apart (then at twice the distance each time): e<epoch>_f<frame>_<reason>_ours.png / _thug1.png;
// twin_compare.ts --shots puts each pair side by side (_pair.png) and names the pair nearest each difference.
//
// THUG1 runs from a copy (--thug1, default C:\Games\THUG1-twin - made from C:\Games\THUG1\Game the first time, or
// --thug1-source): its partymod.ini is set windowed at --size and the recorder (tools/physrec/build_recorder.cmd's
// out\physrec\recorder) is put in it at its entry point with the twin's physrec-twin.ini. THUG1.exe's own install is
// only read. Ours (--game, default C:\Games\THUG2) starts with -twin and -level. Both go straight into their level in
// free skate (--career: THUG1 in career mode; ours still free skate - start our THUG1 career by hand). Play in our
// window (a pad works in either: ours reads it in the background too); THUG1 takes our pad each frame. The traces:
// <game>\twin-ours.trace and <thug1 copy>\twin\twin-thug1.trace; then
//   node tools/physrec/twin_compare.ts <thug1 trace> <ours trace>
// One skater (round T1SKATER): both games skate --skater (default hawk - THUG1's free skate default, a master_skater_list
// name): THUG1's recorder runs its load_pro_skater name=<skater> before the level; ours starts the level itself
// (-twin-level, not -level) once its main menu settles, in free skate with the THUG1 career's skater layer
// (-twin-career, --skater-career: THUG1's skater scripts, tricks, roster and stats - as the physics replayer's free
// skate runs) and that roster's skater - so both skate THUG1's skater scripts with the same stats, and the drift the
// traces show is the engines'. --thug2-skater: ours keeps THUG2's skater layer and the save's skater (-level, as before).
// Refuses when either game already runs from its folder. Nothing goes online.

import { execFileSync } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { clearAutomationFiles, launchExeOrError, resolveGameFolder, runningGames } from "./edit_level.ts";
import {
    Channel,
    cameraCommand,
    compareObjects,
    differences,
    differencesText,
    iniSection,
    type OriginalRecord,
    overLimits,
    pairPicture,
    parseObjects,
    parseSpots,
    parseTods,
    parseWhere,
    pngSize,
    recorderSpotsText,
    replaceIniSection,
    type Spot,
    settledFile,
    sha256,
    todSuffix,
} from "./twin_spots.ts";
import { ensureWorkspaceMuted, isWorkspace, setIniValue } from "./workspace_ini.ts";

const USAGE = `usage: twin.ts [--game-side thug1|thps4|thps3] [--original COPY] [--original-source FOLDER] [--original-level LOAD]
  [--original-sound] [--original-twin-ini k=v,k=v]
  [--game GAME] [--thug1 COPY] [--thug1-source FOLDER] [--level LEVEL] [--thug1-level LOAD]
  [--career] [--session NAME] [--seed N] [--rng keyed|frame|epoch|off] [--calls LIST] [--record FILE | --no-record] [--replay FILE]
  [--monitor N] [--size WxH] [--no-layout] [--shots FOLDER] [--shot-seconds S] [--shot-distance D] [--no-shots]
  [--thug1-sound] [--thug1-twin-ini k=v,k=v] [--recorder FOLDER] [--skater NAME] [--skater-career ID] [--thug2-skater]
  [--objects]
  [--spots FILE | --ours-only RUN] [--out FOLDER] [--tod LIST] [--settle-frames N] [--graphics-from INI]
  [--hold-frames N] [--lift UNITS]

Start an original game (THUG1, THPS4 or THPS3) and ours side by side, one pad for both, each writing a trace.
--spots / --ours-only: spot pictures instead (tools/game/twin_spots.ts) - the original, then ours, one at a time.`;

// (round TWINTH4) The original games a twin can run: each one's exe (its PartyMod build, as the user's install has it),
// the copy it runs from and the install that copy is made from, the levels both start in (ours' name, the original's
// load script), its skater, the career whose skater layer ours skates (-twin-career) and its front-end levels (no
// epochs there). THUG1's recorder goes in at the entry point (its window and device are made before its main loop);
// THPS3 / THPS4's after the start, as physrec records them (tools/physrec/README.md "Recording").
export interface GameSide {
    name: string;
    exe: string;
    copy: string;
    source: string;
    level: string;
    originalLevel: string;
    skater: string;
    career: string;
    atEntry: boolean;
    profileFlags: boolean;
    frontEndLevels?: string;
    // (round TWINTH20) why --career can't run this game's side: ours skates free skate (with the career's skater layer),
    // and the original's career start holds its skater where ours' free skate doesn't
    noCareer?: string;
    // (round TWINTH21) the game mode of its ported career (the overlay's ported_careers: THPS4's portedcareer): with
    // --career ours starts the level in that mode too (-twin-career-mode - its goals, goal peds and career scripts, as
    // the original's career mode makes them); a side without one: ours skates free skate with the career's skater layer
    careerMode?: string;
    // (round TWINTH22) with --career: the original's career progress (its goals won, goal points, flags - what decides
    // which goal peds, goal objects and pick-ups a level makes) put on ours' career before ours' level starts
    // (-twin-career-progress: the recorder publishes it as the original's level is up - twin_channel.h Side::progress)
    careerProgress?: boolean;
    // (round TWINTH22) with --career: neither game runs the level's intro (the recorder's skip_intro - the original's
    // ShouldRunIntroScript answers false -, ours' -twin-skip-intro): THPS3's career intro holds its skater out of the
    // world for its goals screen and goal cameras, which ours' career start (classic_mode_skip_intro) doesn't play
    skipIntro?: boolean;
}
export const GAME_SIDES: Readonly<Record<string, GameSide>> = {
    thug1: {
        name: "THUG1",
        exe: "THUGPM.exe",
        copy: "C:\\Games\\THUG1-twin",
        source: "C:\\Games\\THUG1\\Game",
        level: "nj",
        originalLevel: "load_nj",
        skater: "hawk",
        career: "thug1",
        atEntry: true,
        profileFlags: true,
    },
    thps4: {
        name: "THPS4",
        exe: "THPS4.exe",
        copy: "C:\\Games\\THPS4-twin1",
        source: "C:\\Games\\THPS4\\Game",
        level: "sch",
        originalLevel: "load_sch",
        skater: "hawk",
        career: "thps4",
        careerMode: "portedcareer",
        careerProgress: true,
        atEntry: false,
        profileFlags: false,
        frontEndLevels: "load_skateshop,load_mainmenu,load_cas,load_sk4ed",
    },
    thps3: {
        name: "THPS3",
        exe: "THPS3.exe",
        copy: "C:\\Games\\THPS3-twin1",
        source: "C:\\Games\\THPS3",
        level: "foun",
        originalLevel: "load_foun",
        skater: "hawk",
        career: "thps3",
        atEntry: false,
        profileFlags: false,
        frontEndLevels: "load_shp,load_skateshop,load_mainmenu,load_cas",
        // (round TWINTH22: --career runs both in THPS3's career - ours in its portedclassic mode -, neither with the
        // level's intro; TWINTH20 refused it - THPS3's intro held its skater while ours skated free skate)
        careerMode: "portedclassic",
        careerProgress: true,
        skipIntro: true,
    },
};

// (round TWINTH22) Ours' career-start options with --career in the side's career mode: the original's progress put on
// ours' career (careerProgress), no level intro (skipIntro).
export function careerStartArgs(side: GameSide): string[] {
    return [...(side.careerProgress ? ["-twin-career-progress"] : []), ...(side.skipIntro ? ["-twin-skip-intro"] : [])];
}

// The recorder's ini for the original's side.
export function twinIni(o: {
    game?: string;
    frontEndLevels?: string;
    level: string;
    gameType: string;
    outDir: string;
    session: string;
    seed: number;
    rng: string;
    calls: string;
    mute: boolean;
    windowDisplay: number;
    windowRect?: ClientRect | null;
    windowBehind?: boolean;
    shots?: string;
    skater?: string;
    skipIntro?: boolean; // (round TWINTH22: the original's ShouldRunIntroScript answers false)
    twinExtra?: string[]; // (key=value lines for [twin]: the proof's test options - test_load_delay_ms, fake_input_from / _to)
}): string {
    return [
        `; written by tools/game/twin.ts - the twin session's ${o.game ?? "THUG1"} side (tools/physrec/README.md)`,
        "[physrec]",
        `out_dir=${o.outDir}`,
        `level=${o.level}`,
        `game_type=${o.gameType}`,
        ...(o.skater ? [`skater=${o.skater}`] : []),
        "record=hotkey",
        `mute=${o.mute ? 1 : 0}`,
        `window_display=${o.windowDisplay}`,
        "skip_movies=1",
        ...(o.skipIntro ? ["skip_intro=1"] : []),
        "",
        "[twin]",
        "on=1",
        `session=${o.session}`,
        `seed=${o.seed}`,
        `rng=${o.rng}`,
        ...(o.calls ? [`calls=${o.calls}`] : []),
        ...(o.frontEndLevels ? [`front_end_levels=${o.frontEndLevels}`] : []),
        ...(o.windowRect ? [`window_rect=${rectText(o.windowRect)}`] : []),
        ...(o.windowBehind ? ["window_behind=1"] : []),
        ...(o.shots ? [`shots=${o.shots}`] : []),
        "end_with_host=1",
        ...(o.twinExtra ?? []),
        "",
    ].join("\r\n");
}

// Our side's level start: -level (THUG2's skater layer, the save's skater), or (round T1SKATER) the twin's own start
// with a career's skater layer and a roster skater - the same skater as THUG1's side.
// (round TWINTH21) `careerMode`: the career's own game mode (-twin-career-mode) - the level in the career, not free skate.
export function ourLevelArgs(
    level: string,
    one: { career: string; skater: string; careerMode?: string | undefined } | null,
): string[] {
    if (one === null) return ["-level", level];
    const args = ["-twin-level", level, "-twin-career", one.career, "-twin-skater", one.skater];
    return one.careerMode ? [...args, "-twin-career-mode", one.careerMode] : args;
}

// (round TWIN6) The career's numbered flags for our side (-twin-flags): `<number> <name>` lines from its converted
// global_flags.qb (<game>\thug2-decomp-<career>\careers\<career>_scripts) - THUG1's profile flags are bits by number,
// the career's by name; at each epoch's start ours copies THUG1's into its career's (src/devtools/twin.cpp copy_flags).
export function flagNumbersText(globalFlagsQb: Buffer): string {
    const f = new qb.QbFile(globalFlagsQb, "global_flags.qb", false);
    const lines: string[] = [];
    for (const [k, v] of f.globals) {
        const name = f.names.get(k.value);
        if (typeof v === "number" && name !== undefined) lines.push(`${v} ${name}`);
    }
    return lines.length ? `${lines.join("\r\n")}\r\n` : "";
}
export function careerFlagsFile(game: string, career: string): string {
    return path.join(game, `thug2-decomp-${career}`, "careers", `${career}_scripts`, "global_flags.qb");
}

// (round TWIN18) The source game's names of scripts a converter renamed: the twin keys each random consumer by its
// script's name as THUG1 has it (src/devtools/twin.cpp source_name_of), and a converter that splits a script by game
// mode keeps the source's code under another name and calls it from a script of the source's name -
// `script <name> { if InNetGame { <net's> <...> } else { <source's> <...> } }` (thug2-thug1-level-converter's netSplit:
// THUG1's as THUG1_<name>, THUGPRO's as THUGPRO_<name>). Found by that form, never by a name: every such script of a
// converted .qb gives a line `<the else branch's script> <name>` (names as the file has them). The career layers'
// copies (thug1_set_<name>...) are the game's to name: career_moves.h layer_name_of.
const IF_TOKENS: ReadonlySet<number> = new Set([0x25, 0x47]); // if / fast if
const ELSE_TOKENS: ReadonlySet<number> = new Set([0x26, 0x48]); // else / fast else
const ENDIF = 0x28;
const NAME = 0x16;
const ALL_ARGS = 0x2c; // <...>
export function dispatchedNames(f: qb.QbFile): [number, number][] {
    const IN_NET_GAME = qb.checksum("InNetGame");
    const call = (s: qb.Statement | undefined): number | null =>
        s?.length === 2 && s[0]![0] === NAME && s[1]![0] === ALL_ARGS ? s[0]![1].readUInt32LE(0) : null;
    const out: [number, number][] = [];
    for (const [name, body] of f.scripts) {
        if (body.length !== 5) continue;
        const [test, net, otherwise, other, end] = body;
        if (test?.length !== 2 || !IF_TOKENS.has(test[0]![0]) || test[1]![0] !== NAME) continue;
        if (test[1]![1].readUInt32LE(0) !== IN_NET_GAME) continue;
        if (otherwise?.length !== 1 || !ELSE_TOKENS.has(otherwise[0]![0])) continue;
        if (end?.length !== 1 || end[0]![0] !== ENDIF) continue;
        const [a, b] = [call(net), call(other)];
        if (a === null || b === null || a === b || b === name) continue;
        out.push([b, name]);
    }
    return out;
}
// The `<ours> <source>` lines for -twin-names from a converted folder's levels (<folder>\levels\<l>\*.qb): names as the
// files have them (a name no file has written as its checksum, 0x........ - the game reads either).
export function sourceNamesText(convertedFolder: string): string {
    const levels = path.join(convertedFolder, "levels");
    if (!fs.existsSync(levels)) return "";
    const lines = new Map<number, string>();
    for (const level of fs.readdirSync(levels).sort()) {
        const dir = path.join(levels, level);
        if (!fs.statSync(dir).isDirectory()) continue;
        for (const file of fs.readdirSync(dir).sort()) {
            if (!file.toLowerCase().endsWith(".qb")) continue;
            let f: qb.QbFile;
            try {
                f = new qb.QbFile(fs.readFileSync(path.join(dir, file)), file, true);
            } catch (e) {
                print(
                    `twin names: ${level}\\${file} not read (${e instanceof Error ? e.message : String(e)}) - skipped`,
                );
                continue;
            }
            const text = (v: number) => f.names.get(v) ?? `0x${(v >>> 0).toString(16).padStart(8, "0")}`;
            for (const [ours, source] of dispatchedNames(f)) lines.set(ours, `${text(ours)} ${text(source)}`);
        }
    }
    return lines.size ? `${[...lines.values()].join("\r\n")}\r\n` : "";
}

// (round TWINTH23) The career's own scripts the converter renamed by its script_prefix (careers/<career>.json, e.g.
// THPS4's "thps4_": thps4_GenericProWaiting for the source's GenericProWaiting) as `<ours> <source>` lines, from the
// names of the converted levels' *.qb (the career copies define them: levels/sch/sch_career.qb) - so their keyed random
// streams key by the source's name (in sch the goal peds' GenericProWaiting / ped_walking_wave /
// GenericPro_PlayAnim_and_vo drew under ours' names). "" without a prefix.
export function careerPrefixNamesText(convertedFolder: string, career: string): string {
    const json = path.join(convertedFolder, "careers", `${career}.json`);
    if (!fs.existsSync(json)) return "";
    const prefix = (JSON.parse(fs.readFileSync(json, "utf8")) as { script_prefix?: string }).script_prefix;
    const levels = path.join(convertedFolder, "levels");
    if (!prefix || !fs.existsSync(levels)) return "";
    const files = fs
        .readdirSync(levels)
        .sort()
        .map((level) => path.join(levels, level))
        .filter((dir) => fs.statSync(dir).isDirectory())
        .flatMap((dir) =>
            fs
                .readdirSync(dir)
                .sort()
                .filter((file) => file.toLowerCase().endsWith(".qb"))
                .map((file) => path.join(dir, file)),
        );
    // (the names table's entries read straight from the bytes - 0x2B, the checksum, the text and a 0: the source games'
    // own script files there don't all parse as THUG2's)
    const lines = new Map<number, string>();
    const want = Buffer.from(prefix, "latin1");
    for (const file of files) {
        const b = fs.readFileSync(file);
        for (let at = b.indexOf(want); at >= 0; at = b.indexOf(want, at + 1)) {
            const end = b.indexOf(0, at);
            if (at < 5 || b[at - 5] !== 0x2b || end < 0) continue;
            const name = b.subarray(at, end).toString("latin1");
            if (name.length > prefix.length && /^[\w]+$/.test(name)) {
                lines.set(b.readUInt32LE(at - 4), `${name} ${name.slice(prefix.length)}`);
            }
        }
    }
    return lines.size ? `${[...lines.values()].join("\r\n")}\r\n` : "";
}

// (round TWINTH22) The career framework's `<ours> <source>` lines the pipeline writes into the overlay
// (thug2-content-pipeline ported_careers.ts SOURCE_NAMES_FILE: ported_career_cash_icon init_cash_icon...), "" without one.
export const FRAMEWORK_NAMES_FILE = "source_names.txt";
export function frameworkNamesText(overlay: string): string {
    const file = path.join(overlay, FRAMEWORK_NAMES_FILE);
    if (!fs.existsSync(file)) {
        print(
            `twin names: no ${file} (an overlay older than round TWINTH22) - the framework's scripts keep ours' names`,
        );
        return "";
    }
    const lines = fs
        .readFileSync(file, "utf8")
        .split(/\r?\n/)
        .filter((l) => /^\S+ \S+$/.test(l));
    return lines.length ? `${lines.join("\r\n")}\r\n` : "";
}

// --- the channel's version (round T1TWIN3) ---
// Both programs carry the text THUG-TWIN-CHANNEL-VERSION=<n>; (src/devtools/twin_channel.h kVersionStamp): our game's
// exe and the recorder's DLL. A pair that disagrees would run with no twin at all (the game logs "another version" and
// is off), so the launcher compares them first. A file with no stamp is older than the stamps (version 2 or less).
export function channelVersionOf(bytes: Buffer): number | null {
    const at = bytes.indexOf("THUG-TWIN-CHANNEL-VERSION=", 0, "latin1");
    if (at < 0) return null;
    const match = /^THUG-TWIN-CHANNEL-VERSION=(\d+);/.exec(bytes.subarray(at, at + 40).toString("latin1"));
    return match ? Number(match[1]) : null;
}
// The refusal's text, or null when the two agree.
export function channelMismatch(
    game: { name: string; version: number | null },
    recorder: { name: string; version: number | null },
): string | null {
    if (game.version !== null && game.version === recorder.version) return null;
    const show = (v: number | null) =>
        v === null ? "no version stamp (older than the stamps)" : `channel version ${v}`;
    return (
        `the twin's two halves don't match: ${game.name} has ${show(game.version)}, ${recorder.name} has ${show(recorder.version)}. ` +
        (game.version === null || (recorder.version !== null && game.version < recorder.version)
            ? "Install a newer game build (the one that has the twin's current channel)."
            : "Rebuild and install the recorder: tools\\physrec\\build_recorder.cmd, then --recorder <its out folder>.") +
        " Nothing was started."
    );
}

// --- the side-by-side layout ---
export interface ClientRect {
    x: number;
    y: number;
    width: number;
    height: number;
}
export interface MonitorInfo {
    primary: boolean;
    workX: number;
    workY: number;
    workW: number;
    workH: number;
    dpi: number;
    caption: number; // SM_CYCAPTION at the monitor's DPI
    frameX: number; // SM_CXSIZEFRAME
    frameY: number; // SM_CYSIZEFRAME
    pad: number; // SM_CXPADDEDBORDER
}
export const rectText = (r: ClientRect) => `${r.x},${r.y},${r.width},${r.height}`;

// The two client areas, THUG1's (left) and ours (right): `aspect` (width / height), as large as fit side by side in
// the work area with each window's frame and title bar, centred in its half - or `size` (both that size), centred the
// same way when it fits.
export function sideBySide(
    monitor: MonitorInfo,
    aspect: number,
    size?: { width: number; height: number },
): { thug1: ClientRect; ours: ClientRect } {
    const border = monitor.frameX + monitor.pad;
    const top = monitor.caption + monitor.frameY + monitor.pad;
    const half = Math.floor(monitor.workW / 2);
    let width: number;
    let height: number;
    if (size) {
        ({ width, height } = size);
    } else {
        width = half - 2 * border;
        height = Math.floor(width / aspect);
        const most = monitor.workH - top - border;
        if (height > most) {
            height = most;
            width = Math.floor(height * aspect);
        }
    }
    width -= width % 2;
    height -= height % 2;
    const y = monitor.workY + top + Math.max(0, Math.floor((monitor.workH - top - border - height) / 2));
    const left = (slot: number): number =>
        monitor.workX + slot * half + border + Math.max(0, Math.floor((half - 2 * border - width) / 2));
    return { thug1: { x: left(0), y, width, height }, ours: { x: left(1), y, width, height } };
}

// The monitors as Windows has them (per-monitor DPI aware: desktop pixels), with the frame metrics at each one's DPI.
export function readMonitors(): MonitorInfo[] {
    const script = `Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class TwinMonitors {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int l, t, r, b; }
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct INFO { public int cb; public RECT mon; public RECT work; public uint flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string dev; }
  public delegate bool Proc(IntPtr h, IntPtr dc, ref RECT r, IntPtr d);
  [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, Proc p, IntPtr d);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern bool GetMonitorInfo(IntPtr h, ref INFO i);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr h, int t, out uint x, out uint y);
  [DllImport("user32.dll")] static extern int GetSystemMetricsForDpi(int i, uint dpi);
  public static string List() {
    SetThreadDpiAwarenessContext(new IntPtr(-4));
    var o = new List<string>();
    EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr h, IntPtr dc, ref RECT r, IntPtr d) => {
      var i = new INFO(); i.cb = Marshal.SizeOf(i); GetMonitorInfo(h, ref i);
      uint dx, dy; GetDpiForMonitor(h, 0, out dx, out dy);
      o.Add(String.Format("{{\\"primary\\":{0},\\"workX\\":{1},\\"workY\\":{2},\\"workW\\":{3},\\"workH\\":{4},\\"dpi\\":{5},\\"caption\\":{6},\\"frameX\\":{7},\\"frameY\\":{8},\\"pad\\":{9}}}",
        (i.flags & 1) != 0 ? "true" : "false", i.work.l, i.work.t, i.work.r - i.work.l, i.work.b - i.work.t, dx,
        GetSystemMetricsForDpi(4, dx), GetSystemMetricsForDpi(32, dx), GetSystemMetricsForDpi(33, dx), GetSystemMetricsForDpi(92, dx)));
      return true; }, IntPtr.Zero);
    return "[" + String.Join(",", o) + "]";
  }
}
'@
[TwinMonitors]::List()`;
    // (-EncodedCommand: the script's quotes reach PowerShell as written)
    const encoded = Buffer.from(script, "utf16le").toString("base64");
    const out = execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-EncodedCommand", encoded], {
        encoding: "utf8",
    });
    return JSON.parse(out.trim()) as MonitorInfo[];
}

// partymod.ini set windowed at the size (its other settings kept) - and (round T1TWININPUT) UsePS2Controls off: PartyMod's
// PS2 controls patch THUG.exe's ten two-trigger tests (acid drops, break vert, the spine transfer, recover in air,
// walking's acid drop) into "either" in memory, and pick the PS2 trick triggers (Trigger, not Xbox_Trigger); our side
// runs a twin under the source game's own rules (src/game/rider/controls.h source_input_rules: both triggers), so THUG1
// runs its exe's own tests too. (A session with THUG1's UsePS2Controls=1 against ours' 0 desynced at a spine transfer: THUG1
// took L2 alone a frame before ours had both.)
export function windowedPartymod(text: string, width: number, height: number): string {
    let out = setIniValue(text, "Miscellaneous", "UsePS2Controls", "0");
    out = setIniValue(out, "Graphics", "Windowed", "1");
    out = setIniValue(out, "Graphics", "Borderless", "0");
    out = setIniValue(out, "Graphics", "ResolutionX", String(width));
    return setIniValue(out, "Graphics", "ResolutionY", String(height));
}

// (round TWIN10) Our bindings - the effective ones: the ini's value, else the game's default (src/engine/pad_input/
// sdl_input.cpp load_key_binds / load_pad_binds; SDL 2 scan codes, PartyMod's controller numbers) - for every binding
// THUG1's PartyMod reads. ([Keybinds] Caveman has no THUG1 binding: see sharedBindings.)
export const OUR_KEY_DEFAULTS: Readonly<Record<string, number>> = {
    Pause: 40,
    ViewToggle: 9,
    SwivelLock: 53,
    Focus: 88,
    Grind: 96,
    Grab: 94,
    Ollie: 90,
    Flip: 92,
    SpinLeft: 89,
    SpinRight: 91,
    Nollie: 95,
    Switch: 97,
    Right: 7,
    Left: 4,
    Forward: 26,
    Backward: 22,
    Feeble: 225,
    CameraRight: 85,
    CameraLeft: 84,
    CameraUp: 87,
    CameraDown: 86,
    ItemRight: 15,
    ItemLeft: 13,
    ItemUp: 12,
    ItemDown: 14,
};
export const OUR_PAD_DEFAULTS: Readonly<Record<string, number>> = {
    Pause: 6,
    ViewToggle: 4,
    SwivelLock: 8,
    Focus: 7,
    Grind: 3,
    Grab: 1,
    Ollie: 0,
    Flip: 2,
    SpinLeft: 9,
    SpinRight: 10,
    Nollie: 22,
    Switch: 21,
    Right: 14,
    Left: 13,
    Forward: 11,
    Backward: 12,
    MovementStick: 0,
    CameraStick: 1,
};

// An ini's integer value in [section] (the first key=value line there; undefined without one or not a number).
export function iniInt(text: string, section: string, key: string): number | undefined {
    let current = "";
    for (const raw of text.split(/\r?\n/)) {
        const line = raw.replace(/;.*$/, "").trim();
        const h = /^\[(.+)\]$/.exec(line);
        if (h) {
            current = h[1]!.trim().toLowerCase();
            continue;
        }
        const kv = /^([^=]+?)\s*=\s*(-?\d+)\s*$/.exec(line);
        if (current === section.toLowerCase() && kv && kv[1]!.toLowerCase() === key.toLowerCase()) return Number(kv[2]);
    }
    return undefined;
}

// (round TWIN10) THUG1's partymod.ini given our bindings, so a key or a button gives the same pad in either window. While
// THUG1's window has the focus its recorder publishes THUG1's own devices' pad and ours merges it into the frame's pad
// for both games (round T1TWIN3: src/devtools/twin.cpp merge_pads, the trace's "passes with THUG1's input"); THUG1's
// PartyMod read the keyboard by its own [Keybinds] - the user's session 20261224-133743 had 1508 passes so (its 1448
// sim frames all), with THUG1's SpinLeft=A / SpinRight=S (and Nollie=A / Switch=S): stepping off the board took A or S,
// Tab (our SpinLeft) in ours - which window had the focus at the start decided the mapping. Both games' controls are
// the same build of PartyMod's but for one difference ours made (sdl_input.cpp read_key_shoulders, UsePS2Controls off):
// our keyboard's spin left gives the Xbox pad's black, spin right white - THUG1's PartyMod the other way round (the
// session's pads: A in THUG1's window gave white + L1/L2) - so THUG1's SpinLeft / SpinRight take our SpinRight /
// SpinLeft keys. The controller's are the same way round in both (read_pad_shoulders): copied as they are. Our
// [Keybinds] Caveman (black in ours) has no binding in THUG1's PartyMod: in THUG1's window that key does nothing (our
// SpinLeft key does the same there). A controller number THUG1's PartyMod hasn't (ours: 23-27, SDL 3's MISC2-MISC6)
// is left as THUG1's and listed in `unshared`.
export function sharedBindings(thug1Text: string, oursText: string, unshared: string[] = []): string {
    let out = thug1Text;
    const swap: Record<string, string> = { SpinLeft: "SpinRight", SpinRight: "SpinLeft" };
    for (const [key, fallback] of Object.entries(OUR_KEY_DEFAULTS)) {
        const from = swap[key] ?? key;
        const value = iniInt(oursText, "Keybinds", from) ?? OUR_KEY_DEFAULTS[from] ?? fallback;
        out = setIniValue(out, "Keybinds", key, String(value));
    }
    for (const [key, fallback] of Object.entries(OUR_PAD_DEFAULTS)) {
        const value = iniInt(oursText, "Gamepad", key) ?? fallback;
        if (value > 22) {
            unshared.push(`[Gamepad] ${key}=${value}`);
            continue;
        }
        out = setIniValue(out, "Gamepad", key, String(value));
    }
    return out;
}

// A program started on its own (PowerShell's Start-Process: it outlives this script and the console it came from), with
// these variables added to its environment: its process id.
export function startDetached(exe: string, args: string[], cwd: string, env: Record<string, string>): string {
    const quote = (text: string) => `'${text.replace(/'/g, "''")}'`;
    const list = args.map((a) => quote(/[\s"]/.test(a) ? `"${a.replace(/"/g, '\\"')}"` : a)).join(",");
    const script =
        `$p = Start-Process -FilePath ${quote(exe)} -WorkingDirectory ${quote(cwd)}` +
        `${args.length ? ` -ArgumentList @(${list})` : ""} -PassThru; $p.Id`;
    return execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", script], {
        encoding: "utf8",
        env: { ...process.env, ...env },
    }).trim();
}

// (round T1TWIN4) Where the session's pads are written (--record), "" for none: every session keeps them by default
// (<game>\twin-pads\<stamp>.pads) so that a divergence can be replayed - not when replaying, nor with --no-record.
export function padsPath(
    o: { record?: string | undefined; noRecord?: boolean | undefined; replay?: string | undefined },
    game: string,
    stamp: string,
): string {
    if (o.record) return path.resolve(o.record);
    if (o.noRecord || o.replay) return "";
    return path.join(game, "twin-pads", `${stamp}.pads`);
}

// --- (round TWINSPOT) spot pictures (tools/game/twin_spots.ts) ---
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const exeRunsFrom = (folder: string, exe: string) =>
    runningGames().some((p) => p !== null && path.resolve(p).toLowerCase() === path.join(folder, exe).toLowerCase());
function processAlive(pid: number): boolean {
    try {
        process.kill(pid, 0);
        return true;
    } catch (e) {
        return (e as NodeJS.ErrnoException).code === "EPERM"; // (not ours to signal: there all the same)
    }
}
function stampNow(): string {
    const now = new Date();
    const two = (n: number) => String(n).padStart(2, "0");
    return `${now.getFullYear()}${two(now.getMonth() + 1)}${two(now.getDate())}-${two(now.getHours())}${two(now.getMinutes())}${two(now.getSeconds())}`;
}
// The original's own process (the injector starts it and leaves): found by its exe's path.
function originalPid(copy: string, exe: string): number | null {
    const script =
        `Get-Process -Name '${exe.replace(/\.exe$/i, "")}' -ErrorAction SilentlyContinue | ` +
        `Where-Object { $_.Path -eq '${path.join(copy, exe).replace(/'/g, "''")}' } | ForEach-Object { $_.Id }; exit 0`;
    const out = execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", script], {
        encoding: "utf8",
    });
    const id = Number(out.trim().split(/\s+/)[0]);
    return Number.isFinite(id) && id > 0 ? id : null;
}

async function runSpots(o: {
    side: GameSide;
    values: Record<string, string | boolean | undefined>;
    exe: string;
    game: string;
    copy: string;
    source: string;
    level: string;
    originalLevel: string;
    skater: string;
    career: string;
    inject: string;
    asked: { width: number; height: number };
}): Promise<number> {
    const v = o.values as Record<string, string | undefined>;
    const tods = parseTods(v.tod);
    const settle = Number(v["settle-frames"]);
    if (!(settle >= 1 && settle <= 3600)) exitWith(`--settle-frames ${v["settle-frames"]}: 1 to 3600`);
    const oursOnly = v["ours-only"] ? path.resolve(v["ours-only"]) : null;
    const run = oursOnly ?? path.resolve(v.out ?? path.join(o.game, "twin-spots", stampNow()));
    const out = oursOnly ? path.resolve(v.out ?? path.join(oursOnly, `ours-${stampNow()}`)) : run;
    const originalDir = path.join(run, "original");
    let spots: Spot[];
    if (oursOnly) {
        if (!fs.existsSync(path.join(oursOnly, "spots.json")))
            exitWith(`--ours-only ${oursOnly}: no spots.json (not a spot run)`);
        spots = JSON.parse(fs.readFileSync(path.join(oursOnly, "spots.json"), "utf8")) as Spot[];
    } else {
        spots = parseSpots(fs.readFileSync(path.resolve(v.spots!), "utf8"));
    }
    fs.mkdirSync(out, { recursive: true });
    const report: string[] = [];
    const say = (line: string) => {
        print(line);
        report.push(line);
    };
    say(
        `spots: ${spots.length} (${spots.map((s) => s.name).join(", ")}) - ${o.side.name} ${o.originalLevel}, ours ${o.level}; out ${out}`,
    );
    // (the windows: the same client size, the original's on the left half's place, ours' on the right's; a workspace's
    // on its second monitor, behind)
    const workspace = isWorkspace(o.game);
    const monitors = readMonitors();
    const index =
        v.monitor !== undefined
            ? Number(v.monitor) - 1
            : workspace && monitors.length > 1
              ? monitors.findIndex((m) => !m.primary)
              : monitors.findIndex((m) => m.primary);
    const monitor = monitors[index];
    if (!monitor) exitWith(`--monitor ${v.monitor}: 1 to ${monitors.length}`);
    const layout = sideBySide(monitor, o.asked.width / o.asked.height, o.asked);
    if (exeRunsFrom(o.game, path.basename(o.exe)) || exeRunsFrom(o.copy, o.side.exe))
        exitWith("a game already runs from one of the folders - not started");

    // 1. the original
    if (!oursOnly) {
        fs.mkdirSync(originalDir, { recursive: true });
        fs.writeFileSync(path.join(run, "spots.json"), `${JSON.stringify(spots, null, 1)}\n`);
        fs.writeFileSync(path.join(originalDir, "spots.txt"), recorderSpotsText(spots));
        if (!fs.existsSync(path.join(o.copy, o.side.exe))) {
            if (!fs.existsSync(path.join(o.source, o.side.exe))) exitWith(`no ${o.side.exe} in ${o.source}`);
            print(`copying ${o.source} to ${o.copy} (once)...`);
            fs.cpSync(o.source, o.copy, { recursive: true });
        }
        const partymod = path.join(o.copy, "partymod.ini");
        const partymodBefore = fs.existsSync(partymod) ? fs.readFileSync(partymod, "utf8") : null;
        fs.writeFileSync(
            partymod,
            // (PlayIntro=0: its intro movies play through DirectShow, not PlayMovie - skip_movies can't skip them, and
            // the game makes no frame until they end)
            setIniValue(
                windowedPartymod(
                    fs.existsSync(partymod) ? fs.readFileSync(partymod, "utf8") : "",
                    o.asked.width,
                    o.asked.height,
                ),
                "Miscellaneous",
                "PlayIntro",
                "0",
            ),
        );
        const ini = path.join(o.copy, "physrec-spots.ini");
        fs.writeFileSync(
            ini,
            [
                `; written by tools/game/twin.ts --spots - ${o.side.name}'s spot pictures (tools/physrec/recorder/twin_spots.h)`,
                "[physrec]",
                `out_dir=${path.join(o.copy, "twin")}`,
                `level=${o.originalLevel}`,
                "game_type=freeskate",
                ...(o.skater ? [`skater=${o.skater}`] : []),
                "record=hotkey",
                "mute=1",
                "window_display=0",
                "skip_movies=1",
                "",
                "[spots]",
                "on=1",
                `file=${path.join(originalDir, "spots.txt")}`,
                `out=${originalDir}`,
                `lift=${v.lift}`,
                `hold_frames=${v["hold-frames"]}`,
                `window_rect=${rectText(layout.thug1)}`,
                `window_behind=${workspace ? 1 : 0}`,
                "quit=1",
                "",
            ].join("\r\n"),
        );
        for (const f of ["done.txt", "refused.txt"]) fs.rmSync(path.join(originalDir, f), { force: true });
        startDetached(
            o.inject,
            [path.join(o.copy, o.side.exe), "--ini", ini, ...(o.side.atEntry ? ["--at-entry"] : [])],
            o.copy,
            {
                SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN: workspace ? "1" : "0",
            },
        );
        say(`${o.side.name}: started with the recorder's spots (${ini})`);
        let pid: number | null = null;
        for (let i = 0; i < 60 && pid === null; ++i) {
            await sleep(500);
            pid = originalPid(o.copy, o.side.exe);
        }
        if (pid === null) exitWith(`${o.side.name} didn't start`);
        const deadline = Date.now() + (180 + 30 * spots.length) * 1000;
        while (processAlive(pid) && Date.now() < deadline) await sleep(1000);
        // (the copy's partymod.ini as it was: the twin sessions keep their own settings)
        if (!processAlive(pid) && partymodBefore !== null) fs.writeFileSync(partymod, partymodBefore);
        if (processAlive(pid)) {
            process.kill(pid);
            exitWith(
                `${o.side.name} didn't finish its spots in time - closed; its log: ${path.join(o.copy, "twin", "physrec_hook.log")}`,
            );
        }
        const refused = path.join(originalDir, "refused.txt");
        if (fs.existsSync(refused)) exitWith(`REFUSED: ${fs.readFileSync(refused, "utf8").trim()}`);
        if (!fs.existsSync(path.join(originalDir, "done.txt")))
            exitWith(
                `${o.side.name} closed before its spots were done - its log: ${path.join(o.copy, "twin", "physrec_hook.log")}`,
            );
        // (this run's part of the recorder's log - it appends)
        const hookLog = fs.readFileSync(path.join(o.copy, "twin", "physrec_hook.log"), "utf8");
        fs.writeFileSync(
            path.join(originalDir, "physrec_hook.log"),
            hookLog.slice(Math.max(0, hookLog.lastIndexOf("--- physrec_hook loaded"))),
        );
        say(`${o.side.name}: ${fs.readFileSync(path.join(originalDir, "done.txt"), "utf8").trim()}`);
    }
    const originals = new Map<string, OriginalRecord>();
    for (const s of spots) {
        const file = path.join(originalDir, `${s.name}_original.json`);
        if (!fs.existsSync(file)) {
            say(`${s.name}: FAILED - no record from ${o.side.name}`);
            continue;
        }
        const rec = JSON.parse(fs.readFileSync(file, "utf8")) as OriginalRecord;
        if (!rec.ok || !rec.camera) {
            say(`${s.name}: FAILED in ${o.side.name} - ${rec.failed ?? "no camera"} - skipped`);
            continue;
        }
        originals.set(s.name, rec);
    }
    if (!originals.size) {
        fs.writeFileSync(path.join(out, "report.txt"), `${report.join("\r\n")}\r\n`);
        exitWith("no spot made a picture in the original - nothing for ours");
    }

    // 2. ours
    const ourIni = path.join(o.game, "thug2-decomp.ini");
    if (v["graphics-from"]) {
        if (!workspace) exitWith("--graphics-from: only into a workspace (its game lock restores the ini)");
        const from = fs.readFileSync(path.resolve(v["graphics-from"]), "utf8");
        fs.writeFileSync(
            ourIni,
            replaceIniSection(fs.readFileSync(ourIni, "utf8"), "Graphics", iniSection(from, "Graphics")),
        );
        say(`ours: [Graphics] from ${path.resolve(v["graphics-from"])}`);
    }
    if (workspace && ensureWorkspaceMuted(o.game)) say("a workspace: [features] mute_audio=1");
    const graphics = iniSection(fs.readFileSync(ourIni, "utf8"), "Graphics");
    clearAutomationFiles(o.game);
    // (the same skater as the original's: its game's ported career's skater layer and roster skater, chosen in the
    // front end before the level - `skater`, devtools/twin.h choose_career_skater; --thug2-skater: the save's skater)
    const sameSkater = !v["thug2-skater"];
    if (sameSkater && (!o.career || !o.skater))
        exitWith(
            `ours has no ${o.side.name} skater to match the original's (the side's profile names no career / skater) - --thug2-skater takes the save's`,
        );
    const ourArgs = [...(sameSkater ? [] : ["-level", o.level]), "-window-rect", rectText(layout.ours)];
    const ourPid = Number(startDetached(o.exe, ourArgs, o.game, {}));
    say(`ours: started ${o.exe} ${ourArgs.join(" ")} (pid ${ourPid})`);
    const channel = new Channel(o.game, () => processAlive(ourPid));
    let good = 0;
    let bad = 0;
    try {
        if (sameSkater) {
            await channel.run("waitfor ready", 300);
            say(`ours: ${await channel.run(`skater ${o.career} ${o.skater}`)} (${o.side.name}'s skater: ${o.skater})`);
            await channel.run(`level ${o.level}`, 300);
        }
        await channel.run(`waitfor level ${o.level}`, 300);
        await channel.run("wait 120", 120);
        await channel.run("console hud off");
        const lights = await channel.run("console lights");
        const lightLevel = /lights: level ([0-9a-f]{8})/i.exec(lights)?.[1];
        const lightFile = lightLevel
            ? path.join(o.game, "thug2-decomp-lights", `${lightLevel.toLowerCase()}.json`)
            : "";
        const lightHash = lightFile && fs.existsSync(lightFile) ? sha256(lightFile) : "";
        say(`ours: ${lights.trim()}${lightHash ? ` - ${lightFile} sha256 ${lightHash}` : " - no light file found"}`);
        for (const s of spots) {
            const orig = originals.get(s.name);
            if (!orig?.camera) continue;
            await channel.run("console measure off");
            await channel.run("camera off");
            // (where the original's skater stood once landed - the original is the truth; the world frozen at once, so
            // ours doesn't roll off it)
            const [x, y, z] = orig.skater.pos;
            const teleport = `teleport ${x} ${y} ${z} ${orig.skater.heading ?? s.heading} board`;
            // (then held there as the original's was - its position put back, no velocity, its own update running so
            // it comes to its idle - and the world frozen; the hold written with the teleport: the channel runs the next
            // line the frame after, waiting for the status file between them let it roll on for several frames)
            const holdFrames = Number(v["hold-frames"]);
            await channel.runAll([teleport, `still ${holdFrames + 30}`]);
            // (the original's moving objects - by id, its node's checksum - held where they were in its picture, those
            // ours has too; the skater's own id, 0, left out)
            const oursObjects = parseObjects(await channel.run("objects"));
            const holds = (orig.objects ?? [])
                .filter(([id]) => id !== 0 && oursObjects.has(id))
                .map(([id, ox, oy, oz]) => `still_object ${id} ${ox} ${oy} ${oz}`);
            if (holds.length) await channel.runAll(holds);
            await channel.run(`wait ${holdFrames}`, holdFrames / 10 + 60);
            // (the world frozen, the holds ended - and the objects put at the original's points once more: an object on a
            // path took its path's point at its last update, and in the frozen world nothing moves it from there)
            await channel.runAll(["console measure on", "still 0", ...holds]);
            await channel.run(cameraCommand(orig.camera));
            for (const tod of tods) {
                if (tod) await channel.run(`console rt tod ${tod}`);
                await channel.run(`wait ${settle}`, settle / 10 + 120);
                const where = parseWhere(await channel.run("where"));
                const stem = `${s.name}${todSuffix(tod)}`;
                const oursPng = path.join(out, `${stem}_ours.png`);
                fs.rmSync(oursPng, { force: true });
                await channel.run(`screenshot ${oursPng}`);
                if (!(await settledFile(oursPng))) throw new Error(`${stem}: our picture wasn't written`);
                const d = differences(orig, where);
                const objectsCompared = compareObjects(
                    orig.objects ?? [],
                    parseObjects(await channel.run("objects")),
                    [0],
                );
                const origPng = path.join(originalDir, orig.picture!);
                const sizes = { original: pngSize(origPng), ours: pngSize(oursPng) };
                const problems = d ? overLimits(d) : ["ours' skater or camera not read"];
                if (sizes.original.width !== sizes.ours.width || sizes.original.height !== sizes.ours.height)
                    problems.push(
                        `picture sizes ${sizes.original.width}x${sizes.original.height} / ${sizes.ours.width}x${sizes.ours.height}`,
                    );
                const folder = problems.length ? path.join(out, "bad") : out;
                fs.mkdirSync(folder, { recursive: true });
                if (problems.length) fs.renameSync(oursPng, path.join(folder, path.basename(oursPng)));
                const oursAt = path.join(folder, path.basename(oursPng));
                fs.copyFileSync(origPng, path.join(folder, `${stem}_original.png`));
                pairPicture(origPng, oursAt, path.join(folder, `${stem}_pair.png`));
                const record = {
                    spot: s,
                    tod: tod || "the level's",
                    ok: problems.length === 0,
                    problems,
                    original: {
                        game: orig.game,
                        skater: orig.skater,
                        character: o.skater,
                        camera: orig.camera,
                        display: orig.display,
                        moving: orig.moving,
                        picture: sizes.original,
                    },
                    ours: {
                        skater: where.skater,
                        character: sameSkater ? `${o.career} ${o.skater}` : "the save's skater",
                        camera: where.camera,
                        build: where.build,
                        tod: tod || "level",
                        graphics,
                        light_file: lightFile,
                        light_file_sha256: lightHash,
                        lights,
                        settle_frames: settle,
                        picture: sizes.ours,
                    },
                    differences: d,
                    objects: objectsCompared,
                };
                fs.writeFileSync(path.join(folder, `${stem}.json`), `${JSON.stringify(record, null, 1)}\n`);
                say(
                    `${stem}: ${problems.length ? `BAD - ${problems.join("; ")}` : "ok"} - ${d ? differencesText(d) : ""}; objects: ${objectsCompared.both} in both (${objectsCompared.apart.length} more than 1 unit apart${objectsCompared.apart.length ? `: ${objectsCompared.apart.map((a) => `${a.id} ${a.units}`).join(", ")}` : ""}), ${objectsCompared.original_only.length} only the original's, ${objectsCompared.ours_only.length} only ours'`,
                );
                if (problems.length) ++bad;
                else ++good;
            }
        }
        await channel.run("console measure off");
        await channel.run("quit", 30).catch(() => "");
    } catch (e) {
        say(`ours: STOPPED - ${e instanceof Error ? e.message : String(e)}`);
        if (processAlive(ourPid)) process.kill(ourPid);
        ++bad;
    }
    for (let i = 0; i < 30 && processAlive(ourPid); ++i) await sleep(1000);
    if (processAlive(ourPid)) process.kill(ourPid);
    fs.copyFileSync(path.join(o.game, "thug2-decomp.log"), path.join(out, "thug2-decomp.log"));
    say(`pairs: ${good} good, ${bad} bad or failed; ${out}`);
    fs.writeFileSync(path.join(out, "report.txt"), `${report.join("\r\n")}\r\n`);
    return bad ? 1 : 0;
}

function main(): number | Promise<number> {
    const { values } = parseCli(USAGE, {
        options: {
            game: { type: "string", default: "C:\\Games\\THUG2" },
            "game-side": { type: "string", default: "thug1" },
            original: { type: "string" },
            "original-source": { type: "string" },
            "original-level": { type: "string" },
            "original-sound": { type: "boolean" },
            "original-twin-ini": { type: "string" },
            thug1: { type: "string" },
            "thug1-source": { type: "string" },
            level: { type: "string" },
            "thug1-level": { type: "string" },
            career: { type: "boolean" },
            session: { type: "string", default: "default" },
            seed: { type: "string", default: "12345" },
            rng: { type: "string", default: "keyed" },
            calls: { type: "string" },
            record: { type: "string" },
            "no-record": { type: "boolean" },
            replay: { type: "string" },
            size: { type: "string" },
            monitor: { type: "string" },
            "no-layout": { type: "boolean" },
            shots: { type: "string" },
            "shot-seconds": { type: "string", default: "5" },
            "shot-distance": { type: "string", default: "100" },
            "no-shots": { type: "boolean" },
            "thug1-sound": { type: "boolean" },
            recorder: { type: "string" },
            skater: { type: "string" },
            "skater-career": { type: "string" },
            "thug2-skater": { type: "boolean" },
            "thug1-twin-ini": { type: "string" },
            objects: { type: "boolean" },
            spots: { type: "string" },
            "ours-only": { type: "string" },
            out: { type: "string" },
            tod: { type: "string" },
            "settle-frames": { type: "string", default: "300" },
            "graphics-from": { type: "string" },
            "hold-frames": { type: "string", default: "120" },
            lift: { type: "string", default: "12" },
        },
    });
    const side = GAME_SIDES[values["game-side"]];
    if (!side) exitWith(`--game-side ${values["game-side"]}: ${Object.keys(GAME_SIDES).join(", ")}`);
    // (the --thug1-* names are the --original-* ones' older spelling)
    const originalCopy = values.original ?? values.thug1 ?? side.copy;
    const originalSource = values["original-source"] ?? values["thug1-source"] ?? side.source;
    const originalLevel = values["original-level"] ?? values["thug1-level"] ?? side.originalLevel;
    const originalSound = values["original-sound"] ?? values["thug1-sound"] ?? false;
    const originalTwinIni = values["original-twin-ini"] ?? values["thug1-twin-ini"];
    const level = values.level ?? side.level;
    const skater = values.skater ?? side.skater;
    const skaterCareer = values["skater-career"] ?? side.career;
    const name = side.name;
    if (values.career && side.noCareer) exitWith(`--career with --game-side ${values["game-side"]}: ${side.noCareer}`);
    const size = values.size === undefined ? null : /^(\d+)x(\d+)$/.exec(values.size);
    if (values.size !== undefined && !size) exitWith(`--size ${values.size}: WxH`);
    if (!["keyed", "frame", "epoch", "off"].includes(values.rng))
        exitWith(`--rng ${values.rng}: keyed, frame, epoch or off`);
    const recorder = values.recorder ?? path.join(import.meta.dirname, "..", "..", "out", "physrec", "recorder");
    const inject = path.join(recorder, "physrec_inject.exe");
    if (!fs.existsSync(inject) || !fs.existsSync(path.join(recorder, "physrec_hook.dll")))
        exitWith(`no recorder in ${recorder} - tools\\physrec\\build_recorder.cmd builds it`);
    const game = resolveGameFolder(values.game);
    const found = launchExeOrError(values.game, game);
    if ("error" in found) exitWith(found.error);
    // (round T1TWIN3: the recorder DLL and our exe must speak one channel version - checked before anything starts)
    const mismatch = channelMismatch(
        { name: "our game", version: channelVersionOf(fs.readFileSync(found.exe)) },
        {
            name: "the recorder DLL",
            version: channelVersionOf(fs.readFileSync(path.join(recorder, "physrec_hook.dll"))),
        },
    );
    if (mismatch) exitWith(mismatch);
    const thug1 = path.resolve(originalCopy);
    const source = path.resolve(originalSource);
    if (thug1.toLowerCase() === source.toLowerCase()) exitWith(`--original must be a copy, not ${name}'s own folder`);
    if (values.spots !== undefined || values["ours-only"] !== undefined) {
        // (round TWINSPOT) spot pictures: no twin session - the original's run, then ours'
        return runSpots({
            side,
            values,
            exe: found.exe,
            game,
            copy: thug1,
            source,
            level,
            originalLevel,
            skater,
            career: skaterCareer,
            inject,
            asked: size ? { width: Number(size[1]), height: Number(size[2]) } : { width: 1280, height: 720 },
        });
    }
    const running = runningGames();
    const from = (folder: string) =>
        running.some((p) => p === null || path.dirname(path.resolve(p)).toLowerCase() === folder.toLowerCase());
    if (from(game)) exitWith(`THUG2 IS ALREADY RUNNING FROM ${game} - not started; close it first`);
    if (!fs.existsSync(path.join(thug1, side.exe))) {
        if (!fs.existsSync(path.join(source, side.exe)))
            exitWith(`no ${side.exe} (${name}'s PartyMod build) in ${source} - --original-source`);
        print(`copying ${source} to ${thug1} (once)...`);
        fs.cpSync(source, thug1, { recursive: true });
    }
    const partymod = path.join(thug1, "partymod.ini");
    // (the layout: both 16:9 side by side - or the old 1280x720 each, wherever they open, with --no-layout)
    const asked = size ? { width: Number(size[1]), height: Number(size[2]) } : undefined;
    let layout: { thug1: ClientRect; ours: ClientRect } | null = null;
    if (!values["no-layout"]) {
        const monitors = readMonitors();
        const index = values.monitor === undefined ? monitors.findIndex((m) => m.primary) : Number(values.monitor) - 1;
        const monitor = monitors[index];
        if (!monitor) exitWith(`--monitor ${values.monitor}: 1 to ${monitors.length}`);
        layout = sideBySide(monitor, 16 / 9, asked);
        print(
            `layout: monitor ${index + 1} (work area ${monitor.workW}x${monitor.workH} at ${monitor.workX},${monitor.workY}, ` +
                `${monitor.dpi} dpi): ${name} ${rectText(layout.thug1)}, ours ${rectText(layout.ours)}`,
        );
    }
    const width = layout?.thug1.width ?? asked?.width ?? 1280;
    const height = layout?.thug1.height ?? asked?.height ?? 720;
    // (round TWIN10) and given our key and button bindings (sharedBindings: either window, the same pad)
    const ourIni = path.join(game, "thug2-decomp.ini");
    const unshared: string[] = [];
    fs.writeFileSync(
        partymod,
        sharedBindings(
            windowedPartymod(fs.existsSync(partymod) ? fs.readFileSync(partymod, "utf8") : "", width, height),
            fs.existsSync(ourIni) ? fs.readFileSync(ourIni, "utf8") : "",
            unshared,
        ),
    );
    print(`${name}'s partymod.ini: our key and button bindings (spin left / right keys swapped for its PartyMod)`);
    if (unshared.length)
        print(`WARNING: not given to ${name} (its PartyMod has no such button): ${unshared.join(", ")}`);
    // (round T1TWININPUT) the trick triggers follow each game's UsePS2Controls (THUG1's is off now): ours' on reads the PS2
    // sets (Trigger) where THUG1 reads the Xbox ones - say so
    if (fs.existsSync(ourIni) && /^\s*UsePS2Controls\s*=\s*1/im.test(fs.readFileSync(ourIni, "utf8")))
        print(
            `WARNING: ours has UsePS2Controls=1 - its tricks read the PS2 trigger sets, ${name}'s (UsePS2Controls=0 for the twin) the Xbox ones: trick buttons may differ`,
        );
    const outDir = path.join(thug1, "twin");
    fs.mkdirSync(outDir, { recursive: true });
    const workspace = isWorkspace(game);
    const now = new Date();
    const two = (n: number) => String(n).padStart(2, "0");
    const stamp = `${now.getFullYear()}${two(now.getMonth() + 1)}${two(now.getDate())}-${two(now.getHours())}${two(now.getMinutes())}${two(now.getSeconds())}`;
    const shots = values["no-shots"] ? "" : path.resolve(values.shots ?? path.join(game, "twin-shots", stamp));
    if (shots) fs.mkdirSync(shots, { recursive: true });
    const ini = path.join(thug1, "physrec-twin.ini");
    fs.writeFileSync(
        ini,
        twinIni({
            game: name,
            ...(side.frontEndLevels ? { frontEndLevels: side.frontEndLevels } : {}),
            level: originalLevel,
            gameType: values.career ? "career" : "freeskate",
            outDir,
            session: values.session,
            seed: Number(values.seed),
            rng: values.rng,
            calls: values.calls ?? "",
            mute: !originalSound || workspace,
            windowDisplay: workspace && !layout ? 2 : 0,
            windowRect: layout?.thug1 ?? null,
            windowBehind: workspace,
            shots,
            ...(values["thug2-skater"] ? {} : { skater }),
            ...(values.career && side.skipIntro ? { skipIntro: true } : {}),
            twinExtra: [
                ...(originalTwinIni ? originalTwinIni.split(",") : []),
                ...(values.objects ? ["objects=1"] : []),
            ],
        }),
    );
    if (workspace && ensureWorkspaceMuted(game))
        print("a workspace: [features] mute_audio=1 (its games always run muted)");
    clearAutomationFiles(game);
    const ourArgs = ["-twin", "-twin-session", values.session, "-twin-seed", values.seed, "-twin-rng", values.rng];
    if (name !== "THUG1") ourArgs.push("-twin-original", name);
    // (the game's command line is kept short: the traced commands' default list is both games' own - twin_channel.h)
    if (values.calls) ourArgs.push("-twin-calls", values.calls);
    if (values.objects) ourArgs.push("-twin-objects");
    const careerMode = values.career && skaterCareer === side.career ? side.careerMode : undefined;
    ourArgs.push(...ourLevelArgs(level, values["thug2-skater"] ? null : { career: skaterCareer, skater, careerMode }));
    if (careerMode) ourArgs.push(...careerStartArgs(side));
    if (values.career)
        print(
            careerMode
                ? `--career: ours in ${skaterCareer}'s career mode (${careerMode}) too`
                : `--career: ${name} in its career, ours in free skate with ${skaterCareer}'s skater layer`,
        );
    if (!values["thug2-skater"] && side.profileFlags) {
        const flags = careerFlagsFile(game, skaterCareer);
        if (fs.existsSync(flags)) {
            const out = path.join(game, "twin-flags.txt");
            fs.writeFileSync(out, flagNumbersText(fs.readFileSync(flags)));
            ourArgs.push("-twin-flags", out);
        } else print(`no ${flags}: THUG1's profile flags aren't copied into ours`);
    }
    // (round TWIN18) the source game's names of the converter's renamed scripts, for the keyed random streams
    // (round TWINTH22: and the career framework's scripts that run in a source script's place - the overlay's list)
    const names =
        sourceNamesText(path.join(game, `thug2-decomp-${skaterCareer}`)) +
        careerPrefixNamesText(path.join(game, `thug2-decomp-${skaterCareer}`), skaterCareer) +
        frameworkNamesText(path.join(game, "thug2-decomp-data"));
    if (names) {
        const out = path.join(game, "twin-names.txt");
        fs.writeFileSync(out, names);
        ourArgs.push("-twin-names", out);
    }
    if (layout) ourArgs.push("-window-rect", rectText(layout.ours));
    if (shots) {
        ourArgs.push("-twin-shots", shots);
        if (values["shot-seconds"] !== "5") ourArgs.push("-twin-shot-seconds", values["shot-seconds"]);
        if (values["shot-distance"] !== "100") ourArgs.push("-twin-shot-distance", values["shot-distance"]);
    }
    const record = padsPath(
        { record: values.record, noRecord: values["no-record"], replay: values.replay },
        game,
        stamp,
    );
    if (record) {
        fs.mkdirSync(path.dirname(record), { recursive: true });
        ourArgs.push("-twin-record", record);
    }
    if (values.replay) ourArgs.push("-twin-replay", path.resolve(values.replay));
    // (ours first: it makes the shared memory with the session's seed; a pad read in the background too)
    const ours = startDetached(found.exe, ourArgs, game, { SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS: "1" });
    const original = startDetached(
        inject,
        [path.join(thug1, side.exe), "--ini", ini, ...(side.atEntry ? ["--at-entry"] : [])],
        thug1,
        {
            SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN: workspace ? "1" : "0",
        },
    );
    print(`started ours: ${found.exe} ${ourArgs.join(" ")} (pid ${ours})`);
    print(`started ${name}: ${path.join(thug1, side.exe)} with the recorder (${ini}; pid ${original} - the injector)`);
    print("the traces, once you have played (closing either game ends the session in both):");
    print(
        `  node tools/physrec/twin_compare.ts "${path.join(outDir, `twin-${name.toLowerCase()}.trace`)}" "${path.join(game, "twin-ours.trace")}" --names "${path.join(game, `thug2-decomp-${skaterCareer}`)}"${shots ? ` --shots "${shots}"` : ""}`,
    );
    if (shots) print(`paired shots: ${shots}`);
    if (record) print(`the pads (for --replay): ${record}`);
    print(`logs: ${path.join(game, "thug2-decomp.log")} and ${path.join(outDir, "physrec_hook.log")}`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
