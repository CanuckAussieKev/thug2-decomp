// The twin session's comparer (tools/physrec/README.md "Twin sessions"): the original THUG1's trace (the recorder's
// twin side, tools/physrec/recorder/twin_thug1.cpp) against our game's (src/devtools/twin.h), written in one format by
// both while they played the same pad frame for frame. It reports where the goal flow parts: the first script start
// or traced script command one game ran and the other didn't (or ran with other parameters), with the skater's
// positions and the pads at that frame as context.
//
//   node tools/physrec/twin_compare.ts <thug1.trace> <ours.trace> [--window N] [--ignore regex] [--params]
//        [--max N] [--json out.json] [--names <file or folder>,...] [--shots <folder>]
//
// Epochs are matched by the shared epoch number both games wrote on their E lines (an epoch one game had alone is
// listed, not compared); in an epoch, frames by number. An event (S: a script started, C: a traced command) matches
// one of the same name on the other side within --window frames (default 2): the games are at most a frame apart, and
// a frame's events may fall either side of the pad read. The random draws (D lines) are compared by consumer: for each
// (script, object) its n-th draws (the keyed streams are seeded once an epoch), the first that differs - or how many
// each game drew. --names: the checksums named from the words in these files (a folder: every file in it, e.g. the
// ported career's scripts, <game>\thug2-decomp-thug1) - the traces write checksums, and our game names only those its
// debug name table knows. --params also compares the matched events' parameters (the
// first difference reported). --ignore drops events whose name (as ours names it, or its checksum) matches. Exit code:
// 0 no event differs, 1 some do, 2 the traces can't be compared.
// (round T1TWIN2) The skaters: the first frame their velocities part (F lines' v=, units a second) with ours' K line
// there (what decides the pushing and the speed); the pads compared with the sticks. --shots: the session's paired
// shots folder (tools/game/twin.ts) - each pair made one side-by-side picture (<stem>_pair.png, THUG1 left), and the
// report names the pair nearest each difference it lists.

import * as fs from "node:fs";
import * as path from "node:path";
import { nameChecksum } from "thug2-level-converter-core/level_port/qb_data.ts";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng, encodePng } from "../pbr_maps/png.ts";

const USAGE =
    "usage: twin_compare.ts <thug1.trace> <ours.trace> [--window N] [--ignore regex] [--params] [--max N] " +
    "[--json out.json]";

export interface TwinEvent {
    kind: "S" | "C";
    epoch: number; // the trace's epoch index
    frame: number; // -1: outside a sim frame
    name: string; // the script's checksum (S) or the command's name (C)
    object: string; // S: the object id
    params: string;
    line: number;
}

// A random draw and its consumer (the keyed streams': the script running and its object, or the object updating;
// "- -" a draw from the game's own streams).
export interface TwinDraw {
    epoch: number;
    frame: number;
    consumer: string; // `${script} ${object}`
    stream: number;
    limit: number;
    result: number;
}

export interface TwinFrame {
    x: number;
    y: number;
    z: number;
    buttons: string;
    draws: [number, number];
    unsynced: boolean;
    velocity?: [number, number, number]; // (v=, units a second)
    sticks?: string; // (the pad's bytes 4..7)
}

export interface TwinEpoch {
    index: number;
    seq: number;
    synced: boolean;
    level: string;
}

export interface TwinTrace {
    header: Record<string, string>;
    epochs: TwinEpoch[];
    events: TwinEvent[];
    draws: TwinDraw[];
    frames: Map<string, TwinFrame>; // `${epoch}:${frame}`
    names: Map<string, string>; // checksum -> name (ours' N lines)
    physics: Map<string, string>; // `${epoch}:${frame}` -> the K line (the skater's physics; THUG1's since TWIN9)
    // (round TWIN6) the skater's score as each T line wrote it (a change at a sim frame's pad read), by epoch
    scores?: Map<number, TwinScore[]>;
}

// (round TWIN6) A T line: the total, the score pot (base x multiplier), the last trick landed's score.
export interface TwinScore {
    frame: number;
    total: number;
    pot: number;
    last: number;
}

// (round TWIN6) The first score state the games part at in an epoch: the n-th change of each (frames may differ by a
// few - a change matches the other's n-th whatever its frame), or the count of changes when one game has fewer.
export interface ScoreDifference {
    seq: number;
    index: number; // the change's number in the epoch
    thug1?: TwinScore;
    ours?: TwinScore;
}

