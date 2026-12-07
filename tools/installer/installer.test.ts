// The install engine on temp folders: stubs stand in for the tools it runs (each records its call and makes the outputs the
// step's done test looks for), so the planner, state and resume, choice changes, disk accounting and the
// source-unchanged proof are tested without the games.

import * as assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { after, before, test } from "node:test";
import { EXIT, planReport, prepare, run } from "./engine.ts";
import { buildManifest, diffManifests } from "./files.ts";
import { applyIni, iniHasAll, iniValue, wantedIni } from "./ini.ts";
import { PAYLOAD_FILES, RETIRED } from "./payload.ts";
import { resolveChoices, type ToolRun } from "./resolve.ts";
import { hasState, lock } from "./state.ts";
import { buildSteps, needed, planKeys, UPSCALER_RELEASE } from "./steps.ts";
import type { Choices, ProgressEvent } from "./types.ts";

const scratch = fs.mkdtempSync(path.join(os.tmpdir(), "installer-test-"));
after(() => fs.rmSync(scratch, { recursive: true, force: true }));

let counter = 0;
const fresh = (name: string): string => path.join(scratch, `${name}${counter++}`);
const put = (file: string, text: string): void => {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, text);
};

// A stub tool: records "<name> <args>" in $STUB_CALLS, then does `body` (a function of argv).
const STUB_HEAD = `import * as fs from "node:fs"; import * as path from "node:path";
const a = process.argv.slice(2);
const opt = (n) => { const i = a.indexOf(n); return i < 0 ? undefined : a[i + 1]; };
const mk = (f, t = "x") => { fs.mkdirSync(path.dirname(f), { recursive: true }); fs.writeFileSync(f, t); };
fs.appendFileSync(process.env.STUB_CALLS, JSON.stringify({ tool: path.basename(process.argv[1]), args: a }) + "\\n");
if (process.env.STUB_TOUCH_SOURCE && path.basename(process.argv[1]) === process.env.STUB_TOUCH_TOOL) fs.appendFileSync(process.env.STUB_TOUCH_SOURCE, "changed");
if (process.env.STUB_HANG && path.basename(process.argv[1]) === process.env.STUB_HANG) {
  mk(process.env.STUB_STARTED);
  for (;;) { await new Promise((r) => setTimeout(r, 100)); try { process.kill(process.ppid, 0); } catch { process.exit(9); } }
}
`;

function makeTools(root: string): void {
    const stub = (rel: string, body: string): void => put(path.join(root, ...rel.split("/")), `${STUB_HEAD}${body}\n`);
    stub(
        "tools/pipeline/run.ts",
        `const lv = a.slice(2, a.indexOf("--thps3")); const g = opt("--thug2");
mk(path.join(g, "thug2-decomp-thps3", "levels.json"), JSON.stringify({ levels: lv.map((l) => ({ folder: l, level: l.toLowerCase() })) }));`,
    );
    stub(
        "tools/pipeline/menu_level/make_menu_level.ts",
        `fs.rmSync(path.join(opt("--game"), "thug2-decomp-data"), { recursive: true, force: true }); // (the real one starts from nothing)
mk(path.join(opt("--game"), "thug2-decomp-data", "made-by-make_menu_level.txt"));
mk(path.join(opt("--game"), "thug2-decomp-data", "anteara", "a.txt"));
if (opt("--hd-ui") === "4") mk(path.join(opt("--game"), "thug2-decomp-data", "hd_ui", "x.png"));`,
    );
    stub("tools/anteara/anteara.ts", "");
    // (the network step, faked: makes the unpacked release the real fetch.ts would)
    stub(
        "tools/pipeline/hd_textures/fetch.ts",
        `mk(path.join(${JSON.stringify(root)}, "out", "hd_textures", "${UPSCALER_RELEASE}", "realesrgan-ncnn-vulkan.exe"));`,
    );
    stub("tools/qbjs/unpack_game.ts", `mk(path.join(opt("--game"), "thug2-decomp-backup", "unpacked.json"), "{}");`);
    stub("tools/pbr_maps/pbr_maps.ts", `mk(path.join(opt("--game"), "Data", "levels", "bo", "bo.tex.xbx.pbr"));`);
    stub(
        "tools/pbr_maps/building_relief.ts",
        `mk(path.join(opt("--game"), "Data", "levels", "bo", "bo.tex.xbx.relief"));`,
    );
    stub(
        "tools/game/lights_draft.ts",
        `for (const f of fs.readdirSync(opt("--from"))) fs.copyFileSync(path.join(opt("--from"), f), path.join(opt("--game"), "thug2-decomp-lights", f)) ?? 0;`.replace(
            "fs.copyFileSync(",
            "(fs.mkdirSync(path.join(opt('--game'), 'thug2-decomp-lights'), { recursive: true }), fs.copyFileSync)(",
        ),
    );
    stub(
        "tools/detail_materials/detail_materials.ts",
        `if (a[0] === "pack") mk(path.join(opt("--game"), "thug2-decomp-materials.t2dm"));`,
    );
    put(path.join(root, "data", "lights", "a.json"), "{}");
    put(
        path.join(root, "tools", "detail_materials", "materials.json"),
        JSON.stringify({ materials: [{ asset: "m1", files: { colour: { url: "https://x/c.png", bytes: 3 } } }] }),
    );
}

