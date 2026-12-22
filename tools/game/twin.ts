// NOT ORIGINAL - a twin session (tools/physrec/README.md "Twin sessions"): the original THUG1 and our game started
// together, playing one pad - each sim frame's pad handed from ours to THUG1 for the same frame, the random streams
// seeded the same on both, a trace from each for tools/physrec/twin_compare.ts.
//
//   node tools/game/twin.ts [--game <folder>] [--thug1 <copy>] [--level nj] [--thug1-level load_nj] [--career]
//        [--session <name>] [--seed <n>] [--rng keyed|frame|epoch|off] [--calls <list>] [--record <file>] [--replay <file>]
//        [--size 1280x720] [--thug1-sound] [--recorder <folder>]
//
// THUG1 runs from a copy (--thug1, default C:\Games\THUG1-twin - made from C:\Games\THUG1\Game the first time, or
// --thug1-source): its partymod.ini is set windowed at --size and the recorder (tools/physrec/build_recorder.cmd's
// out\physrec\recorder) is put in it at its entry point with the twin's physrec-twin.ini. THUG1.exe's own install is
// only read. Ours (--game, default C:\Games\THUG2) starts with -twin and -level. Both go straight into their level in
// free skate (--career: THUG1 in career mode; ours still free skate - start our THUG1 career by hand). Play in our
// window (a pad works in either: ours reads it in the background too); THUG1 takes our pad each frame. The traces:
// <game>\twin-ours.trace and <thug1 copy>\twin\twin-thug1.trace; then
//   node tools/physrec/twin_compare.ts <thug1 trace> <ours trace>
// Refuses when either game already runs from its folder. Nothing goes online.

import { execFileSync } from "node:child_process";
import * as fs from "node:fs";
import * as path from "node:path";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { clearAutomationFiles, launchExeOrError, resolveGameFolder, runningGames } from "./edit_level.ts";
import { ensureWorkspaceMuted, isWorkspace, setIniValue } from "./workspace_ini.ts";

const USAGE = `usage: twin.ts [--game GAME] [--thug1 COPY] [--thug1-source FOLDER] [--level LEVEL] [--thug1-level LOAD]
  [--career] [--session NAME] [--seed N] [--rng keyed|frame|epoch|off] [--calls LIST] [--record FILE] [--replay FILE]
  [--size WxH] [--thug1-sound] [--recorder FOLDER]

Start the original THUG1 and our game side by side, one pad for both, each writing a trace.`;

// The recorder's ini for the THUG1 side.
export function twinIni(o: {
    level: string;
    gameType: string;
    outDir: string;
    session: string;
    seed: number;
    rng: string;
    calls: string;
    mute: boolean;
    windowDisplay: number;
}): string {
    return [
        "; written by tools/game/twin.ts - the twin session's THUG1 side (tools/physrec/README.md)",
        "[physrec]",
        `out_dir=${o.outDir}`,
        `level=${o.level}`,
        `game_type=${o.gameType}`,
        "record=hotkey",
        `mute=${o.mute ? 1 : 0}`,
        `window_display=${o.windowDisplay}`,
        "skip_movies=1",
        "",
        "[twin]",
        "on=1",
        `session=${o.session}`,
        `seed=${o.seed}`,
        `rng=${o.rng}`,
        ...(o.calls ? [`calls=${o.calls}`] : []),
        "",
    ].join("\r\n");
}

// partymod.ini set windowed at the size (its other settings kept).
export function windowedPartymod(text: string, width: number, height: number): string {
    let out = setIniValue(text, "Graphics", "Windowed", "1");
    out = setIniValue(out, "Graphics", "Borderless", "0");
    out = setIniValue(out, "Graphics", "ResolutionX", String(width));
    return setIniValue(out, "Graphics", "ResolutionY", String(height));
}

