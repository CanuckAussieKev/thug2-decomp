// The physrec comparer (tools/physrec/README.md): a run recorded in the original game (THPS3 / THPS4, the recorder in
// tools/physrec/recorder) against our game's replay of its inputs (src/devtools/physrec.h), frame by frame.
//
//   node tools/physrec/compare.ts <original.physrec> <ours.physrec> [--tol name=value,...] [--fields a,b,...]
//        [--all] [--segment <seconds>] [--json <out.json>] [--context N]
//
// Rows are matched by `frame`. The fields compared: those both runs have among the shared ones (pos, vel, mat, state,
// flipped, dt, in.*, stat.*, special) - `--fields` names others or a subset, `--all` every column both have. Each field
// has a tolerance (the defaults below; `--tol pos=0.5,vel=2` - by column or by its name before the first dot); a
// frame whose difference is above it fails the field. The report: per field the first frame it fails and what the
// skater was doing then (its state - so the physics step - and the buttons in both runs), the largest difference and
// the frames failed; then the first failure of all - after it the runs part, and every later difference may be its
// consequence. `--segment N` reports the first failure of each N-second segment separately (for a replay resynced at
// each segment's start - the replayer's physrec_segment). Exit code: 0 every field within tolerance, 1 a field failed,
// 2 the files can't be compared.

import * as fs from "node:fs";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { cellNumber, type PhysrecRun, readPhysrec } from "./physrec_file.ts";

const USAGE =
    "usage: compare.ts <original.physrec> <ours.physrec> [--tol name=value,...] [--fields a,b] [--all] [--segment s] " +
    "[--json out.json] [--context N]";

// The default tolerances (absolute, in the field's units: inches, inches / s, matrix entries, seconds): small - a
// float's rounding apart, not a different motion. 0: equal.
export const DEFAULT_TOLERANCES: Readonly<Record<string, number>> = {
    pos: 0.01,
    vel: 0.05,
    mat: 0.0001,
    dt: 1e-7,
    state: 0,
    flipped: 0,
    in: 0,
    stat: 0,
    special: 0,
    cam_pos: 0.01,
    cam_mat: 0.0001,
};

export const SHARED_PREFIXES = [
    "in",
    "pos",
    "vel",
    "mat",
    "state",
    "flipped",
    "dt",
    "stat",
    "special",
    "cam_pos",
    "cam_mat",
] as const;

const STATE_NAMES = ["ground", "air", "wall", "lip", "rail", "wallplant"] as const;
// The physics step each state runs, in each game (THPS3.exe / THPS4.exe: their per-frame updates 0x004A8620 /
// 0x004C8ED0 switch on the state; ours: SkaterPhysicsModule::tick_frame, src/game/rider/core_update.cpp).
const STEPS: Readonly<Record<string, readonly string[]>> = {
    THPS3: ["0x004A2130", "0x004A25A0", "0x004A38C0", "0x004A5B70", "0x004A4A60"],
    THPS4: ["0x004BFE30", "0x004C0B70", "0x004C2670", "0x004C56E0", "0x004C4030"],
    THUG2: [
        "do_ground_physics",
        "do_air_physics",
        "step_wall_ride",
        "step_coping_move",
        "step_grind_move",
        "step_wallplant",
    ],
};

export function stateName(state: number): string {
    return Number.isInteger(state) && state >= 0 && state < STATE_NAMES.length ? STATE_NAMES[state]! : `state ${state}`;
}
export function stepOf(game: string | undefined, state: number): string {
    const steps = STEPS[(game ?? "").toUpperCase()];
    const name = stateName(state);
    return steps?.[state] !== undefined ? `${name} step ${steps[state]}` : `${name} step`;
}

