// NOT ORIGINAL - (round RETHINK0) the device's time a pass, per segment of one game session: a bench scenario marks its
// segments with `echo seg <name>` (settings or `console rt dev` switches changed between them - the same level, pose and
// device state for every one, the baseline repeated in between), the game logs a "gpu passes:" report every 300 frames
// with `[debug] frame_profile=1` (each pass's own device time a frame), and this tool gives each segment's mean over its
// reports - the first `--skip` reports of a segment left out (they hold frames from before the change and the settling).
//
//   node tools/game/pass_segments.ts <game.log>[=<gpu.csv>]... [--skip 1] [--least 0.05] [--against <segment>]
//                                    [--json out.json]
//
// A segment named more than once (in one log or over several) is shown once: the mean of its runs, and the runs' spread
// in the "all passes" row. A log's gpu.csv is a watcher's record of the session (a line every few seconds: time, the
// GPU's load, memory, temperature, clock, power, the count of `echo seg` marks in the game's log so far, the names of
// other programs then drawing on the same GPU): a segment during which another program drew is left out - the device's
// time for a pass is only its own when nothing else shares the device.
import * as fs from "node:fs";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const USAGE =
    "usage: pass_segments.ts <game.log>[=<gpu.csv>]... [--skip 1] [--least 0.05] [--against <segment>] [--json out.json]";

export interface SegmentTimes {
    name: string;
    runs: number; // how many times the segment was run
    reports: number; // the reports averaged, all runs
    passes: Map<string, number>; // own ms a frame
    totals: number[]; // each run's sum of the passes' own times
}

// The marks (counted from 1, as the watcher counts them) during which another program drew on the GPU.
export function sharedMarks(csv: string): Set<number> {
    const out = new Set<number>();
    for (const line of csv.split(/\r?\n/)) {
        const cells = line.split(",");
        if (cells.length >= 8 && cells[7]!.trim() !== "") out.add(Number(cells[6]));
    }
    return out;
}

type Runs = Map<string, { runs: Map<string, number[]>[]; reports: number }>;

// The log's segments: each `echo seg <name>` to the next (or `echo seg end` / the log's end).
export function segmentsOf(log: string, skip: number, shared: ReadonlySet<number> = new Set()): SegmentTimes[] {
    const byName: Runs = new Map();
    addSegments(byName, log, skip, shared);
    return timesOf(byName);
}

function addSegments(byName: Runs, log: string, skip: number, shared: ReadonlySet<number>): void {
    let current: { name: string; blocks: Map<string, number>[] } | undefined;
    let block: Map<string, number> | undefined;
    let marks = 0;
    const close = (): void => {
        if (!current || current.name === "end" || shared.has(marks)) return;
        const kept = current.blocks.slice(skip).filter((b) => b.size > 0);
        const entry = byName.get(current.name) ?? { runs: [], reports: 0 };
        const run = new Map<string, number[]>();
        for (const b of kept) for (const [pass, ms] of b) run.set(pass, [...(run.get(pass) ?? []), ms]);
        if (kept.length) entry.runs.push(run);
        entry.reports += kept.length;
        byName.set(current.name, entry);
    };
    for (const line of log.split(/\r?\n/)) {
        const mark = /^automation: echo seg (\S+)$/.exec(line);
        if (mark) {
            close();
            marks++;
            current = { name: mark[1]!, blocks: [] };
            block = undefined;
            continue;
        }
        if (!current) continue;
        if (line.startsWith("gpu passes: ")) {
            block = new Map();
            current.blocks.push(block);
            continue;
        }
        const pass = /^gpu pass: (.*) ([\d.]+) ms \(own ([\d.]+)\) a frame/.exec(line);
        if (pass && block) block.set(pass[1]!, Number(pass[3]));
    }
    close();
}

function timesOf(byName: Runs): SegmentTimes[] {
    const out: SegmentTimes[] = [];
    for (const [name, entry] of byName) {
        const passes = new Map<string, number>();
        const totals: number[] = [];
        const mean = (v: number[]): number => v.reduce((s, x) => s + x, 0) / v.length;
        for (const run of entry.runs) {
            let total = 0;
            for (const [pass, values] of run) {
                total += mean(values);
                passes.set(pass, (passes.get(pass) ?? 0) + mean(values) / entry.runs.length);
            }
            totals.push(total);
        }
        out.push({ name, runs: entry.runs.length, reports: entry.reports, passes, totals });
    }
    return out;
}

export function tableOf(segments: SegmentTimes[], least: number, against: string | undefined): string[] {
    const base = segments.find((s) => s.name === against) ?? segments[0];
    if (!base) return ["no segments (the scenario's `echo seg <name>` lines, [debug] frame_profile=1)"];
    const names = new Set<string>();
    for (const s of segments) for (const [pass, ms] of s.passes) if (ms >= least) names.add(pass);
    const order = [...names].sort((a, b) => (base.passes.get(b) ?? 0) - (base.passes.get(a) ?? 0));
    const column = 9;
    const cell = (v: number | undefined): string => (v === undefined ? "-" : v.toFixed(2)).padStart(column);
    const lines = [
        `${"own ms a frame".padEnd(58)}${segments.map((s) => s.name.slice(0, column - 1).padStart(column)).join("")}`,
    ];
    const sum = (s: SegmentTimes): number => s.totals.reduce((a, x) => a + x, 0) / Math.max(1, s.totals.length);
    lines.push(`${"all passes".padEnd(58)}${segments.map((s) => cell(sum(s))).join("")}`);
    lines.push(`${`  less ${base.name}`.padEnd(58)}${segments.map((s) => cell(sum(s) - sum(base))).join("")}`);
    lines.push(
        `${"  runs: least - most".padEnd(58)}${segments.map((s) => (s.totals.length > 1 ? `${Math.min(...s.totals).toFixed(1)}-${Math.max(...s.totals).toFixed(1)}` : `${s.reports} rep`).padStart(column)).join("")}`,
    );
    for (const pass of order)
        lines.push(`${pass.slice(0, 57).padEnd(58)}${segments.map((s) => cell(s.passes.get(pass))).join("")}`);
    return lines;
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            skip: { type: "string", default: "1" },
            least: { type: "string", default: "0.05" },
            against: { type: "string" },
            json: { type: "string" },
        },
        allowPositionals: true,
    });
    if (!positionals[0]) exitWith(USAGE);
    const byName: Runs = new Map();
    for (const given of positionals) {
        const [log, csv] = given.split("=") as [string, string | undefined];
        const shared = csv ? sharedMarks(fs.readFileSync(csv, "utf8")) : new Set<number>();
        if (shared.size)
            print(`${log}: marks ${[...shared].sort((a, b) => a - b).join(", ")} left out (the GPU was shared)`);
        addSegments(byName, fs.readFileSync(log, "utf8"), Number(values.skip), shared);
    }
    const segments = timesOf(byName);
    for (const line of tableOf(segments, Number(values.least), values.against)) print(line);
    if (values.json) {
        fs.writeFileSync(
            values.json,
            JSON.stringify(
                segments.map((s) => ({ ...s, passes: Object.fromEntries(s.passes) })),
                null,
                1,
            ),
        );
    }
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
