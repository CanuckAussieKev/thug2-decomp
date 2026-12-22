// (round T1TWIN4) A twin session's pads rebuilt from a trace (tools/physrec/README.md "Twin sessions"), for twin.ts
// --replay when the session wasn't recorded: each F line's buttons (the wire word: bits set while down, the Xbox pad's
// black / white above bit 15) and stick bytes (sticks=, the control data's bytes 4..7) made a P line of the record's
// format (src/devtools/twin.cpp: the 21 control bytes as the poll leaves them - buttons clear while down).
//
//   node tools/physrec/twin_pads.ts <twin-ours.trace> <out.pads>
//
// The traces don't carry the buttons' pressures: a button down gets full pressure (as the keyboard and a digital pad
// give), one up none - what the recorded sessions show.

import * as fs from "node:fs";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const USAGE = "usage: twin_pads.ts <twin trace> <out.pads>";

// The pressure byte of each button bit of the control data's two button bytes (src/engine/pad_input/device.h).
// High byte (the wire word's bits 0-7): select, L3, R3, start, up, right, down, left.
const HIGH_PRESSURE: readonly (number | null)[] = [null, null, null, null, 10, 8, 11, 9];
// Low byte (bits 8-15): L2, R2, L1, R1, triangle, circle, cross, square.
const LOW_PRESSURE: readonly number[] = [18, 19, 16, 17, 12, 13, 14, 15];
const PAD_BYTES = 0x15;
const ANALOG_MODE = 0x70;
const FULL_PRESSURE = 0xff;

// One frame's 21 control bytes from an F line's wire word (hex) and stick bytes (8 hex digits).
export function padBytes(wire: number, sticks: string): number[] {
    const pad = new Array<number>(PAD_BYTES).fill(0);
    pad[1] = ANALOG_MODE;
    const high = wire & 0xff;
    const low = (wire >> 8) & 0xff;
    pad[2] = ~high & 0xff;
    pad[3] = ~low & 0xff;
    for (let i = 0; i < 4; ++i) pad[4 + i] = Number.parseInt(sticks.slice(i * 2, i * 2 + 2), 16);
    for (let bit = 0; bit < 8; ++bit) {
        const h = HIGH_PRESSURE[bit];
        if (h !== null && h !== undefined && (high >> bit) & 1) pad[h] = FULL_PRESSURE;
        const l = LOW_PRESSURE[bit];
        if (l !== undefined && (low >> bit) & 1) pad[l] = FULL_PRESSURE;
    }
    pad[20] = (wire >> 16) & 3;
    return pad;
}

// The trace's F lines as the record's P lines (header first).
export function padsFromTrace(text: string): string[] {
    const out = ["# twin-pads 1 rebuilt from a trace (tools/physrec/twin_pads.ts)"];
    for (const line of text.split(/\r?\n/)) {
        if (!line.startsWith("F ")) continue;
        const parts = line.split(" ");
        const sticks = parts.find((p) => p.startsWith("sticks="))?.slice("sticks=".length);
        const epoch = parts[1];
        const frame = parts[2];
        const wire = parts[6];
        if (epoch === undefined || frame === undefined || wire === undefined || sticks === undefined) continue;
        if (Number(epoch) < 0 || Number(frame) < 0) continue;
        const pad = padBytes(Number.parseInt(wire, 16), sticks);
        out.push(`P ${epoch} ${frame} ${pad.map((b) => b.toString(16).padStart(2, "0")).join("")}`);
    }
    return out;
}

function main(): number {
    const { positionals } = parseCli(USAGE, { options: {}, allowPositionals: true });
    const [trace, outFile] = positionals;
    if (trace === undefined || outFile === undefined) exitWith(USAGE);
    const lines = padsFromTrace(fs.readFileSync(trace, "utf8"));
    fs.writeFileSync(outFile, `${lines.join("\n")}\n`);
    print(`${lines.length - 1} frames' pads written to ${outFile}`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