// (round TWINTH4) The original game a trace names in its header (game=THUG1 / THPS4 / THPS3; an older trace: THUG1).
export function originalName(trace: TwinTrace): string {
    return trace.header["game"] ?? "THUG1";
}

// The text of a struct as both sides write it: {key=value ...}, nesting kept.
function splitRest(rest: string): [string, string] {
    const space = rest.indexOf(" ");
    return space < 0 ? [rest, ""] : [rest.slice(0, space), rest.slice(space + 1)];
}

export function parseTrace(text: string): TwinTrace {
    const trace: TwinTrace = {
        header: {},
        epochs: [],
        events: [],
        draws: [],
        frames: new Map(),
        names: new Map(),
        physics: new Map(),
        scores: new Map(),
    };
    const lines = text.split(/\r?\n/);
    lines.forEach((raw, i) => {
        const line = raw.trimEnd();
        if (line.startsWith("# twin-trace")) {
            for (const part of line.split(" ").slice(2)) {
                const eq = part.indexOf("=");
                if (eq > 0) trace.header[part.slice(0, eq)] = part.slice(eq + 1);
            }
            return;
        }
        if (line.length < 2 || line[1] !== " ") return;
        const kind = line[0];
        const body = line.slice(2);
        if (kind === "N") {
            const [checksum, name] = splitRest(body);
            trace.names.set(checksum.toLowerCase(), name);
            return;
        }
        const [epochText, afterEpoch] = splitRest(body);
        if (kind === "E") {
            const parts = afterEpoch.split(" ");
            const level = parts.find((p) => p.startsWith("level="))?.slice(6) ?? "";
            trace.epochs.push({
                index: Number(epochText),
                seq: Number(parts[0]),
                synced: parts[1] === "synced",
                level,
            });
            return;
        }
        const [frameText, rest] = splitRest(afterEpoch);
        const epoch = Number(epochText);
        const frame = Number(frameText);
        if (kind === "F") {
            const p = rest.split(" ");
            const entry: TwinFrame = {
                x: Number(p[0]),
                y: Number(p[1]),
                z: Number(p[2]),
                buttons: p[3] ?? "",
                draws: [Number(p[4] ?? 0), Number(p[5] ?? 0)],
                unsynced: p.slice(6).includes("unsynced"),
            };
            const v = p.find((word) => word.startsWith("v="));
            if (v) {
                const [vx = 0, vy = 0, vz = 0] = v.slice(2).split(",").map(Number);
                entry.velocity = [vx, vy, vz];
            }
            const sticks = p.find((word) => word.startsWith("sticks="));
            if (sticks) entry.sticks = sticks.slice(7);
            trace.frames.set(`${epoch}:${frame}`, entry);
        } else if (kind === "K") {
            trace.physics.set(`${epoch}:${frame}`, rest);
        } else if (kind === "T") {
            const [total = 0, pot = 0, last = 0] = rest.split(" ").map(Number);
            const list = trace.scores!.get(epoch) ?? [];
            list.push({ frame, total, pot, last });
            trace.scores!.set(epoch, list);
        } else if (kind === "S") {
            const [name, afterName] = splitRest(rest);
            const [object, params] = splitRest(afterName);
            trace.events.push({ kind, epoch, frame, name: name.toLowerCase(), object, params, line: i + 1 });
        } else if (kind === "D") {
            const p = rest.split(" ");
            trace.draws.push({
                epoch,
                frame,
                consumer: `${(p[0] ?? "-").toLowerCase()} ${(p[1] ?? "-").toLowerCase()}`,
                stream: Number(p[2]),
                limit: Number(p[3]),
                result: Number(p[4]),
            });
        } else if (kind === "C") {
            const [name, params] = splitRest(rest);
            trace.events.push({ kind, epoch, frame, name, object: "", params, line: i + 1 });
        }
    });
    return trace;
}

export interface Divergence {
    seq: number;
    frame: number;
    side: "thug1" | "ours" | "both";
    what: string; // "only in THUG1", "only in ours", "params differ"
    event: string;
    other?: string;
    context: string;
}

