// NOT ORIGINAL - frame times measured in the game: a fixed scenario per level run with `[debug] frame_profile`
// (src/platform/frame_profile.h) and reported - the drawn frames a second, their spacing (average, 99th percentile -
// the "1% low" - and the hitches over 33 ms), each loop's work and where it goes (the main loop's phases, the render's
// parts, the device's own time for the frame), and with --samples the functions the main thread spends its time in.
//
//   node tools/game/frame_bench.ts run --game C:\Games\THUG2-<n> --out <folder> [--build <x64 build folder>]
//        [--settings <ini>] [--levels BO,AU,z_dt,sch,foun] [--seconds 30] [--runs 1] [--samples] [--no-lock]
//        [--owner <name>] [--set Section.key=value]... [--scenario <file>]
//   node tools/game/frame_bench.ts report <folder> [--skip 120]
//   node tools/game/frame_bench.ts compare <before folder> <after folder>
//
// run: under the workspace's lock (game_lock.ps1; --no-lock: the caller holds it), --build deployed (deploy_build.ps1
// -Arch x64; without it the folder's exe as it is), the ini's [Graphics] from --settings (default the main install's,
// read only - every key but the window's, its size included - round BUDGET) and --set's, `[debug] frame_profile=1` (2 with --samples). Each level is
// started with -level and driven by the automation channel - pushing forward, an ollie and a turn every five seconds
// for --seconds - then quit (--scenario <file>: the file's automation commands instead, a line each, `#` comments -
// e.g. tools/game/scenarios/live_settings_soak.txt, settings changed while the game runs); the logic is a fixed step a loop, so a run is the same each time. Gathered into
// <out>/<level>/run<k>/: frames.jsonl (a line a loop), game.log, samples.txt (+ samples-named.txt).
// report: per level and run, the loops from --skip after the last loading screen to the end of the scenario - and
// (round PERF4) the frames presented: each one's time and the time it shows (the loop's "s" - render-only frames too),
// their spacing and how far the motion each shows is off that spacing (the judder an even frame rate can still have).
// (round PERF) --spots no,ba,tr [--tods noon,night]: the bench procedure every perf round uses - each scene_bias.ts spot
// (its level, skater and camera; kSceneSpots) at each time of day, the game's random sequences seeded, the camera held,
// kSpotWarmupFrames to settle (reservoirs, caches, Ray Reconstruction, the clocks), then --seconds measured between two
// `echo bench` marks; the report adds the device's time a pass over the measured frames (the log's "gpu pass:" lines
// between the marks). Gathered into <out>/<spot>_<tod>/run<k>/; its report's --skip defaults to kSpotSkip.
// Workspaces only; muted (workspace_ini.ts).

import { spawn } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { fileURLToPath } from "node:url";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { clearAutomationFiles } from "./edit_level.ts";
import { graphicsOf } from "./first_frame_check.ts";
import { iniFor } from "./renderer_parity.ts";
import { kPlanSeed, kSceneSpots, type SceneSpot } from "./scene_bias.ts";
import { ensureWorkspaceMuted, isWorkspace } from "./workspace_ini.ts";

const USAGE = `usage: frame_bench.ts run --game <workspace> --out <folder> [--build <folder>] [--settings <ini>] [--scenario <file>]
                      [--levels BO,AU,z_dt,sch,foun] [--seconds 30] [--runs 1] [--samples] [--no-lock]
                      [--owner name] [--set S.key=v]... [--front-end]
       frame_bench.ts run --game <workspace> --out <folder> --spots no,ba,tr [--tods noon,night] [--seconds 30] ...
       frame_bench.ts report <folder> [--skip 120]
       frame_bench.ts compare <before folder> <after folder> [--skip 120]

Frame times per level in the game with [debug] frame_profile (tools/game/README.md).`;

const HERE = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(HERE, "..", "..");
const MAIN_INI = "C:\\Games\\THUG2\\Game\\thug2-decomp.ini";
export const LEVELS = ["BO", "AU", "z_dt", "sch", "foun"];
export const HITCH_MS = 33.4;
const STEP_FRAMES = 300; // a scenario step: five seconds

// The scenario's commands for a level: up, then `seconds` of skating.
export function scenario(level: string, seconds: number): string[] {
    const out = [`waitfor level ${level} 300`, "wait 60"];
    for (let s = 0; s < seconds * 60; s += STEP_FRAMES) {
        out.push("hold up 280", "wait 120", "press x 4", "wait 100", "hold left 20", "wait 73");
    }
    out.push("quit");
    return out;
}

// The scenario's commands for a level from a file (--scenario): its lines - blank ones and `#` comments left out - once
// the level is up, then quit.
export function scenarioFrom(level: string, text: string): string[] {
    const lines = text
        .split(/\r?\n/)
        .map((line) => line.trim())
        .filter((line) => line !== "" && !line.startsWith("#"));
    return [`waitfor level ${level} 300`, ...lines, "quit"];
}

