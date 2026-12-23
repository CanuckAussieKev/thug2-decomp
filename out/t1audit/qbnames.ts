// Round T1AUDIT: checksum -> name for every word of a folder of decompiled scripts. node qbnames.ts <folder> <out.tsv>
import fs from "node:fs";
import path from "node:path";
const table = new Uint32Array(256);
for (let i = 0; i < 256; i++) { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1; table[i] = c >>> 0; }
function crc(s: string): number { let c = 0xffffffff; for (const ch of s.toLowerCase()) c = (table[(c ^ ch.charCodeAt(0)) & 0xff] ^ (c >>> 8)) >>> 0; return c >>> 0; }
const [dir, out] = process.argv.slice(2);
const seen = new Map<number, string>();
for (const f of fs.readdirSync(dir)) {
    if (!f.endsWith(".ns")) continue;
    for (const w of fs.readFileSync(path.join(dir, f), "utf8").match(/[A-Za-z_][A-Za-z0-9_]*/g) ?? []) { const c = crc(w); if (!seen.has(c)) seen.set(c, w); }
}
fs.writeFileSync(out, [...seen].map(([c, w]) => c.toString(16).padStart(8, "0") + "\t" + w).join("\n") + "\n");
