// Round T1AUDIT: the script names (checksums with a known text) each function of an address range uses.
// node tokens.ts <dump> <qbnames.tsv> <from> <to>
import fs from "node:fs";
const [dump, qbPath, from, to] = process.argv.slice(2);
const qb = new Map<number, string>();
for (const l of fs.readFileSync(qbPath, "utf8").split("\n")) { const c = l.split("\t"); if (c.length > 1) qb.set(parseInt(c[0], 16), c[1]); }
let fn = 0;
const byName = new Map<string, Set<string>>();
for (const line of fs.readFileSync(dump, "utf8").split(/\r?\n/)) {
    if (line.startsWith("F ")) fn = parseInt(line.split(" ")[1], 16);
    else if (fn >= parseInt(from, 16) && fn < parseInt(to, 16)) {
        const head = line.split(" |")[0];
        if (head.includes("[")) continue;
        for (const t of head.match(/0x[0-9a-f]{6,8}\b/g) ?? []) {
            const n = qb.get(parseInt(t, 16));
            if (n) (byName.get(n) ?? byName.set(n, new Set()).get(n)!).add(fn.toString(16).padStart(8, "0"));
        }
    }
}
for (const [n, fns] of [...byName].sort()) console.log(n + "\t" + [...fns].join(" "));