// (round FPSBRIDGE) --front-end: the game started at its front end (no -level) and the scenario's commands as written,
// then quit - a level reached through its menus (a career's level, begun by the career's menu script).
export function scenarioAtFrontEnd(text: string): string[] {
    const lines = text
        .split(/\r?\n/)
        .map((line) => line.trim())
        .filter((line) => line !== "" && !line.startsWith("#"));
    return [...lines, "quit"];
}

// (round PERF) The bench at a spot: the level (started with -level) waited for, the time of day set, the random
// sequences seeded, the skater placed and the camera held there, kSpotWarmupFrames to settle, then `seconds` measured
// between the marks kMeasureBegin / kMeasureEnd.
export const kSpotWarmupFrames = 600;
export const kMeasureBegin = "bench measure begin";
export const kMeasureEnd = "bench measure end";
// (the loops before the measured ones: the waits before the warm-up's end, with a margin for the commands' own frames)
export const kSpotSkip = 120 + 90 + kSpotWarmupFrames + 30;
export function spotScenario(spot: SceneSpot, tod: string, seconds: number): string[] {
    const level = spot.level ?? "bo";
    const v = (p: { x: number; y: number; z: number }, digits: number): string =>
        `${p.x.toFixed(digits)} ${p.y.toFixed(digits)} ${p.z.toFixed(digits)}`;
    return [
        `waitfor level ${level} 600`,
        `console rt tod ${tod}`,
        `console seed ${kPlanSeed}`,
        "wait 120",
        `teleport ${v(spot.skater, 1)} ${spot.heading}`,
        "wait 90",
        `camera ${v(spot.camera, 5)} ${v(spot.direction, 6)}`,
        `wait ${kSpotWarmupFrames}`,
        `echo ${kMeasureBegin}`,
        `wait ${Math.round(seconds * 60)}`,
        `echo ${kMeasureEnd}`,
        "camera off",
        "quit",
    ];
}

// (round BUDGET) The settings' render size: graphicsOf leaves the window's keys out (a workspace keeps its own window),
// but a frame's cost depends on its size - the bench draws at the settings' ResolutionX / ResolutionY (the user's
// target) unless --set gives another. Without this, benches ran at the workspace's 1280x720 and read as a quarter of
// the target's pixel work.
export function renderSizeOf(text: string): Record<string, string> {
    const out: Record<string, string> = {};
    let inside = false;
    for (const raw of text.split(/\r?\n/)) {
        const line = raw.trim();
        if (line.startsWith("[")) {
            inside = line.toLowerCase() === "[graphics]";
            continue;
        }
        const eq = line.indexOf("=");
        if (!inside || eq <= 0) continue;
        const key = line.slice(0, eq).trim();
        if (/^resolution[xy]$/i.test(key)) out[`Graphics.${key}`] = line.slice(eq + 1).trim();
    }
    return out;
}

// (round BUDGET) The size a run drew at, from its log: the window's (its back buffer) and the upscaler's input.
export function drawnSizeOf(log: string): string {
    const window = /Window: (\d+x\d+) pixels/.exec(log)?.[1];
    const upscaler = /upscaler: (\S+)[^\n]*? (\d+)% of (\d+x\d+)/.exec(log);
    if (!window) return "the size drawn at: not in the log";
    return upscaler
        ? `drawn at ${window} (${upscaler[1]} from ${upscaler[2]}% of ${upscaler[3]})`
        : `drawn at ${window} (no upscaler)`;
}

// (round PERF) The device's time a pass over the measured frames: the log's "gpu passes:" reports (each over the
// frames since the one before) that begin and end between the marks, weighted by their frames. Pass name -> own and
// inclusive ms a frame, and the frames counted.
export interface PassTimes {
    frames: number;
    passes: Map<string, { own: number; inclusive: number; calls: number }>;
}
export function passTimes(log: string): PassTimes {
    let inside = false;
    let reports = 0; // (reports since the begin mark: the first covers frames from before it)
    let counting = false;
    let blockFrames = 0;
    let frames = 0;
    const sums = new Map<string, { own: number; inclusive: number; calls: number }>();
    for (const line of log.split(/\r?\n/)) {
        if (line.includes(`echo ${kMeasureBegin}`)) {
            inside = true;
            reports = 0;
        } else if (line.includes(`echo ${kMeasureEnd}`)) {
            inside = false;
        }
        const head = /^gpu passes: (\d+) frames timed/.exec(line);
        if (head) {
            counting = inside && reports++ > 0;
            blockFrames = Number(head[1]);
            if (counting) frames += blockFrames;
            continue;
        }
        const pass = /^gpu pass: (.*) ([\d.]+) ms \(own ([\d.]+)\) a frame, ([\d.]+) calls a frame/.exec(line);
        if (pass && counting) {
            const sum = sums.get(pass[1]!) ?? { own: 0, inclusive: 0, calls: 0 };
            sum.inclusive += Number(pass[2]) * blockFrames;
            sum.own += Number(pass[3]) * blockFrames;
            sum.calls += Number(pass[4]) * blockFrames;
            sums.set(pass[1]!, sum);
        }
    }
    const passes = new Map<string, { own: number; inclusive: number; calls: number }>();
    for (const [name, sum] of sums) {
        passes.set(name, { own: sum.own / frames, inclusive: sum.inclusive / frames, calls: sum.calls / frames });
    }
    return { frames, passes };
}