const BUTTONS = [
    "select",
    "L3",
    "R3",
    "start",
    "up",
    "right",
    "down",
    "left",
    "L2",
    "R2",
    "L1",
    "R1",
    "triangle",
    "circle",
    "cross",
    "square",
] as const;
export function buttonsText(wire: number): string {
    if (!Number.isFinite(wire)) return "?";
    const held = BUTTONS.filter((_, bit) => (wire & (1 << bit)) !== 0);
    return held.length ? held.join("+") : "none";
}

export function toleranceOf(column: string, tolerances: Readonly<Record<string, number>>): number {
    if (tolerances[column] !== undefined) return tolerances[column];
    const prefix = column.split(".")[0] ?? column;
    return tolerances[prefix] ?? 0;
}

export interface FieldResult {
    field: string;
    tolerance: number;
    compared: number;
    failed: number;
    firstFrame: number | null;
    firstOriginal: number | null;
    firstOurs: number | null;
    maxDifference: number;
    maxFrame: number | null;
    context: string;
}

export interface SegmentResult {
    segment: number;
    fromFrame: number;
    toFrame: number;
    firstFrame: number | null;
    firstField: string | null;
    context: string;
}

export interface Comparison {
    original: string;
    ours: string;
    frames: number;
    missing: number;
    fields: FieldResult[];
    first: FieldResult | null;
    segments: SegmentResult[];
    passed: boolean;
    // (round PHYS13) the game types the two runs started in when both headers say (freeskate, career...): a level's
    // scripts differ between them - a run replayed in another mode than it was recorded in parts where they do
    gameTypes: { original: string; ours: string } | null;
}

interface Indexed {
    run: PhysrecRun;
    column: Map<string, number>;
    byFrame: Map<number, string[]>;
}

function index(run: PhysrecRun): Indexed {
    const column = new Map(run.columns.map((name, i) => [name, i] as const));
    const byFrame = new Map<number, string[]>();
    const frameColumn = column.get("frame") ?? 0;
    for (const row of run.rows) byFrame.set(cellNumber(row[frameColumn]), row);
    return { run, column, byFrame };
}

function value(run: Indexed, row: string[] | undefined, name: string): number {
    const at = run.column.get(name);
    return row === undefined || at === undefined ? Number.NaN : cellNumber(row[at]);
}

function contextAt(orig: Indexed, ours: Indexed, frame: number): string {
    const a = orig.byFrame.get(frame);
    const b = ours.byFrame.get(frame);
    const stateA = value(orig, a, "state");
    const stateB = value(ours, b, "state");
    const buttonsA = buttonsText(value(orig, a, "in.buttons"));
    const buttonsB = buttonsText(value(ours, b, "in.buttons"));
    const speed = (run: Indexed, row: string[] | undefined) =>
        Math.hypot(value(run, row, "vel.x"), value(run, row, "vel.y"), value(run, row, "vel.z"));
    const game = orig.run.header.game;
    const buttons = buttonsA === buttonsB ? `buttons ${buttonsA}` : `buttons ${buttonsA} / ours ${buttonsB}`;
    const states =
        stateA === stateB ? `${stepOf(game, stateA)}` : `original ${stepOf(game, stateA)}, ours ${stateName(stateB)}`;
    return `${states}; ${buttons}; speed ${speed(orig, a).toFixed(2)} / ours ${speed(ours, b).toFixed(2)}`;
}

