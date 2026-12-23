// Round T4AUDIT: pairs THPS4.exe's functions with the reference build's by the script names each reads (THPS4: text
// references from Strs.java + checksum immediates; THUG2: checksum immediates), rarest names weighing most.
// node pair4.ts <t4.dump> <strs4.tsv> <t2.dump> <qbnames.tsv> <names.tsv> <out.tsv>
import fs from "node:fs";
const [d4, s4, d2, qbPath, namesPath, out] = process.argv.slice(2);
const qb = new Map<number, string>();
const known = new Set<string>();
for (const l of fs.readFileSync(qbPath, "utf8").split("\n")) { const c = l.split("\t"); if (c.length > 1) { qb.set(parseInt(c[0], 16), c[1].toLowerCase()); known.add(c[1].toLowerCase()); } }
function tokens(dump: string): Map<number, Set<string>> {
    const m = new Map<number, Set<string>>();
    let fn = 0;
    for (const line of fs.readFileSync(dump, "utf8").split(/\r?\n/)) {
        if (line.startsWith("F ")) { fn = parseInt(line.split(" ")[1], 16); continue; }
        const head = line.split(" |")[0];
        if (head.includes("[")) continue;
        for (const t of head.match(/0x[0-9a-f]{6,8}\b/g) ?? []) {
            const n = qb.get(parseInt(t, 16));
            if (n) (m.get(fn) ?? m.set(fn, new Set()).get(fn)!).add(n);
        }
    }
    return m;
}
const n4 = tokens(d4), n2 = tokens(d2);
for (const l of fs.readFileSync(s4, "utf8").split(/\r?\n/)) {
    const c = l.split("\t");
    if (c.length < 3) continue;
    const s = c[2].toLowerCase();
    if (!/^[a-z_][a-z0-9_]*$/.test(s) || !known.has(s)) continue;
    const fn = parseInt(c[0], 16);
    (n4.get(fn) ?? n4.set(fn, new Set()).get(fn)!).add(s);
}
const names = new Map<number, string>();
for (const l of fs.readFileSync(namesPath, "utf8").split("\n")) { const c = l.split("\t"); if (c.length > 2) names.set(parseInt(c[0], 16), c[1] + "\t" + c[2]); }
const df = new Map<string, number>();
for (const m of [n4, n2]) for (const s of m.values()) for (const n of s) df.set(n, (df.get(n) ?? 0) + 1);
const w = (n: string): number => 1 / (df.get(n) ?? 1);
const hex = (a: number): string => a.toString(16).padStart(8, "0");
const rows: string[] = ["t2\tours\tfile\tt4\tscore\tshared\tonly_t2\tonly_t4"];
for (const [a2, s2] of [...n2].sort((x, y) => x[0] - y[0])) {
    let best = 0, bestScore = 0;
    for (const [a4, s4_] of n4) {
        let inter = 0, uni = 0;
        for (const n of s2) { if (s4_.has(n)) inter += w(n); uni += w(n); }
        for (const n of s4_) if (!s2.has(n)) uni += w(n);
        const sc = inter / uni;
        if (sc > bestScore) { bestScore = sc; best = a4; }
    }
    const b = n4.get(best) ?? new Set<string>();
    rows.push([hex(a2), names.get(a2) ?? "?\t?", best ? hex(best) : "-", bestScore.toFixed(2), [...s2].filter((n) => b.has(n)).join(" "), [...s2].filter((n) => !b.has(n)).join(" "), [...b].filter((n) => !s2.has(n)).join(" ")].join("\t"));
}
fs.writeFileSync(out, rows.join("\n") + "\n");
fs.writeFileSync(out.replace(/\.tsv$/, "_t4names.tsv"), [...n4].sort((x, y) => x[0] - y[0]).map(([a, s]) => hex(a) + "\t" + [...s].join(" ")).join("\n") + "\n");
console.log(n2.size, n4.size);
