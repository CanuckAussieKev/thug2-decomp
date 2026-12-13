// NOT ORIGINAL - counts the ported levels' kill zones and which of them a ported career runs as the source game's own
// scripts. Round WATERKILL (the user, 2026-12-13: THPS4 Alcatraz's tram skitch launch - landing in the bay restarted the
// skater at the level's restart, not at the goal's: the career ran the free-skate level's kill zone line, which reads
// the trigger script with no goal on).
//
//   node tools/compat/kill_zone_audit.ts <folder> [<folder>...] [--json <file>]
//
// A folder is a converter's staging output (levels\<x>\<x>.qb, and <x>_career.qb for a level with a ported career).
// A kill zone: a script a node of the level's node array names as its TriggerScript whose body is nothing but THUG2 kill
// commands (and the ifs choosing between them) - the line the converters write for a source trigger script that kills
// the skater (core nodes.killScripts / killCommands, THUGPRO's TP-76). Per level with a career: its kill zones, and how
// many the career's .qb defines again (the source game's script, translated for the career - the rule since round
// WATERKILL: in a ported career the source game's scripts decide). Read only.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

// THUG2's kill commands (core nodes.ts THUG2_KILLS: the commands a kill zone's line is made of)
const KILL_COMMANDS: ReadonlySet<number> = new Set(
    ["SK3_KillSkater", "SK3_KillSkater_Water", "SK3_KillSkater_Pungee", "KillSkater"].map(qb.checksum),
);

/** Whether a script body is a kill zone's line: every statement that calls something calls a kill command. */
export function isKillZone(body: readonly qb.Statement[]): boolean {
    let kills = 0;
    for (const line of body) {
        const first = line[0];
        if (first === undefined || first[0] !== 0x16) continue; // (if / else / endif and their conditions)
        if (!KILL_COMMANDS.has(first[1].readUInt32LE(0))) return false;
        kills++;
    }
    return kills > 0;
}

/** The scripts the level's node arrays name as TriggerScript. */
export function triggerScripts(q: qb.QbFile): Set<number> {
    const out = new Set<number>();
    for (const [, value] of q.globals) {
        if (!Array.isArray(value)) continue;
        for (const node of value) {
            if (!(node instanceof qb.Struct)) continue;
            const script = node.get("TriggerScript");
            if (script instanceof qb.Name) out.add(script.value);
        }
    }
    return out;
}

export interface LevelKills {
    level: string;
    killZones: string[]; // the level's kill zone scripts
    career: string[] | null; // the ones the career's .qb defines again (null: no career)
}

export function auditLevel(level: string, levelQb: Uint8Array, careerQb: Uint8Array | null): LevelKills {
    const q = new qb.QbFile(levelQb, level, true); // (THUG2-format: random weights)
    const name = (k: number): string => q.names.get(k) ?? `#${k.toString(16).padStart(8, "0")}`;
    const zones = [...triggerScripts(q)].filter((s) => {
        const body = q.scripts.get(s);
        return body !== undefined && isKillZone(body);
    });
    let career: string[] | null = null;
    if (careerQb !== null) {
        const c = new qb.QbFile(careerQb, `${level}_career`, true);
        career = zones
            .filter((s) => c.scripts.has(s))
            .map(name)
            .sort();
    }
    return { level, killZones: zones.map(name).sort(), career };
}

function levelsOf(folder: string): LevelKills[] {
    const root = fs.existsSync(path.join(folder, "levels")) ? path.join(folder, "levels") : folder;
    const out: LevelKills[] = [];
    for (const level of fs.readdirSync(root).sort()) {
        const levelQb = path.join(root, level, `${level}.qb`);
        if (!fs.existsSync(levelQb)) continue;
        const careerQb = path.join(root, level, `${level}_career.qb`);
        out.push(
            auditLevel(level, fs.readFileSync(levelQb), fs.existsSync(careerQb) ? fs.readFileSync(careerQb) : null),
        );
    }
    return out;
}

function main(argv: readonly string[] = process.argv.slice(2)): undefined {
    const { values, positionals } = parseArgs({
        args: [...argv],
        options: { json: { type: "string" } },
        allowPositionals: true,
    });
    if (!positionals.length) throw new Error("usage: kill_zone_audit.ts <folder> [<folder>...] [--json <file>]");
    const all: LevelKills[] = [];
    for (const folder of positionals) {
        let zones = 0;
        let inCareer = 0;
        let careerZones = 0;
        for (const l of levelsOf(folder)) {
            all.push(l);
            zones += l.killZones.length;
            if (l.career === null) continue;
            careerZones += l.killZones.length;
            inCareer += l.career.length;
            console.log(`${l.level}: ${l.killZones.length} kill zones, ${l.career.length} the career's own`);
        }
        console.log(
            `${folder}: ${zones} kill zones; in levels with a career ${careerZones}, run as the source game's ` +
                `scripts there ${inCareer}, as free skate's line ${careerZones - inCareer}`,
        );
    }
    if (values.json !== undefined) fs.writeFileSync(values.json, `${JSON.stringify(all, null, 1)}\n`);
    return undefined;
}

if (isMain(import.meta.url)) void runMain(() => main());