interface Fixture {
    choices: Choices;
    calls: () => { tool: string; args: string[] }[];
    sourceHashes: () => string[];
}

function fixture(over: Partial<Choices> = {}): Fixture {
    const base = fresh("t");
    const source = path.join(base, "source");
    put(path.join(source, "Game", "THUG2.exe"), "exe");
    put(path.join(source, "Game", "Data", "pre", "qb_scripts.prx"), "prx");
    put(path.join(source, "Game", "Data", "levels", "x.txt"), "x".repeat(1000));
    put(path.join(source, "Launcher.exe"), "launcher");
    fs.mkdirSync(path.join(source, "Game", "Save"), { recursive: true });
    const payload = path.join(base, "payload");
    put(path.join(payload, "thug2-decomp.exe"), "ours");
    put(path.join(payload, "SDL3.dll"), "sdl");
    put(path.join(payload, "plugins", "thug2-level-editor.dll"), "plugin");
    put(path.join(payload, "thug2-decomp.pdb"), "pdb");
    const tools = path.join(base, "tools-root");
    makeTools(tools);
    const calls = path.join(base, "calls.jsonl");
    fs.writeFileSync(calls, "");
    process.env.STUB_CALLS = calls;
    const choices: Choices = {
        source,
        dest: path.join(base, "dest"),
        payload,
        toolsRoot: tools,
        manifest: null,
        strictSource: false,
        ns: null,
        ports: [{ game: "thps3", folder: path.join(base, "thps3"), levels: ["Foun", "Can"] }],
        compat: "thugpro",
        uiUpscale: false,
        thawBmx: false,
        surfaceMaps: true,
        buildingRelief: true,
        detailMaterials: false,
        detailCache: null,
        mapLevels: [],
        lights: true,
        lightsFrom: null,
        unpack: true,
        withPdb: false,
        settings: {},
        textures: "none",
        offline: true,
        ...over,
    };
    return {
        choices,
        calls: () =>
            fs
                .readFileSync(calls, "utf-8")
                .split("\n")
                .filter((l) => l)
                .map((l) => JSON.parse(l) as { tool: string; args: string[] }),
        sourceHashes: () => {
            const m = buildManifest(source);
            return Object.entries(m.files).map(([k, v]) => `${k} ${v.sha256}`);
        },
    };
}

const collect = (): { events: ProgressEvent[]; emit: (e: ProgressEvent) => void } => {
    const events: ProgressEvent[] = [];
    return { events, emit: (e) => events.push(e) };
};
const statusOf = (events: ProgressEvent[], step: string): string[] =>
    events.filter((e) => e.step === step).map((e) => e.status);
const reserve = { reserve: 0 };

before(() => {
    delete process.env.STUB_HANG;
    delete process.env.STUB_TOUCH_SOURCE;
});

