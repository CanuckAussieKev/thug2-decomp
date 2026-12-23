// Round T4AUDIT: checksum -> name from the name tables of a folder tree of .qb files (token 0x2B: checksum, text, 0),
// each entry kept only when the text's checksum is the entry's. node qbnames.ts <out.tsv> <folder>...
import fs from "node:fs";
import path from "node:path";
const table = new Uint32Array(256);
for (let i = 0; i < 256; i++) { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xedb88320 : c >>> 1; table[i] = c >>> 0; }
function crc(s: string): number { let c = 0xffffffff; for (const ch of s.toLowerCase()) c = (table[(c ^ (ch === "/" ? 92 : ch.charCodeAt(0))) & 0xff] ^ (c >>> 8)) >>> 0; return c >>> 0; }
const [out, ...dirs] = process.argv.slice(2);
const seen = new Map<number, string>();
function walk(dir: string): void {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) walk(p);
        else if (/\.qb$/i.test(e.name)) {
            const b = fs.readFileSync(p);
            for (let i = 0; i + 6 < b.length; i++) {
                if (b[i] !== 0x2b) continue;
                const c = b.readUInt32LE(i + 1);
                let j = i + 5;
                while (j < b.length && b[j] >= 0x20 && b[j] < 0x7f && j - i < 200) j++;
                if (j === i + 5 || b[j] !== 0) continue;
                const s = b.toString("latin1", i + 5, j);
                if (crc(s) === c && !seen.has(c)) seen.set(c, s);
            }
        }
    }
}
for (const d of dirs) walk(d);
fs.writeFileSync(out, [...seen].map(([c, w]) => c.toString(16).padStart(8, "0") + "\t" + w).join("\n") + "\n");
console.log(seen.size);