// A consumer whose draws differ between the games: its first draw that differs, or how many each drew.
export interface DrawDifference {
    seq: number;
    consumer: string; // its names where ours knows them
    frame: number;
    what: string; // "THUG1 drew 3, ours 2" / "draw 2: THUG1 17 of 100, ours 54 of 100"
}

export interface EpochReport {
    seq: number;
    level: string;
    thug1Frames: number;
    oursFrames: number;
    thug1Unsynced: number; // THUG1's frames run without the host's pad (the lockstep broken)
    events: number;
    matched: number;
    onlyThug1: number;
    onlyOurs: number;
    paramsDiffer: number;
    buttonsDiffer: number;
    firstButtonsDiffer: number; // -1: none
    maxDrift: number;
    consumers: number;
    consumersDiffer: number;
}

// The first frame of an epoch where the skaters' velocities differ by more than the tolerance (both traces with v=).
export interface SkaterParting {
    seq: number;
    frame: number;
    thug1: TwinFrame;
    ours: TwinFrame;
    apart: number; // their positions' distance there
    speeds: [number, number]; // horizontal speeds, units a second
    physics?: string; // ours' K line at that frame
    thug1Physics?: string; // (round TWIN9) THUG1's K line there (its tracer writes one since TWIN9)
    // the horizontal speeds of the frames from the parting on (a few), and over the epoch's first 120 frames each
    // game's steady values: its highest speed and its biggest frame-to-frame gain (a second, a second)
    following: [number, number][];
    topSpeed: [number, number];
    topGain: [number, number];
}

export interface TwinComparison {
    original: string; // (round TWINTH4) the original game's name, from its trace's header (game=): THUG1, THPS4, THPS3
    epochs: EpochReport[];
    partings: SkaterParting[];
    shots?: ShotPair[]; // (--shots: the session's paired shots)
    alone: { side: "thug1" | "ours"; seq: number; level: string }[];
    divergences: Divergence[];
    draws: DrawDifference[];
    scores?: ScoreDifference[]; // (round TWIN6)
    passed: boolean;
}

export interface CompareOptions {
    window?: number;
    ignore?: RegExp;
    params?: boolean;
    velocityTolerance?: number; // (units a second: 1)
}

const horizontal = (f: TwinFrame) => (f.velocity ? Math.hypot(f.velocity[0], f.velocity[2]) : 0);

function skaterParting(
    thug1: TwinTrace,
    ours: TwinTrace,
    e1: TwinEpoch,
    e2: TwinEpoch,
    frames: number,
    tolerance: number,
): SkaterParting | null {
    const topSpeed: [number, number] = [0, 0];
    const topGain: [number, number] = [0, 0];
    const last: [number, number] = [-1, -1];
    for (let k = 0; k < Math.min(frames, 120); ++k) {
        const pair = [thug1.frames.get(`${e1.index}:${k}`), ours.frames.get(`${e2.index}:${k}`)];
        pair.forEach((f, side) => {
            if (!f?.velocity) return;
            const speed = horizontal(f);
            topSpeed[side] = Math.max(topSpeed[side]!, speed);
            if (last[side]! >= 0) topGain[side] = Math.max(topGain[side]!, speed - last[side]!);
            last[side] = speed;
        });
    }
    for (let k = 0; k < frames; ++k) {
        const a = thug1.frames.get(`${e1.index}:${k}`);
        const b = ours.frames.get(`${e2.index}:${k}`);
        if (!a?.velocity || !b?.velocity) continue;
        const dv = Math.hypot(
            a.velocity[0] - b.velocity[0],
            a.velocity[1] - b.velocity[1],
            a.velocity[2] - b.velocity[2],
        );
        if (dv <= tolerance) continue;
        const following: [number, number][] = [];
        for (let j = k; j < Math.min(frames, k + 8); ++j) {
            const fa = thug1.frames.get(`${e1.index}:${j}`);
            const fb = ours.frames.get(`${e2.index}:${j}`);
            if (fa && fb) following.push([horizontal(fa), horizontal(fb)]);
        }
        const physics = ours.physics.get(`${e2.index}:${k}`);
        const thug1Physics = thug1.physics.get(`${e1.index}:${k}`);
        return {
            seq: e1.seq,
            frame: k,
            thug1: a,
            ours: b,
            apart: Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z),
            speeds: [horizontal(a), horizontal(b)],
            ...(physics ? { physics } : {}),
            ...(thug1Physics ? { thug1Physics } : {}),
            following,
            topSpeed,
            topGain,
        };
    }
    return null;
}

