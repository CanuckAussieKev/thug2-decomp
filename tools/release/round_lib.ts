// NOT ORIGINAL - the release tool's pure logic (tools/release/round.ts): which repos a round releases and in what
// order, pin rewriting, the plan's shape, test-failure filtering and the link-safety rule. No I/O here.

import * as path from "node:path";

// Release order: a repo comes after every repo it can pin (the converters' lineage - thpg -> thp8 -> thaw -> core;
// thps2/3/4, thug1 -> core; thaw, thps3, thps4, thug1 -> compat -> core; the pipeline -> all).
export const REPOS = [
    "thug2-level-converter-core",
    "thug2-thugpro-compat",
    "thug2-thps2-level-converter",
    "thug2-thps3-level-converter",
    "thug2-thps4-level-converter",
    "thug2-thug1-level-converter",
    "thug2-thaw-level-converter",
    "thug2-thp8-level-converter",
    "thug2-thpg-level-converter",
    "thug2-content-pipeline",
] as const;
export type Repo = (typeof REPOS)[number];

export const PIPELINE: Repo = "thug2-content-pipeline";

// A short name (core, compat, thps3, pipeline...) or a full repo name -> the repo.
export function repoName(short: string): Repo {
    const full =
        short === "core"
            ? "thug2-level-converter-core"
            : short === "compat"
              ? "thug2-thugpro-compat"
              : short === "pipeline"
                ? PIPELINE
                : /^th[a-z0-9]+$/.test(short)
                  ? `thug2-${short}-level-converter`
                  : short;
    if (!(REPOS as readonly string[]).includes(full)) throw new RangeError(`unknown repo: ${short}`);
    return full as Repo;
}

export function shortName(repo: Repo): string {
    if (repo === "thug2-level-converter-core") return "core";
    if (repo === "thug2-thugpro-compat") return "compat";
    if (repo === PIPELINE) return "pipeline";
    return repo.replace(/^thug2-/, "").replace(/-level-converter$/, "");
}

export interface RepoChange {
    source: string; // a local clone (or the worktree's tools/pipeline) holding the round's commits
    branch: string;
    bump: "major" | "minor" | "patch";
    message: string;
}

export interface Plan {
    label: string; // the round's name in commit messages, e.g. FSPAUSE
    summary: string; // the root commit's message (what the round did, for the player)
    repos: Partial<Record<Repo, RepoChange>>;
    rootBranch?: string; // a root-repo branch to merge (engine / tools changes); none: pins only
    engine?: boolean; // build and install the exe; default: the root branch changes anything outside tools/, docs/
    reconvert?: "all" | "none" | string[]; // converters to rerun into the main install (default all)
}

const BUMPS = new Set(["major", "minor", "patch"]);

export function parsePlan(json: unknown): Plan {
    const fail = (why: string): never => {
        throw new TypeError(`release plan: ${why}`);
    };
    if (typeof json !== "object" || json === null) fail("not an object");
    const p = json as Record<string, unknown>;
    if (typeof p.label !== "string" || p.label === "") fail("label missing");
    if (typeof p.summary !== "string" || p.summary === "") fail("summary missing");
    const repos: Partial<Record<Repo, RepoChange>> = {};
    for (const [k, v] of Object.entries((p.repos ?? {}) as Record<string, unknown>)) {
        const r = repoName(k);
        const c = v as Record<string, unknown>;
        if (typeof c.source !== "string" || typeof c.branch !== "string") fail(`${k}: source and branch needed`);
        if (!BUMPS.has(c.bump as string)) fail(`${k}: bump must be major, minor or patch`);
        if (typeof c.message !== "string" || c.message === "") fail(`${k}: message missing`);
        repos[r] = c as unknown as RepoChange;
    }
    const plan: Plan = { label: p.label as string, summary: p.summary as string, repos };
    if (p.rootBranch !== undefined) {
        if (typeof p.rootBranch !== "string") fail("rootBranch must be a string");
        plan.rootBranch = p.rootBranch as string;
    }
    if (p.engine !== undefined) {
        if (typeof p.engine !== "boolean") fail("engine must be true or false");
        plan.engine = p.engine as boolean;
    }
    if (p.reconvert !== undefined) {
        const r = p.reconvert;
        if (!(r === "all" || r === "none" || (Array.isArray(r) && r.every((x) => CONVERTERS.includes(x)))))
            fail(`reconvert must be "all", "none" or a list of ${CONVERTERS.join(", ")}`);
        plan.reconvert = r as "all" | "none" | string[];
    }
    return plan;
}

// The repos named in a package.json's pins (`<repo>.git#<sha>`).
export function pinnedRepos(packageJson: string): Repo[] {
    return REPOS.filter((r) => packageJson.includes(`/${r}.git#`));
}

// Every pin of a repo in `shas` moved to its new commit.
export function repin(packageJson: string, shas: Partial<Record<Repo, string>>): string {
    let out = packageJson;
    for (const [r, sha] of Object.entries(shas)) {
        out = out.replace(new RegExp(`(/${r}\\.git#)[0-9a-f]+`, "g"), `$1${sha}`);
    }
    return out;
}

// What a repo's release does: its own change (from the plan), or a patch for moved pins; null: nothing to release.
export function releaseOf(
    repo: Repo,
    plan: Plan,
    pins: Repo[],
    released: ReadonlySet<Repo>,
): { bump: RepoChange["bump"]; message: string; change?: RepoChange } | null {
    const change = plan.repos[repo];
    const moved = pins.filter((d) => released.has(d));
    if (change !== undefined) return { bump: change.bump, message: change.message, change };
    if (moved.length === 0) return null;
    return { bump: "patch", message: pinMessage(moved) };
}

export function pinMessage(moved: Repo[]): string {
    const names = moved.map(shortName);
    return `${names.join(" + ")} pin${names.length > 1 ? "s" : ""}`;
}

// The failing tests of an `npm test` output that are not in `ignore` (substrings of a test's name).
export function failingTests(output: string, ignore: readonly string[]): string[] {
    const lines = new Set<string>();
    for (const line of output.split(/\r?\n/)) {
        if (!line.startsWith("✖ ") || line.startsWith("✖ failing tests")) continue;
        if (ignore.some((i) => line.includes(i))) continue;
        lines.add(line);
    }
    return [...lines];
}

// Paths outside tools/ and docs/ (and plain .md files) are engine changes: they need a build.
export function needsBuild(changedFiles: readonly string[]): boolean {
    return changedFiles.some((f) => !/^(tools|docs)\//.test(f) && !/^[^/]+\.md$/.test(f));
}

export function isInside(child: string, parent: string): boolean {
    const rel = path.relative(path.resolve(parent), path.resolve(child));
    return rel === "" || (!rel.startsWith("..") && !path.isAbsolute(rel));
}

// A link is safe to unlink in a cleanup only when it points into one of the round's own folders.
export function unsafeLinks(links: readonly { at: string; target: string }[], roots: readonly string[]) {
    return links.filter((l) => !roots.some((r) => isInside(l.target, r)));
}

export const CONVERTERS = ["thps2", "thps3", "thps4", "thug1", "thaw", "thpg", "thp8"];

// The pipeline command that converts one game's levels.
export function convertCommand(game: string): string {
    return game === "thp8" ? "thp8/thp8_levels.ts" : `${game}_levels/${game}_levels.ts`;
}

export function convertersOf(plan: Plan): string[] {
    const r = plan.reconvert ?? "all";
    return r === "all" ? CONVERTERS : r === "none" ? [] : r;
}
