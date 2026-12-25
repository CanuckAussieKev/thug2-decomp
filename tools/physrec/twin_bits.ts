// (round TWIN15) The twin traces' bit-level comparer: the K lines' float-bit fields of THUG1's trace
// (tools/physrec/recorder/twin_thug1.cpp) against ours (src/devtools/twin.cpp), frame by frame - the frame-end rows
// pb= / ub= / fb= (position, up, facing) and every step note, in the order each game wrote them: wa= (the wall-ahead
// check), gc= (the ground check), fe= (the frame-end feeler), vb= (the velocity at a labelled point), gg= (the ground's
// gravity flattened onto the floor), sk= (round TWIN16: the skitch's hook point and the position after it), pf= (round TWIN17:
// the skitched car's path-follower steps), dw= (round TWIN17: the deflection off a wall), rt= (round TWIN19: the rotate component's turn steps), sq= (round TWIN19: the skater's matrix before its finalize squares it up). A note is
// ";"-separated "key:value" items; the n-th note of a kind is compared with the other game's n-th, item by item (an
// item one game writes alone - extra diagnostics - is not compared). Prints the frames that differ (at most --max,
// default 40), each item THUG1's / ours, and the first frame that differs. The twin's frames 0 and 1 differ in their
// notes at the start: pass from 2.
//
//   node tools/physrec/twin_bits.ts <thug1.trace> <ours.trace> [from] [to] [--max N]
//
// Exit code: 0 no frame differs, 1 some do, 2 the traces can't be read.

import * as fs from "node:fs";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const USAGE = "usage: twin_bits.ts <thug1.trace> <ours.trace> [from] [to] [--max N]";

export const ROW_KEYS = ["pb", "ub", "fb"] as const;
export const NOTE_KINDS = ["wa", "gc", "fe", "vb", "gg", "sk", "pf", "dw", "rt", "sq", "ar"] as const;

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
        for (const key of ROW_KEYS) {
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
): string[] {
    const out: string[] = [];
    for (const key of ROW_KEYS) {
        const a = thug1.rows.get(key);
        const b = ours.rows.get(key);
        if (a !== b) out.push(`${key}: ${label} ${a ?? "-"} / ours ${b ?? "-"}`);
    }
    for (const kind of kinds) {
        const a = thug1.notes.filter((n) => n.kind === kind);
        const b = ours.notes.filter((n) => n.kind === kind);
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

export function main(argv: string[] = process.argv.slice(2)): number {
    const { positionals, values } = parseCli(USAGE, {
        args: argv,
        allowPositionals: true,
        options: { max: { type: "string" } },
    });
    const [thug1Path, oursPath, fromText, toText] = positionals;
    if (thug1Path === undefined || oursPath === undefined) {
        print(USAGE);
        return 2;
    }
    let thug1: Map<number, BitFrame>;
    let ours: Map<number, BitFrame>;
    let label: string;
    try {
        const text = fs.readFileSync(thug1Path, "utf8");
        label = originalLabel(text);
        thug1 = readBitFrames(text);
        ours = readBitFrames(fs.readFileSync(oursPath, "utf8"));
    } catch (error) {
        print(`twin_bits: ${error instanceof Error ? error.message : String(error)}`);
        return 2;
    }
    const from = fromText === undefined ? Number.NEGATIVE_INFINITY : Number(fromText);
    const to = toText === undefined ? Number.POSITIVE_INFINITY : Number(toText);
    const max = values.max === undefined ? 40 : Number(values.max);
    const written = writtenKinds(thug1);
    const frames = [...thug1.keys()].filter((f) => ours.has(f) && f >= from && f <= to).sort((a, b) => a - b);
    let shown = 0;
    let first: number | undefined;
    for (const frame of frames) {
        const a = thug1.get(frame);
        const b = ours.get(frame);
        if (a === undefined || b === undefined) continue;
        const diffs = frameDifferences(a, b, label, written);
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
