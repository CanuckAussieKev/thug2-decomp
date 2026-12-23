// Round T4AUDIT (from out/t1audit/match.ts): pairs THPS4.exe's functions with the reference build's from two Dump.java outputs and says how alike
// each pair's code is. node match.ts <t1.dump> <t2.dump> <out folder>
import fs from "node:fs";

type Ins = { a: number; text: string; calls: number[]; refs: Map<number, boolean>; val: string | null };
type Fn = { entry: number; size: number; ins: Ins[]; loose: string[]; strict: string[]; tokens: string[]; callSeq: number[] };

function load(path: string): Map<number, Fn> {
    const out = new Map<number, Fn>();
    let cur: Fn | null = null;
    for (const line of fs.readFileSync(path, "utf8").split(/\r?\n/)) {
        if (line.startsWith("F ")) {
            const p = line.split(" ");
            cur = { entry: parseInt(p[1], 16), size: Number(p[2]), ins: [], loose: [], strict: [], tokens: [], callSeq: [] };
            out.set(cur.entry, cur);
        } else if (line.startsWith("I ") && cur) {
            const parts = line.split(" |");
            const head = parts[0];
            const sp = head.indexOf(" ", 2);
            const ins: Ins = { a: parseInt(head.slice(2, sp), 16), text: head.slice(sp + 1), calls: [], refs: new Map(), val: null };
            for (const x of parts.slice(1)) {
                if (x.startsWith("C:")) ins.calls.push(parseInt(x.slice(2), 16));
                else if (x.startsWith("R:")) ins.refs.set(parseInt(x.slice(2, 10), 16), x.endsWith("w"));
                else if (x.startsWith("V:")) ins.val = "f" + x.slice(2).split("/")[0];
                else if (x.startsWith("D:")) ins.val = "d" + x.slice(2);
            }
            cur.ins.push(ins);
        }
    }
    for (const f of out.values()) normalise(f, out);
    return out;
}

function normalise(f: Fn, all: Map<number, Fn>): void {
    for (const ins of f.ins) {
        const mn = ins.text.split(" ")[0];
        if (mn === "CALL" && ins.calls.length === 1 && all.has(ins.calls[0]) && /^CALL 0x/.test(ins.text)) {
            f.callSeq.push(ins.calls[0]);
            f.loose.push("CALL @");
            f.strict.push("CALL @");
            continue;
        }
        if (/^J[A-Z]+ 0x/.test(ins.text)) {
            f.loose.push(mn + " J");
            f.strict.push(mn + " J");
            continue;
        }
        let depth = 0;
        const conv = (loose: boolean): string =>
            ins.text.replace(/\[|\]|-?0x[0-9a-f]+/g, (t) => {
                if (t === "[") { depth++; return t; }
                if (t === "]") { depth--; return t; }
                const neg = t.startsWith("-");
                const v = parseInt(neg ? t.slice(1) : t, 16);
                if (!neg && ins.refs.has(v)) {
                    if (ins.val !== null) return "<" + ins.val + ">";
                    return ins.refs.get(v) ? "Gw" : "Gr";
                }
                if (depth > 0) return "OFF";
                if (v >= 0x10000) { if (loose) f.tokens.push(t); return t; }
                return loose ? "IMM" : t;
            });
        f.loose.push(conv(true));
        depth = 0;
        f.strict.push(conv(false));
    }
}

const [p1, p2, outDir] = process.argv.slice(2);
const t1 = load(p1);
const t2 = load(p2);
console.log("functions", t1.size, t2.size);