function frameCount(trace: TwinTrace, epoch: number): number {
    let count = 0;
    for (const key of trace.frames.keys()) if (key.startsWith(`${epoch}:`)) ++count;
    return count;
}

export function eventName(event: TwinEvent, names: Map<string, string>): string {
    return event.kind === "S" ? (names.get(event.name) ?? event.name) : event.name;
}

function contextOf(thug1: TwinTrace, ours: TwinTrace, e1: number, e2: number, frame: number): string {
    const name = originalName(thug1);
    const a = thug1.frames.get(`${e1}:${frame}`);
    const b = ours.frames.get(`${e2}:${frame}`);
    if (!a || !b) return `frame ${frame}${a ? "" : ` (no ${name} frame)`}${b ? "" : " (no frame of ours)"}`;
    const drift = Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z);
    return (
        `frame ${frame}: ${name} at (${a.x}, ${a.y}, ${a.z}) pad ${a.buttons}, ours at (${b.x}, ${b.y}, ${b.z}) pad ` +
        `${b.buttons} - ${drift.toFixed(1)} apart`
    );
}

function consumerName(consumer: string, names: Map<string, string>): string {
    const [script = "-", object = "-"] = consumer.split(" ");
    const scriptName = script === "0x00000000" ? "(no script)" : (names.get(script) ?? script);
    const objectName = object === "0xffffffff" ? "(no object)" : (names.get(object) ?? object);
    return consumer === "- -" ? "the game's own streams" : `${scriptName} on ${objectName}`;
}

// Each consumer's draws in order: the first that differs, or the counts.
function compareDraws(
    thug1: TwinTrace,
    ours: TwinTrace,
    e1: TwinEpoch,
    e2: TwinEpoch,
    frames: number,
    names: Map<string, string>,
    report: EpochReport,
    result: TwinComparison,
): void {
    const group = (draws: TwinDraw[], epoch: number) => {
        const out = new Map<string, TwinDraw[]>();
        for (const d of draws) {
            if (d.epoch !== epoch || d.frame < 0 || d.frame >= frames) continue;
            const list = out.get(d.consumer);
            if (list) list.push(d);
            else out.set(d.consumer, [d]);
        }
        return out;
    };
    const name = originalName(thug1);
    const a = group(thug1.draws, e1.index);
    const b = group(ours.draws, e2.index);
    const consumers = new Set([...a.keys(), ...b.keys()]);
    report.consumers = consumers.size;
    for (const consumer of consumers) {
        const da = a.get(consumer) ?? [];
        const db = b.get(consumer) ?? [];
        // (a consumer's streams are seeded once an epoch: its n-th draws compared, on whatever frames they came)
        let difference: DrawDifference | null = null;
        const n = Math.min(da.length, db.length);
        for (let i = 0; i < n && !difference; ++i) {
            const x = da[i]!;
            const y = db[i]!;
            if (x.result !== y.result || x.limit !== y.limit) {
                difference = {
                    seq: e1.seq,
                    consumer,
                    frame: Math.min(x.frame, y.frame),
                    what:
                        `draw ${i + 1} (${name} frame ${x.frame}, ours ${y.frame}): ${name} ${x.result} of ${x.limit}, ` +
                        `ours ${y.result} of ${y.limit}`,
                };
            }
        }
        if (!difference && da.length !== db.length) {
            const next = (da.length > db.length ? da : db)[n]!;
            difference = {
                seq: e1.seq,
                consumer,
                frame: next.frame,
                what: `${name} drew ${da.length}, ours ${db.length} (the first ${n} the same)`,
            };
        }
        if (difference) {
            ++report.consumersDiffer;
            result.draws.push({ ...difference, consumer: consumerName(consumer, names) });
        }
    }
}

