// NOT ORIGINAL - tidy thug2-decomp.ini: lists the keys the game no longer reads and, with --write, removes them.
//
//   node tools/game/ini_tidy.ts --ini <path> [--write] [--model <thug2_options_check.exe | keys.tsv>]
//
// Lists by section
//   - "not read any more": a key of a section the settings model covers that the model doesn't have at all (texture_set,
//     hd_ui, new_frontend ...);
//   - "retired": a key the model marks retired ("not in effect: no longer used / now set by ...") - with its reason;
//   - "set by a level": a [Graphics] key of a group stored at a named level (or of the look stored as Classic) whose
//     value isn't that level's - the game reads the level's value, not the key (the settings model's rule, printed by
//     thug2_options_check.exe --follow <ini>);
//   - "same as default" (for information only, never removed): a key whose value is the default's.
// A section the model doesn't cover at all ([Keybinds], [Gamepad], [editor] ...) is left alone, whole.
// --write removes the first three lists' keys - comments, order and everything else stay - after a backup beside the
// ini: <ini>.before-tidy-<yyyymmdd>. Debug keys the game still reads stay (they are in the model).
// The key lists come from the one settings model: thug2_options_check.exe --keys (built beside the game; found in out/build
// when --model isn't given) prints one line per setting - section, key, default, retired reason, tab separated. A text file
// of such lines stands in for it (--model keys.tsv; the tests do).

import { execFileSync } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface ModelKey {
    section: string;
    key: string;
    fallback: string;
    retired: string; // "" when the game still reads it
}

export interface Found {
    section: string;
    key: string;
    value: string;
    line: number; // 1-based
    reason?: string;
}

export interface Report {
    unknown: Found[];
    retired: Found[];
    followed: Found[]; // set by a level: the key's value isn't read (reason: the level and the value read)
    same: Found[];
    left_alone: string[]; // sections the model doesn't cover
}

// A key a level sets over (thug2_options_check.exe --follow <ini>: section, key, the ini's value, the value read, why).
export interface Followed {
    section: string;
    key: string;
    value: string;
    used: string;
    reason: string;
}

export function parseFollowed(text: string): Followed[] {
    const found: Followed[] = [];
    for (const line of text.split(/\r?\n/)) {
        if (line.trim() === "") continue;
        const [section = "", key = "", value = "", used = "", reason = ""] = line.split("\t");
        found.push({ section, key, value, used, reason });
    }
    return found;
}

export function parseModel(text: string): ModelKey[] {
    const keys: ModelKey[] = [];
    for (const line of text.split(/\r?\n/)) {
        if (line.trim() === "") continue;
        const [section = "", key = "", fallback = "", retired = ""] = line.split("\t");
        keys.push({ section, key, fallback, retired });
    }
    return keys;
}

interface Entry {
    section: string;
    key: string;
    value: string;
    line: number;
}

// The ini's keys with their sections (a name is case-insensitive; a ; or # line is a comment).
function entries(text: string): Entry[] {
    const found: Entry[] = [];
    let section = "";
    text.split(/\r?\n/).forEach((raw, index) => {
        const line = raw.trim();
        if (line === "" || line.startsWith(";") || line.startsWith("#")) return;
        if (line.startsWith("[") && line.endsWith("]")) {
            section = line.slice(1, -1).trim();
            return;
        }
        const equals = line.indexOf("=");
        if (equals <= 0) return;
        found.push({
            section,
            key: line.slice(0, equals).trim(),
            value: line.slice(equals + 1).trim(),
            line: index + 1,
        });
    });
    return found;
}

export function analyse(ini: string, model: ModelKey[], followed: Followed[] = []): Report {
    const covered = new Set(model.map((m) => m.section.toLowerCase()));
    const byName = new Map(model.map((m) => [`${m.section}\u0000${m.key}`.toLowerCase(), m]));
    const byLevel = new Map(followed.map((f) => [`${f.section}\u0000${f.key}`.toLowerCase(), f]));
    const report: Report = { unknown: [], retired: [], followed: [], same: [], left_alone: [] };
    for (const entry of entries(ini)) {
        const wanted = { section: entry.section, key: entry.key, value: entry.value, line: entry.line };
        if (!covered.has(entry.section.toLowerCase())) {
            if (!report.left_alone.some((s) => s.toLowerCase() === entry.section.toLowerCase())) {
                report.left_alone.push(entry.section);
            }
            continue;
        }
        const known = byName.get(`${entry.section}\u0000${entry.key}`.toLowerCase());
        const level = byLevel.get(`${entry.section}\u0000${entry.key}`.toLowerCase());
        if (!known) report.unknown.push(wanted);
        else if (known.retired !== "") report.retired.push({ ...wanted, reason: known.retired });
        else if (level) report.followed.push({ ...wanted, reason: `${level.reason}: ${level.used} is read` });
        else if (known.fallback.toLowerCase() === entry.value.toLowerCase()) report.same.push(wanted);
    }
    return report;
}