const pair21 = new Map<number, number>();
const pair12 = new Map<number, number>();
const how = new Map<number, string>();
function accept(a1: number, a2: number, method: string): boolean {
    if (pair12.has(a1) || pair21.has(a2)) return false;
    pair12.set(a1, a2);
    pair21.set(a2, a1);
    how.set(a2, method);
    return true;
}
// Seeds read by hand in earlier rounds.
const seeds: [number, number][] = [];
{
    const c1 = new Map<string, number>(), c2 = new Map<string, number>();
    const rows = fs.readFileSync(process.argv[5], "utf8").split("\n").slice(1).map((l) => l.split("\t")).filter((c) => c.length > 5 && Number(c[5]) >= 0.78 && c[6].split(" ").length >= 2);
    for (const c of rows) { c1.set(c[4], (c1.get(c[4]) ?? 0) + 1); c2.set(c[0], (c2.get(c[0]) ?? 0) + 1); }
    for (const c of rows) if (c1.get(c[4]) === 1) seeds.push([parseInt(c[4], 16), parseInt(c[0], 16)]);
}
for (const [a1, a2] of seeds) {
    if (t1.has(a1) && t2.has(a2)) accept(a1, a2, "seed");
}

function uniqueBy(key: (f: Fn) => string | null, method: string): number {
    const m1 = new Map<string, number[]>();
    const m2 = new Map<string, number[]>();
    for (const f of t1.values()) { const k = key(f); if (k !== null && !pair12.has(f.entry)) (m1.get(k) ?? m1.set(k, []).get(k)!).push(f.entry); }
    for (const f of t2.values()) { const k = key(f); if (k !== null && !pair21.has(f.entry)) (m2.get(k) ?? m2.set(k, []).get(k)!).push(f.entry); }
    let n = 0;
    for (const [k, l1] of m1) {
        const l2 = m2.get(k);
        if (l1.length === 1 && l2 && l2.length === 1 && accept(l1[0], l2[0], method)) n++;
    }
    return n;
}
console.log("strict hash", uniqueBy((f) => (f.ins.length >= 6 ? f.strict.join("\n") : null), "strict"));
console.log("loose hash", uniqueBy((f) => (f.ins.length >= 8 ? f.loose.join("\n") : null), "loose"));
console.log("tokens", uniqueBy((f) => { const s = [...new Set(f.tokens)].sort(); return s.length >= 2 ? s.join(",") : null; }, "tokens"));
console.log("token seq", uniqueBy((f) => (f.tokens.length >= 1 ? f.tokens.join(",") + "#" + Math.round(Math.log2(f.ins.length)) : null), "tokenseq"));

function lcsAlign<T>(a: T[], b: T[], eq: (x: T, y: T) => boolean): [number, number][] {
    const n = a.length, m = b.length;
    const d: Uint16Array[] = [];
    for (let i = 0; i <= n; i++) d.push(new Uint16Array(m + 1));
    for (let i = n - 1; i >= 0; i--) for (let j = m - 1; j >= 0; j--) d[i][j] = eq(a[i], b[j]) ? d[i + 1][j + 1] + 1 : Math.max(d[i + 1][j], d[i][j + 1]);
    const out: [number, number][] = [];
    let i = 0, j = 0;
    while (i < n && j < m) {
        if (eq(a[i], b[j])) { out.push([i, j]); i++; j++; }
        else if (d[i + 1][j] >= d[i][j + 1]) i++;
        else j++;
    }
    return out;
}

