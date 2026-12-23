// Round T4AUDIT2: code the dump's functions don't cover. node gaps.ts <exe> <dump> [<call target va>...]
// Prints the gaps between the dump's functions (F lines) that hold more than 16 bytes that aren't padding (0xCC / 0x90 /
// 0x00), and, for each call target given, every rel32 CALL / JMP to it in the first section with whether a dump
// function covers it.
import { readFileSync } from "node:fs";

const [exePath, dumpPath, ...targets] = process.argv.slice(2);
if (exePath === undefined || dumpPath === undefined) throw new Error("usage: gaps.ts <exe> <dump> [<target va>...]");
const exe = readFileSync(exePath);
const pe = exe.readUInt32LE(0x3c);
const optional = exe.readUInt16LE(pe + 20);
const section = pe + 24 + optional;
const imageBase = exe.readUInt32LE(pe + 24 + 28);
const va = exe.readUInt32LE(section + 12) + imageBase;
const virtualSize = exe.readUInt32LE(section + 8);
const raw = exe.readUInt32LE(section + 20);
const functions: [number, number][] = [];
for (const line of readFileSync(dumpPath, "utf8").split("\n")) {
    if (!line.startsWith("F ")) continue;
    const parts = line.split(" ");
    functions.push([parseInt(parts[1] ?? "0", 16), Number(parts[2] ?? "0")]);
}
functions.sort((a, b) => a[0] - b[0]);
const covered = (address: number): boolean => {
    let low = 0;
    let high = functions.length - 1;
    while (low <= high) {
        const mid = (low + high) >> 1;
        const [start, size] = functions[mid] as [number, number];
        if (address < start) high = mid - 1;
        else if (address >= start + size) low = mid + 1;
        else return true;
    }
    return false;
};
const hex = (n: number): string => n.toString(16).padStart(8, "0");
if (targets.length === 0) {
    let total = 0;
    for (let i = 0; i + 1 < functions.length; i++) {
        const [start, size] = functions[i] as [number, number];
        const next = (functions[i + 1] as [number, number])[0];
        const from = start + size;
        if (next <= from || from < va || next > va + virtualSize) continue;
        let code = 0;
        for (let a = from; a < next; a++) {
            const b = exe[a - va + raw];
            if (b !== 0xcc && b !== 0x90 && b !== 0x00) code++;
        }
        if (code > 16) {
            console.log(`${hex(from)} ${hex(next)} ${code}`);
            total += code;
        }
    }
    console.log(`total ${total}`);
} else {
    const wanted = new Set(targets.map((t) => parseInt(t, 16)));
    for (let a = va; a < va + virtualSize - 5; a++) {
        const b = exe[a - va + raw];
        if (b !== 0xe8 && b !== 0xe9) continue;
        const target = (a + 5 + exe.readInt32LE(a - va + raw + 1)) >>> 0;
        if (wanted.has(target)) console.log(`${hex(a)} -> ${hex(target)} ${covered(a) ? "in a function" : "NOT COVERED"}`);
    }
}
