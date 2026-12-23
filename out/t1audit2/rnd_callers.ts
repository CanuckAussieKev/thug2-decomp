// rnd_callers.ts - which functions draw from the random streams in each exe, paired (pairs.tsv), to see draws only one
// game makes. node rnd_callers.ts <dump dir> <pairs.tsv>
import { readFileSync } from "node:fs";
const [dir, pairsPath] = process.argv.slice(2);
const T1 = { "00403440": "rnd", "00403490": "side", "004034e0": "spread", "00403400": "seed" } as Record<string, string>;
const T2 = { "00403de0": "rnd", "00403e30": "side", "00403e80": "spread", "00403da0": "seed" } as Record<string, string>;
function callers(path: string, targets: Record<string, string>): Map<string, Map<string, number>> {
  const out = new Map<string, Map<string, number>>();
  let f = "";
  for (const line of readFileSync(path, "utf8").split(/\r?\n/)) {
    if (line.startsWith("F ")) f = line.split(" ")[1].toLowerCase();
    const m = /\|[CJ]:([0-9a-f]{8})/.exec(line);
    if (m && targets[m[1]] && line.startsWith("I ")) {
      const per = out.get(f) ?? new Map<string, number>();
      per.set(targets[m[1]], (per.get(targets[m[1]]) ?? 0) + 1);
      out.set(f, per);
    }
  }
  return out;
}
const c1 = callers(`${dir}/t1.dump`, T1);
const c2 = callers(`${dir}/t2.dump`, T2);
const to1 = new Map<string, string>();
for (const line of readFileSync(pairsPath, "utf8").split(/\r?\n/).slice(1)) {
  const [t2, t1] = line.split("\t");
  if (t1) to1.set(t2.toLowerCase(), t1.toLowerCase());
}
const show = (m?: Map<string, number>) => (m ? [...m].map(([k, v]) => `${k}x${v}`).sort().join(" ") : "-");
const seen = new Set<string>();
for (const [f2, kinds] of [...c2].sort()) {
  const f1 = to1.get(f2);
  if (f1) seen.add(f1);
  const a = show(kinds), b = f1 ? show(c1.get(f1)) : "(unpaired)";
  console.log(`${a === b ? "same" : "DIFF"}\tT2 ${f2}\t${a}\tT1 ${f1 ?? "?"}\t${b}`);
}
for (const [f1, kinds] of [...c1].sort()) if (!seen.has(f1)) console.log(`T1ONLY\tT1 ${f1}\t${show(kinds)}`);