// A program started on its own (PowerShell's Start-Process: it outlives this script and the console it came from), with
// these variables added to its environment: its process id.
export function startDetached(exe: string, args: string[], cwd: string, env: Record<string, string>): string {
    const quote = (text: string) => `'${text.replace(/'/g, "''")}'`;
    const list = args.map((a) => quote(/[\s"]/.test(a) ? `"${a.replace(/"/g, '\\"')}"` : a)).join(",");
    const script =
        `$p = Start-Process -FilePath ${quote(exe)} -WorkingDirectory ${quote(cwd)}` +
        `${args.length ? ` -ArgumentList @(${list})` : ""} -PassThru; $p.Id`;
    return execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", script], {
        encoding: "utf8",
        env: { ...process.env, ...env },
    }).trim();
}

function main(): number {
    const { values } = parseCli(USAGE, {
        options: {
            game: { type: "string", default: "C:\\Games\\THUG2" },
            thug1: { type: "string", default: "C:\\Games\\THUG1-twin" },
            "thug1-source": { type: "string", default: "C:\\Games\\THUG1\\Game" },
            level: { type: "string", default: "nj" },
            "thug1-level": { type: "string", default: "load_nj" },
            career: { type: "boolean" },
            session: { type: "string", default: "default" },
            seed: { type: "string", default: "12345" },
            rng: { type: "string", default: "keyed" },
            calls: { type: "string" },
            record: { type: "string" },
            replay: { type: "string" },
            size: { type: "string", default: "1280x720" },
            "thug1-sound": { type: "boolean" },
            recorder: { type: "string" },
        },
    });
    const size = /^(\d+)x(\d+)$/.exec(values.size);
    if (!size) exitWith(`--size ${values.size}: WxH`);
    if (!["keyed", "frame", "epoch", "off"].includes(values.rng))
        exitWith(`--rng ${values.rng}: keyed, frame, epoch or off`);
    const recorder = values.recorder ?? path.join(import.meta.dirname, "..", "..", "out", "physrec", "recorder");
    const inject = path.join(recorder, "physrec_inject.exe");
    if (!fs.existsSync(inject) || !fs.existsSync(path.join(recorder, "physrec_hook.dll")))
        exitWith(`no recorder in ${recorder} - tools\\physrec\\build_recorder.cmd builds it`);
    const game = resolveGameFolder(values.game);
    const found = launchExeOrError(values.game, game);
    if ("error" in found) exitWith(found.error);
    const thug1 = path.resolve(values.thug1);
    const source = path.resolve(values["thug1-source"]);
    if (thug1.toLowerCase() === source.toLowerCase()) exitWith("--thug1 must be a copy, not THUG1's own folder");
    const running = runningGames();
    const from = (folder: string) =>
        running.some((p) => p === null || path.dirname(path.resolve(p)).toLowerCase() === folder.toLowerCase());
    if (from(game)) exitWith(`THUG2 IS ALREADY RUNNING FROM ${game} - not started; close it first`);
    if (!fs.existsSync(path.join(thug1, "THUGPM.exe"))) {
        if (!fs.existsSync(path.join(source, "THUGPM.exe")))
            exitWith(`no THUGPM.exe (THUG1's PartyMod build) in ${source} - --thug1-source`);
        print(`copying ${source} to ${thug1} (once)...`);
        fs.cpSync(source, thug1, { recursive: true });
    }
    const partymod = path.join(thug1, "partymod.ini");
    const [, width, height] = size.map(Number) as [number, number, number];
    fs.writeFileSync(
        partymod,
        windowedPartymod(fs.existsSync(partymod) ? fs.readFileSync(partymod, "utf8") : "", width, height),
    );
    const outDir = path.join(thug1, "twin");
    fs.mkdirSync(outDir, { recursive: true });
    const workspace = isWorkspace(game);
    const ini = path.join(thug1, "physrec-twin.ini");
    fs.writeFileSync(
        ini,
        twinIni({
            level: values["thug1-level"],
            gameType: values.career ? "career" : "freeskate",
            outDir,
            session: values.session,
            seed: Number(values.seed),
            rng: values.rng,
            calls: values.calls ?? "",
            mute: !values["thug1-sound"] || workspace,
            windowDisplay: workspace ? 2 : 0,
        }),
    );
    if (workspace && ensureWorkspaceMuted(game))
        print("a workspace: [features] mute_audio=1 (its games always run muted)");
    clearAutomationFiles(game);
    const ourArgs = ["-twin", "-twin-session", values.session, "-twin-seed", values.seed, "-twin-rng", values.rng];
    // (the game's command line is kept short: the traced commands' default list is both games' own - twin_channel.h)
    if (values.calls) ourArgs.push("-twin-calls", values.calls);
    ourArgs.push("-level", values.level);
    if (values.record) ourArgs.push("-twin-record", path.resolve(values.record));
    if (values.replay) ourArgs.push("-twin-replay", path.resolve(values.replay));
    // (ours first: it makes the shared memory with the session's seed; a pad read in the background too)
    const ours = startDetached(found.exe, ourArgs, game, { SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS: "1" });
    const original = startDetached(inject, [path.join(thug1, "THUGPM.exe"), "--ini", ini, "--at-entry"], thug1, {
        SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN: workspace ? "1" : "0",
    });
    print(`started ours: ${found.exe} ${ourArgs.join(" ")} (pid ${ours})`);
    print(
        `started THUG1: ${path.join(thug1, "THUGPM.exe")} with the recorder (${ini}; pid ${original} - the injector)`,
    );
    print("the traces, once you have played:");
    print(
        `  node tools/physrec/twin_compare.ts "${path.join(outDir, "twin-thug1.trace")}" "${path.join(game, "twin-ours.trace")}" --names "${path.join(game, "thug2-decomp-thug1")}"`,
    );
    print(`logs: ${path.join(game, "thug2-decomp.log")} and ${path.join(outDir, "physrec_hook.log")}`);
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