// (round TWIN6) The first of an epoch's score changes the games part at (null: the same states in the same order).
export function compareScores(a: readonly TwinScore[], b: readonly TwinScore[], seq: number): ScoreDifference | null {
    const same = (x: TwinScore, y: TwinScore) => x.total === y.total && x.pot === y.pot && x.last === y.last;
    // (the changes only: a line repeating the side's state - from nothing at the epoch's start - is no change; THUG1's
    // recorder writes its epoch's first state, ours only what changes)
    const changes = (list: readonly TwinScore[]): TwinScore[] => {
        let at: TwinScore = { frame: 0, total: 0, pot: 0, last: 0 };
        return list.filter((x) => {
            const changed = !same(x, at);
            at = x;
            return changed;
        });
    };
    const ca = changes(a);
    const cb = changes(b);
    for (let i = 0; i < Math.max(ca.length, cb.length); ++i) {
        const x = ca[i];
        const y = cb[i];
        if (x && y && same(x, y) && x.frame === y.frame) continue;
        return { seq, index: i, ...(x ? { thug1: x } : {}), ...(y ? { ours: y } : {}) };
    }
    return null;
}

export function compareTraces(thug1: TwinTrace, ours: TwinTrace, options: CompareOptions = {}): TwinComparison {
    const window = options.window ?? 2;
    const names = new Map([...thug1.names, ...ours.names]);
    const result: TwinComparison = {
        original: originalName(thug1),
        epochs: [],
        partings: [],
        alone: [],
        divergences: [],
        draws: [],
        passed: true,
    };
    const oursBySeq = new Map(ours.epochs.map((e) => [e.seq, e]));
    const thug1Seqs = new Set(thug1.epochs.map((e) => e.seq));
    for (const e of ours.epochs)
        if (!thug1Seqs.has(e.seq)) result.alone.push({ side: "ours", seq: e.seq, level: e.level });
    const kept = (event: TwinEvent) =>
        event.frame >= 0 &&
        !(options.ignore && (options.ignore.test(eventName(event, names)) || options.ignore.test(event.name)));
    for (const e1 of thug1.epochs) {
        const e2 = oursBySeq.get(e1.seq);
        if (!e2) {
            result.alone.push({ side: "thug1", seq: e1.seq, level: e1.level });
            continue;
        }
        const report: EpochReport = {
            seq: e1.seq,
            level: e1.level,
            thug1Frames: frameCount(thug1, e1.index),
            oursFrames: frameCount(ours, e2.index),
            thug1Unsynced: [...thug1.frames.entries()].filter(
                ([key, f]) => key.startsWith(`${e1.index}:`) && f.unsynced,
            ).length,
            events: 0,
            matched: 0,
            onlyThug1: 0,
            onlyOurs: 0,
            paramsDiffer: 0,
            buttonsDiffer: 0,
            firstButtonsDiffer: -1,
            maxDrift: 0,
            consumers: 0,
            consumersDiffer: 0,
        };
        const frames = Math.min(report.thug1Frames, report.oursFrames);
        for (let k = 0; k < frames; ++k) {
            const a = thug1.frames.get(`${e1.index}:${k}`);
            const b = ours.frames.get(`${e2.index}:${k}`);
            if (!a || !b) continue;
            if (
                a.buttons !== b.buttons ||
                (a.sticks !== undefined && b.sticks !== undefined && a.sticks !== b.sticks)
            ) {
                ++report.buttonsDiffer;
                if (report.firstButtonsDiffer < 0) report.firstButtonsDiffer = k;
            }
            report.maxDrift = Math.max(report.maxDrift, Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z));
        }
        const parting = skaterParting(thug1, ours, e1, e2, frames, options.velocityTolerance ?? 1);
        if (parting) result.partings.push(parting);
        const a = thug1.events.filter((ev) => ev.epoch === e1.index && kept(ev) && ev.frame < frames + window);
        const b = ours.events.filter((ev) => ev.epoch === e2.index && kept(ev) && ev.frame < frames + window);
        report.events = a.length + b.length;
        const used = new Array<boolean>(b.length).fill(false);
        // (ours' events by name, in order: the first unused within the window matches)
        const byName = new Map<string, number[]>();
        b.forEach((ev, i) => {
            const key = `${ev.kind} ${ev.name}`;
            const list = byName.get(key);
            if (list) list.push(i);
            else byName.set(key, [i]);
        });
        for (const ev of a) {
            const list = byName.get(`${ev.kind} ${ev.name}`) ?? [];
            const found = list.find((i) => !used[i] && Math.abs(b[i]!.frame - ev.frame) <= window);
            if (found === undefined) {
                ++report.onlyThug1;
                result.divergences.push({
                    seq: e1.seq,
                    frame: ev.frame,
                    side: "thug1",
                    what: `only in ${result.original}`,
                    event: `${ev.kind} ${eventName(ev, names)} ${ev.params}`,
                    context: contextOf(thug1, ours, e1.index, e2.index, ev.frame),
                });
                continue;
            }
            used[found] = true;
            ++report.matched;
            const other = b[found]!;
            if (options.params && other.params !== ev.params) {
                ++report.paramsDiffer;
                result.divergences.push({
                    seq: e1.seq,
                    frame: ev.frame,
                    side: "both",
                    what: "params differ",
                    event: `${ev.kind} ${eventName(ev, names)} ${ev.params}`,
                    other: other.params,
                    context: contextOf(thug1, ours, e1.index, e2.index, ev.frame),
                });
            }
        }
        b.forEach((ev, i) => {
            if (used[i]) return;
            ++report.onlyOurs;
            result.divergences.push({
                seq: e1.seq,
                frame: ev.frame,
                side: "ours",
                what: "only in ours",
                event: `${ev.kind} ${eventName(ev, names)} ${ev.params}`,
                context: contextOf(thug1, ours, e1.index, e2.index, ev.frame),
            });
        });
        compareDraws(thug1, ours, e1, e2, frames, names, report, result);
        const scoreDiff = compareScores(thug1.scores?.get(e1.index) ?? [], ours.scores?.get(e2.index) ?? [], e1.seq);
        if (scoreDiff) {
            result.scores ??= [];
            result.scores.push(scoreDiff);
        }
        result.epochs.push(report);
    }
    result.divergences.sort((x, y) => x.seq - y.seq || x.frame - y.frame);
    result.draws.sort((x, y) => x.seq - y.seq || x.frame - y.frame);
    result.passed = result.divergences.length === 0 && result.draws.length === 0;
    return result;
}