test("a fresh run: every step in order, the destination a copy plus our files, the source untouched", async () => {
    const f = fixture();
    const sourceBefore = f.sourceHashes();
    const { events, emit } = collect();
    assert.equal(await run(f.choices, emit, reserve), EXIT.ok);
    assert.deepEqual(
        f.calls().map((c) => c.tool),
        ["run.ts", "make_menu_level.ts", "unpack_game.ts", "pbr_maps.ts", "building_relief.ts", "lights_draft.ts"],
    );
    const root = path.join(f.choices.dest, "Game");
    for (const rel of [
        "THUG2.exe",
        "thug2-decomp.exe",
        "SDL3.dll",
        "plugins/thug2-level-editor.dll",
        "thug2-decomp-lights/a.json",
    ])
        assert.ok(fs.existsSync(path.join(root, rel)), rel);
    assert.ok(fs.existsSync(path.join(f.choices.dest, "Launcher.exe")), "the whole source copied");
    assert.ok(fs.existsSync(path.join(root, "Save")), "empty folders too");
    assert.ok(!fs.existsSync(path.join(root, "thug2-decomp.pdb")), "symbols only on request");
    assert.equal(
        iniValue(fs.readFileSync(path.join(root, "thug2-decomp.ini"), "utf-8"), "features", "ts_scripts"),
        "1",
    );
    assert.ok(fs.existsSync(path.join(root, "thug2-decomp-data", "anteara")), "Anteara Mod always installed");
    assert.equal(
        iniValue(fs.readFileSync(path.join(root, "thug2-decomp.ini"), "utf-8"), "features", "anteara_mod"),
        null,
        "no anteara_mod line: the game's default",
    );
    assert.equal(iniValue(fs.readFileSync(path.join(root, "thug2-decomp.ini"), "utf-8"), "features", "hd_ui"), "0");
    const overlayCall = f.calls().find((c) => c.tool === "make_menu_level.ts")!;
    assert.equal(overlayCall.args[overlayCall.args.indexOf("--hd-ui") + 1], "0", "no network: --hd-ui 0");
    assert.ok(!f.calls().some((c) => c.tool === "fetch.ts"), "no upscaler fetched by default");
    assert.deepEqual(f.sourceHashes(), sourceBefore);
    assert.deepEqual(statusOf(events, "verify-source").slice(-1), ["done"]);
    // (the port got its levels and the compat arguments)
    assert.deepEqual(f.calls()[0]!.args.slice(0, 4), ["thps3_levels/thps3_levels.ts", "convert", "Foun", "Can"]);
    assert.ok(f.calls()[0]!.args.includes("--no-thugpro-new"));
});

test("a second run changes nothing; a changed choice re-runs only what reads it", async () => {
    const f = fixture();
    await run(f.choices, () => {}, reserve);
    const n = f.calls().length;
    const { events, emit } = collect();
    assert.equal(await run(f.choices, emit, reserve), EXIT.ok);
    assert.equal(f.calls().length, n, "nothing run again");
    assert.ok(events.filter((e) => e.status === "done" && e.message === "up to date").length >= 8);
    // the lights choice: only that step
    await run({ ...f.choices, lights: false }, () => {}, reserve);
    assert.equal(f.calls().length, n);
    // the UI upscaling: its fetch (network, faked), then the overlay and what follows it - not the copy, the port or the lights
    await run({ ...f.choices, uiUpscale: true, offline: false }, () => {}, reserve);
    assert.deepEqual(
        f
            .calls()
            .slice(n)
            .map((c) => c.tool),
        ["fetch.ts", "make_menu_level.ts", "unpack_game.ts", "pbr_maps.ts", "building_relief.ts"],
    );
    const upscaled = f.calls()[n + 1]!;
    assert.equal(upscaled.args[upscaled.args.indexOf("--hd-ui") + 1], "4");
    assert.ok(fs.existsSync(path.join(f.choices.dest, "Game", "thug2-decomp-data", "hd_ui")));
    assert.equal(
        iniValue(fs.readFileSync(path.join(f.choices.dest, "Game", "thug2-decomp.ini"), "utf-8"), "features", "hd_ui"),
        "1",
    );
    // (and back: no network step, the overlay again without the art; the unpack refreshes)
    const back = f.calls().length;
    await run({ ...f.choices, offline: false }, () => {}, reserve);
    assert.deepEqual(
        f
            .calls()
            .slice(back)
            .map((c) => c.tool),
        ["make_menu_level.ts", "unpack_game.ts", "pbr_maps.ts", "building_relief.ts"],
    );
    assert.ok(!fs.existsSync(path.join(f.choices.dest, "Game", "thug2-decomp-data", "hd_ui")));
    // another level: the port, then everything after it
    const m = f.calls().length;
    await run({ ...f.choices, ports: [{ ...f.choices.ports[0]!, levels: ["Foun", "Can", "Rio"] }] }, () => {}, reserve);
    assert.deepEqual(f.calls().slice(m)[0]!.tool, "run.ts");
    assert.equal(f.calls().slice(m).length, 5);
});

