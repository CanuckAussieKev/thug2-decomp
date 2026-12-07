// NOT ORIGINAL - the installer's file helpers: SHA-256 manifests of a folder, the copy that can be killed and resumed, free
// space. A source folder is only ever opened for reading here.

import * as crypto from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";

export interface FileInfo {
    size: number;
    mtimeMs: number;
    sha256: string;
}

// A folder's files (paths relative, "/"-separated) and its folders (empty ones too).
export interface Manifest {
    files: Record<string, FileInfo>;
    dirs: string[];
}

export function sha256File(file: string): string {
    const h = crypto.createHash("sha256");
    const fd = fs.openSync(file, "r");
    try {
        const block = Buffer.allocUnsafe(1 << 20);
        for (;;) {
            const n = fs.readSync(fd, block, 0, block.length, null);
            if (n === 0) break;
            h.update(block.subarray(0, n));
        }
    } finally {
        fs.closeSync(fd);
    }
    return h.digest("hex");
}

export const sha256Text = (text: string): string => crypto.createHash("sha256").update(text).digest("hex");

// Every file and folder under `root` (sorted by name, no links followed), relative with "/".
export function walkTree(root: string): { files: string[]; dirs: string[] } {
    const files: string[] = [];
    const dirs: string[] = [];
    const visit = (dir: string, rel: string): void => {
        const entries = fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1));
        for (const e of entries) {
            const r = rel ? `${rel}/${e.name}` : e.name;
            if (e.isDirectory()) {
                dirs.push(r);
                visit(path.join(dir, e.name), r);
            } else if (e.isFile()) {
                files.push(r);
            }
        }
    };
    visit(root, "");
    return { files, dirs };
}

export interface HashOptions {
    // An earlier manifest: a file whose size and time are the same keeps its hash (never for the source's final check).
    previous?: Manifest | undefined;
    onFile?: ((done: number, total: number, rel: string) => void) | undefined;
}

export function buildManifest(root: string, options: HashOptions = {}): Manifest {
    const { files, dirs } = walkTree(root);
    const out: Record<string, FileInfo> = {};
    let n = 0;
    for (const rel of files) {
        const full = path.join(root, ...rel.split("/"));
        const st = fs.statSync(full);
        const before = options.previous?.files[rel];
        out[rel] =
            before && before.size === st.size && before.mtimeMs === st.mtimeMs
                ? before
                : { size: st.size, mtimeMs: st.mtimeMs, sha256: sha256File(full) };
        options.onFile?.(++n, files.length, rel);
    }
    return { files: out, dirs };
}

export const totalBytes = (m: Manifest): number => Object.values(m.files).reduce((n, f) => n + f.size, 0);

// What differs: files added, removed or changed (by hash), folders added or removed.
export function diffManifests(before: Manifest, after: Manifest): string[] {
    const problems: string[] = [];
    for (const [rel, f] of Object.entries(before.files)) {
        const g = after.files[rel];
        if (!g) problems.push(`removed: ${rel}`);
        else if (g.sha256 !== f.sha256 || g.size !== f.size) problems.push(`changed: ${rel}`);
    }
    for (const rel of Object.keys(after.files)) if (!before.files[rel]) problems.push(`added: ${rel}`);
    const had = new Set(before.dirs);
    const has = new Set(after.dirs);
    for (const d of had) if (!has.has(d)) problems.push(`folder removed: ${d}`);
    for (const d of has) if (!had.has(d)) problems.push(`folder added: ${d}`);
    return problems;
}

export function readJson<T>(file: string): T | null {
    try {
        return JSON.parse(fs.readFileSync(file, "utf-8")) as T;
    } catch {
        return null;
    }
}

// Written beside the target and renamed: a killed run never leaves half a file under the real name.
export function writeJsonAtomic(file: string, value: unknown): void {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const tmp = `${file}.tmp`;
    fs.writeFileSync(tmp, `${JSON.stringify(value, null, 1)}\n`, "utf-8");
    fs.renameSync(tmp, file);
}

// One file copied to <target>.part, then renamed; the copy writable (a stock install's files may be read-only).
export function copyFileAtomic(from: string, to: string): void {
    fs.mkdirSync(path.dirname(to), { recursive: true });
    const part = `${to}.part`;
    fs.copyFileSync(from, part);
    fs.chmodSync(part, 0o666);
    fs.renameSync(part, to);
}

// Bytes in a folder (0 when it isn't there).
export function folderBytes(root: string): number {
    if (!fs.existsSync(root)) return 0;
    const { files } = walkTree(root);
    return files.reduce((n, rel) => n + fs.statSync(path.join(root, ...rel.split("/"))).size, 0);
}

// Free bytes on the volume holding `target` (the nearest existing parent when it isn't there yet).
export function freeBytes(target: string): number {
    let dir = path.resolve(target);
    while (!fs.existsSync(dir)) {
        const parent = path.dirname(dir);
        if (parent === dir) break;
        dir = parent;
    }
    const s = fs.statfsSync(dir);
    return s.bavail * s.bsize;
}

export function isInside(child: string, parent: string): boolean {
    const rel = path.relative(path.resolve(parent), path.resolve(child));
    return rel === "" || (!rel.startsWith("..") && !path.isAbsolute(rel));
}