export function reportText(comparison: TwinComparison, max = 20): string {
    const out: string[] = [];
    const name = comparison.original;
    out.push("epochs both games ran (by the shared epoch number):");
    for (const e of comparison.epochs) {
        out.push(
            `  epoch ${e.seq} level ${e.level}: frames ${name} ${e.thug1Frames} / ours ${e.oursFrames}` +
                (e.thug1Unsynced ? ` (${name} ran ${e.thug1Unsynced} without our pad)` : "") +
                `; events ${e.events}, ` +
                `matched ${e.matched}, only ${name} ${e.onlyThug1}, only ours ${e.onlyOurs}` +
                (e.paramsDiffer ? `, params differ ${e.paramsDiffer}` : "") +
                `; pads differ on ${e.buttonsDiffer} frames` +
                (e.firstButtonsDiffer >= 0 ? ` (first ${e.firstButtonsDiffer})` : "") +
                `; positions up to ${e.maxDrift.toFixed(1)} apart; random consumers ${e.consumers}, ` +
                `${e.consumersDiffer} drawing differently`,
        );
    }
    for (const a of comparison.alone)
        out.push(`  epoch ${a.seq} level ${a.level}: only ${a.side === "thug1" ? name : "ours"} ran it`);
    const shotOf = (seq: number, frame: number) => {
        const shot = nearestShot(comparison, seq, frame);
        return shot ? ` [shots: ${shot}]` : "";
    };
    for (const p of comparison.partings) {
        const v = (f: TwinFrame) => (f.velocity ?? [0, 0, 0]).map((n) => n.toFixed(2)).join(", ");
        out.push(
            `the skaters' velocities part in epoch ${p.seq} at frame ${p.frame}: ${name} (${v(p.thug1)}) ours (${v(p.ours)}) - ` +
                `horizontal ${p.speeds[0].toFixed(2)} / ${p.speeds[1].toFixed(2)} a second, ${p.apart.toFixed(2)} apart${shotOf(p.seq, p.frame)}`,
        );
        out.push(
            `  the next frames' speeds (${name} / ours): ${p.following.map(([a, b]) => `${a.toFixed(1)}/${b.toFixed(1)}`).join(" ")}`,
        );
        out.push(
            `  the epoch's first 120 frames: top speed ${name} ${p.topSpeed[0].toFixed(1)}, ours ${p.topSpeed[1].toFixed(1)}; ` +
                `biggest gain a frame ${name} ${p.topGain[0].toFixed(2)}, ours ${p.topGain[1].toFixed(2)}`,
        );
        if (p.physics) out.push(`  ours' physics there:${p.physics}`);
        if (p.thug1Physics) out.push(`  ${name}'s physics there:${p.thug1Physics}`);
    }
    if (comparison.draws.length) {
        out.push(
            `${comparison.draws.length} random consumers draw differently - the first ${Math.min(max, comparison.draws.length)}:`,
        );
        for (const d of comparison.draws.slice(0, max))
            out.push(`  epoch ${d.seq} frame ${d.frame}: ${d.consumer}: ${d.what}${shotOf(d.seq, d.frame)}`);
    }
    for (const d of comparison.scores ?? []) {
        const t = (x?: TwinScore) => (x ? `frame ${x.frame}: total ${x.total} pot ${x.pot} last ${x.last}` : "none");
        out.push(`the scores part in epoch ${d.seq} at change ${d.index}: ${name} ${t(d.thug1)}; ours ${t(d.ours)}`);
    }
    if (comparison.divergences.length === 0) {
        out.push("no event differs");
        return `${out.join("\n")}\n`;
    }
    out.push(
        `${comparison.divergences.length} events differ - the first ${Math.min(max, comparison.divergences.length)}:`,
    );
    for (const d of comparison.divergences.slice(0, max)) {
        out.push(`  epoch ${d.seq} frame ${d.frame}: ${d.what}: ${d.event}${shotOf(d.seq, d.frame)}`);
        if (d.other !== undefined) out.push(`      ours: ${d.other}`);
        out.push(`      ${d.context}`);
    }
    return `${out.join("\n")}\n`;
}