// The pass table: own ms a frame, largest first (passes under 0.02 ms left out), and their sum.
export function passTableText(times: PassTimes): string {
    if (!times.frames) return "    gpu passes: none measured (frame_profile off, or no marks)";
    const rows = [...times.passes].sort((a, b) => b[1].own - a[1].own);
    const total = rows.reduce((sum, [, t]) => sum + t.own, 0);
    const lines = [`    gpu passes over ${times.frames} frames: ${total.toFixed(2)} ms own in all`];
    for (const [name, t] of rows) {
        if (t.own < 0.02) continue;
        lines.push(
            `      ${t.own.toFixed(3).padStart(7)} ms (incl ${t.inclusive.toFixed(3)}, ${t.calls.toFixed(2)} calls) ${name}`,
        );
    }
    return lines.join("\n");
}

// --- reading a run ---------------------------------------------------------------------------------------------------

export interface Loop {
    frame: number;
    drawn: boolean;
    loading: boolean;
    ms: number; // since the loop before ended
    work: number; // less the pacing wait
    phases: number[];
    presents: [number, number][]; // (round PERF4) each frame presented: when (ms) and the time it shows (ms)
}

export interface Frames {
    phases: string[];
    loops: Loop[];
}

export function parseFrames(text: string): Frames {
    let phases: string[] = [];
    const loops: Loop[] = [];
    for (const line of text.split(/\r?\n/)) {
        if (!line.trim()) continue;
        let row: unknown;
        try {
            row = JSON.parse(line);
        } catch {
            continue; // (the last line of a game closed mid-write)
        }
        const r = row as {
            phases?: string[];
            f?: number;
            d?: number;
            l?: number;
            t?: number;
            w?: number;
            p?: number[];
            s?: [number, number][];
        };
        if (r.phases) {
            phases = r.phases;
            continue;
        }
        if (r.f === undefined) continue;
        loops.push({
            frame: r.f,
            drawn: r.d === 1,
            loading: r.l === 1,
            ms: r.t ?? 0,
            work: r.w ?? 0,
            phases: r.p ?? [],
            presents: r.s ?? [],
        });
    }
    return { phases, loops };
}

export function percentile(values: readonly number[], p: number): number {
    if (!values.length) return 0;
    const sorted = [...values].sort((a, b) => a - b);
    return sorted[Math.min(sorted.length - 1, Math.floor(p * (sorted.length - 1)))]!;
}

const mean = (values: readonly number[]): number =>
    values.length ? values.reduce((a, b) => a + b, 0) / values.length : 0;

export interface Summary {
    loops: number;
    drawn: number;
    seconds: number;
    fps: number; // drawn frames a second
    interval: number; // drawn frames' spacing, ms
    interval99: number;
    worst: number;
    hitches: number; // drawn frames more than HITCH_MS apart
    work: number; // a drawn loop's work, ms
    work99: number;
    drawnPhases: Record<string, number>; // ms, a drawn loop's average
    skippedPhases: Record<string, number>;
    // (round PERF4) the frames presented (none recorded: 0): how many a second, their spacing (ms: the median, 99th
    // percentile) and |the motion a frame shows - the spacing| (ms: median, 90th, 99th percentile)
    presented: number;
    presentFps: number;
    spacing50: number;
    spacing99: number;
    motionOff50: number;
    motionOff90: number;
    motionOff99: number;
}

// The loops measured: from `skip` after the last loading screen (the level's) to the end (the scenario's quit).
export function measured(frames: Frames, skip: number): Loop[] {
    let last = -1;
    frames.loops.forEach((loop, index) => {
        if (loop.loading) last = index;
    });
    // (the closing frames: the quit's last few)
    return frames.loops.slice(last + 1 + skip, Math.max(last + 1 + skip, frames.loops.length - 5));
}

export function summarise(frames: Frames, skip: number): Summary {
    const loops = measured(frames, skip);
    const intervals: number[] = [];
    const work: number[] = [];
    let since = 0;
    let first = true;
    const drawnSums = new Array<number>(frames.phases.length).fill(0);
    const skippedSums = new Array<number>(frames.phases.length).fill(0);
    let drawn = 0;
    let seconds = 0;
    for (const loop of loops) {
        since += loop.ms;
        seconds += loop.ms / 1000;
        const sums = loop.drawn ? drawnSums : skippedSums;
        loop.phases.forEach((ms, i) => {
            if (i < sums.length) sums[i] = sums[i]! + ms;
        });
        if (!loop.drawn) continue;
        drawn++;
        work.push(loop.work);
        if (!first) intervals.push(since);
        first = false;
        since = 0;
    }
    const skipped = loops.length - drawn;
    const presents = loops.flatMap((loop) => loop.presents);
    const spacing: number[] = [];
    const motionOff: number[] = [];
    for (let i = 1; i < presents.length; i++) {
        const [at, shows] = presents[i]!;
        const [before, showed] = presents[i - 1]!;
        spacing.push(at - before);
        motionOff.push(Math.abs(shows - showed - (at - before)));
    }
    const phasesOf = (sums: number[], count: number): Record<string, number> => {
        const out: Record<string, number> = {};
        frames.phases.forEach((name, i) => {
            out[name] = count ? sums[i]! / count : 0;
        });
        return out;
    };
    return {
        loops: loops.length,
        drawn,
        seconds,
        fps: seconds > 0 ? drawn / seconds : 0,
        interval: mean(intervals),
        interval99: percentile(intervals, 0.99),
        worst: intervals.length ? Math.max(...intervals) : 0,
        hitches: intervals.filter((ms) => ms > HITCH_MS).length,
        work: mean(work),
        work99: percentile(work, 0.99),
        drawnPhases: phasesOf(drawnSums, drawn),
        skippedPhases: phasesOf(skippedSums, skipped),
        presented: presents.length,
        presentFps: seconds > 0 ? presents.length / seconds : 0,
        spacing50: percentile(spacing, 0.5),
        spacing99: percentile(spacing, 0.99),
        motionOff50: percentile(motionOff, 0.5),
        motionOff90: percentile(motionOff, 0.9),
        motionOff99: percentile(motionOff, 0.99),
    };
}

