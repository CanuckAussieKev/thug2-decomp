// NOT ORIGINAL - a round's whole life, for the lead: set up an agent's worktree and converter clones, release the
// round bottom-up (converter repos -> pipeline -> this repo), build and install it into the main install, reconvert
// and run the checks, then remove the round's folders. Machine paths come from local.json's "release" block
// (README.md here).
//
//   node tools/release/round.ts setup <round> [core|compat|thps3|...]     worktree + clones + npm links
//   node tools/release/round.ts release <plan.json> [--from <phase>] [--min-free <GB>]   phases: repos root install reconvert kinds checks
//   node tools/release/round.ts cleanup <round> [--force]                 links, worktree, clones, branch
//
// release keeps its progress in out/release/<label>/state.json: run it again (or with --from) after a failure and the
// repos already released are not released twice. Logs: out/release/<label>/.

import { type SpawnSyncOptions, spawnSync } from "node:child_process";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { isUnpacked } from "thug2-level-converter-core/level_port/archive_files.ts";
import { exitWith, helpFromHeader, isMain, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { requireNs } from "thug2-level-converter-core/lib/neverscript.ts";
import {
    convertCommand,
    convertersOf,
    failingTests,
    isInside,
    needsBuild,
    PIPELINE,
    parsePlan,
    pinnedRepos,
    REPOS,
    type Repo,
    releaseOf,
    repin,
    repoName,
    shortName,
    unsafeLinks,
} from "./round_lib.ts";

const ROOT = path.resolve(import.meta.dirname, "..", "..");
const COAUTHOR = "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>";
const PHASES = ["repos", "root", "install", "reconvert", "kinds", "checks"] as const;
type Phase = (typeof PHASES)[number];

interface Config {
    github: string; // https://github.com/<owner>
    mainGame: string; // the main install's folder (the lock's -Game)
    origGame: string; // an untouched THUG2 game root (reach gates' --thug2)
    buildWorktree: string; // a worktree kept for main's builds (its build folder configured once)
    buildBranch: string;
    buildDir: string; // relative to buildWorktree
    vsDevCmd: string;
    clonesRoot: string; // <clonesRoot>/<round>-repos
    ignoreTests: string[]; // test names (substrings) whose failure doesn't stop a release
    coauthor?: string;
}

function config(): Config {
    const file = path.join(ROOT, "local.json");
    const local = fs.existsSync(file) ? (JSON.parse(fs.readFileSync(file, "utf8")) as Record<string, unknown>) : {};
    const c = local.release as Partial<Config> | undefined;
    const need = [
        "github",
        "mainGame",
        "origGame",
        "buildWorktree",
        "buildBranch",
        "buildDir",
        "vsDevCmd",
        "clonesRoot",
    ];
    const missing = need.filter((k) => typeof c?.[k as keyof Config] !== "string");
    if (missing.length > 0) exitWith(`local.json: "release" needs ${missing.join(", ")} (tools/release/README.md)`);
    return { ignoreTests: [], ...c } as Config;
}

// ---- running things

interface RunOpts {
    cwd?: string;
    log?: string;
    allowFail?: boolean;
    timeout?: number;
    env?: NodeJS.ProcessEnv;
}

function run(cmd: string, args: string[], o: RunOpts = {}, shell = false): { status: number; out: string } {
    const opts: SpawnSyncOptions = {
        cwd: o.cwd ?? ROOT,
        encoding: "utf8",
        maxBuffer: 512 * 1024 * 1024,
        windowsHide: true,
        env: o.env ?? process.env,
    };
    if (o.timeout !== undefined) opts.timeout = o.timeout;
    // A shell command is one string (Node warns about arguments passed with shell: true).
    const r = shell ? spawnSync([cmd, ...args].join(" "), { ...opts, shell: true }) : spawnSync(cmd, args, opts);
    const out = `${r.stdout ?? ""}${r.stderr ?? ""}`;
    if (o.log !== undefined) fs.appendFileSync(o.log, `> ${cmd} ${args.join(" ")}  (${opts.cwd})\n${out}\n`);
    const status = r.status ?? (r.error ? 1 : 0);
    if (status !== 0 && !o.allowFail) {
        const tail = out.trimEnd().split(/\r?\n/).slice(-20).join("\n");
        throw new Error(
            `${cmd} ${args.join(" ")} failed (${status}) in ${opts.cwd}${r.error ? `: ${r.error.message}` : ""}\n${tail}`,
        );
    }
    return { status, out };
}

const git = (cwd: string, args: string[], o: RunOpts = {}) => run("git", args, { ...o, cwd }).out.trim();
const npm = (cwd: string, args: string, o: RunOpts = {}) => run("npm", [args], { ...o, cwd }, true);
const node = (args: string[], o: RunOpts = {}) => run(process.execPath, args, o);
const ps = (args: string[], o: RunOpts = {}) =>
    run("powershell", ["-NoProfile", "-ExecutionPolicy", "Bypass", ...args], o);

// Free commit (Windows' commit limit less what is committed), in GB; elsewhere the free memory.
function freeGB(): number {
    if (process.platform !== "win32") return os.freemem() / 2 ** 30;
    const r = ps(["-Command", "(Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory"], { allowFail: true });
    const kb = Number.parseInt(r.out.trim(), 10);
    return Number.isFinite(kb) ? kb / 2 ** 20 : Number.POSITIVE_INFINITY;
}

let minFree = 0; // --min-free <GB>: every heavy step waits for that much (other sessions' games share the machine)

function waitForMemory(step: string): void {
    if (minFree <= 0) return;
    let said = false;
    for (let free = freeGB(); free < minFree; free = freeGB()) {
        if (!said) print(`${step}: waiting for ${minFree} GB free (${free.toFixed(1)} GB now)`);
        said = true;
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 60_000);
    }
}

