// A physrec run (tools/physrec/README.md): one file per run, written by the recorder in THPS3 / THPS4
// (tools/physrec/recorder) and by our game's replayer / recorder (src/devtools/physrec.h).
//
//   physrec 1
//   {"format":"physrec","version":1,"game":"THPS3",...}      the run: game, level, fields with their sources...
//   frame	time	in.buttons	...                             the columns (tab separated)
//   0	0	0	128	...                                           one row a frame (empty: not there that frame)
//   # end frames=270 why=...                                  comments
//
// Numbers are decimal (floats %.9g: exact float32), checksums 0x%08x, byte strings hex.

import * as fs from "node:fs";

export interface PhysrecHeader {
    format?: string;
    version?: number;
    game?: string;
    level?: string;
    [key: string]: unknown;
}

export interface PhysrecRun {
    header: PhysrecHeader;
    columns: string[];
    // rows[i][c]: the text of column c (as written)
    rows: string[][];
    comments: string[];
}

export function parsePhysrec(text: string, name = "run"): PhysrecRun {
    const lines = text.split(/\r?\n/);
    if (!(lines[0] ?? "").startsWith("physrec ")) throw new Error(`${name}: not a physrec file (no "physrec 1" line)`);
    const version = Number((lines[0] ?? "").slice(8));
    if (version !== 1) throw new Error(`${name}: physrec version ${version} (this tool reads 1)`);
    let header: PhysrecHeader;
    try {
        header = JSON.parse(lines[1] ?? "") as PhysrecHeader;
    } catch (error) {
        throw new Error(`${name}: the header line isn't JSON (${String(error)})`);
    }
    const columns = (lines[2] ?? "").split("\t");
    if (columns[0] !== "frame") throw new Error(`${name}: the columns don't start with frame`);
    const rows: string[][] = [];
    const comments: string[] = [];
    for (let i = 3; i < lines.length; i++) {
        const line = lines[i] ?? "";
        if (line === "") continue;
        if (line.startsWith("#")) {
            comments.push(line);
            continue;
        }
        rows.push(line.split("\t"));
    }
    return { header, columns, rows, comments };
}

export function readPhysrec(file: string): PhysrecRun {
    return parsePhysrec(fs.readFileSync(file, "utf8"), file);
}

// A cell as a number: decimal, 0x hex; NaN for empty / other text.
export function cellNumber(text: string | undefined): number {
    if (text === undefined || text === "") return Number.NaN;
    if (text.startsWith("0x")) return Number.parseInt(text.slice(2), 16);
    const value = Number(text);
    return Number.isFinite(value) || text === "nan" || text === "inf" || text === "-inf" ? value : Number.NaN;
}

export function writePhysrec(run: PhysrecRun): string {
    const out = ["physrec 1", JSON.stringify(run.header), run.columns.join("\t")];
    for (const row of run.rows) out.push(row.join("\t"));
    for (const comment of run.comments) out.push(comment);
    return `${out.join("\n")}\n`;
}