const f1 = (n: number): string => n.toFixed(1);
const f2 = (n: number): string => n.toFixed(2);

export function summaryText(name: string, s: Summary): string {
    const phases = Object.entries(s.drawnPhases)
        .filter(([, ms]) => ms >= 0.05)
        .map(([phase, ms]) => `${phase} ${f2(ms)}`)
        .join(", ");
    return [
        `${name}: ${s.loops} loops (${s.drawn} drawn) in ${f1(s.seconds)} s - ${f1(s.fps)} steps drawn a second; frames ${f2(s.interval)} ms apart ` +
            `(99%: ${f2(s.interval99)}, worst ${f1(s.worst)}, ${s.hitches} over ${HITCH_MS} ms); work ${f2(s.work)} ms (99%: ${f2(s.work99)})`,
        `    a drawn loop: ${phases || "-"}`,
        ...(s.presented
            ? [
                  `    presented: ${s.presented} (${f1(s.presentFps)} a second) ${f2(s.spacing50)} ms apart (99%: ` +
                      `${f2(s.spacing99)}); the motion shown off that by ${f2(s.motionOff50)} ms (90%: ` +
                      `${f2(s.motionOff90)}, 99%: ${f2(s.motionOff99)})`,
              ]
            : []),
    ].join("\n");
}

// (round BUDGET) A presented frame's wall time and where it goes. The loop is the 60 Hz step's: a loop presents its
// step's frame (when drawn) and the render-only frames after it (max_fps), so "a drawn loop"'s phases above add up every
// frame the loop presented (rt_record counts each one's) and its "fps" counts the steps drawn, not the frames shown.
// Here everything is over the measured loops' wall time divided by the frames presented. The rows add up to the wall
// time: the step's work, the 60 Hz wait, the frames' recording on the CPU (their render, before_present, present and
// extra_frame phases less the waits inside them), the waits for the device (the frame slot's fence: the frame before
// last still on the device - vk_slot_wait) and for the swap chain (vk_acquire), and the time outside every phase (the
// cap's sleep before a render-only frame, the step's Reflex sleep). Phases nest, so the parts listed under a row
// (rt_record...) are information, not added. The device's rows aren't wall time: the frame's span on the device (its
// first command to its last - "gpu") and the passes' own times summed (the marked work: what the pass table lists).
export interface Budget {
    presents: number;
    wall: number; // ms a present
    rows: [string, number][]; // add up to wall
    parts: [string, number][]; // information: nested phases, ms a present
    device: [string, number][];
}
const kStepPhases = ["events", "system", "logic"];
const kRecordPhases = ["render", "before_present", "present", "extra_frame"];
const kRecordWaits = ["vk_slot_wait", "vk_acquire"];
const kNestedParts = [
    "rt_record",
    "rt_begin",
    "viewports",
    "shadow_textures",
    "2d",
    "draw_world",
    "fx_opaque",
    "vk_finish",
    "vk_submit",
    "vk_queue_present",
    "reflex_sleep",
];
export function budgetOf(frames: Frames, loops: readonly Loop[], passesOwn: number | null): Budget {
    const index = new Map(frames.phases.map((name, i) => [name, i]));
    const sums = new Array<number>(frames.phases.length).fill(0);
    let wall = 0;
    let presents = 0;
    for (const loop of loops) {
        wall += loop.ms;
        presents += loop.presents.length;
        loop.phases.forEach((ms, i) => {
            if (i < sums.length) sums[i] = sums[i]! + ms;
        });
    }
    const per = (total: number): number => (presents ? total / presents : 0);
    const sum = (names: readonly string[]): number =>
        names.reduce((total, name) => total + (index.has(name) ? sums[index.get(name)!]! : 0), 0);
    const step = sum(kStepPhases);
    const pace = sum(["pace"]);
    const slotWait = sum(["vk_slot_wait"]);
    const acquire = sum(["vk_acquire"]);
    const record = sum(kRecordPhases) - sum(kRecordWaits);
    const outside = wall - step - pace - sum(kRecordPhases);
    const rows: [string, number][] = [
        ["the step's work (events, system, logic)", per(step)],
        ["the 60 Hz wait (pace)", per(pace)],
        ["the frames' recording on the CPU (render + present + extra_frame, less the waits)", per(record)],
        ["waiting for the frame slot - the device (vk_slot_wait)", per(slotWait)],
        ["waiting for the swap chain (vk_acquire)", per(acquire)],
        ["outside every phase (the cap's sleep, the step's Reflex sleep)", per(outside)],
    ];
    const parts: [string, number][] = kNestedParts
        .filter((name) => index.has(name))
        .map((name): [string, number] => [name, per(sum([name]))]);
    const device: [string, number][] = [];
    if (index.has("gpu")) device.push(["the frame's span on the device (gpu)", per(sum(["gpu"]))]);
    if (passesOwn !== null) device.push(["the passes' own times summed (marked work)", passesOwn]);
    return { presents, wall: per(wall), rows, parts, device };
}