function commit(cwd: string, message: string, coauthor: string, extra: string[] = []): boolean {
    const f = path.join(os.tmpdir(), `thug2-release-msg-${process.pid}.txt`);
    fs.writeFileSync(f, `${message}\n\n${coauthor}\n`);
    const r = run("git", ["commit", "-q", ...extra, "-F", f], { cwd, allowFail: true });
    fs.rmSync(f, { force: true });
    return r.status === 0;
}

// ---- links (npm junctions)

function linksUnder(dir: string, skip: (p: string) => boolean = () => false): { at: string; target: string }[] {
    const out: { at: string; target: string }[] = [];
    const walk = (d: string): void => {
        let entries: fs.Dirent[];
        try {
            entries = fs.readdirSync(d, { withFileTypes: true });
        } catch {
            return;
        }
        for (const e of entries) {
            const p = path.join(d, e.name);
            if (e.isSymbolicLink()) out.push({ at: p, target: path.resolve(d, fs.readlinkSync(p)) });
            else if (e.isDirectory() && e.name !== ".git" && !skip(p)) walk(p);
        }
    };
    if (fs.existsSync(dir)) walk(dir);
    return out;
}

function unlink(p: string): void {
    try {
        fs.unlinkSync(p);
    } catch {
        fs.rmdirSync(p); // a junction some Node versions unlink only as a folder (never recursive)
    }
}

function link(at: string, target: string): void {
    const st = fs.lstatSync(at, { throwIfNoEntry: false });
    if (st?.isSymbolicLink()) unlink(at);
    else if (st !== undefined) fs.rmSync(at, { recursive: true, force: true });
    fs.mkdirSync(path.dirname(at), { recursive: true });
    fs.symlinkSync(target, at, "junction");
}

// The packages in a node_modules (and its @scopes) that are links out of `dir`.
function linksOut(dir: string): { at: string; target: string }[] {
    const nm = path.join(dir, "node_modules");
    if (!fs.existsSync(nm)) return [];
    const out: { at: string; target: string }[] = [];
    for (const e of fs.readdirSync(nm, { withFileTypes: true })) {
        const p = path.join(nm, e.name);
        if (e.isSymbolicLink()) out.push({ at: p, target: path.resolve(nm, fs.readlinkSync(p)) });
        else if (e.isDirectory() && e.name.startsWith("@")) out.push(...linksUnder(p, () => true));
    }
    return out.filter((l) => !isInside(l.target, dir));
}

// npm ci / install in a folder whose node_modules links out of it would delete what the links point at.
function guardNpmCi(dir: string): void {
    const bad = linksOut(dir);
    if (bad.length > 0)
        throw new Error(
            `refusing npm ci in ${dir}: links out of it\n${bad.map((l) => `${l.at} -> ${l.target}`).join("\n")}`,
        );
}

// ---- setup

