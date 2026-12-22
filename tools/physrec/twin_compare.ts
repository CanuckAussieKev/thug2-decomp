// The twin session's comparer (tools/physrec/README.md "Twin sessions"): the original THUG1's trace (the recorder's
// twin side, tools/physrec/recorder/twin_thug1.cpp) against our game's (src/devtools/twin.h), written in one format by
// both while they played the same pad frame for frame. It reports where the goal flow parts: the first script start
// or traced script command one game ran and the other didn't (or ran with other parameters), with the skater's
// positions and the pads at that frame as context.
//
//   node tools/physrec/twin_compare.ts <thug1.trace> <ours.trace> [--window N] [--ignore regex] [--params]
//        [--max N] [--json out.json] [--names <file or folder>,...]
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

import * as fs from "node:fs";
import * as path from "node:path";
import { nameChecksum } from "thug2-level-converter-core/level_port/qb_data.ts";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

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
}

// The text of a struct as both sides write it: {key=value ...}, nesting kept.
function splitRest(rest: string): [string, string] {
    const space = rest.indexOf(" ");
    return space < 0 ? [rest, ""] : [rest.slice(0, space), rest.slice(space + 1)];
}

export function parseTrace(text: string): TwinTrace {
    const trace: TwinTrace = { header: {}, epochs: [], events: [], draws: [], frames: new Map(), names: new Map() };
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
            trace.frames.set(`${epoch}:${frame}`, {
                x: Number(p[0]),
                y: Number(p[1]),
                z: Number(p[2]),
                buttons: p[3] ?? "",
                draws: [Number(p[4] ?? 0), Number(p[5] ?? 0)],
                unsynced: p[6] === "unsynced",
            });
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

export interface TwinComparison {
    epochs: EpochReport[];
    alone: { side: "thug1" | "ours"; seq: number; level: string }[];
    divergences: Divergence[];
    draws: DrawDifference[];
    passed: boolean;
}

export interface CompareOptions {
    window?: number;
    ignore?: RegExp;
    params?: boolean;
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
    const a = thug1.frames.get(`${e1}:${frame}`);
    const b = ours.frames.get(`${e2}:${frame}`);
    if (!a || !b) return `frame ${frame}${a ? "" : " (no THUG1 frame)"}${b ? "" : " (no frame of ours)"}`;
    const drift = Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z);
    return (
        `frame ${frame}: THUG1 at (${a.x}, ${a.y}, ${a.z}) pad ${a.buttons}, ours at (${b.x}, ${b.y}, ${b.z}) pad ` +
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
                        `draw ${i + 1} (THUG1 frame ${x.frame}, ours ${y.frame}): THUG1 ${x.result} of ${x.limit}, ` +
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
                what: `THUG1 drew ${da.length}, ours ${db.length} (the first ${n} the same)`,
            };
        }
        if (difference) {
            ++report.consumersDiffer;
            result.draws.push({ ...difference, consumer: consumerName(consumer, names) });
        }
    }
}

export function compareTraces(thug1: TwinTrace, ours: TwinTrace, options: CompareOptions = {}): TwinComparison {
    const window = options.window ?? 2;
    const names = new Map([...thug1.names, ...ours.names]);
    const result: TwinComparison = { epochs: [], alone: [], divergences: [], draws: [], passed: true };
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
            if (a.buttons !== b.buttons) {
                ++report.buttonsDiffer;
                if (report.firstButtonsDiffer < 0) report.firstButtonsDiffer = k;
            }
            report.maxDrift = Math.max(report.maxDrift, Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z));
        }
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
                    what: "only in THUG1",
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
        result.epochs.push(report);
    }
    result.divergences.sort((x, y) => x.seq - y.seq || x.frame - y.frame);
    result.draws.sort((x, y) => x.seq - y.seq || x.frame - y.frame);
    result.passed = result.divergences.length === 0 && result.draws.length === 0;
    return result;
}

export function reportText(comparison: TwinComparison, max = 20): string {
    const out: string[] = [];
    out.push("epochs both games ran (by the shared epoch number):");
    for (const e of comparison.epochs) {
        out.push(
            `  epoch ${e.seq} level ${e.level}: frames THUG1 ${e.thug1Frames} / ours ${e.oursFrames}; events ${e.events}, ` +
                `matched ${e.matched}, only THUG1 ${e.onlyThug1}, only ours ${e.onlyOurs}` +
                (e.paramsDiffer ? `, params differ ${e.paramsDiffer}` : "") +
                `; pads differ on ${e.buttonsDiffer} frames` +
                (e.firstButtonsDiffer >= 0 ? ` (first ${e.firstButtonsDiffer})` : "") +
                `; positions up to ${e.maxDrift.toFixed(1)} apart; random consumers ${e.consumers}, ` +
                `${e.consumersDiffer} drawing differently`,
        );
    }
    for (const a of comparison.alone)
        out.push(`  epoch ${a.seq} level ${a.level}: only ${a.side === "thug1" ? "THUG1" : "ours"} ran it`);
    if (comparison.draws.length) {
        out.push(
            `${comparison.draws.length} random consumers draw differently - the first ${Math.min(max, comparison.draws.length)}:`,
        );
        for (const d of comparison.draws.slice(0, max))
            out.push(`  epoch ${d.seq} frame ${d.frame}: ${d.consumer}: ${d.what}`);
    }
    if (comparison.divergences.length === 0) {
        out.push("no event differs");
        return `${out.join("\n")}\n`;
    }
    out.push(
        `${comparison.divergences.length} events differ - the first ${Math.min(max, comparison.divergences.length)}:`,
    );
    for (const d of comparison.divergences.slice(0, max)) {
        out.push(`  epoch ${d.seq} frame ${d.frame}: ${d.what}: ${d.event}`);
        if (d.other !== undefined) out.push(`      ours: ${d.other}`);
        out.push(`      ${d.context}`);
    }
    return `${out.join("\n")}\n`;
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
        comparison = compareTraces(thug1, ours, {
            ...(values.window ? { window: Number(values.window) } : {}),
            ...(values.ignore ? { ignore: new RegExp(values.ignore, "i") } : {}),
            params: values.params === true,
        });
    } catch (error) {
        print(`twin_compare: ${error instanceof Error ? error.message : String(error)}`);
        return 2;
    }
    process.stdout.write(reportText(comparison, values.max ? Number(values.max) : 20));
    if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(comparison, null, 2)}\n`);
    return comparison.passed ? 0 : 1;
}

if (isMain(import.meta.url)) await runMain(() => main());