export function budgetText(b: Budget): string {
    if (!b.presents) return "    a present: none recorded";
    const lines = [`    a present: ${f2(b.wall)} ms wall (${f1(1000 / b.wall)} a second) =`];
    for (const [name, ms] of b.rows) lines.push(`      ${f2(ms).padStart(6)} ${name}`);
    lines.push(`      (inside, not added: ${b.parts.map(([name, ms]) => `${name} ${f2(ms)}`).join(", ") || "-"})`);
    for (const [name, ms] of b.device) lines.push(`      device: ${f2(ms)} ms ${name}`);
    return lines.join("\n");
}

// The runs of a folder: <folder>/<level>/run<k>/frames.jsonl.
export function runsOf(folder: string): { level: string; run: string; file: string }[] {
    const out: { level: string; run: string; file: string }[] = [];
    if (!fs.existsSync(folder)) return out;
    for (const level of fs.readdirSync(folder).sort()) {
        const dir = path.join(folder, level);
        if (!fs.statSync(dir).isDirectory()) continue;
        for (const run of fs.readdirSync(dir).sort()) {
            const file = path.join(dir, run, "frames.jsonl");
            if (fs.existsSync(file)) out.push({ level, run, file });
        }
    }
    return out;
}

function summariesOf(folder: string, skip: number): Map<string, Summary[]> {
    const out = new Map<string, Summary[]>();
    for (const { level, file } of runsOf(folder)) {
        const s = summarise(parseFrames(fs.readFileSync(file, "utf8")), skip);
        if (!s.loops) continue;
        out.set(level, [...(out.get(level) ?? []), s]);
    }
    return out;
}

// The run with the median average spacing (the runs' noise: the others are listed in the report).
function median(summaries: readonly Summary[]): Summary {
    const sorted = [...summaries].sort((a, b) => a.work - b.work);
    return sorted[Math.floor((sorted.length - 1) / 2)]!;
}

// A run's report: its summary, the size it drew at and a present's budget (round BUDGET), and the pass table when
// `passes` (a spot bench's: the marks bound them).
function runText(label: string, file: string, skip: number, passes: boolean): string {
    const frames = parseFrames(fs.readFileSync(file, "utf8"));
    const lines = [summaryText(label, summarise(frames, skip))];
    const logFile = path.join(path.dirname(file), "game.log");
    const log = fs.existsSync(logFile) ? fs.readFileSync(logFile, "utf8") : null;
    const times = log !== null && passes ? passTimes(log) : null;
    const own = times?.frames ? [...times.passes.values()].reduce((total, t) => total + t.own, 0) : null;
    if (log !== null) lines.push(`    ${drawnSizeOf(log)}`);
    lines.push(budgetText(budgetOf(frames, measured(frames, skip), own)));
    if (times?.frames) lines.push(passTableText(times));
    return lines.join("\n");
}

// (round BUDGET3) `skip` null: each run's own - a spot bench's (its log has the measure marks) from the warm-up's end
// (kSpotSkip), else 120 loops. Before, `report` on a spot bench's folder counted its warm-up too.
export function reportFolder(folder: string, skip: number | null): string {
    const lines: string[] = [];
    for (const { level, run, file } of runsOf(folder)) {
        const log = path.join(path.dirname(file), "game.log");
        const spot = fs.existsSync(log) && fs.readFileSync(log, "utf8").includes(`echo ${kMeasureBegin}`);
        lines.push(runText(`${level} ${run}`, file, skip ?? (spot ? kSpotSkip : 120), true));
    }
    const text = lines.join("\n");
    fs.writeFileSync(path.join(folder, "report.txt"), `${text}\n`);
    return text;
}

export function compareFolders(before: string, after: string, skip: number): string {
    const a = summariesOf(before, skip);
    const b = summariesOf(after, skip);
    const lines = [
        "level: fps, frame spacing avg / 99% (ms), work avg / 99% (ms), hitches - before -> after (median run)",
    ];
    for (const level of [...new Set([...a.keys(), ...b.keys()])]) {
        const x = a.get(level);
        const y = b.get(level);
        const text = (s: Summary | undefined): string =>
            s
                ? `${f1(s.fps)} fps, ${f2(s.interval)} / ${f2(s.interval99)}, ${f2(s.work)} / ${f2(s.work99)}, ${s.hitches}`
                : "-";
        lines.push(`${level}: ${text(x && median(x))} -> ${text(y && median(y))}`);
    }
    return lines.join("\n");
}