function worktreeOf(round: string): string {
    return path.join(ROOT, ".claude", "worktrees", `round-${round}`);
}

function setup(round: string, shorts: string[]): number {
    const cfg = config();
    const wt = worktreeOf(round);
    const branch = `round-${round}`;
    if (!fs.existsSync(wt)) git(ROOT, ["worktree", "add", "-q", "-b", branch, wt, "main"]);
    git(wt, ["-c", "protocol.file.allow=always", "submodule", "update", "--init", "-q"]);
    if (linksOut(wt).length === 0)
        npm(wt, "install --no-audit --no-fund", { log: path.join(wt, "out_npm_install.log") });
    else print("worktree already linked to clones - npm install skipped");
    const pipe = path.join(wt, "tools", "pipeline");
    if (git(pipe, ["branch", "--show-current"]) !== branch) git(pipe, ["checkout", "-q", "-B", branch]);
    print(`worktree ${wt} (branch ${branch}; tools/pipeline branch ${branch})`);

    const repos = REPOS.filter((r) => r !== PIPELINE && shorts.map(repoName).includes(r));
    if (repos.length === 0) return 0;
    const clones = path.join(cfg.clonesRoot, `${round}-repos`);
    fs.mkdirSync(clones, { recursive: true });
    const pins = fs.readFileSync(path.join(pipe, "package.json"), "utf8");
    for (const r of repos) {
        const dir = path.join(clones, r);
        const sha = new RegExp(`/${r}\\.git#([0-9a-f]+)`).exec(pins)?.[1];
        if (sha === undefined) throw new Error(`the pipeline pins no ${r}`);
        if (!fs.existsSync(dir)) {
            git(clones, ["clone", "-q", `${cfg.github}/${r}.git`, r]);
            git(dir, ["checkout", "-q", "-b", round, sha]);
            npm(dir, "ci --no-audit --no-fund", { log: path.join(clones, `npm_ci_${shortName(r)}.log`) });
        }
        print(`clone ${dir} (branch ${round}) at ${sha.slice(0, 8)}`);
    }
    // Every copy of a cloned repo the worktree or the clones would load -> the clone.
    const homes = [wt, pipe, ...repos.map((r) => path.join(clones, r))];
    for (const home of homes) {
        const nm = path.join(home, "node_modules");
        if (!fs.existsSync(nm)) continue;
        const nested = fs
            .readdirSync(nm)
            .filter((n) => n.startsWith("thug2-"))
            .map((n) => path.join(nm, n, "node_modules"));
        for (const where of [nm, ...nested]) {
            if (where !== nm && fs.lstatSync(path.dirname(where)).isSymbolicLink()) continue; // now the clone
            for (const r of repos) {
                const at = path.join(where, r);
                if (path.join(clones, r) === home || !fs.existsSync(at)) continue;
                link(at, path.join(clones, r));
                print(`link ${at} -> ${path.join(clones, r)}`);
            }
        }
    }
    for (const r of repos)
        npm(path.join(clones, r), "run prepare", { log: path.join(clones, `prepare_${shortName(r)}.log`) });
    print(
        `SETUP DONE ${round} - after a change in a clone: npm run prepare there; never npm ci / install in a linked folder`,
    );
    return 0;
}

// ---- cleanup

function cleanup(round: string, force: boolean): number {
    const cfg = config();
    const wt = worktreeOf(round);
    const clones = path.join(cfg.clonesRoot, `${round}-repos`);
    const branch = `round-${round}`;
    const exists = git(ROOT, ["branch", "--list", branch]) !== "";
    if (
        exists &&
        !force &&
        run("git", ["merge-base", "--is-ancestor", branch, "main"], { allowFail: true }).status !== 0
    )
        exitWith(`${branch} is not merged into main (--force removes it anyway)`);
    const skipBuild = (p: string) => isInside(p, path.join(wt, "out", "build"));
    const links = [...linksUnder(wt, skipBuild), ...linksUnder(clones)];
    const bad = unsafeLinks(links, [wt, clones]);
    if (bad.length > 0)
        exitWith(
            `links out of the round's folders - not touched:\n${bad.map((l) => `${l.at} -> ${l.target}`).join("\n")}`,
        );
    for (const l of links) unlink(l.at);
    const left = [...linksUnder(wt, skipBuild), ...linksUnder(clones)];
    if (left.length > 0) exitWith(`links still there:\n${left.map((l) => l.at).join("\n")}`);
    print(`${links.length} link(s) removed`);
    if (fs.existsSync(wt)) git(ROOT, ["worktree", "remove", "--force", wt]);
    if (fs.existsSync(clones)) fs.rmSync(clones, { recursive: true, force: true });
    if (exists) git(ROOT, ["branch", "-D", branch]);
    git(ROOT, ["worktree", "prune"]);
    print(`CLEANUP DONE ${round}`);
    return 0;
}

