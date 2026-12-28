// (round TWIN15) The twin traces' bit-level comparer: the K lines' float-bit fields of THUG1's trace
// (tools/physrec/recorder/twin_thug1.cpp) against ours (src/devtools/twin.cpp), frame by frame - the frame-end rows
// pb= / ub= / fb= (position, up, facing) and every step note, in the order each game wrote them: wa= (the wall-ahead
// check), gc= (the ground check), fe= (the frame-end feeler), vb= (the velocity at a labelled point), gg= (the ground's
// gravity flattened onto the floor), sk= (round TWIN16: the skitch's hook point and the position after it), pf= (round TWIN17:
// the skitched car's path-follower steps), dw= (round TWIN17: the deflection off a wall), rt= (round TWIN19: the rotate component's turn steps), sq= (round TWIN19: the skater's matrix before its finalize squares it up), mx= (round TWINTH13: the matrix and velocity after
// a labelled step - the vert air start, breaking out of vert, the finalize's square-up), sf= (round TWINTH14: the side feelers' sums, push, align, turn angle and step). A note is
// ";"-separated "key:value" items; the n-th note of a kind is compared with the other game's n-th, item by item (an
// item one game writes alone - extra diagnostics - is not compared). Prints the frames that differ (at most --max,
// default 40), each item THUG1's / ours, and the first frame that differs. The twin's frames 0 and 1 differ in their
// notes at the start: pass from 2.
//
//   node tools/physrec/twin_bits.ts <thug1.trace> <ours.trace> [from] [to] [--max N] [--objects]
//
// (round TWINTH12) --objects compares the O lines instead (both sides' `O <epoch> <frame> <id> <x> <y> <z>`, the
// position's float bits - twin.ts --objects): per object both write, the frames each first and last wrote it and the
// first frame its position differs (both positions there and the frame before), by that frame.
//
// Exit code: 0 no frame differs, 1 some do, 2 the traces can't be read.

import * as fs from "node:fs";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const USAGE = "usage: twin_bits.ts <thug1.trace> <ours.trace> [from] [to] [--max N] [--objects]";

export const ROW_KEYS = ["pb", "ub", "fb"] as const;
// (round TWINTH12) rows compared only where the original's trace writes them (the THPS sides' velocity vl=)
export const OPTIONAL_ROW_KEYS = ["vl"] as const;
export const NOTE_KINDS = ["wa", "gc", "fe", "vb", "gg", "sk", "pf", "dw", "rt", "sq", "ar", "mx", "sf"] as const;

export interface BitNote {
    kind: string;
    items: Map<string, string>;
}
export interface BitFrame {
    rows: Map<string, string>;
    notes: BitNote[];
}

// The K lines' bit fields by frame (the first epoch's frames only when a frame repeats in a later epoch: the first
// line wins).
export function readBitFrames(text: string): Map<number, BitFrame> {
    const frames = new Map<number, BitFrame>();
    const notePattern = new RegExp(` (${NOTE_KINDS.join("|")})=(\\S+)`, "g");
    for (const line of text.split(/\r?\n/)) {
        const head = /^K (-?\d+) (-?\d+)(.*)$/.exec(line);
        if (!head) continue;
        const frame = Number(head[2]);
        if (frames.has(frame)) continue;
        const rest = head[3] ?? "";
        const rows = new Map<string, string>();
        for (const key of [...ROW_KEYS, ...OPTIONAL_ROW_KEYS]) {
            const m = new RegExp(` ${key}=([0-9a-f,]+)`).exec(rest);
            if (m?.[1] !== undefined) rows.set(key, m[1]);
        }
        const notes: BitNote[] = [];
        for (const m of rest.matchAll(notePattern)) {
            const items = new Map<string, string>();
            for (const item of (m[2] ?? "").split(";")) {
                const colon = item.indexOf(":");
                if (colon > 0) items.set(item.slice(0, colon), item.slice(colon + 1));
            }
            notes.push({ kind: m[1] ?? "", items });
        }
        frames.set(frame, { rows, notes });
    }
    return frames;
}

// (round TWINTH4) The original's label in the lines: T1 for THUG1's trace (and an older one, its header without game=),
// else the game's name (THPS4, THPS3).
export function originalLabel(text: string): string {
    const game = /^# twin-trace \S+.* game=(\S+)/m.exec(text)?.[1];
    return game === undefined || game === "THUG1" ? "T1" : game;
}

// (round TWINTH15) Kinds whose notes are labelled points ("<label>:<bits>", vb=): a label one game writes and the other's
// trace never does (ours' THPS-only vb=fric / along / side against THUG1's trace) is left out before the notes are
// paired, as an item one game writes alone - else every later note of the kind is paired with the wrong one.
export const LABELLED_KINDS: readonly string[] = ["vb"];
function noteLabel(note: BitNote): string {
    return `${note.kind}:${note.items.keys().next().value ?? ""}`;
}
// The labels of the labelled kinds a trace's frames write at all ("vb:cap_in"...).
export function writtenLabels(frames: Map<number, BitFrame>): Set<string> {
    const seen = new Set<string>();
    for (const frame of frames.values())
        for (const note of frame.notes) if (LABELLED_KINDS.includes(note.kind)) seen.add(noteLabel(note));
    return seen;
}

