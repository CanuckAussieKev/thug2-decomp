// NOT ORIGINAL - the install's state: <dest>\thug2-decomp-install\state.json says which steps finished and with which
// inputs (their key), so a killed run resumes and a changed choice re-runs only what reads it. One lock file keeps two
// runs out of the same folder.

import * as fs from "node:fs";
import * as path from "node:path";
import { readJson, writeJsonAtomic } from "./files.ts";

export const STATE_FOLDER = "thug2-decomp-install";

export interface StepRecord {
    key: string;
    finishedAt: string;
    seconds: number;
}

export interface State {
    version: 1;
    source: string;
    choices?: unknown; // what the run was asked for (for status and the uninstaller)
    steps: Record<string, StepRecord>;
}

export const stateDir = (dest: string): string => path.join(dest, STATE_FOLDER);
const stateFile = (dest: string): string => path.join(stateDir(dest), "state.json");

export function loadState(dest: string, source: string): State {
    const s = readJson<State>(stateFile(dest));
    if (s && s.version === 1) return s;
    return { version: 1, source, steps: {} };
}

export function saveState(dest: string, state: State): void {
    writeJsonAtomic(stateFile(dest), state);
}

export const hasState = (dest: string): boolean => fs.existsSync(stateFile(dest));

const alive = (pid: number): boolean => {
    try {
        process.kill(pid, 0);
        return true;
    } catch (e) {
        return (e as NodeJS.ErrnoException).code === "EPERM";
    }
};

// Takes the folder's lock (a stale one - its process gone - is replaced); the returned function lets it go.
export function lock(dest: string): () => void {
    const file = path.join(stateDir(dest), "install.lock");
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const held = readJson<{ pid: number }>(file);
    if (held && held.pid !== process.pid && alive(held.pid)) {
        throw new Error(`${dest}: another install run (pid ${held.pid}) is working in this folder`);
    }
    fs.writeFileSync(file, JSON.stringify({ pid: process.pid }), "utf-8");
    return () => fs.rmSync(file, { force: true });
}