function callRounds(tag: string): void {
for (let round = 0; round < 40; round++) {
    const votes = new Map<string, number>();
    for (const [a1, a2] of pair12) {
        const s1 = t1.get(a1)!.callSeq, s2 = t2.get(a2)!.callSeq;
        if (s1.length === 0 || s2.length === 0 || s1.length > 3000 || s2.length > 3000) continue;
        const k1 = s1.map((x) => (pair12.has(x) ? pair12.get(x)! : -1));
        const k2 = s2.map((x) => (pair21.has(x) ? x : -1));
        const al = lcsAlign(k1, k2, (x, y) => x === y);
        // unmatched callees between two aligned anchors, the same count on both sides
        let pi = -1, pj = -1;
        const gaps: [number, number, number, number][] = [];
        for (const [i, j] of [...al.filter(([i]) => k1[i] !== -1), [s1.length, s2.length] as [number, number]]) {
            gaps.push([pi + 1, i, pj + 1, j]);
            pi = i; pj = j;
        }
        for (const [i0, i1, j0, j1] of gaps) {
            const u1 = [], u2 = [];
            for (let i = i0; i < i1; i++) if (k1[i] === -1) u1.push(s1[i]);
            for (let j = j0; j < j1; j++) if (k2[j] === -1) u2.push(s2[j]);
            if (u1.length !== u2.length || i1 - i0 !== j1 - j0) continue;
            for (let k = 0; k < u1.length; k++) { const key = u1[k] + ":" + u2[k]; votes.set(key, (votes.get(key) ?? 0) + 1); }
        }
    }
    const best1 = new Map<number, [number, number]>(), best2 = new Map<number, [number, number]>();
    for (const [key, n] of votes) {
        const [a1, a2] = key.split(":").map(Number);
        if (!best1.has(a1) || best1.get(a1)![1] < n) best1.set(a1, [a2, n]);
        if (!best2.has(a2) || best2.get(a2)![1] < n) best2.set(a2, [a1, n]);
    }
    let n = 0;
    for (const [a1, [a2]] of best1) {
        if (best2.get(a2)![0] !== a1) continue;
        const f1 = t1.get(a1)!, f2 = t2.get(a2)!;
        const r = f1.ins.length / f2.ins.length;
        if (r < 0.4 || r > 2.5) continue;
        if (accept(a1, a2, "calls" + tag + round)) n++;
    }
    console.log("round", tag, round, "+", n, "total", pair12.size);
    if (n === 0) break;
}
}
callRounds("a");

// What a function computes, in a form the two compilers' different code keeps: arithmetic counts, constants, names.
const SQRT1 = 0;
function features(f: Fn, first: boolean): Map<string, number> {
    const m = new Map<string, number>();
    const add = (k: string): void => void m.set(k, (m.get(k) ?? 0) + 1);
    for (const ins of f.ins) {
        const mn = ins.text.split(" ")[0];
        if (/^F(I?MUL|MULP)$/.test(mn)) add("mul");
        else if (/^F(I?ADD|ADDP)$/.test(mn)) add("add");
        else if (/^F(I?SUBR?|SUBR?P)$/.test(mn)) add("sub");
        else if (/^F(I?DIVR?|DIVR?P)$/.test(mn)) add("div");
        else if (mn === "FSQRT" || (first && mn === "CALL" && ins.calls[0] === SQRT1)) add("sqrt");
        else if (/^F(CHS|ABS|SIN|COS|PATAN|PTAN)$/.test(mn)) add(mn);
        else if (/^F(U?COMP?P?|TST|U?COMIP?)$/.test(mn)) add("cmp");
        else if (mn === "FILD") add("ild");
        if (ins.val !== null) {
            const v = Number(ins.val.slice(1));
            if (v !== 0 && v !== 1) add("k" + Math.fround(v));
        }
    }
    for (const t of f.tokens) add("t" + t);
    return m;
}
function featureDiff(a: Map<string, number>, b: Map<string, number>): string[] {
    const out: string[] = [];
    for (const k of new Set([...a.keys(), ...b.keys()])) {
        const x = a.get(k) ?? 0, y = b.get(k) ?? 0;
        if (x !== y) out.push(k + ":" + y + ">" + x);
    }
    return out.sort();
}
function featureSim(a: Map<string, number>, b: Map<string, number>): number {
    let inter = 0, uni = 0;
    for (const k of new Set([...a.keys(), ...b.keys()])) {
        const x = a.get(k) ?? 0, y = b.get(k) ?? 0;
        inter += Math.min(x, y); uni += Math.max(x, y);
    }
    return uni === 0 ? 0 : inter / uni;
}
const feat1 = new Map<number, Map<string, number>>(), feat2 = new Map<number, Map<string, number>>();
for (const f of t1.values()) feat1.set(f.entry, features(f, true));
for (const f of t2.values()) feat2.set(f.entry, features(f, false));