// ---- release

interface State {
    repos: Partial<Record<Repo, { version: string; sha: string }>>;
    done: Phase[];
    engine?: boolean; // the root branch changes the engine (found before the merge)
}

// Nothing is written into a game folder while a game runs from it (the user may be playing): wait for it to close.
function waitForGameClosed(game: string): void {
    let said = false;
    while (
        ps(
            [
                "-Command",
                `if (Get-Process | Where-Object { $_.Path -like '${path.win32.normalize(game)}\\*' }) { exit 0 } else { exit 1 }`,
            ],
            { allowFail: true },
        ).status === 0
    ) {
        if (!said) print(`waiting for the game in ${game} to close`);
        said = true;
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 30_000);
    }
}

function release(planFile: string, from: Phase | undefined): number {
    const cfg = config();
    const coauthor = cfg.coauthor ?? COAUTHOR;
    const plan = parsePlan(JSON.parse(fs.readFileSync(planFile, "utf8")));
    const dir = path.join(ROOT, "out", "release", plan.label.toLowerCase());
    fs.mkdirSync(dir, { recursive: true });
    const stateFile = path.join(dir, "state.json");
    const state: State = fs.existsSync(stateFile)
        ? (JSON.parse(fs.readFileSync(stateFile, "utf8")) as State)
        : { repos: {}, done: [] };
    // --from: the phases before it count as done (run before, or not wanted), it and the ones after it run.
    if (from !== undefined) state.done = PHASES.slice(0, PHASES.indexOf(from));
    const save = () => fs.writeFileSync(stateFile, `${JSON.stringify(state, null, 2)}\n`);
    const game = cfg.mainGame;
    const gameRoot = fs.existsSync(path.join(game, "Game")) ? path.join(game, "Game") : game;
    // The tests that read converted careers would read the main install's. These checks run in the repos and root
    // phases, before this release's reconvert, so that data is always the last release's (new career scripts missing -
    // T3CEND's pipeline tests 2026-12-25 without a reconvert, LOBASE's 2026-12-26 with one). They are left out (they
    // skip with no game); the checks phase's career_resolution --check audits the careers after the reconvert.
    const careerGame = path.join(dir, "no-converted-careers");
    print("tests on converted careers skipped: the release's checks phase audits the reconverted careers");
    const env = { ...process.env, THUG2_CAREER_GAME: careerGame, THUG2_CAREERS_GAME: careerGame };
    const checks = (cwd: string, name: string) => {
        const log = path.join(dir, `${name}-checks.log`);
        fs.writeFileSync(log, "");
        waitForMemory(`${name} npm ci`);
        if (npm(cwd, "ci --no-audit --no-fund", { log, allowFail: true, env }).status !== 0)
            npm(cwd, "ci --no-audit --no-fund", { log, env });
        npm(cwd, "run -s typecheck", { log, env });
        npm(cwd, "run -s lint", { log, env });
        waitForMemory(`${name} npm test`);
        const t = npm(cwd, "test", { log, env, allowFail: true });
        if (t.status !== 0) {
            const failed = failingTests(t.out, cfg.ignoreTests);
            if (failed.length > 0) throw new Error(`${name} tests failed:\n${failed.slice(0, 15).join("\n")}`);
            print(`${name}: only ignored tests failed (${cfg.ignoreTests.join(", ")})`);
        }
    };
    const phase = (p: Phase, fn: () => void) => {
        if (state.done.includes(p)) {
            print(`${p}: done before`);
            return;
        }
        print(`== ${p}`);
        fn();
        state.done.push(p);
        save();
    };
    const shas = () =>
        Object.fromEntries(Object.entries(state.repos).map(([r, v]) => [r, v.sha])) as Partial<Record<Repo, string>>;

    phase("repos", () => {
        const scratch = path.join(os.tmpdir(), `thug2-release-${plan.label.toLowerCase()}`);
        for (const r of REPOS) {
            if (state.repos[r] !== undefined) {
                print(`${r} v${state.repos[r].version} ${state.repos[r].sha} (released before)`);
                continue;
            }
            const cl = path.join(scratch, r);
            fs.rmSync(cl, { recursive: true, force: true });
            fs.mkdirSync(scratch, { recursive: true });
            git(scratch, ["clone", "-q", `${cfg.github}/${r}.git`, r]);
            const pkg = path.join(cl, "package.json");
            const what = releaseOf(
                r,
                plan,
                pinnedRepos(fs.readFileSync(pkg, "utf8")),
                new Set(Object.keys(state.repos) as Repo[]),
            );
            if (what === null) {
                fs.rmSync(cl, { recursive: true, force: true });
                continue;
            }
            if (what.change !== undefined) {
                git(cl, ["fetch", "-q", what.change.source, what.change.branch]);
                const m = run(
                    "git",
                    [
                        "merge",
                        "-q",
                        "--no-edit",
                        "FETCH_HEAD",
                        "-m",
                        `Merge round ${plan.label} (${what.change.branch})\n\n${coauthor}`,
                    ],
                    { cwd: cl, allowFail: true },
                );
                if (m.status !== 0)
                    throw new Error(
                        `${r}: merge of ${what.change.branch} failed - resolve in ${cl}\n${git(cl, ["status", "--short"])}`,
                    );
            }
            fs.writeFileSync(pkg, repin(fs.readFileSync(pkg, "utf8"), shas()));
            npm(cl, `version ${what.bump} --no-git-tag-version`);
            const version = (JSON.parse(fs.readFileSync(pkg, "utf8")) as { version: string }).version;
            npm(cl, "install --package-lock-only --ignore-scripts --no-audit --no-fund");
            commit(cl, `v${version}: ${what.message} (${plan.label})`, coauthor, ["-a"]);
            checks(cl, shortName(r));
            git(cl, ["tag", `v${version}`]);
            git(cl, ["push", "-q", "origin", "HEAD:main"]);
            git(cl, ["push", "-q", "origin", `v${version}`]);
            state.repos[r] = { version, sha: git(cl, ["rev-parse", "HEAD"]) };
            save();
            print(`${r} v${version} ${state.repos[r].sha}`);
        }
        print("REPOS-RELEASED");
    });

    phase("root", () => {
        if (fs.statSync(path.join(ROOT, ".git")).isFile())
            throw new Error("run release from the main checkout, not a worktree");
        const dirty =
            run("git", ["diff", "--quiet"], { allowFail: true }).status !== 0 ||
            run("git", ["diff", "--cached", "--quiet"], { allowFail: true }).status !== 0;
        if (dirty)
            throw new Error(
                `DIRTY-CHECKOUT - another session's changes in the shared checkout:\n${git(ROOT, ["status", "--short"])}`,
            );
        // Local commits origin/main hasn't are another session's release in flight (its root commit before its push):
        // building on them would push them half-done, and a rebase would rewrite them - wait for that release instead.
        git(ROOT, ["fetch", "-q", "origin", "main"]);
        const ahead = git(ROOT, ["log", "--oneline", "origin/main..HEAD"]);
        if (ahead !== "")
            throw new Error(
                `LOCAL-AHEAD - main has commits origin/main doesn't (another session's release in flight?):\n${ahead}`,
            );
        git(ROOT, ["pull", "-q", "--ff-only", "origin", "main"]);
        const pipeBefore = git(ROOT, ["rev-parse", "HEAD:tools/pipeline"]);
        const pipeSha = state.repos[PIPELINE]?.sha;
        const pipe = path.join(ROOT, "tools", "pipeline");
        if (plan.rootBranch !== undefined) {
            const changed = git(ROOT, ["diff", "--name-only", `HEAD...${plan.rootBranch}`]).split("\n");
            state.engine = needsBuild(changed.filter((f) => f !== ""));
            save();
            const m = run("git", ["merge", "-q", "--no-ff", "--no-commit", plan.rootBranch], { allowFail: true });
            const merging = run("git", ["rev-parse", "-q", "--verify", "MERGE_HEAD"], { allowFail: true }).status === 0;
            if (m.status !== 0 && !merging) throw new Error(`ROOT-MERGE-FAILED\n${m.out}`);
        }
        if (pipeSha !== undefined) {
            git(pipe, ["fetch", "-q", `${cfg.github}/${PIPELINE}.git`, "main"]);
            git(pipe, ["checkout", "-q", pipeSha]);
            git(ROOT, ["add", "tools/pipeline"]);
        }
        if (plan.rootBranch !== undefined) {
            git(ROOT, ["rm", "-rq", "--cached", "--ignore-unmatch", "out/pending"]);
            const conflicts = git(ROOT, ["diff", "--name-only", "--diff-filter=U"]);
            if (conflicts !== "")
                throw new Error(
                    `ROOT-MERGE-CONFLICT - resolve, commit, run the root checks and push yourself, then --from install:\n${conflicts}`,
                );
            if (run("git", ["rev-parse", "-q", "--verify", "MERGE_HEAD"], { allowFail: true }).status === 0)
                commit(ROOT, `Merge ${plan.rootBranch} (${plan.label})`, coauthor);
        }
        const pkg = path.join(ROOT, "package.json");
        fs.writeFileSync(pkg, repin(fs.readFileSync(pkg, "utf8"), shas()));
        npm(ROOT, "install --package-lock-only --no-audit --no-fund");
        git(ROOT, ["add", "tools/pipeline", "package.json", "package-lock.json"]);
        // A merged branch's stale submodule checkout must not take the pipeline back.
        const pipeAfter = git(ROOT, ["rev-parse", ":tools/pipeline"]);
        git(pipe, ["fetch", "-q", `${cfg.github}/${PIPELINE}.git`, "main"]);
        if (
            run("git", ["merge-base", "--is-ancestor", pipeBefore, pipeAfter], { cwd: pipe, allowFail: true })
                .status !== 0
        )
            throw new Error(
                `PIPELINE-POINTER-BACKWARDS: tools/pipeline ${pipeBefore.slice(0, 8)} -> ${pipeAfter.slice(0, 8)} (a stale submodule in the merged branch?)`,
            );
        if (!commit(ROOT, plan.summary, coauthor)) print("nothing new to commit at the root");
        guardNpmCi(ROOT);
        checks(ROOT, "main");
        git(ROOT, ["push", "-q", "origin", "main"]);
        print(`pushed-main ${git(ROOT, ["rev-parse", "--short", "HEAD"])}`);
    });

    phase("install", () => {
        const engine = plan.engine ?? state.engine ?? false;
        if (!engine) {
            print("no engine change - no build");
            return;
        }
        const wt = cfg.buildWorktree;
        git(wt, ["checkout", "-q", cfg.buildBranch]);
        git(wt, ["merge", "-q", "--ff-only", "main"]);
        git(path.join(wt, "tools", "pipeline"), ["fetch", "-q", `${cfg.github}/${PIPELINE}.git`, "main"]);
        git(wt, ["-c", "protocol.file.allow=always", "submodule", "update", "--init", "-q"]);
        guardNpmCi(wt);
        npm(wt, "ci --no-audit --no-fund", { log: path.join(dir, "build-npm.log") });
        const build = path.join(wt, cfg.buildDir);
        if (!fs.existsSync(path.join(build, "CMakeCache.txt")))
            throw new Error(`${build} is not configured (cmake --preset once)`);
        const cmd = path.join(dir, "build.cmd");
        fs.writeFileSync(
            cmd,
            `@echo off\r\nset _MSPDBSRV_ENDPOINT_=thug2release\r\ncall "${cfg.vsDevCmd}" -arch=amd64 -host_arch=amd64 -no_logo\r\n` +
                `cmake --build "${build}" -j 3\r\nexit /b %ERRORLEVEL%\r\n`,
        );
        waitForMemory("build");
        const b = run("cmd", ["/c", cmd], { log: path.join(dir, "build.log"), allowFail: true });
        if (b.status !== 0)
            throw new Error(
                `BUILD-FAILED\n${b.out
                    .split(/\r?\n/)
                    .filter((l) => /error|FAILED/i.test(l))
                    .slice(0, 8)
                    .join("\n")}`,
            );
        print("build ok");
        waitForGameClosed(game);
        const tag = `${plan.label.toLowerCase()}-${new Date().toISOString().slice(0, 10)}`;
        ps(
            [
                "-File",
                path.join(ROOT, "tools", "release", "install_build.ps1"),
                "-Game",
                game,
                "-BuildDir",
                build,
                "-Tag",
                tag,
            ],
            {
                log: path.join(dir, "install.log"),
            },
        );
        const a = fs.readFileSync(path.join(build, "thug2-decomp.exe"));
        const i = fs.readFileSync(path.join(gameRoot, "thug2-decomp.exe"));
        if (!a.equals(i)) throw new Error("the installed exe is not the build's");
        print("exe-match");
    });

    phase("reconvert", () => {
        const games = convertersOf(plan);
        if (plan.reconvert === "none") {
            print("no reconvert");
            return;
        }
        const ns = requireNs();
        const lock = path.join(ROOT, "tools", "game", "game_lock.ps1");
        waitForGameClosed(game);
        ps(["-File", lock, "-Action", "acquire", "-Owner", "lead-reconvert", "-Game", game, "-WaitMinutes", "30"]);
        try {
            let failed = 0;
            for (const g of games) {
                waitForMemory(`convert ${g}`);
                fs.writeFileSync(path.join(dir, `convert-${g}.log`), "");
                const r = node(["tools/pipeline/run.ts", convertCommand(g), "convert", "--thug2", game, "--ns", ns], {
                    log: path.join(dir, `convert-${g}.log`),
                    allowFail: true,
                    timeout: 1500_000,
                });
                print(`${g}: ${r.status === 0 ? "converted" : "CONVERT-FAILED"}`);
                if (r.status !== 0) failed++;
            }
            waitForMemory("make_menu_level");
            fs.writeFileSync(path.join(dir, "menu.log"), "");
            const m = node(["tools/pipeline/menu_level/make_menu_level.ts", "--game", game, "--ns", ns], {
                log: path.join(dir, "menu.log"),
                allowFail: true,
            });
            if (m.status !== 0) throw new Error("MENU-FAILED - menu.log");
            // Converters and make_menu_level run on an unpacked game as it is (core archive_files); its scripts' .ts
            // are then brought into step with what they wrote.
            fs.writeFileSync(path.join(dir, "sync.log"), "");
            if (isUnpacked(gameRoot))
                node(["tools/qbjs/sync_scripts.ts", "--game", game], { log: path.join(dir, "sync.log") });
            if (failed > 0) throw new Error(`${failed} converter(s) failed - convert-*.log`);
        } finally {
            ps(["-File", lock, "-Action", "release", "-Owner", "lead-reconvert", "-Game", game], { allowFail: true });
        }
    });

    // A texture's material kind is matched by the texture's content: a converter that wrote other textures, or an engine
    // that reads another form of the files, needs them made again.
    phase("kinds", () => {
        const engine = plan.engine ?? state.engine ?? false;
        if (!engine && plan.reconvert === "none") {
            print("no engine change, no reconvert - the material kinds stay");
            return;
        }
        const lock = path.join(ROOT, "tools", "game", "game_lock.ps1");
        waitForGameClosed(game);
        ps(["-File", lock, "-Action", "acquire", "-Owner", "lead-kinds", "-Game", game, "-WaitMinutes", "30"]);
        try {
            waitForMemory("material kinds");
            fs.writeFileSync(path.join(dir, "kinds.log"), "");
            node(["tools/material_kinds/material_kinds.ts", "make", "--game", gameRoot, "--models"], {
                log: path.join(dir, "kinds.log"),
                timeout: 1500_000,
            });
            print("material kinds made");
        } finally {
            ps(["-File", lock, "-Action", "release", "-Owner", "lead-kinds", "-Game", game], { allowFail: true });
        }
    });

    phase("checks", () => {
        const problems: string[] = [];
        const read = (f: string) =>
            fs.existsSync(path.join(dir, f)) ? fs.readFileSync(path.join(dir, f), "utf8") : "";
        const untranslated = (read("sync.log").match(/doesn't translate/g) ?? []).length;
        print(`doesn't translate: ${untranslated}`);
        if (untranslated > 0) problems.push(`${untranslated} script(s) don't translate (sync.log)`);
        const menu = read("menu.log");
        for (const want of [/overlay names: (\d+) problem/, /endless waits: (\d+)/]) {
            const all = [...menu.matchAll(new RegExp(want, "g"))];
            const n = all.at(-1)?.[1];
            if (n !== undefined) print(all.at(-1)?.[0]);
            if (n !== undefined && n !== "0") problems.push(`${all.at(-1)?.[0]} (menu.log)`);
        }
        for (const g of convertersOf(plan)) {
            const errors = read(`convert-${g}.log`)
                .split(/\r?\n/)
                .filter((l) => /^ERROR|ERROR -/i.test(l)).length;
            if (errors > 0) {
                print(`${g}: ${errors} error line(s) in its convert`);
                problems.push(`${errors} error line(s) (convert-${g}.log)`);
            }
        }
        // career_resolution reads the install's converted careers too: like the gates, it runs with the reconvert that
        // brings this release's data (T3CEND: the main install's old THPS3 data lacked its new end-of-run scripts).
        if (plan.reconvert === "none") print("career_resolution: skipped - no reconvert, it runs with the next one");
        else {
            waitForMemory("career_resolution");
            const res = node(["tools/pipeline/menu_level/career_resolution.ts", "--game", gameRoot, "--check"], {
                log: path.join(dir, "resolution.log"),
                allowFail: true,
                env,
            });
            print(res.status === 0 ? "resolution-ok" : "RESOLUTION-CHECK-FAILED");
            if (res.status !== 0) problems.push("career_resolution --check (resolution.log)");
        }
        // The gates hold the new converters' rules against the install's converted data: without a reconvert that data
        // is the old converters' and a lowered allow-list fails on it - they run with the reconvert that brings it.
        if (plan.reconvert === "none") print("reach gates: skipped - no reconvert, they run with the next one");
        else {
            waitForMemory("reach gates");
            const gates = node(["tools/reach_gates.ts", "--game", gameRoot, "--thug2", cfg.origGame], {
                log: path.join(dir, "gates.log"),
                allowFail: true,
            });
            print(gates.status === 0 ? "gates-ok" : "GATES-FAILED");
            if (gates.status !== 0) problems.push("reach gates (gates.log)");
        }
        // The light files name lamps by the level's triangles: a change of the drawn geometry leaves lamps with no surface
        // and no light (AUTHENTIC took the smoothed curves out and 40 of New Orleans' lamps went dark with them).
        const lamps = node(["tools/game/light_triangle_audit.ts", "--game", gameRoot], {
            log: path.join(dir, "lamps.log"),
            allowFail: true,
        });
        print(lamps.status === 0 ? "lamps-ok" : "LAMPS-WITHOUT-A-SURFACE");
        if (lamps.status !== 0) problems.push("light_triangle_audit (lamps.log)");
        if (problems.length > 0) throw new Error(`CHECKS-FAILED:\n${problems.join("\n")}`);
    });

    // The fresh clones are only for the release: gone once it is done (kept after a failure, to look at).
    fs.rmSync(path.join(os.tmpdir(), `thug2-release-${plan.label.toLowerCase()}`), { recursive: true, force: true });
    const v = Object.entries(state.repos).map(([r, x]) => `${shortName(r as Repo)} v${x.version} ${x.sha.slice(0, 8)}`);
    print(`RELEASE DONE ${plan.label}: main ${git(ROOT, ["rev-parse", "--short", "HEAD"])}; ${v.join(", ")}`);
    return 0;
}

function main(): number {
    const [cmd, ...rest] = process.argv.slice(2);
    const flag = (name: string) => {
        const i = rest.indexOf(name);
        if (i < 0) return undefined;
        const value = rest[i + 1];
        rest.splice(i, 2);
        return value;
    };
    if (cmd === "setup" && rest[0] !== undefined) return setup(rest[0], rest.slice(1));
    if (cmd === "cleanup" && rest[0] !== undefined) return cleanup(rest[0], rest.includes("--force"));
    if (cmd === "release") {
        const from = flag("--from");
        const free = flag("--min-free");
        if (free !== undefined) minFree = Number(free);
        if (!Number.isFinite(minFree) || minFree < 0) exitWith("--min-free: a number of GB");
        if (from !== undefined && !(PHASES as readonly string[]).includes(from))
            exitWith(`--from: one of ${PHASES.join(", ")}`);
        if (rest[0] === undefined) exitWith("usage: round.ts release <plan.json> [--from <phase>]");
        return release(rest[0], from as Phase | undefined);
    }
    exitWith(
        "usage: round.ts setup <round> [repos...] | release <plan.json> [--from <phase>] | cleanup <round> [--force]",
    );
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main());
}