// The note kinds a trace's frames write at all, in NOTE_KINDS' order.
export function writtenKinds(frames: Map<number, BitFrame>): string[] {
    const seen = new Set<string>();
    for (const frame of frames.values()) for (const note of frame.notes) seen.add(note.kind);
    return NOTE_KINDS.filter((kind) => seen.has(kind));
}

// What differs in one frame, the original's against ours: "<field>: T1 <value> / ours <value>" lines.
// (round TWINTH7) `kinds`: the note kinds compared - by default every kind; main() gives the kinds the original's trace
// writes at all (the THPS sides write gc= / fe= only: ours' other notes are then not counted as differences).
export function frameDifferences(
    thug1: BitFrame,
    ours: BitFrame,
    label = "T1",
    kinds: readonly string[] = NOTE_KINDS,
    originalLabels?: ReadonlySet<string>,
): string[] {
    const out: string[] = [];
    for (const key of ROW_KEYS) {
        const a = thug1.rows.get(key);
        const b = ours.rows.get(key);
        if (a !== b) out.push(`${key}: ${label} ${a ?? "-"} / ours ${b ?? "-"}`);
    }
    for (const key of OPTIONAL_ROW_KEYS) {
        const a = thug1.rows.get(key);
        const b = ours.rows.get(key);
        if (a !== undefined && a !== b) out.push(`${key}: ${label} ${a} / ours ${b ?? "-"}`);
    }
    for (const kind of kinds) {
        const a = thug1.notes.filter((n) => n.kind === kind);
        const b = ours.notes.filter(
            (n) =>
                n.kind === kind &&
                (originalLabels === undefined || !LABELLED_KINDS.includes(kind) || originalLabels.has(noteLabel(n))),
        );
        if (a.length !== b.length) out.push(`${kind}: ${label} ${a.length} notes / ours ${b.length}`);
        const count = Math.min(a.length, b.length);
        for (let i = 0; i < count; ++i) {
            const x = a[i]?.items ?? new Map<string, string>();
            const y = b[i]?.items ?? new Map<string, string>();
            for (const [key, value] of x) {
                const theirs = y.get(key);
                if (theirs !== undefined && theirs !== value)
                    out.push(`${kind}[${i}].${key}: ${label} ${value} / ours ${theirs}`);
            }
        }
    }
    return out;
}