export function compareRuns(
    original: PhysrecRun,
    ours: PhysrecRun,
    options: {
        tolerances?: Readonly<Record<string, number>>;
        fields?: readonly string[];
        all?: boolean;
        segmentFrames?: number;
    } = {},
): Comparison {
    const tolerances = { ...DEFAULT_TOLERANCES, ...options.tolerances };
    const orig = index(original);
    const mine = index(ours);
    const shared = original.columns.filter((c) => c !== "frame" && c !== "time" && mine.column.has(c));
    const wanted = (column: string) => {
        if (options.all) return true;
        if (options.fields?.length) return options.fields.some((f) => column === f || column.startsWith(`${f}.`));
        const prefix = column.split(".")[0] ?? column;
        return (SHARED_PREFIXES as readonly string[]).includes(prefix);
    };
    const columns = shared.filter(wanted);
    const frames = [...orig.byFrame.keys()].filter((f) => Number.isFinite(f)).sort((a, b) => a - b);
    let compared = 0;
    let missing = 0;
    const results = columns.map(
        (field): FieldResult => ({
            field,
            tolerance: toleranceOf(field, tolerances),
            compared: 0,
            failed: 0,
            firstFrame: null,
            firstOriginal: null,
            firstOurs: null,
            maxDifference: 0,
            maxFrame: null,
            context: "",
        }),
    );
    const segmentFrames = options.segmentFrames ?? 0;
    const segments = new Map<number, SegmentResult>();
    for (const frame of frames) {
        const a = orig.byFrame.get(frame);
        const b = mine.byFrame.get(frame);
        if (b === undefined) {
            missing++;
            continue;
        }
        compared++;
        const segmentIndex = segmentFrames > 0 ? Math.floor(frame / segmentFrames) : -1;
        if (segmentIndex >= 0 && !segments.has(segmentIndex)) {
            segments.set(segmentIndex, {
                segment: segmentIndex,
                fromFrame: segmentIndex * segmentFrames,
                toFrame: (segmentIndex + 1) * segmentFrames - 1,
                firstFrame: null,
                firstField: null,
                context: "",
            });
        }
        for (const result of results) {
            // (round PHYS6: frame 0 is the update before the run - a replay puts frame 0's state after it and plays
            // the pad and the frame lengths from frame 1, so its in.* and dt are the replayer's own, not compared)
            if (frame === frames[0] && (result.field.startsWith("in.") || result.field === "dt")) continue;
            const x = value(orig, a, result.field);
            const y = value(mine, b, result.field);
            if (Number.isNaN(x) && Number.isNaN(y)) continue; // (neither has it this frame)
            result.compared++;
            const difference = Number.isNaN(x) || Number.isNaN(y) ? Number.POSITIVE_INFINITY : Math.abs(x - y);
            if (difference > result.maxDifference) {
                result.maxDifference = difference;
                result.maxFrame = frame;
            }
            if (difference > result.tolerance) {
                result.failed++;
                if (result.firstFrame === null) {
                    result.firstFrame = frame;
                    result.firstOriginal = Number.isNaN(x) ? null : x;
                    result.firstOurs = Number.isNaN(y) ? null : y;
                    result.context = contextAt(orig, mine, frame);
                }
                const segment = segments.get(segmentIndex);
                if (segment !== undefined && segment.firstFrame === null) {
                    segment.firstFrame = frame;
                    segment.firstField = result.field;
                    segment.context = contextAt(orig, mine, frame);
                }
            }
        }
    }
    let first: FieldResult | null = null;
    for (const result of results) {
        if (result.firstFrame !== null && (first === null || result.firstFrame < (first.firstFrame ?? 0)))
            first = result;
    }
    return {
        original: String(original.header.game ?? "?"),
        ours: String(ours.header.game ?? "?"),
        frames: compared,
        missing,
        fields: results,
        first,
        segments: [...segments.values()],
        passed: first === null && compared > 0 && missing === 0,
        // (round PHYS21: a recording from before the recorder wrote its game type is replayed in free skate unless
        // physrec_mode says otherwise - user_foundry, recorded in THPS3's career, failed at 1464 in free skate; such a
        // run is "unrecorded" here, so its verdict says which type ours ran in)
        gameTypes:
            typeof ours.header.game_type === "string"
                ? {
                      original:
                          typeof original.header.game_type === "string" ? original.header.game_type : "unrecorded",
                      ours: ours.header.game_type,
                  }
                : null,
    };
}

function number(x: number | null): string {
    if (x === null) return "-";
    if (!Number.isFinite(x)) return String(x);
    return Number.isInteger(x) ? String(x) : x.toPrecision(9);
}

