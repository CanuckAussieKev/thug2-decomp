// NOT ORIGINAL - the install engine: runs the plan's steps in order, skipping those whose recorded key matches and whose
// outputs are there, recording each finished step, and writing progress as events. A killed run is resumed by running
// again; the steps are idempotent. The source install is only read; a last step proves it unchanged.

import { spawn } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { findInstall } from "thug2-level-converter-core/lib/install.ts";
import { freeBytes, isInside } from "./files.ts";
import { hasState, loadState, lock, type State, saveState, stateDir } from "./state.ts";
import { buildSteps, ESTIMATE, factsOf, planKeys } from "./steps.ts";
import type { Choices, Ctx, Emit, PlannedStep } from "./types.ts";

export const EXIT = { ok: 0, failed: 1, usage: 2, incomplete: 3 } as const;

// Runs `script` with this Node; stdout / stderr lines go to `onLine`; resolves with the whole stdout, rejects on a non-zero
// exit (with the last lines).
export function runNode(
    script: string,
    args: string[],
    env: Record<string, string>,
    onLine?: (line: string) => void,
): Promise<string> {
    return new Promise((resolve, reject) => {
        const child = spawn(process.execPath, [script, ...args], {
            env: { ...process.env, ...env },
            stdio: ["ignore", "pipe", "pipe"],
        });
        let out = "";
        const tail: string[] = [];
        const lineReader = (stream: NodeJS.ReadableStream, keep: boolean): void => {
            let pending = "";
            stream.setEncoding?.("utf-8");
            stream.on("data", (chunk: string) => {
                if (keep) out += chunk;
                pending += chunk;
                const lines = pending.split(/\r?\n/);
                pending = lines.pop() ?? "";
                for (const l of lines) {
                    if (!l.trim()) continue;
                    tail.push(l);
                    if (tail.length > 15) tail.shift();
                    onLine?.(l);
                }
            });
            stream.on("end", () => {
                if (pending.trim()) {
                    tail.push(pending);
                    onLine?.(pending);
                }
            });
        };
        lineReader(child.stdout, true);
        lineReader(child.stderr, false);
        child.on("error", reject);
        child.on("close", (code) => {
            if (code === 0) resolve(out);
            else
                reject(new Error(`${path.basename(script)} ${args[0] ?? ""} exited with ${code}:\n${tail.join("\n")}`));
        });
    });
}

export function makeCtx(choices: Choices, emit: Emit): Ctx {
    const sourceRoot = findInstall(choices.source, "thug2");
    if (sourceRoot === null)
        throw new Error(
            `${choices.source} doesn't look like a THUG2 install (THUG2.exe or Data\\pre\\qb_scripts.prx, in it or in its Game folder)`,
        );
    const rel = path.relative(choices.source, sourceRoot);
    return {
        choices,
        sourceRoot,
        root: path.join(choices.dest, rel),
        stateDir: stateDir(choices.dest),
        emit,
        tool: (...parts) => path.join(choices.toolsRoot, ...parts),
        node: (step, script, args, env = {}) =>
            runNode(script, args, env, (line) => emit({ step, status: "log", done: null, total: null, message: line })),
    };
}

export type StepState = "up-to-date" | "pending" | "changed" | "not-yet" | "blocked-offline";

export interface PlanRow {
    id: string;
    title: string;
    state: StepState;
    network: boolean;
    estimate: number;
}

export interface PlanReport {
    source: string;
    dest: string;
    root: string;
    rows: PlanRow[];
    neededBytes: number; // the steps to run, plus the reserve
    freeBytes: number;
    enoughSpace: boolean;
}

export interface Prepared {
    ctx: Ctx;
    steps: PlannedStep[];
    state: State;
}

export function prepare(choices: Choices, emit: Emit, levelCounts: Record<string, number> = {}): Prepared {
    const ctx = makeCtx(choices, emit);
    const steps = planKeys(buildSteps(choices, factsOf(choices.source, ctx.sourceRoot), levelCounts));
    return { ctx, steps, state: loadState(choices.dest, choices.source) };
}

function stepState(step: PlannedStep, ctx: Ctx, state: State): StepState {
    if (step.notYet) return "not-yet";
    const rec = state.steps[step.id];
    if (!step.always && rec?.key === step.key && step.done(ctx)) return "up-to-date";
    if (step.network && ctx.choices.offline && !step.done(ctx)) return "blocked-offline";
    return rec && rec.key !== step.key ? "changed" : "pending";
}