// (round TWINTH12) The O lines: per object id, its position bits ("x,y,z" hex) by frame - the first line of a frame
// wins, as readBitFrames' (a later epoch's repeat of a frame isn't read).
export function readObjectFrames(text: string): Map<string, Map<number, string>> {
    const objects = new Map<string, Map<number, string>>();
    for (const line of text.split(/\r?\n/)) {
        const m = /^O (-?\d+) (-?\d+) (0x[0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)(?:\s+\S+=\S+)*\s*$/.exec(line);
        if (!m) continue;
        const id = m[3] ?? "";
        let frames = objects.get(id);
        if (frames === undefined) {
            frames = new Map<number, string>();
            objects.set(id, frames);
        }
        const frame = Number(m[2]);
        if (!frames.has(frame)) frames.set(frame, `${m[4]},${m[5]},${m[6]}`);
    }
    return objects;
}

// A position's bits as numbers ("x,y,z" hex -> floats).
export function bitsToFloats(bits: string): number[] {
    const view = new DataView(new ArrayBuffer(4));
    return bits.split(",").map((h) => {
        view.setUint32(0, Number.parseInt(h, 16));
        return view.getFloat32(0);
    });
}

export interface ObjectSplit {
    id: string;
    original: [number, number]; // (the first and last frame the original wrote it)
    ours: [number, number];
    first?: number; // (the first frame both wrote it at different positions)
    before?: number; // (the last frame before `first` both wrote)
    at?: [string, string]; // (both positions at `first`, the original's first)
    was?: [string, string]; // (both at `before`)
}

// Per object both traces write, where its positions part (frames from..to).
export function objectSplits(
    original: Map<string, Map<number, string>>,
    ours: Map<string, Map<number, string>>,
    from = Number.NEGATIVE_INFINITY,
    to = Number.POSITIVE_INFINITY,
): ObjectSplit[] {
    const out: ObjectSplit[] = [];
    const span = (m: Map<number, string>): [number, number] => {
        const keys = [...m.keys()];
        return [Math.min(...keys), Math.max(...keys)];
    };
    for (const [id, a] of original) {
        const b = ours.get(id);
        if (b === undefined) continue;
        const split: ObjectSplit = { id, original: span(a), ours: span(b) };
        const frames = [...a.keys()].filter((f) => b.has(f) && f >= from && f <= to).sort((x, y) => x - y);
        let before: number | undefined;
        for (const f of frames) {
            const x = a.get(f) ?? "";
            const y = b.get(f) ?? "";
            if (x !== y) {
                split.first = f;
                split.at = [x, y];
                if (before !== undefined) {
                    split.before = before;
                    split.was = [a.get(before) ?? "", b.get(before) ?? ""];
                }
                break;
            }
            before = f;
        }
        out.push(split);
    }
    return out.sort(
        (x, y) =>
            (x.first ?? Number.POSITIVE_INFINITY) - (y.first ?? Number.POSITIVE_INFINITY) || (x.id < y.id ? -1 : 1),
    );
}

function floatsText(bits: string): string {
    return bitsToFloats(bits)
        .map((v) => v.toPrecision(9))
        .join(",");
}

function objectsMain(
    originalText: string,
    oursText: string,
    label: string,
    from: number,
    to: number,
    max: number,
): number {
    const original = readObjectFrames(originalText);
    const ours = readObjectFrames(oursText);
    const splits = objectSplits(original, ours, from, to);
    let shown = 0;
    for (const s of splits) {
        if (s.first === undefined || shown >= max) continue;
        ++shown;
        const [a, b] = s.at ?? ["", ""];
        const d = bitsToFloats(a).map((v, i) => (bitsToFloats(b)[i] ?? 0) - v);
        print(
            `${s.id}: parts at O ${s.first} (${label} frames ${s.original[0]}-${s.original[1]}, ours ${s.ours[0]}-${s.ours[1]})` +
                ` ${label} ${floatsText(a)} / ours ${floatsText(b)} (ours - ${label} ${d.map((v) => v.toPrecision(4)).join(",")})`,
        );
        if (s.before !== undefined && s.was !== undefined)
            print(`    O ${s.before}: ${label} ${floatsText(s.was[0])} / ours ${floatsText(s.was[1])}`);
    }
    const parted = splits.filter((s) => s.first !== undefined).length;
    const only = (x: Map<string, unknown>, y: Map<string, unknown>) => [...x.keys()].filter((id) => !y.has(id)).length;
    print(
        `${splits.length} objects in both (${only(original, ours)} ${label} only, ${only(ours, original)} ours only); ` +
            `${parted} part` +
            (parted > 0 ? `; the first at O ${splits[0]?.first} (${splits[0]?.id})` : ""),
    );
    return parted === 0 ? 0 : 1;
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { positionals, values } = parseCli(USAGE, {
        args: argv,
        allowPositionals: true,
        options: { max: { type: "string" }, objects: { type: "boolean" } },
    });
    const [thug1Path, oursPath, fromText, toText] = positionals;
    if (thug1Path === undefined || oursPath === undefined) {
        print(USAGE);
        return 2;
    }
    let text: string;
    let oursText: string;
    try {
        text = fs.readFileSync(thug1Path, "utf8");
        oursText = fs.readFileSync(oursPath, "utf8");
    } catch (error) {
        print(`twin_bits: ${error instanceof Error ? error.message : String(error)}`);
        return 2;
    }
    const label = originalLabel(text);
    const from = fromText === undefined ? Number.NEGATIVE_INFINITY : Number(fromText);
    const to = toText === undefined ? Number.POSITIVE_INFINITY : Number(toText);
    const max = values.max === undefined ? 40 : Number(values.max);
    if (values.objects) return objectsMain(text, oursText, label, from, to, max);
    const thug1 = readBitFrames(text);
    const ours = readBitFrames(oursText);
    const written = writtenKinds(thug1);
    const labels = writtenLabels(thug1);
    const frames = [...thug1.keys()].filter((f) => ours.has(f) && f >= from && f <= to).sort((a, b) => a - b);
    let shown = 0;
    let first: number | undefined;
    for (const frame of frames) {
        const a = thug1.get(frame);
        const b = ours.get(frame);
        if (a === undefined || b === undefined) continue;
        const diffs = frameDifferences(a, b, label, written, labels);
        if (diffs.length === 0) continue;
        first ??= frame;
        if (shown < max) {
            print(`K ${frame}:`);
            for (const d of diffs) print(`    ${d}`);
        }
        ++shown;
    }
    // (the frames before the first that differs, from `from` on: bit-identical - the twin's first frames 0 / 1 differ
    // in their notes at the start, so pass from 2)
    const same = frames.filter((f) => first === undefined || f < first);
    print(
        `${frames.length} frames in both; ${shown} differ` +
            (first !== undefined ? `; the first at K ${first}` : "") +
            (same.length > 0 ? `; bit-identical K ${same[0]}-${same[same.length - 1]}` : ""),
    );
    return shown === 0 ? 0 : 1;
}

if (isMain(import.meta.url)) await runMain(() => main());