// --- the paired shots (tools/game/twin.ts --shots) ---
export interface ShotPair {
    epoch: number; // the trace's epoch index (both games count them alike)
    seq: number; // the shared epoch number (-1: not known)
    frame: number;
    stem: string; // e<epoch>_f<frame>_<reason>
    thug1?: string;
    ours?: string;
    pair?: string; // the side-by-side picture
}

// A shot's file name: e<epoch>_f<frame>_<reason>_<thug1 | ours | pair>.png (null: not one).
export function decodeShotName(
    name: string,
): { epoch: number; frame: number; stem: string; side: "thug1" | "ours" | "pair" } | null {
    // (the original's pictures: _thug1 / _thps4 / _thps3 - the recorder's suffix is its game's name)
    const m = /^(e(\d+)_f(\d+)_[a-z]+)_(thug1|thps4|thps3|ours|pair)\.png$/i.exec(name);
    if (!m) return null;
    const side = m[4]!.toLowerCase();
    return {
        epoch: Number(m[2]),
        frame: Number(m[3]),
        stem: m[1]!,
        side: side === "ours" || side === "pair" ? side : "thug1",
    };
}

// The pairs in a shots folder: e<epoch>_f<frame>_<reason>_thug1.png / _ours.png.
export function findShots(folder: string): ShotPair[] {
    const pairs = new Map<string, ShotPair>();
    for (const name of fs.readdirSync(folder)) {
        const shot = decodeShotName(name);
        if (!shot) continue;
        const entry = pairs.get(shot.stem) ?? { epoch: shot.epoch, seq: -1, frame: shot.frame, stem: shot.stem };
        entry[shot.side] = path.join(folder, name);
        pairs.set(shot.stem, entry);
    }
    return [...pairs.values()].sort((a, b) => a.epoch - b.epoch || a.frame - b.frame);
}

// Both pictures of a pair side by side (THUG1 left, ours right; the shorter one centred on black), as a PNG.
export function composePair(left: Uint8Array, right: Uint8Array): Buffer {
    const a = decodePng(left);
    const b = decodePng(right);
    const gap = 8;
    const width = a.width + gap + b.width;
    const height = Math.max(a.height, b.height);
    const out = new Uint8Array(width * height * 4);
    for (let i = 3; i < out.length; i += 4) out[i] = 255;
    const blit = (img: { width: number; height: number; data: Uint8Array }, x0: number) => {
        const y0 = Math.floor((height - img.height) / 2);
        for (let y = 0; y < img.height; ++y)
            out.set(img.data.subarray(y * img.width * 4, (y + 1) * img.width * 4), ((y + y0) * width + x0) * 4);
    };
    blit(a, 0);
    blit(b, a.width + gap);
    return encodePng(width, height, out);
}