test("a deleted output is made again", async () => {
    const f = fixture();
    await run(f.choices, () => {}, reserve);
    const n = f.calls().length;
    fs.rmSync(path.join(f.choices.dest, "Game", "SDL3.dll"));
    await run(f.choices, () => {}, reserve);
    assert.equal(f.calls().length, n);
    assert.ok(fs.existsSync(path.join(f.choices.dest, "Game", "SDL3.dll")));
    fs.rmSync(path.join(f.choices.dest, "Game", "thug2-decomp-data"), { recursive: true });
    await run(f.choices, () => {}, reserve);
    assert.equal(f.calls()[n]!.tool, "make_menu_level.ts");
});

test("killed in the middle of a step: the run resumes, finished steps are not run again", async () => {
    const f = fixture();
    const started = path.join(path.dirname(f.choices.dest), "started");
    const args = [
        path.join(import.meta.dirname, "install.ts"),
        "run",
        "--source",
        f.choices.source,
        "--dest",
        f.choices.dest,
        "--payload",
        f.choices.payload!,
        "--tools-root",
        f.choices.toolsRoot,
        "--offline",
        "--reserve-gb",
        "0",
    ];
    // (no --port: the CLI would ask import_levels; the hang is in the overlay step)
    const child = spawn(process.execPath, args, {
        env: { ...process.env, STUB_HANG: "make_menu_level.ts", STUB_STARTED: started },
        stdio: "ignore",
    });
    for (let i = 0; i < 300 && !fs.existsSync(started); i++) await new Promise((r) => setTimeout(r, 100));
    assert.ok(fs.existsSync(started), "the overlay step started");
    spawnSync("taskkill", ["/F", "/T", "/PID", String(child.pid)]);
    if (process.platform !== "win32") child.kill("SIGKILL");
    await new Promise((r) => child.on("close", r));
    assert.ok(hasState(f.choices.dest));
    const hung = f.calls().length;
    const { events, emit } = collect();
    const resumed = { ...f.choices, ports: [] };
    assert.equal(await run(resumed, emit, reserve), EXIT.ok);
    assert.equal(statusOf(events, "copy")[0], "done", "the copy is not made again");
    assert.equal(events.find((e) => e.step === "copy")!.message, "up to date");
    assert.equal(f.calls().slice(hung)[0]!.tool, "make_menu_level.ts");
    assert.ok(fs.existsSync(path.join(f.choices.dest, "Game", "thug2-decomp.exe")));
});

test("killed in the middle of the copy: the files made stay, the rest follows, no half files are left", async () => {
    const f = fixture();
    let seen = 0;
    const code = await run(
        f.choices,
        (e) => {
            if (e.step === "copy" && e.status === "progress" && ++seen === 2) throw new Error("killed");
        },
        reserve,
    );
    assert.equal(code, EXIT.failed);
    const dest = f.choices.dest;
    assert.ok(!fs.existsSync(path.join(dest, "thug2-decomp-install", "copy-complete.json")));
    const logged = fs
        .readFileSync(path.join(dest, "thug2-decomp-install", "copied.jsonl"), "utf-8")
        .split("\n")
        .filter((l) => l).length;
    assert.ok(logged >= 1);
    put(path.join(dest, "Game", "Data", "levels", "x.txt.part"), "half");
    assert.equal(await run(f.choices, () => {}, reserve), EXIT.ok);
    const stray = buildManifest(dest).files;
    assert.ok(!Object.keys(stray).some((k) => k.endsWith(".part")));
    assert.equal(fs.readFileSync(path.join(dest, "Game", "Data", "levels", "x.txt"), "utf-8").length, 1000);
});

test("not enough room: refused before anything is written", async () => {
    const f = fixture();
    const { events, emit } = collect();
    assert.equal(await run(f.choices, emit, { reserve: 1e18 }), EXIT.failed);
    assert.match(events.at(-1)!.message, /not enough room/);
    assert.ok(!fs.existsSync(f.choices.dest));
});

