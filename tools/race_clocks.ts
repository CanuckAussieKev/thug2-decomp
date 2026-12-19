// NOT ORIGINAL - (round RACETIME) every race of the ported careers and its clock. A read-only count:
//
//   node tools/race_clocks.ts [--game <folder>] [--json]
//
// --game: the game folder whose staging folders (thug2-decomp-<game>\levels\<level>\<level>_career.ts) hold the
// converted careers (default: the main install, read only).
//
// A race is a goal with race_waypoints (RaceObjective). In a ported career it runs its source game's race step (THPS4.exe
// 0x004F4020, THUG1.exe 0x004F4410 - src/game/goals/goal_net_types.cpp advance_career_race_gate): the clock starts at
// the first waypoint's time and each waypoint reached adds its own - the goal's `time` is not used. THUG2's own step
// (advance_race_gate) keeps the goal's time and adds waypoint times only with its add-time component; under it a ported
// race ran on its generic `time` (THPS4's thps4_Goal_Race_GenericParams: 120 s).
//
// Each race_waypoints list is listed with the script that holds it (the goal's AddGoal script), its waypoints' times, the
// clock at the start and the most it can reach (every waypoint's time).

import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";

import { exitWith, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface Race {
    game: string;
    level: string;
    script: string; // the script the list is in
    times: (number | null)[]; // each waypoint's time (null: none - 0 s)
}

// The text of the bracketed list opening at `open` ("[" or "{"), without its brackets.
function bracketed(text: string, open: number): string {
    const pairs: Record<string, string> = { "[": "]", "{": "}", "(": ")" };
    const stack: string[] = [];
    let quote = "";
    for (let i = open; i < text.length; i++) {
        const c = text[i]!;
        if (quote) {
            if (c === "\\") i++;
            else if (c === quote) quote = "";
            continue;
        }
        if (c === '"' || c === "'" || c === "`") quote = c;
        else if (pairs[c] !== undefined) stack.push(pairs[c]!);
        else if (c === stack[stack.length - 1]) {
            stack.pop();
            if (stack.length === 0) return text.slice(open + 1, i);
        }
    }
    throw new Error(`an unclosed list at ${open}`);
}

// The top-level structures of a list's text.
function structures(list: string): string[] {
    const out: string[] = [];
    for (let i = 0; i < list.length; i++) {
        if (list[i] === "{") {
            const body = bracketed(list, i);
            out.push(body);
            i += body.length + 1;
        }
    }
    return out;
}

// The races of one converted career script file (TypeScript as the converters write it).
export function racesIn(text: string, game: string, level: string): Race[] {
    const races: Race[] = [];
    const key = /\brace_waypoints:\s*\[/g;
    for (let m = key.exec(text); m !== null; m = key.exec(text)) {
        const open = m.index + m[0].length - 1;
        const before = text.lastIndexOf('script("', m.index);
        const script = before < 0 ? "?" : text.slice(before + 8, text.indexOf('"', before + 8));
        const times = structures(bracketed(text, open)).map((s) => {
            // (the waypoint's own `time`, not one inside a nested structure)
            let depth = 0;
            let top = "";
            for (const c of s) {
                if (c === "{" || c === "[") depth++;
                else if (c === "}" || c === "]") depth--;
                else if (depth === 0) top += c;
            }
            const t = /\btime:\s*(-?[0-9.]+)/.exec(top);
            return t ? Number(t[1]) : null;
        });
        races.push({ game, level, script, times });
    }
    return races;
}

// Every race of every converted career in a game folder.
export function races(gameFolder: string): Race[] {
    const out: Race[] = [];
    for (const staging of readdirSync(gameFolder)
        .filter((f) => /^thug2-decomp-/i.test(f))
        .sort()) {
        const levels = join(gameFolder, staging, "levels");
        // (a converter's staging folder: its careers beside its levels - not the overlay's copy of them)
        if (!existsSync(levels) || !existsSync(join(gameFolder, staging, "careers"))) continue;
        const game = staging.slice("thug2-decomp-".length).toUpperCase();
        for (const level of readdirSync(levels).sort()) {
            const file = join(levels, level, `${level}_career.ts`);
            if (existsSync(file)) out.push(...racesIn(readFileSync(file, "utf8"), game, level));
        }
    }
    return out;
}

const seconds = (t: number | null): number => t ?? 0;
export const startClock = (r: Race): number => seconds(r.times[0] ?? null);
export const fullClock = (r: Race): number => r.times.reduce<number>((a, t) => a + seconds(t), 0);

function main(argv: readonly string[]): number {
    let game = "C:/Games/THUG2/Game";
    let json = false;
    for (let i = 0; i < argv.length; i++) {
        if (argv[i] === "--game") game = argv[++i] ?? exitWith("--game needs a folder");
        else if (argv[i] === "--json") json = true;
        else exitWith(`unknown argument ${argv[i]}`);
    }
    const all = races(game);
    if (json) {
        console.log(JSON.stringify(all, null, 2));
        return 0;
    }
    for (const r of all) {
        const times = r.times.map((t) => (t === null ? "-" : String(t))).join(" ");
        console.log(
            `${r.game} ${r.level} ${r.script}: ${r.times.length} waypoints [${times}] - starts ${startClock(r)} s, ` +
                `${fullClock(r)} s with every waypoint`,
        );
    }
    console.log(`${all.length} race lists`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