// The pairs made side-by-side pictures (those not made yet); the shared epoch numbers filled in from the trace.
export function pairShots(folder: string, ours: TwinTrace): ShotPair[] {
    const pairs = findShots(folder);
    const seqOf = new Map(ours.epochs.map((e) => [e.index, e.seq]));
    for (const pair of pairs) {
        pair.seq = seqOf.get(pair.epoch) ?? -1;
        if (pair.thug1 && pair.ours && !pair.pair) {
            try {
                const file = path.join(folder, `${pair.stem}_pair.png`);
                fs.writeFileSync(file, composePair(fs.readFileSync(pair.thug1), fs.readFileSync(pair.ours)));
                pair.pair = file;
            } catch {
                // (a picture still being written or not a PNG we read: left unpaired)
            }
        }
    }
    return pairs;
}

// The pair nearest (epoch, frame) - its side-by-side picture's name, or one side's.
export function nearestShot(comparison: TwinComparison, seq: number, frame: number): string | null {
    let best: ShotPair | null = null;
    for (const pair of comparison.shots ?? []) {
        if (pair.seq !== seq) continue;
        if (!best || Math.abs(pair.frame - frame) < Math.abs(best.frame - frame)) best = pair;
    }
    if (!best) return null;
    const file = best.pair ?? best.ours ?? best.thug1;
    return file ? `${path.basename(file)} (frame ${best.frame})` : null;
}

// Every word (letters, digits, _) of the files - a folder's, all of them - by its checksum.
export function namesFrom(paths: readonly string[]): Map<string, string> {
    const names = new Map<string, string>();
    const visit = (file: string) => {
        const stat = fs.statSync(file);
        if (stat.isDirectory()) {
            for (const entry of fs.readdirSync(file)) visit(path.join(file, entry));
            return;
        }
        if (stat.size > 64 * 1024 * 1024) return;
        const text = fs.readFileSync(file, "latin1");
        for (const word of text.match(/[A-Za-z_][A-Za-z0-9_]{2,63}/g) ?? []) {
            const key = `0x${nameChecksum(word).toString(16).padStart(8, "0")}`;
            if (!names.has(key)) names.set(key, word);
        }
    };
    for (const p of paths) visit(p);
    return names;
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { positionals, values } = parseCli(USAGE, {
        args: argv,
        allowPositionals: true,
        options: {
            window: { type: "string" },
            ignore: { type: "string" },
            params: { type: "boolean" },
            max: { type: "string" },
            json: { type: "string" },
            names: { type: "string" },
            shots: { type: "string" },
        },
    });
    if (positionals.length !== 2) {
        print(USAGE);
        return 2;
    }
    let comparison: TwinComparison;
    try {
        const thug1 = parseTrace(fs.readFileSync(positionals[0]!, "utf8"));
        const ours = parseTrace(fs.readFileSync(positionals[1]!, "utf8"));
        if (values.names) {
            for (const [key, name] of namesFrom(values.names.split(",")))
                if (!ours.names.has(key)) ours.names.set(key, name);
        }
        if (thug1.epochs.length === 0 || ours.epochs.length === 0)
            throw new Error("a trace has no epoch (no sim frame)");
        let pairs: ShotPair[] | undefined;
        if (values.shots) {
            pairs = pairShots(values.shots, ours);
            const made = pairs.filter((p) => p.pair).length;
            print(`shots: ${pairs.length} frames in ${values.shots}, ${made} side-by-side pairs (<stem>_pair.png)`);
            for (const p of pairs)
                if (!p.thug1 || !p.ours)
                    print(
                        `  ${p.stem}: only ${p.thug1 ? `${originalName(thug1)}'s` : "ours"} - the other wasn't taken`,
                    );
        }
        comparison = compareTraces(thug1, ours, {
            ...(values.window ? { window: Number(values.window) } : {}),
            ...(values.ignore ? { ignore: new RegExp(values.ignore, "i") } : {}),
            params: values.params === true,
        });
        if (pairs) comparison.shots = pairs;
    } catch (error) {
        print(`twin_compare: ${error instanceof Error ? error.message : String(error)}`);
        return 2;
    }
    process.stdout.write(reportText(comparison, values.max ? Number(values.max) : 20));
    if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(comparison, null, 2)}\n`);
    return comparison.passed ? 0 : 1;
}

if (isMain(import.meta.url)) await runMain(() => main());