// --- running ---------------------------------------------------------------------------------------------------------

function powershell(script: string, args: string[]): Promise<{ code: number; out: string }> {
    return new Promise((resolve) => {
        const child = spawn(
            "powershell",
            ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path.join(HERE, script), ...args],
            {
                windowsHide: true,
            },
        );
        let text = "";
        child.stdout.on("data", (d: Buffer) => {
            text += d.toString("utf8");
        });
        child.stderr.on("data", (d: Buffer) => {
            text += d.toString("utf8");
        });
        child.on("close", (code) => resolve({ code: code ?? -1, out: text }));
    });
}

function python(args: string[]): Promise<{ code: number; out: string }> {
    return new Promise((resolve) => {
        const child = spawn("python", ["-I", ...args], { windowsHide: true });
        let text = "";
        child.stdout.on("data", (d: Buffer) => {
            text += d.toString("utf8");
        });
        child.on("close", (code) => resolve({ code: code ?? -1, out: text }));
    });
}

interface Sample {
    phase: string;
    module: string;
    rva: number;
    own: number;
    inclusive: number;
    exeOwn: number;
}

export function parseSamples(text: string): { total: number; samples: Sample[] } {
    let total = 0;
    const samples: Sample[] = [];
    for (const line of text.split(/\r?\n/)) {
        const head = /^# (\d+) samples/.exec(line);
        if (head) {
            total = Number(head[1]);
            continue;
        }
        const parts = line.split("\t");
        if (parts.length < 5) continue;
        samples.push({
            phase: parts[0]!,
            module: parts[1]!,
            rva: Number.parseInt(parts[2]!, 16),
            own: Number(parts[3]),
            inclusive: Number(parts[4]),
            exeOwn: Number(parts[5] ?? 0),
        });
    }
    return { total, samples };
}

interface FunctionSamples {
    module: string;
    rva: number;
    own: number;
    inclusive: number;
    exeOwn: number;
}

// The samples of the phases `wanted` picks, by function.
function byFunctionOf(samples: readonly Sample[], wanted: (phase: string) => boolean): FunctionSamples[] {
    const byFunction = new Map<string, FunctionSamples>();
    for (const s of samples) {
        if (!wanted(s.phase)) continue;
        const key = `${s.module}:${s.rva}`;
        const f = byFunction.get(key) ?? { module: s.module, rva: s.rva, own: 0, inclusive: 0, exeOwn: 0 };
        f.own += s.own;
        f.inclusive += s.inclusive;
        f.exeOwn += s.exeOwn;
        byFunction.set(key, f);
    }
    return [...byFunction.values()];
}

const isHitch = (phase: string): boolean => phase.startsWith("hitch ");

// The samples by function, named with the exe's PDB: the phases' shares, then the top `count` by own time, by own time
// with the system's and drivers' counted to the exe's function that called them, and by inclusive time - over every
// loop measured (and the busiest phases alone with `phaseDetail`), then over the hitches' loops alone (work past 33 ms).
export async function nameSamples(file: string, exe: string, count: number, phaseDetail = false): Promise<string> {
    const { total, samples } = parseSamples(fs.readFileSync(file, "utf8"));
    const byPhase = new Map<string, number>();
    for (const s of samples) byPhase.set(s.phase, (byPhase.get(s.phase) ?? 0) + s.own);
    const phases = [...byPhase.entries()].filter(([p]) => !isHitch(p)).sort((a, b) => b[1] - a[1]);
    const hitchPhases = [...byPhase.entries()].filter(([p]) => isHitch(p)).sort((a, b) => b[1] - a[1]);
    const hitchSamples = hitchPhases.reduce((sum, [, n]) => sum + n, 0);
    const groups = [{ title: "every loop", functions: byFunctionOf(samples, (p) => !isHitch(p)), of: total }];
    if (phaseDetail) {
        for (const [phase] of phases.slice(0, 8))
            groups.push({ title: `phase ${phase}`, functions: byFunctionOf(samples, (p) => p === phase), of: total });
    }
    if (hitchSamples)
        groups.push({ title: "the hitches", functions: byFunctionOf(samples, isHitch), of: hitchSamples });
    const exeName = path.basename(exe).toLowerCase();
    const tops = groups.map((g) => ({
        ...g,
        own: [...g.functions].sort((a, b) => b.own - a.own).slice(0, count),
        exe: [...g.functions].sort((a, b) => b.exeOwn - a.exeOwn).slice(0, count),
        incl: [...g.functions].sort((a, b) => b.inclusive - a.inclusive).slice(0, count),
    }));
    const rvas = new Set<number>();
    for (const t of tops)
        for (const f of [...t.own, ...t.exe, ...t.incl]) if (f.module.toLowerCase() === exeName) rvas.add(f.rva);
    const names = new Map<number, string>();
    const list = [...rvas];
    for (let at = 0; at < list.length; at += 200) {
        const resolved = await python([
            path.join(ROOT, "tools", "standalone", "addr2sym.py"),
            exe,
            ...list.slice(at, at + 200).map((r) => `0x${r.toString(16)}`),
        ]);
        for (const line of resolved.out.split(/\r?\n/)) {
            // (the name, without its source file and line)
            const m = /^0x([0-9a-fA-F]+) (.*?)(?: [A-Za-z]:[\\/].*)?$/.exec(line.trim());
            if (m) names.set(Number.parseInt(m[1]!, 16), m[2]!.replace(/\+0x0$/, ""));
        }
    }
    const name = (f: { module: string; rva: number }): string =>
        f.module.toLowerCase() === exeName
            ? (names.get(f.rva) ?? `0x${f.rva.toString(16)}`)
            : `${f.module}+0x${f.rva.toString(16)}`;
    const pct = (n: number, of: number): string => `${((100 * n) / Math.max(1, of)).toFixed(1)}%`.padStart(6);
    const lines = [`${total} samples (${hitchSamples} of them in hitches)`, "by phase (own samples):"];
    for (const [phase, n] of phases) lines.push(`  ${pct(n, total)} ${phase}`);
    if (hitchSamples) {
        lines.push("the hitches by phase:");
        for (const [phase, n] of hitchPhases) lines.push(`  ${pct(n, hitchSamples)} ${phase.slice("hitch ".length)}`);
    }
    for (const t of tops) {
        lines.push(`== ${t.title}: own`);
        for (const f of t.own) lines.push(`  ${pct(f.own, t.of)} ${name(f)}`);
        lines.push(`== ${t.title}: own, the system's and drivers' time counted to the exe's function that called them`);
        for (const f of t.exe) lines.push(`  ${pct(f.exeOwn, t.of)} ${name(f)}`);
        lines.push(`== ${t.title}: inclusive`);
        for (const f of t.incl) lines.push(`  ${pct(f.inclusive, t.of)} ${name(f)}`);
    }
    return lines.join("\n");
}