export function reportText(comparison: Comparison): string {
    const lines: string[] = [];
    lines.push(
        `${comparison.original} against ${comparison.ours}: ${comparison.frames} frames compared` +
            (comparison.missing ? `, ${comparison.missing} of the original's frames missing in ours` : ""),
    );
    for (const r of comparison.fields) {
        if (r.firstFrame === null) {
            lines.push(
                `  ${r.field.padEnd(14)} ok      (tolerance ${r.tolerance}, largest ${number(r.maxDifference)})`,
            );
        } else {
            lines.push(
                `  ${r.field.padEnd(14)} FAILS   from frame ${r.firstFrame}: ${number(r.firstOriginal)} / ours ` +
                    `${number(r.firstOurs)} (tolerance ${r.tolerance}); ${r.failed} of ${r.compared} frames; largest ` +
                    `${number(r.maxDifference)} at ${r.maxFrame} - ${r.context}`,
            );
        }
    }
    if (comparison.segments.length) {
        lines.push("segments:");
        for (const s of comparison.segments) {
            lines.push(
                s.firstFrame === null
                    ? `  ${s.segment} (frames ${s.fromFrame}-${s.toFrame}): ok`
                    : `  ${s.segment} (frames ${s.fromFrame}-${s.toFrame}): first ${s.firstField} at ${s.firstFrame} - ${s.context}`,
            );
        }
    }
    const types = comparison.gameTypes;
    const mismatch =
        types !== null && types.original !== types.ours
            ? types.original === "unrecorded"
                ? ` (NOTE: the recording doesn't say its game type, replayed in ${types.ours} - physrec_mode)`
                : ` (NOTE: recorded in ${types.original}, replayed in ${types.ours} - physrec_mode)`
            : "";
    if (comparison.first) {
        const f = comparison.first;
        lines.push(
            `FAIL: the runs part at frame ${f.firstFrame}: ${f.field} ${number(f.firstOriginal)} / ours ` +
                `${number(f.firstOurs)} - ${f.context}${mismatch}`,
        );
    } else if (comparison.passed) {
        lines.push(`PASS: every field within its tolerance on every frame${mismatch}`);
    } else {
        lines.push("FAIL: nothing compared or frames missing");
    }
    return `${lines.join("\n")}\n`;
}

function parseTolerances(text: string | undefined): Record<string, number> {
    const out: Record<string, number> = {};
    for (const part of (text ?? "").split(",")) {
        if (!part.trim()) continue;
        const [name, raw] = part.split("=");
        const value = Number(raw);
        if (!name || !Number.isFinite(value)) throw new Error(`--tol ${part}: name=value`);
        out[name.trim()] = value;
    }
    return out;
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { positionals, values } = parseCli(USAGE, {
        args: argv,
        allowPositionals: true,
        options: {
            tol: { type: "string" },
            fields: { type: "string" },
            all: { type: "boolean" },
            segment: { type: "string" },
            json: { type: "string" },
        },
    });
    if (positionals.length !== 2) {
        print(USAGE);
        return 2;
    }
    let comparison: Comparison;
    try {
        const original = readPhysrec(positionals[0]!);
        const ours = readPhysrec(positionals[1]!);
        const segmentSeconds = values.segment === undefined ? 0 : Number(values.segment);
        comparison = compareRuns(original, ours, {
            tolerances: parseTolerances(values.tol),
            ...(values.fields ? { fields: values.fields.split(",") } : {}),
            all: values.all === true,
            segmentFrames: segmentSeconds > 0 ? Math.round(segmentSeconds * 60) : 0,
        });
    } catch (error) {
        print(`compare: ${error instanceof Error ? error.message : String(error)}`);
        return 2;
    }
    process.stdout.write(reportText(comparison));
    if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(comparison, null, 2)}\n`);
    return comparison.passed ? 0 : 1;
}

if (isMain(import.meta.url)) await runMain(() => main());
