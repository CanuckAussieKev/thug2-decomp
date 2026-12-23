// Round T1AUDIT: for each paired function, the calls / script names / constants each side has that the other doesn't,
// in order (what survives the two compilers' different code). node skel.ts <t1.dump> <t2.dump> <pairs.tsv> <names.tsv>
// <qbnames.tsv> <t2 address>...   (no addresses: every pair, one summary line each)
import fs from "node:fs";
type Ins = { text: string; calls: number[]; refs: Set<number>; val: string | null };
function load(path: string): Map<number, Ins[]> {
    const out = new Map<number, Ins[]>();
    let cur: Ins[] = [];
    for (const line of fs.readFileSync(path, "utf8").split(/\r?\n/)) {
        if (line.startsWith("F ")) { cur = []; out.set(parseInt(line.split(" ")[1], 16), cur); }
        else if (line.startsWith("I ")) {
            const parts = line.split(" |");
            const ins: Ins = { text: parts[0].slice(parts[0].indexOf(" ", 2) + 1), calls: [], refs: new Set(), val: null };
            for (const x of parts.slice(1)) {
                if (x.startsWith("C:")) ins.calls.push(parseInt(x.slice(2), 16));
                else if (x.startsWith("R:")) ins.refs.add(parseInt(x.slice(2, 10), 16));
                else if (x.startsWith("V:")) ins.val = x.slice(2).split("/")[0];
                else if (x.startsWith("D:")) ins.val = x.slice(2);
            }
            cur.push(ins);
        }
    }
    return out;
}
const [p1, p2, pairsPath, namesPath, qbPath, ...want] = process.argv.slice(2);
const t1 = load(p1), t2 = load(p2);
const pair12 = new Map<number, number>(), pair21 = new Map<number, number>();
for (const l of fs.readFileSync(pairsPath, "utf8").split("\n").slice(1)) { const c = l.split("\t"); if (c.length > 1) { pair21.set(parseInt(c[0], 16), parseInt(c[1], 16)); pair12.set(parseInt(c[1], 16), parseInt(c[0], 16)); } }
const names = new Map<number, string>();
for (const l of fs.readFileSync(namesPath, "utf8").split("\n")) { const c = l.split("\t"); if (c.length > 1 && (!names.has(parseInt(c[0], 16)) || c[1].includes("::"))) names.set(parseInt(c[0], 16), c[1]); }
const qb = new Map<number, string>();
for (const l of fs.readFileSync(qbPath, "utf8").split("\n")) { const c = l.split("\t"); if (c.length > 1) qb.set(parseInt(c[0], 16), c[1]); }
const hex = (a: number): string => a.toString(16).padStart(8, "0");
const SQRT1 = 0x005f8400;
// Calls that one compiler inlined and the other didn't, or that carry no behaviour (the C runtime's float-to-int).
const QUIET2 = new Set([0x005bfa8c, 0x006236fc, 0x00402320, 0x00402340, 0x00402440, 0x00402470, 0x004024a0, 0x004024d0, 0x00404090]);
const QUIET1 = new Set([0x00583fb5, 0x005f8ea0]);
for (const q of [...QUIET2]) if (pair21.has(q)) QUIET1.add(pair21.get(q)!);
const ROOT2 = new Set([0x004023f0, 0x004023c0]); // make_unit, len_of: a square root either way
function skeleton(ins: Ins[], first: boolean): string[] {
    const out: string[] = [];
    for (const i of ins) {
        const mn = i.text.split(" ")[0];
        if (mn === "CALL" && i.calls.length === 1) {
            const c = i.calls[0];
            if (first) {
                if (c === SQRT1) out.push("sqrt");
                else if (QUIET1.has(c)) continue;
                else if (pair12.has(c) && ROOT2.has(pair12.get(c)!)) out.push("sqrt");
                else out.push(pair12.has(c) ? "call " + (names.get(pair12.get(c)!) ?? hex(pair12.get(c)!)) : "call T1:" + hex(c));
            } else if (ROOT2.has(c)) out.push("sqrt");
            else if (!QUIET2.has(c)) out.push(pair21.has(c) ? "call " + (names.get(c) ?? hex(c)) : "call T2:" + (names.get(c) ?? "") + hex(c));
            continue;
        }
        if (mn === "CALL") { out.push("call indirect"); continue; }
        if (mn === "FSQRT") { out.push("sqrt"); continue; }
        if (/^F(SIN|COS|PATAN|PTAN|ABS)$/.test(mn)) { out.push(mn); continue; }
        if (i.val !== null) { const v = Math.fround(Number(i.val)); if (v !== 0 && v !== 1) out.push("k " + v); continue; }
        let depth = 0;
        for (const t of i.text.match(/\[|\]|0x[0-9a-f]+/g) ?? []) {
            if (t === "[") depth++; else if (t === "]") depth--;
            else if (depth === 0) {
                const v = parseInt(t, 16);
                if (i.refs.has(v) || v < 0x10000 || /^J|^CALL/.test(mn)) continue;
                if (qb.has(v)) out.push("name " + qb.get(v));
                else {
                    const f = new Float32Array(new Uint32Array([v]).buffer)[0];
                    if (Number.isFinite(f) && Math.abs(f) > 1e-6 && Math.abs(f) < 1e7) { if (f !== 1) out.push("k " + f); }
                    else out.push("imm " + t);
                }
            }
        }
    }
    return out;
}
function lcs(a: string[], b: string[]): [number, number][] {
    const n = a.length, m = b.length, d: Uint16Array[] = [];
    for (let i = 0; i <= n; i++) d.push(new Uint16Array(m + 1));
    for (let i = n - 1; i >= 0; i--) for (let j = m - 1; j >= 0; j--) d[i][j] = a[i] === b[j] ? d[i + 1][j + 1] + 1 : Math.max(d[i + 1][j], d[i][j + 1]);
    const out: [number, number][] = [];
    let i = 0, j = 0;
    while (i < n && j < m) { if (a[i] === b[j]) { out.push([i, j]); i++; j++; } else if (d[i + 1][j] >= d[i][j + 1]) i++; else j++; }
    return out;
}
// The physics value readers: THUG1 reads many through the skater's structure first where the reference build reads the
// global straight away (no name is in both in either game's physics.qb): one word for both.
const FETCH = new Set(["call tuning_float_lookup", "call fetch_float", "call read_tuning_float", "call fetch_int_value", "call read_tuning_int", "call physics_integer"]);
function ops(ins: Ins[]): Record<string, number> {
    const m: Record<string, number> = { mul: 0, add: 0, sub: 0, div: 0, fcmp: 0, jcc: 0, chs: 0 };
    for (const i of ins) {
        const mn = i.text.split(" ")[0];
        if (/^F(I?MUL|MULP)$/.test(mn)) m.mul++;
        else if (/^F(I?ADD|ADDP)$/.test(mn)) m.add++;
        else if (/^F(I?SUBR?|SUBR?P)$/.test(mn)) m.sub++;
        else if (/^F(I?DIVR?|DIVR?P)$/.test(mn)) m.div++;
        else if (/^F(U?COMP?P?|TST|U?COMIP?)$/.test(mn)) m.fcmp++;
        else if (mn === "FCHS") m.chs++;
        else if (/^J[A-LN-Z][A-Z]*$/.test(mn)) m.jcc++;
    }
    return m;
}
const list = want.length > 0 ? want.map((x) => parseInt(x, 16)) : [...pair21.keys()].sort((a, b) => a - b);
for (const a2 of list) {
    const a1 = pair21.get(a2);
    if (a1 === undefined) { console.log(hex(a2), "UNPAIRED"); continue; }
    const s1 = skeleton(t1.get(a1)!, true).map((x) => (FETCH.has(x) ? "call fetch" : x)), s2 = skeleton(t2.get(a2)!, false).map((x) => (FETCH.has(x) ? "call fetch" : x));
    const al = [...lcs(s1, s2), [s1.length, s2.length] as [number, number]];
    let pi = 0, pj = 0;
    const hunks: string[] = [];
    let only1 = 0, only2 = 0;
    for (const [i, j] of al) {
        if (i > pi || j > pj) {
            const x = s1.slice(pi, i), y = s2.slice(pj, j);
            // what merely moved within the hunk is the compilers' order, not a difference
            for (let k = x.length - 1; k >= 0; k--) { const q = y.indexOf(x[k]); if (q >= 0) { x.splice(k, 1); y.splice(q, 1); } }
            if (x.length > 0 || y.length > 0) {
                only1 += x.length; only2 += y.length;
                hunks.push(`  after [${pi > 0 ? s1[pi - 1] : "start"}] (#${pj}/${s2.length}):  THUG1 {${x.join("; ")}}  THUG2 {${y.join("; ")}}`);
            }
        }
        pi = i + 1; pj = j + 1;
    }
    const o1 = ops(t1.get(a1)!), o2 = ops(t2.get(a2)!);
    const od = Object.keys(o1).filter((k) => o1[k] !== o2[k]).map((k) => `${k} ${o1[k]}/${o2[k]}`).join(", ");
    console.log(`${hex(a2)} <- ${hex(a1)} ${names.get(a2) ?? ""}  skeleton ${s2.length}/${s1.length}  only THUG1 ${only1}, only THUG2 ${only2}  ops(T1/T2): ${od || "same"}  size ${t1.get(a1)!.length}/${t2.get(a2)!.length}`);
    if (want.length > 0) for (const h of hunks) console.log(h);
}
