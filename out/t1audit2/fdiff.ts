// fdiff.ts - triage a THUG2 / THUG1 function pair: the script names and the constants only one side uses.
// node fdiff.ts <dump dir> <names.tsv> <phys.tsv> <file filter regex>   (dumps: t1.dump / t2.dump, lines "F addr n",
// "I addr asm |C:..|D:value"); prints one line per pair that differs. A first sieve only: equal sets prove nothing.
import { readFileSync } from "node:fs";

const [dir, namesPath, physPath, filter] = process.argv.slice(2);
const names = new Map<string, string>();
for (const line of readFileSync(namesPath, "utf8").split(/\r?\n/)) {
  const [hex, name] = line.split("\t");
  if (hex && name) names.set(hex.toLowerCase().replace(/^0x/, "").padStart(8, "0"), name);
}
type Facts = { names: Set<string>; constants: Set<string>; size: number };
function load(path: string): Map<string, Facts> {
  const out = new Map<string, Facts>();
  let current: Facts | undefined;
  for (const line of readFileSync(path, "utf8").split(/\r?\n/)) {
    if (line.startsWith("F ")) {
      current = { names: new Set(), constants: new Set(), size: 0 };
      out.set(line.split(" ")[1].toLowerCase(), current);
    } else if (current && line.startsWith("I ")) {
      current.size++;
      for (const m of line.matchAll(/0x([0-9a-f]{7,8})\b/g)) {
        const name = names.get(m[1].padStart(8, "0"));
        if (name) current.names.add(name);
      }
      const d = /\|[DV]:([^\s\/]+)/.exec(line);
      if (d) current.constants.add(String(Number(Number(d[1]).toPrecision(6))));
    }
  }
  return out;
}
const t1 = load(`${dir}/t1.dump`);
const t2 = load(`${dir}/t2.dump`);
const only = (a: Set<string>, b: Set<string>) => [...a].filter((x) => !b.has(x)).sort();
for (const line of readFileSync(physPath, "utf8").split(/\r?\n/)) {
  const [a2, file, lineNo, a1] = line.split("\t");
  if (!a1 || !new RegExp(filter ?? ".").test(file)) continue;
  const f2 = t2.get(a2.toLowerCase());
  const f1 = t1.get(a1.toLowerCase());
  if (!f2 || !f1) {
    console.log(`${file}:${lineNo}\t${a2}\t${a1}\t${a1 === "UNMATCHED" ? "UNMATCHED" : "missing in a dump"}`);
    continue;
  }
  const n1 = only(f1.names, f2.names), n2 = only(f2.names, f1.names);
  const c1 = only(f1.constants, f2.constants), c2 = only(f2.constants, f1.constants);
  const flag = n1.length + n2.length + c1.length + c2.length === 0 ? "same-sets" : "DIFF";
  console.log(`${file}:${lineNo}\t${a2}\t${a1}\t${flag}\tsize ${f2.size}/${f1.size}\tT1 only: ${n1.join(",")} ${c1.join(",")}\tT2 only: ${n2.join(",")} ${c2.join(",")}`);
}
