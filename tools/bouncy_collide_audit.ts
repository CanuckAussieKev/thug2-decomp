// NOT ORIGINAL - (round BOUNCEONCE) a source game's bouncy objects (LevelObject nodes with the Bouncy flag) that run a
// CollideScript when the skater hits them, by level and script. THPS4's engine ran that script only for a hit at rest
// (not again while the object was still bouncing - THPS4.exe 0x004981A0); THUG2's rigid body, which the ports make of
// them, at every push - again once its 1/12 s pusher pause is over, so a hit ran it twice (the
// node flag CollideScriptAtRestOnly the THPS4 converter writes). Also counted: the nodes with the flag 0x65BA5A75 (text
// unknown), with which THPS4 let a bouncing object be hit again once it had bounced. Read only.
//
//   node tools/bouncy_collide_audit.ts <the source game's levels folder> [--list]
//
// e.g. C:/Games/THPS4/Game/data/levels (THPS3: Data/Levels - its bouncy objects have no CollideScript).

import * as fs from "node:fs";
import * as path from "node:path";
import { checksum, type Entry, Name, QbFile, type QbValue, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { exitWith, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

const REHIT_FLAG = 0x65ba5a75; // THPS4.exe 0x00496E90 reads it into +0x710 (cleared when present)
const COLLIDE_SCRIPT = checksum("CollideScript");

function readQb(file: string): QbFile | null {
    const data = fs.readFileSync(file);
    for (const weights of [false, true]) {
        try {
            return new QbFile(data, file, weights);
        } catch {}
    }
    return null;
}

// Each node with the fields of the structures it names (shared node fields) in it.
function nodesOf(q: QbFile): Struct[] {
    const structs = new Map(q.globals.flatMap(([k, v]) => (v instanceof Struct ? [[k.value, v] as const] : [])));
    const arrays = q.globals.flatMap(([, v]) => (Array.isArray(v) && v[0] instanceof Struct ? [v] : []));
    return arrays.flatMap((a: readonly QbValue[]) =>
        a.flatMap((node) =>
            node instanceof Struct
                ? [
                      new Struct(
                          node.entries.flatMap(([key, value]): Entry[] => {
                              const shared =
                                  key === null && value instanceof Name ? structs.get(value.value) : undefined;
                              return shared === undefined ? [[key, value]] : shared.entries;
                          }),
                      ),
                  ]
                : [],
        ),
    );
}

export interface BouncyCollide {
    level: string;
    node: string;
    script: string;
    rehit: boolean;
}

// The bouncy objects of one level file, and those with a CollideScript.
export function levelBouncies(q: QbFile, level: string): { bouncy: number; rehit: number; collide: BouncyCollide[] } {
    const text = (v: number): string => q.names.get(v) ?? `0x${v.toString(16).padStart(8, "0")}`;
    let bouncy = 0;
    let rehit = 0;
    const collide: BouncyCollide[] = [];
    for (const node of nodesOf(q)) {
        if (!node.hasFlag("Bouncy")) continue;
        bouncy++;
        const flagged = node.entries.some(
            ([k, v]) => (k === null && v instanceof Name && v.value === REHIT_FLAG) || k?.value === REHIT_FLAG,
        );
        if (flagged) rehit++;
        const script = node.get(COLLIDE_SCRIPT);
        const name = node.get("Name");
        if (script instanceof Name && script.value !== 0)
            collide.push({
                level,
                node: name instanceof Name ? text(name.value) : "?",
                script: text(script.value),
                rehit: flagged,
            });
    }
    return { bouncy, rehit, collide };
}

function main(argv: string[]): number {
    const list = argv.includes("--list");
    const root = argv.find((a) => !a.startsWith("--"));
    if (root === undefined) exitWith("usage: node tools/bouncy_collide_audit.ts <levels folder> [--list]");
    const total = { bouncy: 0, rehit: 0, collide: 0, collideRehit: 0 };
    for (const dir of fs.readdirSync(root).sort()) {
        const folder = path.join(root, dir);
        if (!fs.statSync(folder).isDirectory()) continue;
        for (const file of fs.readdirSync(folder).sort()) {
            if (!/\.qb$/i.test(file) || /_(scripts|sfx)\.qb$/i.test(file)) continue;
            const q = readQb(path.join(folder, file));
            if (q === null) {
                console.log(`${file}: not read`);
                continue;
            }
            const r = levelBouncies(q, file);
            if (r.bouncy === 0) continue;
            total.bouncy += r.bouncy;
            total.rehit += r.rehit;
            total.collide += r.collide.length;
            total.collideRehit += r.collide.filter((c) => c.rehit).length;
            const byScript = new Map<string, BouncyCollide[]>();
            for (const c of r.collide) byScript.set(c.script, [...(byScript.get(c.script) ?? []), c]);
            console.log(
                `${file}: ${r.bouncy} bouncy objects, ${r.collide.length} with a CollideScript, ${r.rehit} flagged 0x65BA5A75`,
            );
            for (const [script, cs] of byScript)
                console.log(`  ${script}: ${cs.length}${list ? ` - ${cs.map((c) => c.node).join(" ")}` : ""}`);
        }
    }
    console.log(
        `ALL: ${total.bouncy} bouncy objects, ${total.collide} with a CollideScript (${total.collideRehit} of them ` +
            `flagged 0x65BA5A75), ${total.rehit} flagged`,
    );
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main(process.argv.slice(2)));
