// NOT ORIGINAL - the platform test audit (round PLATFORMTESTS, the user's decision D-157): every platform / region
// test a set of compiled .qb files calls (IsPS2, IsNGC, IsXBOX, IsWIN32, IsPC, GetPlatform, IsPal...), counted by
// command and file - a name token whose checksum is one of the commands. Run it on a source game's scripts (what it
// tests), on a converter's staged output or on the overlay (what the port still tests: after D-157 a source game's
// tests are written as their answers, so a port's scripts hold only THUG2's own).
//
//   node tools/platform_test_audit.ts <folder or .qb> [...] [--list]

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";

// The commands that ask the platform or region, as the games' CFunction tables name them (THUG2's, thug2_cfuncs.ts;
// THPS3 / THPS4 / THUG1 / THAW have the same names - the checksum ignores case).
export const PLATFORM_COMMANDS = [
    "IsPS2",
    "IsNGC",
    "IsXBOX",
    "IsWIN32",
    "IsPC",
    "IsGameCube",
    "IsXenon",
    "IsPS3",
    "IsWii",
    "GetPlatform",
    "IsPal",
    "IsJapan",
] as const;

const BY_CHECKSUM = new Map<number, string>(PLATFORM_COMMANDS.map((n) => [qb.checksum(n), n]));

function* qbFiles(at: string): Generator<string> {
    const stat = fs.statSync(at);
    if (stat.isFile()) {
        if (/\.qb$/i.test(at)) yield at;
        return;
    }
    for (const e of fs.readdirSync(at, { withFileTypes: true })) {
        const p = path.join(at, e.name);
        if (e.isDirectory()) yield* qbFiles(p);
        else if (/\.qb$/i.test(e.name)) yield p;
    }
}

// command -> file -> count
export function countPlatformTests(roots: readonly string[]): Map<string, Map<string, number>> {
    const out = new Map<string, Map<string, number>>();
    for (const root of roots) {
        for (const file of qbFiles(root)) {
            const data = fs.readFileSync(file);
            let tok: Generator<qb.Token>;
            try {
                tok = qb.tokens(data, true);
                for (const [, t, p] of tok) {
                    if (t !== 0x16 || p.length !== 4) continue;
                    const name = BY_CHECKSUM.get(p.readUInt32LE(0));
                    if (name === undefined) continue;
                    const files = out.get(name) ?? new Map<string, number>();
                    files.set(file, (files.get(file) ?? 0) + 1);
                    out.set(name, files);
                }
            } catch {
                // (a file of another layout: THPS3's / THPS4's random tokens carry no weights - retry without)
                for (const [, t, p] of qb.tokens(data, false)) {
                    if (t !== 0x16 || p.length !== 4) continue;
                    const name = BY_CHECKSUM.get(p.readUInt32LE(0));
                    if (name === undefined) continue;
                    const files = out.get(name) ?? new Map<string, number>();
                    files.set(file, (files.get(file) ?? 0) + 1);
                    out.set(name, files);
                }
            }
        }
    }
    return out;
}

if (isMain(import.meta.url)) {
    const { values, positionals } = parseArgs({ options: { list: { type: "boolean" } }, allowPositionals: true });
    const counts = countPlatformTests(positionals);
    let total = 0;
    for (const [name, files] of [...counts].sort()) {
        const n = [...files.values()].reduce((a, b) => a + b, 0);
        total += n;
        console.log(`${name}: ${n} in ${files.size} file(s)`);
        if (values.list) for (const [f, c] of [...files].sort()) console.log(`    ${c}  ${f}`);
    }
    console.log(`total ${total}`);
}
