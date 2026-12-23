// NOT ORIGINAL - finds tool code that reads a THUG2 game folder's archives (Data\pre\*.prx / .prf / .prd / .ppf / .ppd)
// or the unpack's backup (<game>\thug2-decomp-backup) itself, instead of through the level converter core's
// level_port/archive_files.ts (and prx.entries / prx.find, which go through it): an archive is read whichever way it is
// there - its file, or, on a game unpacked by tools/qbjs/unpack_game.ts, its files loose in Data by the list it left in
// Data\pre -, and nothing but the unpack's --restore / --refresh (and the installer's uninstall, which runs them) ever
// looks in the backup. tools/archive_reads.test.ts runs it over every repository the decomp installs (core, the
// converters, the compatibility profile, the pipeline, Anteara Mod) and the decomp's own tools.
//
//   node tools/archive_reads.ts [<folder>...]    (the sites found; exit 1 when there is one)

import * as fs from "node:fs";
import * as path from "node:path";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";

export type Site = { file: string; line: number; text: string; why: string };

// A THUG2 archive's name in code: a literal or template ending in one of its extensions (THUG1's / THPS4's .pre are
// other games' archives, never unpacked).
const ARCHIVE_NAME = /\.(prx|prf|prd|ppf|ppd)["'`]/i;

// What a line may not do itself (code only: its // comment and string-only lines are left out).
const RULES: { why: string; test: (code: string, next: string) => boolean }[] = [
    {
        why: "reads the unpack's backup folder (only unpack_game's --restore / --refresh may)",
        test: (code) => /thug2-decomp-backup/.test(code),
    },
    {
        why: "opens an archive file itself (prx.readArchive of its bytes: core archive_files.archiveAt / prx.entries)",
        test: (code) => /readArchive\(\s*(fs\.)?readFileSync\(/.test(code),
    },
    {
        why: "finds an archive by its file alone (findCaseless / findPath / existsSync / statSync: core findArchive / archiveExists)",
        test: (code) =>
            /\b(findCaseless|findPath|existsSync|statSync|isFile)\(/.test(code) &&
            (ARCHIVE_NAME.test(code) ||
                /\bfind(Caseless|Path)\(.*["']pre["']\s*,(?!\s*["'][^"']*\.pre["'])/i.test(code) ||
                /\bfind(Caseless|Path)\(.*\.\.\.\w*PRX\b/i.test(code)),
    },
    {
        why: "checks an archive's file is there before reading it (existsSync: core archiveExists)",
        test: (code, next) => {
            const at = /\bexistsSync\((\w+)\)/.exec(code);
            return at !== null && new RegExp(`prx\\.(entries|find)\\(${at[1]}\\b`).test(code + next);
        },
    },
    {
        why: "reads an archive with its own parser (core prx.entries / prx.find / archive_files)",
        test: (code) => /["']<iihHI["']/.test(code),
    },
    {
        why: "lists Data\\pre's archive files itself (readdirSync: core archivesIn)",
        test: (code, next) => /\breaddirSync\(/.test(code) && /\.prx\b/i.test(code + next),
    },
];

// The files allowed what the rules forbid: the core module that is the one way in, the format's own reader, the unpack
// itself (it makes and restores the backup) and the installer step that runs it.
const ALLOWED: { file: RegExp; why?: RegExp }[] = [
    { file: /thug2-level-converter-core[\\/]level_port[\\/](archive_files|prx)\.ts$/ },
    // (the unpack's layout itself: the backup's name, and qbVersions' archives still there - a soft-deleted one's files
    // are Data's, counted as Data)
    { file: /thug2-level-converter-core[\\/]level_port[\\/]qbts[\\/]game_files\.ts$/ },
    { file: /tools[\\/]qbjs[\\/]unpack_game\.ts$/ },
    { file: /tools[\\/]archive_reads\.ts$/ },
    // (the retail export rewrites the archive files a vanilla game has - a writer: an unpacked game's are loose, and
    // it writes those)
    { file: /retail[\\/]retail_export\.ts$/, why: /opens an archive file/ },
];

const codeOf = (line: string): string => {
    // (a // comment, not one inside a string: "//" after a quote's start is rare enough in these tools)
    const at = line.search(/(^|[^:"'`\\])\/\//);
    return at < 0 ? line : line.slice(0, at + (line[at] === "/" ? 0 : 1));
};

// The sites of one file's text.
export function sitesIn(file: string, text: string): Site[] {
    const allowed = ALLOWED.filter((a) => a.file.test(file));
    const lines = text.split(/\r?\n/);
    const out: Site[] = [];
    lines.forEach((line, k) => {
        const code = codeOf(line);
        if (!code.trim()) return;
        const next = codeOf(lines[k + 1] ?? "") + codeOf(lines[k + 2] ?? "");
        for (const rule of RULES) {
            if (!rule.test(code, next)) continue;
            if (allowed.some((a) => a.why === undefined || a.why.test(rule.why))) continue;
            out.push({ file, line: k + 1, text: line.trim(), why: rule.why });
        }
    });
    return out;
}

// The tool code under a folder: .ts, not tests, not type declarations, not node_modules (but the folder itself may be
// a package in one).
export function toolFiles(dir: string): string[] {
    const out: string[] = [];
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) {
            if (e.name !== "node_modules" && e.name !== "out" && !e.name.startsWith(".")) out.push(...toolFiles(p));
        } else if (e.name.endsWith(".ts") && !e.name.endsWith(".test.ts") && !e.name.endsWith(".d.ts")) {
            out.push(p);
        }
    }
    return out;
}

const ROOT = path.resolve(import.meta.dirname, "..");
const PACKAGES = /^thug2-(level-converter-core|[a-z0-9]+-level-converter|[a-z0-9]+-compat)$/;

// Every repository's tool code the decomp has: its tools (the pipeline and Anteara Mod are submodules in it) and the
// packages it installs (each converter, core, the compatibility profile - a linked clone or the installed copy).
export function allFolders(): string[] {
    const modules = path.join(ROOT, "node_modules");
    const packages = fs.existsSync(modules) ? fs.readdirSync(modules).filter((n) => PACKAGES.test(n)) : [];
    return [path.join(ROOT, "tools"), ...packages.map((n) => fs.realpathSync(path.join(modules, n)))];
}

export function allSites(folders = allFolders()): Site[] {
    return folders.flatMap((dir) => toolFiles(dir).flatMap((f) => sitesIn(f, fs.readFileSync(f, "utf8"))));
}

if (isMain(import.meta.url)) {
    const args = process.argv.slice(2);
    const sites = allSites(args.length ? args.map((a) => path.resolve(a)) : undefined);
    for (const s of sites) console.log(`${s.file}:${s.line}: ${s.why}\n    ${s.text}`);
    console.log(`${sites.length} site(s)`);
    process.exit(sites.length ? 1 : 0);
}