// Functions keep their link order where a source file is unchanged: between two pairs next to each other in both
// programs, the unpaired ones in between pair up in order when they look alike.
for (let big = 0; big < 4; big++) {
    const before = pair12.size;
    const o1 = [...t1.keys()].sort((a, b) => a - b), o2 = [...t2.keys()].sort((a, b) => a - b);
    const idx1 = new Map(o1.map((a, i) => [a, i]));
    for (let pass = 0; pass < 6; pass++) {
        let n = 0;
        let prev: [number, number] | null = null;
        for (let j = 0; j < o2.length; j++) {
            const a1 = pair21.get(o2[j]);
            if (a1 === undefined) continue;
            const i = idx1.get(a1)!;
            if (prev && i > prev[0] && i - prev[0] <= 40 && j - prev[1] <= 40 && (i - prev[0] > 1 && j - prev[1] > 1)) {
                const g1 = o1.slice(prev[0] + 1, i).filter((a) => !pair12.has(a)), g2 = o2.slice(prev[1] + 1, j).filter((a) => !pair21.has(a));
                const score = (x: number, y: number): number => {
                    const f1 = t1.get(x)!, f2 = t2.get(y)!;
                    const r = Math.min(f1.ins.length, f2.ins.length) / Math.max(f1.ins.length, f2.ins.length);
                    const fs_ = featureSim(feat1.get(x)!, feat2.get(y)!);
                    const cs = Math.min(f1.callSeq.length, f2.callSeq.length) / Math.max(1, f1.callSeq.length, f2.callSeq.length);
                    return 0.4 * r + 0.4 * fs_ + 0.2 * cs;
                };
                if (g1.length > 0 && g2.length > 0) {
                    const d: number[][] = [];
                    for (let a = 0; a <= g1.length; a++) d.push(new Array(g2.length + 1).fill(0));
                    for (let a = g1.length - 1; a >= 0; a--) for (let b = g2.length - 1; b >= 0; b--) {
                        const sc = score(g1[a], g2[b]);
                        d[a][b] = Math.max(d[a + 1][b], d[a][b + 1], sc >= 0.55 ? d[a + 1][b + 1] + sc : 0);
                    }
                    let a = 0, b = 0;
                    while (a < g1.length && b < g2.length) {
                        const sc = score(g1[a], g2[b]);
                        if (sc >= 0.55 && d[a][b] === d[a + 1][b + 1] + sc) { if (accept(g1[a], g2[b], "order" + pass)) n++; a++; b++; }
                        else if (d[a + 1][b] >= d[a][b + 1]) a++;
                        else b++;
                    }
                }
            }
            prev = [i, j];
        }
        console.log("order pass", pass, "+", n, "total", pair12.size);
        if (n === 0) break;
    }
    callRounds("b" + big);
    if (pair12.size === before) break;
}

function similarity(a: string[], b: string[]): number {
    if (a.length * b.length > 30_000_000) return -1;
    return (2 * lcsAlign(a, b, (x, y) => x === y).length) / (a.length + b.length);
}
const rows: string[] = ["t2\tt1\tmethod\tn2\tn1\tverdict\tsimilarity\tcalls\tfeatures"];
for (const [a2, a1] of [...pair21].sort((x, y) => x[0] - y[0])) {
    const f1 = t1.get(a1)!, f2 = t2.get(a2)!;
    const callsSame = (): boolean => f1.callSeq.length === f2.callSeq.length && f1.callSeq.every((c, i) => pair12.get(c) === f2.callSeq[i]);
    let verdict = "DIFF";
    if (f1.strict.join("\n") === f2.strict.join("\n")) verdict = callsSame() ? "SAME" : "SAME-code-calls-differ";
    else if (f1.loose.join("\n") === f2.loose.join("\n")) verdict = callsSame() ? "LOOSE" : "LOOSE-calls-differ";
    const sim = verdict.startsWith("SAME") || verdict.startsWith("LOOSE") ? 1 : similarity(f1.loose, f2.loose);
    rows.push([a2.toString(16).padStart(8, "0"), a1.toString(16).padStart(8, "0"), how.get(a2), f2.ins.length, f1.ins.length, verdict, sim.toFixed(3),
        callsSame() ? "calls=" : "calls:" + f2.callSeq.length + ">" + f1.callSeq.length, featureDiff(feat1.get(a1)!, feat2.get(a2)!).join(" ") || "feat="].join("\t"));
}
fs.writeFileSync(outDir + "/pairs.tsv", rows.join("\n") + "\n");
console.log("pairs", pair12.size);