// The ini's text without the lines of `remove` (1-based line numbers): a section left with no key and no comment goes
// with its header; the line ends, the comments and the order are kept.
export function without(ini: string, remove: Set<number>): string {
    const lines = ini.split(/(?<=\n)/);
    const kept: string[] = [];
    let header = -1; // index in kept of the current section's header
    let content = false;
    const closeSection = () => {
        if (header >= 0 && !content) {
            kept.splice(header, kept.length - header);
        }
    };
    lines.forEach((raw, index) => {
        if (remove.has(index + 1)) return;
        const line = raw.trim();
        if (line.startsWith("[") && line.endsWith("]")) {
            closeSection();
            header = kept.length;
            content = false;
        } else if (line !== "") {
            content = true;
        }
        kept.push(raw);
    });
    closeSection();
    return kept.join("");
}

function two(n: number): string {
    return String(n).padStart(2, "0");
}

export function backupName(ini: string, now: Date): string {
    return `${ini}.before-tidy-${now.getFullYear()}${two(now.getMonth() + 1)}${two(now.getDate())}`;
}

function findModelExe(): string | null {
    const root = path.resolve(import.meta.dirname, "..", "..", "out", "build");
    if (!fs.existsSync(root)) return null;
    let best: { file: string; time: number } | null = null;
    for (const dir of fs.readdirSync(root)) {
        const file = path.join(root, dir, "thug2_options_check.exe");
        if (fs.existsSync(file)) {
            const time = fs.statSync(file).mtimeMs;
            if (!best || time > best.time) best = { file, time };
        }
    }
    return best?.file ?? null;
}

function loadModel(arg: string | undefined): ModelKey[] {
    const source = arg ?? findModelExe();
    if (!source) throw new Error("no settings model: build thug2_options_check or give --model <exe | keys.tsv>");
    const text = source.toLowerCase().endsWith(".exe")
        ? execFileSync(source, ["--keys"], { encoding: "utf-8" })
        : fs.readFileSync(source, "utf-8");
    return parseModel(text);
}

// The keys a level sets over: the model exe's --follow (a keys.tsv model has no rule to run: none).
function loadFollowed(arg: string | undefined, ini: string): Followed[] {
    const source = arg ?? findModelExe();
    if (!source?.toLowerCase().endsWith(".exe")) return [];
    return parseFollowed(execFileSync(source, ["--follow", ini], { encoding: "utf-8" }));
}

export function formatReport(report: Report): string[] {
    const out: string[] = [];
    const list = (title: string, found: Found[], showReason: boolean) => {
        out.push("", `${title} (${found.length}):`);
        const sections = [...new Set(found.map((f) => f.section))];
        for (const section of sections) {
            out.push(`  [${section}]`);
            for (const f of found.filter((x) => x.section === section)) {
                out.push(`    ${f.key}=${f.value}${showReason && f.reason ? `   - ${f.reason}` : ""}`);
            }
        }
    };
    list("Not read any more (not in the settings model)", report.unknown, false);
    list("Retired (not in effect: no longer used / now set by another setting)", report.retired, true);
    list("Set by a level (the group is at a named level: its value is read, not the key)", report.followed, true);
    list("Same as default (for information only - not removed)", report.same, false);
    if (report.left_alone.length) {
        out.push(
            "",
            `Sections the model doesn't cover, left alone: ${report.left_alone.map((s) => `[${s}]`).join(" ")}`,
        );
    }
    return out;
}

async function main(): Promise<number> {
    const { values } = parseCli(
        "usage: node tools/game/ini_tidy.ts --ini <path> [--write] [--model <thug2_options_check.exe | keys.tsv>]",
        {
            options: {
                ini: { type: "string" },
                write: { type: "boolean", default: false },
                model: { type: "string" },
            },
        },
    );
    if (!values.ini) {
        process.stderr.write("--ini <path> is required\n");
        return 2;
    }
    const text = fs.readFileSync(values.ini, "utf-8");
    const report = analyse(text, loadModel(values.model), loadFollowed(values.model, values.ini));
    print(`${values.ini}:`);
    for (const line of formatReport(report)) print(line);
    const remove = new Set([...report.unknown, ...report.retired, ...report.followed].map((f) => f.line));
    if (!values.write) {
        print("", `${remove.size} line(s) would be removed (--write does it, after a backup).`);
        return 0;
    }
    if (remove.size === 0) {
        print("", "nothing to remove.");
        return 0;
    }
    const backup = backupName(values.ini, new Date());
    if (!fs.existsSync(backup)) fs.copyFileSync(values.ini, backup);
    fs.writeFileSync(values.ini, without(text, remove));
    print("", `removed ${remove.size} line(s); the old file is ${backup}`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