export function planReport(p: Prepared, reserve: number = ESTIMATE.margin): PlanReport {
    const rows = p.steps.map((s) => ({
        id: s.id,
        title: s.title,
        state: stepState(s, p.ctx, p.state),
        network: s.network,
        estimate: s.estimate,
    }));
    const need = rows.filter((r) => r.state === "pending" || r.state === "changed").reduce((n, r) => n + r.estimate, 0);
    const neededBytes = need + (need > 0 ? reserve : 0);
    const free = freeBytes(p.ctx.choices.dest);
    return {
        source: p.ctx.choices.source,
        dest: p.ctx.choices.dest,
        root: p.ctx.root,
        rows,
        neededBytes,
        freeBytes: free,
        enoughSpace: free >= neededBytes,
    };
}

// What must hold before anything is written; throws with the reason.
export function checkFolders(choices: Choices): void {
    const { source, dest } = choices;
    if (isInside(dest, source) || isInside(source, dest))
        throw new Error(`${dest} and ${source} are inside each other`);
    if (fs.existsSync(dest) && fs.readdirSync(dest).length > 0 && !hasState(dest)) {
        throw new Error(`${dest} is not empty and was not made by this installer: choose a new folder`);
    }
    const prior = hasState(dest) ? loadState(dest, source).source : source;
    if (path.resolve(prior) !== path.resolve(source))
        throw new Error(`${dest} was installed from ${prior}, not ${source}`);
}

// Runs the plan. Returns an EXIT code: failed (1), incomplete (3: a step blocked offline or skipped for a dependency).
export async function run(
    choices: Choices,
    emit: Emit,
    options: { reserve?: number; levelCounts?: Record<string, number> } = {},
): Promise<number> {
    checkFolders(choices);
    return runPrepared(prepare(choices, emit, options.levelCounts), emit, options.reserve);
}

// The prepared steps run in order (run's, after the folders' check).
export async function runPrepared(p: Prepared, emit: Emit, reserve?: number): Promise<number> {
    const { choices } = p.ctx;
    const report = planReport(p, reserve);
    if (!report.enoughSpace) {
        emit({
            step: "install",
            status: "failed",
            done: null,
            total: null,
            message: `not enough room on the destination's drive: ${(report.neededBytes / 1e9).toFixed(1)} GB needed, ${(report.freeBytes / 1e9).toFixed(1)} GB free`,
        });
        return EXIT.failed;
    }
    fs.mkdirSync(p.ctx.stateDir, { recursive: true });
    const unlock = lock(choices.dest);
    try {
        const state = p.state;
        state.choices = choices;
        // (saved at once: a run failing in its first step leaves a folder this installer knows, which the next run may resume)
        saveState(choices.dest, state);
        const good = new Set<string>();
        let incomplete = false;
        for (const step of p.steps) {
            const say = (
                status: "start" | "done" | "skipped" | "blocked" | "not-yet" | "failed",
                message: string,
            ): void => emit({ step: step.id, status, done: null, total: null, message });
            const missing = step.deps.filter((d) => !good.has(d));
            if (missing.length) {
                say("skipped", `waiting on ${missing.join(", ")}`);
                incomplete = true;
                continue;
            }
            if (step.notYet) {
                say("not-yet", `${step.title}: not built yet`);
                continue;
            }
            const rec = state.steps[step.id];
            if (!step.always && rec?.key === step.key && step.done(p.ctx)) {
                say("done", "up to date");
                good.add(step.id);
                continue;
            }
            if (step.network && choices.offline) {
                if (step.done(p.ctx)) {
                    state.steps[step.id] = { key: step.key, finishedAt: new Date().toISOString(), seconds: 0 };
                    saveState(choices.dest, state);
                    say("done", "already there (nothing to fetch)");
                    good.add(step.id);
                } else {
                    say("blocked", `${step.title}: needs the network (offline)`);
                    incomplete = true;
                }
                continue;
            }
            say("start", step.title);
            const t0 = Date.now();
            try {
                await step.run(p.ctx);
            } catch (e) {
                say("failed", (e as Error).message);
                return EXIT.failed;
            }
            const seconds = (Date.now() - t0) / 1000;
            if (!step.always) {
                state.steps[step.id] = { key: step.key, finishedAt: new Date().toISOString(), seconds };
                saveState(choices.dest, state);
            }
            say("done", `${seconds.toFixed(1)} s`);
            good.add(step.id);
        }
        emit({
            step: "install",
            status: "finished",
            done: null,
            total: null,
            message: incomplete ? "unfinished: see the blocked and skipped steps" : "finished",
        });
        return incomplete ? EXIT.incomplete : EXIT.ok;
    } finally {
        unlock();
    }
}