test("disk accounting counts the steps still to run only", async () => {
    const f = fixture();
    const before = planReport(
        prepare(f.choices, () => {}),
        0,
    );
    assert.ok(before.neededBytes > 1000);
    assert.ok(before.rows.every((r) => r.state === "pending"));
    await run(f.choices, () => {}, reserve);
    const after = planReport(
        prepare(f.choices, () => {}),
        0,
    );
    assert.equal(after.neededBytes, 0);
    assert.ok(after.rows.filter((r) => r.id !== "verify-source").every((r) => r.state === "up-to-date"));
    const changed = planReport(
        prepare({ ...f.choices, uiUpscale: true }, () => {}),
        0,
    );
    assert.equal(changed.rows.find((r) => r.id === "copy")!.state, "up-to-date");
    assert.equal(changed.rows.find((r) => r.id === "overlay")!.state, "changed");
    assert.ok(changed.rows.find((r) => r.id === "overlay")!.estimate > 1e9, "the upscaled art needs more room");
});

test("the source changing during the run is caught", async () => {
    const f = fixture();
    process.env.STUB_TOUCH_SOURCE = path.join(f.choices.source, "Game", "Data", "levels", "x.txt");
    process.env.STUB_TOUCH_TOOL = "lights_draft.ts";
    try {
        const { events, emit } = collect();
        assert.equal(await run(f.choices, emit, reserve), EXIT.failed);
        const failed = events.find((e) => e.status === "failed")!;
        assert.equal(failed.step, "verify-source");
        assert.match(failed.message, /changed: Game\/Data\/levels\/x\.txt/);
    } finally {
        delete process.env.STUB_TOUCH_SOURCE;
    }
});

test("folders: not empty, inside each other, another source", async () => {
    const f = fixture();
    put(path.join(f.choices.dest, "something.txt"), "mine");
    await assert.rejects(
        run(f.choices, () => {}, reserve),
        /not empty/,
    );
    assert.ok(!hasState(f.choices.dest));
    await assert.rejects(
        run({ ...f.choices, dest: path.join(f.choices.source, "in") }, () => {}, reserve),
        /inside each other/,
    );
    const g = fixture();
    await run(g.choices, () => {}, reserve);
    await assert.rejects(
        run({ ...g.choices, source: fixture().choices.source }, () => {}, reserve),
        /installed from/,
    );
});

test("a step that needs the network: blocked offline, done when its files are there", async () => {
    const f = fixture({ detailMaterials: true, detailCache: undefined as unknown as null });
    const cache = path.join(path.dirname(f.choices.dest), "cache");
    const withCache = { ...f.choices, detailMaterials: true, detailCache: cache };
    const { events, emit } = collect();
    assert.equal(await run(withCache, emit, reserve), EXIT.incomplete);
    assert.deepEqual(statusOf(events, "detail-fetch"), ["blocked"]);
    assert.deepEqual(statusOf(events, "detail-pack"), ["skipped"]);
    assert.equal(statusOf(events, "verify-source").at(-1), "done");
    put(path.join(cache, "m1", "c.png"), "abc");
    assert.equal(await run(withCache, () => {}, reserve), EXIT.ok);
    assert.ok(fs.existsSync(path.join(f.choices.dest, "Game", "thug2-decomp-materials.t2dm")));
    assert.ok(!f.calls().some((c) => c.tool === "detail_materials.ts" && c.args[0] === "fetch"), "nothing fetched");
});

test("the textures step is planned and reports it is not built yet", async () => {
    const f = fixture({ textures: "seedvr2" });
    const { events, emit } = collect();
    assert.equal(await run(f.choices, emit, reserve), EXIT.ok);
    assert.deepEqual(statusOf(events, "textures"), ["not-yet"]);
});

test("steps: a step's key follows its inputs and its dependencies' keys", () => {
    const f = fixture();
    const facts = { sourceBytes: 1, archiveBytes: 1, sourceRel: "Game" };
    const keys = (c: Choices): Map<string, string> => new Map(planKeys(buildSteps(c, facts)).map((s) => [s.id, s.key]));
    const a = keys(f.choices);
    assert.deepEqual([...a], [...keys(f.choices)], "deterministic");
    const b = keys({ ...f.choices, uiUpscale: true });
    const differ = [...a.keys()].filter((id) => a.get(id) !== b.get(id));
    assert.deepEqual(differ, ["overlay", "unpack", "surface-maps", "building-relief", "ini"]);
    assert.ok(![...a.keys()].includes("ui-upscaler") && [...b.keys()].includes("ui-upscaler"));
});