interface RunOptions {
    game: string;
    out: string;
    build: string | null;
    settings: string;
    levels: string[];
    seconds: number;
    runs: number;
    samples: boolean;
    lock: boolean;
    owner: string;
    set: Record<string, string>;
    skip: number;
    scenario: string | null; // (--scenario's commands, read)
    spots: SceneSpot[]; // (round PERF) --spots: the bench at these spots instead of --levels
    tods: string[];
    frontEnd: boolean; // (round FPSBRIDGE) --front-end: --scenario from the front end, no -level
}

async function runLevel(
    options: RunOptions,
    level: string,
    folder: string,
    spotCommands: string[] | null = null,
): Promise<string> {
    const { game } = options;
    clearAutomationFiles(game);
    const log = path.join(game, "thug2-decomp.log");
    const frames = path.join(game, "thug2-decomp-frames.jsonl");
    const samples = path.join(game, "thug2-decomp-samples.txt");
    for (const file of [log, frames, samples]) fs.rmSync(file, { force: true });
    const args = ["-Game", game, "-Arch", "x64", "-Seconds", String(options.seconds + 400), "-HangSeconds", "120"];
    args.push("-Shot", level, "-ShotDir", folder);
    if (!(options.frontEnd && options.scenario !== null && !spotCommands)) args.push("-Level", level);
    const commands =
        spotCommands ??
        (options.scenario !== null
            ? options.frontEnd
                ? scenarioAtFrontEnd(options.scenario)
                : scenarioFrom(level, options.scenario)
            : scenario(level, options.seconds));
    args.push("-Commands", commands.join(";"));
    const result = await powershell("run_game.ps1", args);
    fs.mkdirSync(folder, { recursive: true });
    fs.writeFileSync(path.join(folder, "run.txt"), result.out);
    for (const [from, to] of [
        [log, "game.log"],
        [frames, "frames.jsonl"],
        [samples, "samples.txt"],
    ] as const) {
        if (fs.existsSync(from)) fs.copyFileSync(from, path.join(folder, to));
    }
    if (!fs.existsSync(path.join(folder, "frames.jsonl"))) return `exit ${result.code}; no frames (frame_profile off?)`;
    if (options.samples && fs.existsSync(path.join(folder, "samples.txt"))) {
        const named = await nameSamples(
            path.join(folder, "samples.txt"),
            path.join(game, "thug2-decomp.exe"),
            30,
            true,
        );
        fs.writeFileSync(path.join(folder, "samples-named.txt"), `${named}\n`);
    }
    const label = spotCommands ? path.basename(path.dirname(folder)) : level;
    return `exit ${result.code}\n${runText(label, path.join(folder, "frames.jsonl"), options.skip, spotCommands !== null)}`;
}

