// NOT ORIGINAL - the "left out" lists of docs/careers/differences.md, made from the ported careers' own records: each
// converter's careers/<id>.json (written into a game folder's staging folder by a full convert) has `left_out` - what
// of the source game's career isn't ported, why, and where it is in the source game's files. The page's hand-written
// parts (each career's design differences) are left as they are; only the text between a career's markers is made:
//
//   <!-- careers_doc: left_out <id> -->
//   ... (made here)
//   <!-- careers_doc: end -->
//
//   node tools/careers_doc.ts [--game <folder>] [--check]
//
// --game: the game folder whose staging folders hold the careers (default: the main install, C:\Games\THUG2\Game);
// --check: write nothing - exit 1 when the page isn't what the careers say (tools/careers_doc.test.ts runs it).

import * as fs from "node:fs";
import * as path from "node:path";
import { stagingFolders } from "thug2-level-converter-core/level_port/ported_levels.ts";
import { isScriptGlobals } from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import { exitWith, isMain, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

export const PAGE = path.join(import.meta.dirname, "..", "docs", "careers", "differences.md");
export const DEFAULT_GAME = "C:\\Games\\THUG2\\Game";
const CAREERS_FOLDER = "careers";

export interface LeftOut {
    what: string;
    reason: string;
    source: string;
}
export interface CareerRecord {
    id: string;
    title: string;
    game: string;
    left_out: LeftOut[];
}

const BEGIN = /<!-- careers_doc: left_out ([a-z0-9_]+) -->\r?\n[\s\S]*?<!-- careers_doc: end -->/g;

// Every staging folder's careers in `game` (by id; a later staging folder's file of the same id is ignored).
export function readCareers(game: string): Map<string, CareerRecord> {
    const out = new Map<string, CareerRecord>();
    for (const staging of stagingFolders(game)) {
        const folder = path.join(game, staging, CAREERS_FOLDER);
        if (!fs.existsSync(folder)) continue;
        for (const name of fs
            .readdirSync(folder)
            .filter((n) => n.toLowerCase().endsWith(".json") && !isScriptGlobals(path.join(folder, n)))
            .sort()) {
            const career = JSON.parse(fs.readFileSync(path.join(folder, name), "utf8")) as CareerRecord;
            if (!out.has(career.id)) out.set(career.id, career);
        }
    }
    return out;
}

const cell = (text: string): string => text.replaceAll("|", "\\|").replaceAll("\n", " ");

// A career's left-out list as the page shows it: one row per reason (the records that share it together, in the
// career's order), each with the places in the source game's files.
export function leftOutTable(career: CareerRecord): string {
    if (career.left_out.length === 0) return "Nothing is left out.";
    const byReason = new Map<string, { what: string[]; sources: string[] }>();
    for (const l of career.left_out) {
        let row = byReason.get(l.reason);
        if (!row) {
            row = { what: [], sources: [] };
            byReason.set(l.reason, row);
        }
        row.what.push(l.what);
        if (!row.sources.includes(l.source)) row.sources.push(l.source);
    }
    const lines = ["| Left out | Why | Where (the source game's files) |", "| --- | --- | --- |"];
    for (const [reason, row] of byReason)
        lines.push(`| ${cell(row.what.join("; "))} | ${cell(reason)} | ${cell(row.sources.join("; "))} |`);
    return lines.join("\n");
}

// The page with each career's marked block made from its record; `missing` the ids with a block but no record (their
// blocks left as they are).
export function updatePage(
    page: string,
    careers: ReadonlyMap<string, CareerRecord>,
): { page: string; missing: string[] } {
    const missing: string[] = [];
    const out = page.replace(BEGIN, (block, id: string) => {
        const career = careers.get(id);
        if (!career) {
            missing.push(id);
            return block;
        }
        const eol = block.includes("\r\n") ? "\r\n" : "\n";
        return [
            `<!-- careers_doc: left_out ${id} -->`,
            "<!-- made by tools/careers_doc.ts from the career's left_out records - don't edit by hand -->",
            leftOutTable(career),
            "<!-- careers_doc: end -->",
        ].join(eol);
    });
    return { page: out, missing };
}

// The ids of the careers the page has a block for.
export function pageCareers(page: string): string[] {
    return [...page.matchAll(BEGIN)].map((m) => m[1]!);
}

function main(argv: readonly string[]): number {
    let game = DEFAULT_GAME;
    let check = false;
    for (let k = 0; k < argv.length; k++) {
        if (argv[k] === "--game") game = argv[++k] ?? exitWith("--game needs a folder");
        else if (argv[k] === "--check") check = true;
        else exitWith(`usage: careers_doc.ts [--game <folder>] [--check] (not ${argv[k]})`);
    }
    const careers = readCareers(game);
    if (careers.size === 0) exitWith(`no careers in ${game}'s staging folders (convert them first)`);
    const page = fs.readFileSync(PAGE, "utf8");
    const { page: made, missing } = updatePage(page, careers);
    if (missing.length) print(`no career record for: ${missing.join(", ")} (their lists left as they are)`);
    if (check) {
        if (made !== page) {
            print(`${PAGE} isn't current: node tools/careers_doc.ts --game ${game}`);
            return 1;
        }
        print(`${PAGE} is current (${careers.size} careers)`);
        return 0;
    }
    if (made.replaceAll("\r\n", "\n") !== page.replaceAll("\r\n", "\n")) fs.writeFileSync(PAGE, made);
    print(`${PAGE}: ${made === page ? "already current" : "updated"} (${[...careers.keys()].join(", ")})`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
