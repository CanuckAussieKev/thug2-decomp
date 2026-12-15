// NOT ORIGINAL - (round CAREERSHOP2) the THUG2 main-menu nodes and cameras a ported career's screens touch in its
// front-end level. A career whose game's front end ran in a level of its own (its careers entry's front_end - THPS4's
// skate shop) opens its menu, Create-a-Skater, skater select and shop there; THUG2's front-end scripts those screens run
// (mainmenu_cas.qb, skateshop.qb) place the skater at THUG2's main-menu nodes (trg_playerrestart, SS_player_restart),
// light it with THUG2's main-menu lights (FakeLights prefix=TRG_TR_Level_Light) and point THUG2's cameras at it (the
// main menu's camera clips, CAS's camera made round THUG2's skater - cas_setup_rotating_camera's virtual_cam). None of
// those is in the career's level: a missing node read as nothing (Obj_MoveToNode trg_playerrestart ended the game in
// CasAI). The rule: a career's front-end screens use its game's own nodes and cameras in its game's front-end level,
// never THUG2's main menu's - this counts the uses that break it (0 when the rule holds).
//
//   node tools/game/career_front_end_audit.ts [<game folder>] [--career <id>] [--json]
//
// <game folder>: a game's root (default C:\Games\THUG2-1) with the game's TypeScript scripts (Data\scripts, Data\levels)
// and the overlay (thug2-decomp-data: its files in place of the game's of the same path). Read: THUG2's main menu's node
// array (levels\mainmenu\mainmenu.json) and camera clips (levels\mainmenu\*.ska.xbx); each career with front_end, its
// front-end level's nodes and cameras; the scripts reached from the career's screens (every ported_career* / newfe_ported
// _career* script and its set's Create-a-Skater pages - calls and the scripts a value names, through the career's
// layers: its skater_layer and front_end_layer lend its scripts in THUG2's names). A use: a reached script's statement
// naming a THUG2 main-menu node (or a prefix of one) the front-end level hasn't, a THUG2 main-menu camera clip, or
// THUG2's skater-relative CAS camera (virtual_cam).

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface Use {
    script: string;
    file: string;
    line: number;
    what: string; // "node trg_playerrestart", "camera mainmenu_camera03", "camera virtual_cam"
    text: string;
}

export interface CareerReport {
    career: string;
    frontEnd: string; // its front-end level's folder
    reached: number; // scripts reached from its screens
    uses: Use[];
}

interface ScriptDef {
    name: string;
    file: string;
    line: number;
    body: string[];
}

const lower = (s: string): string => s.toLowerCase();

// Every .ts under `dir` by its path relative to `root` (lower case), later roots in place of earlier ones.
function scriptFiles(roots: readonly { root: string; dirs: readonly string[] }[]): Map<string, string> {
    const out = new Map<string, string>();
    for (const { root, dirs } of roots) {
        for (const dir of dirs) {
            const at = path.join(root, dir);
            if (!fs.existsSync(at)) continue;
            for (const entry of fs.readdirSync(at, { recursive: true, withFileTypes: true })) {
                if (!entry.isFile() || !entry.name.endsWith(".ts")) continue;
                const full = path.join(entry.parentPath, entry.name);
                out.set(lower(path.relative(root, full)), full);
            }
        }
    }
    return out;
}

/** The scripts a TypeScript script file defines: name, line, body lines. */
export function scriptDefs(file: string, source: string): ScriptDef[] {
    const lines = source.split(/\r?\n/);
    const out: ScriptDef[] = [];
    let cur: ScriptDef | null = null;
    for (let i = 0; i < lines.length; i++) {
        const l = lines[i]!;
        const m = /^script\("([^"]+)"/.exec(l);
        if (m) {
            cur = { name: m[1]!, file, line: i + 1, body: [] };
            out.push(cur);
            continue;
        }
        if (/^\S/.test(l) && !l.startsWith("}")) cur = null;
        if (cur) cur.body.push(l);
    }
    return out;
}