async function runAll(options: RunOptions): Promise<number> {
    const { game, out } = options;
    if (!isWorkspace(game)) exitWith(`${game} isn't a workspace (C:\\Games\\THUG2-<n>): this tool runs only there`);
    const settingsText = fs.readFileSync(options.settings, "utf8");
    // (round BUDGET) the settings' render size too - a --set of it wins
    const graphics = { ...graphicsOf(settingsText), ...renderSizeOf(settingsText) };
    fs.mkdirSync(out, { recursive: true });
    const journal = path.join(out, "run.txt");
    const note = (line: string): void => {
        print(line);
        fs.appendFileSync(journal, `${line}\n`);
    };
    if (options.lock) {
        const lock = await powershell("game_lock.ps1", [
            "-Action",
            "acquire",
            "-Owner",
            options.owner,
            "-Game",
            game,
            "-WaitMinutes",
            "30",
        ]);
        note(lock.out.trim());
        if (lock.code !== 0) return 1;
    }
    const ini = path.join(game, "thug2-decomp.ini");
    const base = fs.readFileSync(ini, "utf8");
    try {
        if (options.build) {
            const deploy = await powershell("deploy_build.ps1", [
                "-Game",
                game,
                "-Arch",
                "x64",
                "-BuildDir",
                options.build,
                "-NoEditorTools",
            ]);
            note(deploy.out.trim());
            if (deploy.code !== 0) return 1;
        }
        const profile = { "debug.frame_profile": options.samples ? "2" : "1" };
        fs.writeFileSync(ini, iniFor(base, [graphics, options.set, profile], "vulkan"), "utf8");
        ensureWorkspaceMuted(game);
        for (const spot of options.spots) {
            for (const tod of options.tods) {
                // (the time of day from the start: set once the level is up, the level's light is made again - its
                // relight's work then lands in the measured frames)
                fs.writeFileSync(
                    ini,
                    iniFor(base, [graphics, options.set, profile, { "Graphics.tod": tod }], "vulkan"),
                    "utf8",
                );
                for (let run = 1; run <= options.runs; run++) {
                    const folder = path.join(out, `${spot.name}_${tod}`, `run${run}`);
                    const commands = spotScenario(spot, tod, options.seconds);
                    note(await runLevel(options, spot.level ?? "bo", folder, commands));
                }
            }
        }
        for (const level of options.spots.length ? [] : options.levels) {
            for (let run = 1; run <= options.runs; run++) {
                note(await runLevel(options, level, path.join(out, level, `run${run}`)));
            }
        }
    } finally {
        fs.writeFileSync(ini, base, "utf8");
        if (options.lock) {
            const release = await powershell("game_lock.ps1", [
                "-Action",
                "release",
                "-Owner",
                options.owner,
                "-Game",
                game,
            ]);
            note(release.out.trim());
        }
    }
    reportFolder(out, options.skip);
    return 0;
}

async function main(): Promise<number> {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            game: { type: "string" },
            out: { type: "string" },
            build: { type: "string" },
            settings: { type: "string", default: MAIN_INI },
            levels: { type: "string", default: LEVELS.join(",") },
            seconds: { type: "string", default: "30" },
            runs: { type: "string", default: "1" },
            samples: { type: "boolean", default: false },
            "no-lock": { type: "boolean", default: false },
            owner: { type: "string", default: "frame-bench" },
            set: { type: "string", multiple: true },
            skip: { type: "string", default: "120" },
            scenario: { type: "string" },
            spots: { type: "string" },
            tods: { type: "string", default: "noon" },
            "front-end": { type: "boolean", default: false },
        },
        allowPositionals: true,
    });
    const [command, first, second] = positionals;
    // (a spot bench's loops measured from the warm-up's end unless --skip says otherwise)
    const skip = values.spots && values.skip === "120" ? kSpotSkip : Number(values.skip);
    const spots = (values.spots ?? "")
        .split(",")
        .filter((name) => name !== "")
        .map((name) => kSceneSpots.find((spot) => spot.name === name) ?? exitWith(`no spot ${name} (scene_bias.ts)`));
    const set: Record<string, string> = {};
    for (const s of values.set ?? []) {
        const eq = s.indexOf("=");
        if (eq <= 0) exitWith(`--set Section.key=value (${s})`);
        set[s.slice(0, eq)] = s.slice(eq + 1);
    }
    if (command === "report" && first && positionals.length === 2) {
        print(reportFolder(path.resolve(first), values.skip === "120" && !values.spots ? null : skip));
        return 0;
    }
    if (command === "compare" && first && second && positionals.length === 3) {
        print(compareFolders(path.resolve(first), path.resolve(second), skip));
        return 0;
    }
    if (command === "run" && positionals.length === 1) {
        if (!values.game || !values.out) exitWith("run needs --game and --out");
        return runAll({
            game: path.resolve(values.game),
            out: path.resolve(values.out),
            build: values.build ? path.resolve(values.build) : null,
            settings: path.resolve(values.settings),
            levels: values.levels.split(","),
            seconds: Number(values.seconds),
            runs: Number(values.runs),
            samples: values.samples === true,
            lock: values["no-lock"] !== true,
            owner: values.owner,
            set,
            skip,
            scenario: values.scenario ? fs.readFileSync(path.resolve(values.scenario), "utf8") : null,
            spots,
            tods: values.tods.split(","),
            frontEnd: values["front-end"] === true,
        });
    }
    print(USAGE);
    return 2;
}

if (isMain(import.meta.url)) await runMain(() => main());