test("the ini: our keys, the settings over them, nothing else touched", () => {
    const f = fixture({
        uiUpscale: true,
        thawBmx: true,
        settings: { Graphics: { msaa: "4" }, features: { hd_ui: "0" } },
    });
    const wanted = wantedIni(f.choices);
    assert.equal(wanted.features!.hd_ui, "0");
    const text = applyIni("[Graphics]\r\nmsaa=2\r\nvsync=1\r\n", wanted);
    assert.ok(text.includes("\r\n"));
    assert.equal(iniValue(text, "Graphics", "msaa"), "4");
    assert.equal(iniValue(text, "Graphics", "vsync"), "1");
    assert.equal(iniValue(text, "features", "ts_scripts"), "1");
    assert.ok(iniHasAll(text, wanted));
    assert.ok(!iniHasAll("", wanted));
});

test("the payload list follows game_exe.ps1's deployed files", () => {
    const ps1 = fs
        .readFileSync(path.join(import.meta.dirname, "..", "game", "game_exe.ps1"), "utf-8")
        .replace(/#.*$/gm, "");
    const block = /\$DeployedFiles = @\(([\s\S]*?)\)\s*\n/.exec(ps1)![1]!;
    const names = [...block.matchAll(/'([^']+)'/g)].map((m) => m[1]!.replaceAll("\\", "/"));
    const mine = new Set(PAYLOAD_FILES);
    for (const n of names)
        assert.ok(mine.has(n) || RETIRED.includes(n), `${n} is in game_exe.ps1 but not in payload.ts`);
    for (const n of mine)
        assert.ok(n === "thug2-decomp.exe" || names.includes(n), `${n} is in payload.ts but not in game_exe.ps1`);
});

test("the port games match import_levels.ts's table", async () => {
    const { GAMES } = await import("../pipeline/editor_import/import_levels.ts");
    const { PORT_TOOLS } = await import("./steps.ts");
    for (const [game, info] of Object.entries(GAMES))
        assert.deepEqual(
            {
                tool: PORT_TOOLS[game as keyof typeof PORT_TOOLS].tool,
                option: PORT_TOOLS[game as keyof typeof PORT_TOOLS].option,
                staging: PORT_TOOLS[game as keyof typeof PORT_TOOLS].staging,
            },
            { tool: info.tool, option: info.option, staging: info.staging },
        );
});

test("the command line's choices: games detected, levels checked", async () => {
    const f = fixture();
    const asked: string[][] = [];
    const run: ToolRun = async (_script, args) => {
        asked.push(args);
        const game = "game\tthps3\tTHPS3\t/g/thps3\n";
        const levels =
            "level\tFoun\tFoundry\tx\tdefault\t-\t-\nlevel\tCan\tCanada\tx\tdefault\t-\t-\nlevel\tSk3Ed\tPark\tx\t-\t-\t-\n";
        return args[0] === "detect" ? game : game + levels;
    };
    const base = {
        source: f.choices.source,
        dest: f.choices.dest,
        payload: f.choices.payload!,
        toolsRoot: f.choices.toolsRoot,
    };
    const r = await resolveChoices({ ...base, port: ["/g/thps3"], levels: ["thps3=foun"] }, run);
    assert.deepEqual(r.choices.ports, [{ game: "thps3", folder: "/g/thps3", levels: ["Foun"] }]);
    assert.equal(r.levelCounts.thps3, 2);
    assert.equal(asked[0]![0], "detect");
    await assert.rejects(
        resolveChoices({ ...base, port: ["thps3=/g/thps3"], levels: ["thps3=Nope"] }, run),
        /no level Nope/,
    );
    await assert.rejects(resolveChoices({ ...base, levels: ["thps3=Foun"] }, run), /no --port/);
    await assert.rejects(resolveChoices({ ...base, payload: f.choices.source }, run), /no thug2-decomp\.exe/);
    assert.equal((await resolveChoices(base, run)).choices.uiUpscale, false, "off by default");
    assert.equal((await resolveChoices({ ...base, uiUpscale: true }, run)).choices.uiUpscale, true);
});

test("the lock keeps a second run out; a dead run's lock is replaced", () => {
    const dest = fresh("lock");
    const release = lock(dest);
    // (this process holds it: the same pid may take it again, as a resumed run in one process would)
    release();
    const dead = spawnSync(process.execPath, ["-e", "0"]);
    put(path.join(dest, "thug2-decomp-install", "install.lock"), JSON.stringify({ pid: dead.pid ?? 99999999 }));
    lock(dest)();
    put(path.join(dest, "thug2-decomp-install", "install.lock"), JSON.stringify({ pid: process.ppid }));
    assert.throws(() => lock(dest), /another install run/);
});

test("manifests: a changed, added or removed file is found", () => {
    const dir = fresh("m");
    put(path.join(dir, "a.txt"), "a");
    put(path.join(dir, "d", "b.txt"), "b");
    const m1 = buildManifest(dir);
    put(path.join(dir, "a.txt"), "A");
    fs.rmSync(path.join(dir, "d", "b.txt"));
    put(path.join(dir, "c.txt"), "c");
    assert.deepEqual(diffManifests(m1, buildManifest(dir)), ["changed: a.txt", "removed: d/b.txt", "added: c.txt"]);
});

// A vanilla manifest made from the fixture's own source, plus what a PartyMod-era install had besides.
function referenceManifest(
    f: Fixture,
    extra: Record<string, { size: number; sha256: string; kind: string }> = {},
): string {
    const entries: Record<string, { size: number; sha256: string; kind: string }> = {};
    for (const [rel, v] of Object.entries(buildManifest(f.choices.source).files)) {
        if (!rel.startsWith("Game/")) continue;
        const inside = rel.slice("Game/".length);
        if (inside.toLowerCase() === "thug2.exe") continue;
        entries[inside] = { size: v.size, sha256: v.sha256, kind: "game" };
    }
    const file = path.join(path.dirname(f.choices.dest), "manifest.json");
    fs.writeFileSync(file, JSON.stringify({ manifest: { ...entries, ...extra } }));
    return file;
}

const ABSENT = { size: 1, sha256: "0".repeat(64) };

test("source check: extra and changed files, an unknown exe and missing files the game doesn't need are warnings", async () => {
    const f = fixture();
    const manifest = referenceManifest(f, {
        "SDL2.dll": { ...ABSENT, kind: "partymod" },
        "gamecontrollerdb.txt": { ...ABSENT, kind: "partymod" },
        "binkw32.dll": { ...ABSENT, kind: "game" },
    });
    put(path.join(f.choices.source, "Game", "Data", "movies", "demo_1.bik"), "demo");
    put(path.join(f.choices.source, "Game", "Data", "levels", "x.txt"), "y".repeat(1000)); // changed after the manifest
    const { events, emit } = collect();
    assert.equal(await run({ ...f.choices, manifest }, emit, reserve), EXIT.ok);
    const warnings = events.filter((e) => e.step === "check-source" && e.status === "warn").map((e) => e.message);
    assert.ok(warnings.some((w) => /THUG2\.exe: an executable this project does not know|THUG2\.exe/.test(w)));
    assert.ok(warnings.some((w) => w === "changed: Data/levels/x.txt"));
    assert.ok(warnings.some((w) => w === "extra: Data/movies/demo_1.bik"));
    assert.ok(warnings.some((w) => w === "missing (not needed): SDL2.dll"));
    assert.ok(warnings.some((w) => w === "missing (not needed): binkw32.dll"));
});

test("source check: a missing game data file is an error, without --strict-source too", async () => {
    const f = fixture();
    const manifest = referenceManifest(f, { "Data/levels/gone.qb": { ...ABSENT, kind: "game" } });
    const { events, emit } = collect();
    assert.equal(await run({ ...f.choices, manifest }, emit, reserve), EXIT.failed);
    const failed = events.find((e) => e.step === "check-source" && e.status === "failed")!;
    assert.match(failed.message, /missing: Data\/levels\/gone\.qb/);
    assert.ok(!fs.existsSync(path.join(f.choices.dest, "Game")), "nothing copied");
    // (the failed check is made again, not taken for done)
    assert.equal(await run({ ...f.choices, manifest }, () => {}, reserve), EXIT.failed);
    // the file is there after all: the next run goes through
    put(path.join(f.choices.source, "Game", "Data", "levels", "gone.qb"), "q");
    const again = referenceManifest(f, { "Data/levels/gone.qb": { ...ABSENT, kind: "game" } });
    assert.equal(
        await run({ ...f.choices, manifest: again }, () => {}, reserve),
        EXIT.ok,
        "its hash differs: only a warning",
    );
});

test("source check: --strict-source also makes a changed file an error", async () => {
    const f = fixture();
    const manifest = referenceManifest(f);
    put(path.join(f.choices.source, "Game", "Data", "levels", "x.txt"), "z".repeat(1000));
    const { events, emit } = collect();
    assert.equal(await run({ ...f.choices, manifest, strictSource: true }, emit, reserve), EXIT.failed);
    assert.match(events.find((e) => e.status === "failed")!.message, /changed: Data\/levels\/x\.txt/);
});

test("source check: what the game needs is kind game under Data, nothing else", () => {
    assert.equal(needed("Data/pre/qb_scripts.prx", { size: 1, sha256: "", kind: "game" }), true);
    assert.equal(needed("data/movies/bik/intro.bik", { size: 1, sha256: "", kind: "game" }), true);
    assert.equal(needed("binkw32.dll", { size: 1, sha256: "", kind: "game" }), false);
    assert.equal(needed("SDL2.dll", { size: 1, sha256: "", kind: "partymod" }), false);
    assert.equal(needed("Data/x", { size: 1, sha256: "", kind: "exe" }), false);
});

test("defaults: surface maps and building relief on, with their opt-outs; the UI upscale off", async () => {
    const f = fixture();
    const base = {
        source: f.choices.source,
        dest: f.choices.dest,
        payload: f.choices.payload!,
        toolsRoot: f.choices.toolsRoot,
    };
    const none: ToolRun = async () => "";
    const d = (await resolveChoices(base, none)).choices;
    assert.deepEqual([d.surfaceMaps, d.buildingRelief, d.uiUpscale], [true, true, false]);
    const o = (await resolveChoices({ ...base, noSurfaceMaps: true, noBuildingRelief: true }, none)).choices;
    assert.deepEqual([o.surfaceMaps, o.buildingRelief], [false, false]);
    const ids = (c: Choices): string[] =>
        buildSteps(c, { sourceBytes: 1, archiveBytes: 1, sourceRel: "Game" }).map((s) => s.id);
    assert.ok(ids(d).includes("surface-maps") && ids(d).includes("building-relief"));
    assert.ok(!ids(o).includes("surface-maps") && !ids(o).includes("building-relief"));
});

test("--ui-upscale: the fetch is a network step; offline it is blocked and the overlay waits", async () => {
    const f = fixture();
    const { events, emit } = collect();
    assert.equal(await run({ ...f.choices, uiUpscale: true }, emit, reserve), EXIT.incomplete);
    assert.deepEqual(statusOf(events, "ui-upscaler"), ["blocked"]);
    assert.deepEqual(statusOf(events, "overlay"), ["skipped"]);
    assert.ok(!f.calls().some((c) => c.tool === "fetch.ts" || c.tool === "make_menu_level.ts"));
    const plan = planReport(
        prepare({ ...f.choices, uiUpscale: true }, () => {}),
        0,
    );
    assert.equal(plan.rows.find((r) => r.id === "ui-upscaler")!.network, true);
    assert.equal(plan.rows.find((r) => r.id === "overlay")!.network, false);
});

test("Anteara Mod: without it in the tools root the overlay step fails", async () => {
    const f = fixture();
    fs.rmSync(path.join(f.choices.toolsRoot, "tools", "anteara"), { recursive: true });
    const { events, emit } = collect();
    assert.equal(await run(f.choices, emit, reserve), EXIT.failed);
    assert.match(events.find((e) => e.status === "failed")!.message, /Anteara Mod is missing/);
});

test("the upscaler's release name is the converters' pinned one", async () => {
    const core = await import("thug2-level-converter-core/level_port/hd_textures.ts");
    assert.equal(UPSCALER_RELEASE, core.TOOL_RELEASE);
});