// A body's lines the front-end level runs: the branches only THUG2's main menu takes (`if (yield* LevelIs(N.
// load_mainmenu)) {...}`, the else of `if (!(yield* LevelIs(...)))`) left out - the career's front-end level isn't it.
const MAIN_MENU_IF = /^(\s*)(?:\} else )?if \((!\()?(?:\(?yield\* LevelIs\(N\.load_mainmenu\)\)?)\)?\) \{$/i;
export function frontEndLines(body: readonly string[]): string[] {
    const out: string[] = [];
    for (let i = 0; i < body.length; i++) {
        const m = MAIN_MENU_IF.exec(body[i]!);
        if (!m) {
            out.push(body[i]!);
            continue;
        }
        const indent = m[1]!;
        const negated = m[2] !== undefined;
        // the branch's end: the next line at its indent starting with "}"
        let j = i + 1;
        while (j < body.length && !(body[j]!.startsWith(`${indent}}`) && !body[j]!.startsWith(`${indent} `))) j++;
        const close = body[j] ?? "";
        const hasElse = /^\s*\} else(?: if .*)? \{$/.test(close);
        if (!negated) {
            // the then-branch skipped; an else kept as a plain block
            i = hasElse ? j : j;
            if (hasElse) out.push(`${indent}{`);
            continue;
        }
        // negated: the then-branch kept, an else skipped
        out.push(`${indent}{`);
        for (let k = i + 1; k < j; k++) out.push(body[k]!);
        if (hasElse) {
            let e = j + 1;
            while (e < body.length && !(body[e]!.startsWith(`${indent}}`) && !body[e]!.startsWith(`${indent} `))) e++;
            out.push(`${indent}}`);
            i = e;
        } else i = j - 1;
    }
    return out;
}

// The names a body line refers to: called (`yield* name(`, `.name(`) or named (`N.name`).
export function namesIn(line: string): string[] {
    const out: string[] = [];
    for (const m of line.matchAll(/(?:yield\* |\.)([A-Za-z_][A-Za-z0-9_]*)\(/g)) out.push(m[1]!);
    for (const m of line.matchAll(/\bN\.([A-Za-z_][A-Za-z0-9_]*)/g)) out.push(m[1]!);
    return out;
}

// A node array's names (a level .json's <level>_NodeArray).
function nodeNames(json: string): Set<string> {
    const out = new Set<string>();
    if (!fs.existsSync(json)) return out;
    const globals = (JSON.parse(fs.readFileSync(json, "utf8")) as { globals?: Record<string, unknown> }).globals ?? {};
    for (const [k, v] of Object.entries(globals)) {
        if (!/_NodeArray$/i.test(k) || !Array.isArray(v)) continue;
        for (const n of v as { Name?: unknown }[]) if (typeof n.Name === "string") out.add(lower(n.Name));
    }
    return out;
}

// A level folder's camera clips (<name>.ska.xbx).
function cameraClips(dir: string): Set<string> {
    const out = new Set<string>();
    if (!fs.existsSync(dir)) return out;
    for (const f of fs.readdirSync(dir)) if (/\.ska\.xbx$/i.test(f)) out.add(lower(f.replace(/\.ska\.xbx$/i, "")));
    return out;
}

// The career's screens: its menu over its front-end level (ported_career_front_end_menu - ported_careers.ts) and what
// that menu's rows and pages open. Not followed: the scripts that leave the front-end level or its screens - a level
// loaded (THUG2's Back to its CAREER menu, a level played) or a mode started in it (Practice: the skater skates the level,
// its pause is the career's practice pause) - and THUG2's own menus that are no screen of a career (its main menu, pause
// menu, options: a career's screen that reaches one has a bug of its own, not counted here).
const SCREEN_ROOTS = ["ported_career_front_end_menu"];
const BOUNDARY = new Set(
    [
        "ported_career_play",
        "ported_career_front_end_leave",
        "ported_career_mode_start",
        "ported_career_practice_start",
        "level_select_change_level",
        "level_select_change_level_quit",
        "change_level",
        "load_level",
        "load_mainmenu",
        "ChangeLevel",
        "create_main_menu",
        "create_pause_menu",
        "create_options_menu",
        "create_your_options_menu",
        "create_setup_options_menu",
    ].map(lower),
);

interface Career {
    career: string;
    front_end?: string;
    skater_layer?: string;
    front_end_layer?: string;
    cas_set?: string;
}

export function audit(game: string, only?: string): CareerReport[] {
    const overlay = path.join(game, "thug2-decomp-data");
    const levelsJson = path.join(overlay, "scripts", "game", "Levels.json");
    if (!fs.existsSync(levelsJson)) throw new Error(`no overlay Levels.json in ${game}`);
    const globals = (JSON.parse(fs.readFileSync(levelsJson, "utf8")) as { globals: Record<string, unknown> }).globals;
    const careers = ((globals.ported_careers ?? []) as Career[]).filter(
        (c) => c.front_end !== undefined && (only === undefined || lower(c.career) === lower(only)),
    );
    const mainNodes = nodeNames(path.join(game, "Data", "levels", "mainmenu", "mainmenu.json"));
    const mainCams = cameraClips(path.join(game, "Data", "levels", "mainmenu"));
    const reports: CareerReport[] = [];
    for (const c of careers) {
        const level = Object.values(globals).find(
            (v): v is { load_script: string; level: { $string: string } } =>
                typeof v === "object" &&
                v !== null &&
                lower(String((v as { load_script?: unknown }).load_script)) === lower(c.front_end!) &&
                typeof (v as { level?: { $string?: unknown } }).level?.$string === "string",
        );
        const levelName = level?.level.$string ?? "";
        const levelDir = path.join(overlay, "levels", levelName);
        const ownNodes = nodeNames(path.join(levelDir, `${levelName}.json`));
        const ownCams = cameraClips(levelDir);
        const files = scriptFiles([
            { root: path.join(game, "Data"), dirs: ["scripts", path.join("levels", "mainmenu")] },
            { root: overlay, dirs: ["scripts", path.join("levels", "mainmenu"), path.join("levels", levelName)] },
        ]);
        const defs = new Map<string, ScriptDef>();
        for (const file of [...files.values()].sort())
            for (const d of scriptDefs(file, fs.readFileSync(file, "utf8"))) defs.set(lower(d.name), d);
        // its layers: THUG2's name -> the career's script
        const lent = new Map<string, string>();
        for (const layer of [c.skater_layer, c.front_end_layer]) {
            const struct = layer === undefined ? undefined : (globals[layer] as Record<string, unknown> | undefined);
            for (const [k, v] of Object.entries(struct ?? {})) if (typeof v === "string") lent.set(lower(k), lower(v));
        }
        const resolve = (name: string): ScriptDef | undefined => defs.get(lent.get(lower(name)) ?? lower(name));
        const entries = SCREEN_ROOTS.map(resolve).filter((d): d is ScriptDef => d !== undefined);
        const casSet = c.cas_set === undefined ? undefined : globals[c.cas_set];
        for (const m of JSON.stringify(casSet ?? {}).matchAll(/"pad_choose_script":"([^"]+)"/g)) {
            const d = resolve(m[1]!);
            if (d) entries.push(d);
        }
        const seen = new Set<ScriptDef>();
        const todo = [...entries];
        while (todo.length) {
            const d = todo.pop()!;
            if (seen.has(d)) continue;
            seen.add(d);
            for (const l of frontEndLines(d.body))
                for (const n of namesIn(l)) {
                    const to = BOUNDARY.has(lower(n)) ? undefined : resolve(n);
                    if (to && !seen.has(to)) todo.push(to);
                }
        }
        const uses: Use[] = [];
        for (const d of [...seen].sort((a, b) => a.name.localeCompare(b.name))) {
            const kept = new Set(frontEndLines(d.body));
            d.body.forEach((l, i) => {
                if (!kept.has(l)) return;
                const add = (what: string): void => {
                    uses.push({
                        script: d.name,
                        file: path.relative(game, d.file),
                        line: d.line + 1 + i,
                        what,
                        text: l.trim(),
                    });
                };
                if (/\bN\.virtual_cam\b/.test(l)) add("camera virtual_cam (THUG2's CAS camera round its skater)");
                for (const m of l.matchAll(/\bN\.([A-Za-z_][A-Za-z0-9_]*)/g)) {
                    const n = lower(m[1]!);
                    if (mainCams.has(n) && !ownCams.has(n)) add(`camera ${m[1]}`);
                    if (/\bprefix:\s*N\./.test(l) && l.includes(`prefix: N.${m[1]}`)) {
                        const hits = [...mainNodes].some((x) => x.startsWith(n));
                        const own = [...ownNodes].some((x) => x.startsWith(n));
                        if (hits && !own) add(`node prefix ${m[1]}`);
                    } else if (mainNodes.has(n) && !ownNodes.has(n)) add(`node ${m[1]}`);
                }
            });
        }
        reports.push({ career: c.career, frontEnd: levelName, reached: seen.size, uses });
    }
    return reports;
}

function main(argv: string[]): number {
    const { values, positionals } = parseArgs({
        args: argv,
        options: { json: { type: "boolean" }, career: { type: "string" } },
        allowPositionals: true,
    });
    const reports = audit(positionals[0] ?? "C:/Games/THUG2-1", values.career);
    if (values.json) {
        console.log(JSON.stringify(reports, null, 2));
        return 0;
    }
    let total = 0;
    for (const r of reports) {
        console.log(
            `career ${r.career} (front end ${r.frontEnd}): ${r.reached} scripts reached, ${r.uses.length} uses`,
        );
        for (const u of r.uses) console.log(`    ${u.script} (${u.file}:${u.line}) ${u.what}: ${u.text}`);
        total += r.uses.length;
    }
    console.log(`total: ${total} uses of THUG2 main-menu nodes / cameras in careers' front-end screens`);
    return 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
