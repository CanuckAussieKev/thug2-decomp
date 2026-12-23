// kc.ts <exe> <va>... - the float / double / int / text at virtual addresses of a PE file (read only)
import { readFileSync } from "node:fs";
const [exe, ...vas] = process.argv.slice(2);
const b = readFileSync(exe);
const pe = b.readUInt32LE(0x3c);
const n = b.readUInt16LE(pe + 6);
const opt = pe + 24;
const base = b.readUInt32LE(opt + 28);
const secs = pe + 24 + b.readUInt16LE(pe + 20);
function off(va: number): number {
    for (let i = 0; i < n; i++) {
        const s = secs + i * 40;
        const v = b.readUInt32LE(s + 12) + base;
        const size = Math.max(b.readUInt32LE(s + 8), b.readUInt32LE(s + 16));
        if (va >= v && va < v + size) return va - v + b.readUInt32LE(s + 20);
    }
    return -1;
}
for (const a of vas) {
    const o = off(parseInt(a, 16));
    if (o < 0 || o + 8 > b.length) { console.log(a, "unmapped"); continue; }
    let t = "";
    for (let i = o; i < o + 40 && b[i] >= 32 && b[i] < 127; i++) t += String.fromCharCode(b[i]);
    console.log(a, "f=" + b.readFloatLE(o), "d=" + b.readDoubleLE(o), "i=" + b.readInt32LE(o), "x=" + b.readUInt32LE(o).toString(16), t.length > 3 ? JSON.stringify(t) : "");
}
