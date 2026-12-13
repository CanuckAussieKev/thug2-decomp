// The text escapes in a game's scripts: every string token of every .qb under the folders given (and every string
// literal of the generated .ts scripts), a string counted as text when it has a space (paths have backslashes too),
// its escapes (a backslash, a letter, the character after it) tallied - which escape codes a source game's texts use,
// for mapping them to THUG2's (render_pc/text.cpp's \b \m \s \c \u \L, ui/text_element.cpp's \m -> \b, \n line ends).
//
//   node tools/text_escape_audit.ts <folder>... [--examples N]
//
// (round FEFIX: THPS3's and THPS4's texts audited against the new front end's escape handling)

import * as fs from "node:fs";
import * as path from "node:path";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { exitWith, isMain, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const ESCAPE = /\\([A-Za-z])([0-9A-Za-z]?)/g;

function* files(folder: string): Generator<string> {
    for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
        const full = path.join(folder, entry.name);
        if (entry.isDirectory()) yield* files(full);
        else if (/\.(qb|ts)$/i.test(entry.name)) yield full;
    }
}

function* texts(file: string): Generator<string> {
    const data = fs.readFileSync(file);
    if (/\.qb$/i.test(file)) {
        for (const [, t, payload] of qb.tokens(data)) {
            if (t === 0x1b && payload.length > 0) yield payload.subarray(0, payload.length - 1).toString("latin1");
        }
        return;
    }
    // (a generated script: its double-quoted literals, "\\" spelling one backslash)
    for (const m of data.toString("utf8").matchAll(/"((?:[^"\\\n]|\\.)*)"/g)) yield m[1]!.replace(/\\\\/g, "\\");
}

export interface EscapeTally {
    strings: number; // text strings with an escape
    codes: Map<string, { count: number; examples: string[] }>;
}

export function tallyText(text: string, tally: EscapeTally, examples: number): void {
    if (!text.includes(" ")) return;
    let any = false;
    for (const m of text.matchAll(ESCAPE)) {
        const letter = m[1]!;
        if (letter === "n" || letter === "N") continue; // (a line end)
        const code = `\\${letter}${/[0-9a-fA-F]/.test(m[2] ?? "") ? "<hex>" : ""}`;
        const entry = tally.codes.get(code) ?? { count: 0, examples: [] };
        entry.count++;
        if (entry.examples.length < examples && !entry.examples.includes(text)) entry.examples.push(text);
        tally.codes.set(code, entry);
        any = true;
    }
    if (any) tally.strings++;
}

function main(): number {
    const args = process.argv.slice(2);
    let examples = 2;
    const folders: string[] = [];
    for (let i = 0; i < args.length; i++) {
        if (args[i] === "--examples") examples = Number(args[++i]);
        else folders.push(args[i]!);
    }
    if (!folders.length) {
        exitWith("usage: node tools/text_escape_audit.ts <folder>... [--examples N]");
    }
    for (const folder of folders) {
        const tally: EscapeTally = { strings: 0, codes: new Map() };
        for (const file of files(folder)) for (const text of texts(file)) tallyText(text, tally, examples);
        print(`${folder}: ${tally.strings} text strings with an escape`);
        for (const [code, entry] of [...tally.codes].sort((a, b) => b[1].count - a[1].count)) {
            print(
                `  ${code.padEnd(8)} ${String(entry.count).padStart(5)}  ${entry.examples.map((e) => JSON.stringify(e.slice(0, 70))).join("  ")}`,
            );
        }
    }
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
