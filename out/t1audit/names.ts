// Round T1AUDIT: our name for each address comment in src (address -> name, file:line). node names.ts <src> <out.tsv>
import fs from "node:fs";
import path from "node:path";
const [src, out] = process.argv.slice(2);
const rows: string[] = [];
function walk(dir: string): void {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) walk(p);
        else if (/\.(cpp|h)$/.test(e.name)) {
            const lines = fs.readFileSync(p, "utf8").split(/\r?\n/);
            for (let i = 0; i < lines.length; i++) {
                const m = /^\s*\/\/ (0x[0-9A-Fa-f]{8})\b/.exec(lines[i]);
                if (!m) continue;
                let j = i + 1;
                while (j < lines.length && /^\s*(\/\/|$|\[\[|template)/.test(lines[j])) j++;
                const sig = (lines[j] ?? "").trim();
                const n = /([A-Za-z_~][\w:~]*)\s*\(/.exec(sig);
                rows.push([m[1].slice(2).toLowerCase(), n ? n[1] : sig.slice(0, 60), path.relative(src, p).replaceAll("\\", "/") + ":" + (i + 1)].join("\t"));
            }
        }
    }
}
walk(src);
fs.writeFileSync(out, rows.join("\n") + "\n");
