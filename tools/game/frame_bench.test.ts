import assert from "node:assert/strict";
import { test } from "node:test";
import {
    budgetOf,
    drawnSizeOf,
    kMeasureBegin,
    kMeasureEnd,
    measured,
    parseFrames,
    parseSamples,
    passTimes,
    percentile,
    renderSizeOf,
    scenario,
    spotScenario,
    summarise,
} from "./frame_bench.ts";
import { kSceneSpots } from "./scene_bias.ts";

// A run: two loading loops, then four measured loops (skip 1) - drawn, drawn, skipped, drawn - and the closing five.
const loop = (f: number, d: number, l: number, t: number, w: number, p: number[]): string =>
    JSON.stringify({ f, d, l, t, w, p });
const FRAMES = [
    JSON.stringify({ phases: ["pace", "logic"] }),
    loop(1, 1, 1, 100, 100, [0, 50]),
    loop(2, 1, 1, 100, 100, [0, 50]),
    loop(3, 1, 0, 16, 10, [6, 2]), // (skipped: the settle loop)
    JSON.stringify({ phases: ["pace", "logic", "render"] }),
    loop(4, 1, 0, 20, 18, [2, 3, 12]),
    loop(5, 1, 0, 16, 12, [4, 2, 8]),
    loop(6, 0, 0, 14, 4, [10, 2, 0]),
    loop(7, 1, 0, 40, 38, [2, 6, 30]),
    ...[8, 9, 10, 11, 12].map((f) => loop(f, 1, 0, 16, 10, [6, 2, 2])),
    '{"f":13,"d"', // (cut off when the game closed)
].join("\n");

test("frames.jsonl parsed: the phases' names (the last list), each loop", () => {
    const frames = parseFrames(FRAMES);
    assert.deepEqual(frames.phases, ["pace", "logic", "render"]);
    assert.equal(frames.loops.length, 12);
    assert.equal(frames.loops[0]!.loading, true);
    assert.equal(frames.loops[5]!.drawn, false);
});

test("the loops measured: after the last loading loop and the skip, without the closing five", () => {
    const loops = measured(parseFrames(FRAMES), 1);
    assert.deepEqual(
        loops.map((l) => l.frame),
        [4, 5, 6, 7],
    );
});

test("the summary: drawn frames' spacing (a skipped loop's time added to the next), work, hitches, phases", () => {
    const s = summarise(parseFrames(FRAMES), 1);
    assert.equal(s.loops, 4);
    assert.equal(s.drawn, 3);
    // spacing: frame 5 16 ms after 4, frame 7 14 + 40 after 5
    assert.equal(s.interval, (16 + 54) / 2);
    assert.equal(s.worst, 54);
    assert.equal(s.hitches, 1);
    assert.equal(s.work, (18 + 12 + 38) / 3);
    assert.equal(s.drawnPhases.render, (12 + 8 + 30) / 3);
    assert.equal(s.skippedPhases.pace, 10);
    assert.ok(Math.abs(s.fps - 3 / 0.09) < 1e-9);
});

test("the frames presented: their spacing and how far the motion each shows is off it", () => {
    // (three loops' presents - one with a render-only frame too: at 0, 24, 48, 72 ms showing 0, 24, 55, 72)
    const row = (f: number, s: [number, number][]): string =>
        JSON.stringify({ f, d: 1, l: 0, t: 24, w: 24, p: [0], s });
    const text = [
        JSON.stringify({ phases: ["pace"] }),
        JSON.stringify({ f: 1, d: 1, l: 1, t: 10, w: 10, p: [0] }),
        row(2, [[1000, 500]]),
        row(3, [
            [1024, 524],
            [1048, 555],
        ]),
        row(4, [[1072, 572]]),
        ...[5, 6, 7, 8, 9].map((f) => row(f, [])),
    ].join("\n");
    const s = summarise(parseFrames(text), 0);
    assert.equal(s.presented, 4);
    assert.equal(s.spacing50, 24);
    // off by 0, 7, 7 (sorted 0, 7, 7: the median 7)
    assert.equal(s.motionOff50, 7);
    assert.equal(s.motionOff99, 7);
});

test("percentile: the value at p of the sorted list", () => {
    assert.equal(percentile([5, 1, 4, 2, 3], 0.5), 3);
    assert.equal(percentile([5, 1, 4, 2, 3], 0.99), 4);
    assert.equal(percentile([], 0.99), 0);
});

test("samples.txt parsed: the total, each phase / function's counts (the exe's own column optional)", () => {
    const text = [
        "# 120 samples of the main thread; phase\tmodule\trva\town\tinclusive\texe own",
        "logic\tthug2-decomp.exe\t780E80\t10\t40\t12",
        "hitch logic\tntdll.dll\t1623C0\t3\t3",
    ].join("\n");
    const { total, samples } = parseSamples(text);
    assert.equal(total, 120);
    assert.equal(samples.length, 2);
    assert.deepEqual(samples[0], {
        phase: "logic",
        module: "thug2-decomp.exe",
        rva: 0x780e80,
        own: 10,
        inclusive: 40,
        exeOwn: 12,
    });
    assert.equal(samples[1]!.exeOwn, 0);
});

test("the scenario: the level waited for, a five-second step per five seconds asked, then quit", () => {
    const commands = scenario("BO", 10);
    assert.equal(commands[0], "waitfor level BO 300");
    assert.equal(commands.filter((c) => c.startsWith("hold up")).length, 2);
    assert.equal(commands.at(-1), "quit");
});

test("(round PERF) a spot's bench: the time of day, seeded, placed, held, warmed up, then measured between the marks", () => {
    const spot = kSceneSpots.find((s) => s.name === "no")!;
    const commands = spotScenario(spot, "night", 20);
    assert.equal(commands[0], "waitfor level no 600");
    assert.ok(commands.includes("console rt tod night"));
    assert.ok(commands.some((c) => c.startsWith("console seed ")));
    const begin = commands.indexOf(`echo ${kMeasureBegin}`);
    assert.ok(commands.slice(0, begin).some((c) => c.startsWith("camera ")));
    assert.equal(commands[begin + 1], "wait 1200");
    assert.equal(commands[begin + 2], `echo ${kMeasureEnd}`);
    assert.equal(commands.at(-1), "quit");
});

test("(round PERF) the pass times: the reports inside the marks but the first, weighted by their frames", () => {
    const report = (frames: number, ms: number): string =>
        `gpu passes: ${frames} frames timed (own time)\ngpu pass: the Gpu: stream ${ms} ms (own ${ms}) a frame, 1.00 calls a frame`;
    const log = [
        report(300, 9),
        `automation: echo ${kMeasureBegin}`,
        report(300, 8), // (covers frames before the mark)
        report(300, 2),
        report(100, 6),
        `automation: echo ${kMeasureEnd}`,
        report(300, 9),
    ].join("\n");
    const times = passTimes(log);
    assert.equal(times.frames, 400);
    assert.equal(times.passes.get("the Gpu: stream")!.own, 3);
});

test("(round BUDGET) the settings' render size carried (graphicsOf leaves the window's keys out)", () => {
    const ini = [
        "[Graphics]",
        "ResolutionX=2560",
        "ResolutionY=1440",
        "Windowed=1",
        "rt_gi=1",
        "[Other]",
        "ResolutionX=5",
    ];
    assert.deepEqual(renderSizeOf(ini.join("\n")), { "Graphics.ResolutionX": "2560", "Graphics.ResolutionY": "1440" });
});

test("(round BUDGET) the size a run drew at, from its log", () => {
    const log = [
        "pc: Window: 2560x1440 pixels, display scale 1.00",
        "vulkan: upscaler: DLSS - NVIDIA DLSS Ray Reconstruction (Streamline), 67% of 2560x1440, ...",
    ].join("\n");
    assert.equal(drawnSizeOf(log), "drawn at 2560x1440 (DLSS from 67% of 2560x1440)");
    assert.equal(drawnSizeOf("nothing"), "the size drawn at: not in the log");
});

test("(round BUDGET) a present's budget: rows adding up to the wall time, nested parts and the device apart", () => {
    const phases = ["events", "pace", "logic", "render", "vk_slot_wait", "rt_record", "present", "vk_acquire"];
    phases.push("extra_frame", "gpu");
    // two loops, three presents: 60 ms of wall
    const row = (p: number[], s: [number, number][]): string =>
        JSON.stringify({ f: 1, d: 1, l: 0, t: 30, w: 20, p, s });
    const frames = parseFrames(
        [
            JSON.stringify({ phases }),
            row(
                [1, 5, 4, 10, 2, 3, 1, 0.5, 8, 9],
                [
                    [0, 0],
                    [10, 10],
                ],
            ),
            row([1, 2, 4, 12, 3, 3, 2, 0.5, 0, 9], [[20, 20]]),
        ].join("\n"),
    );
    const b = budgetOf(frames, frames.loops, 7.5);
    assert.equal(b.presents, 3);
    assert.equal(b.wall, 20);
    const total = b.rows.reduce((sum, [, ms]) => sum + ms, 0);
    assert.ok(Math.abs(total - b.wall) < 1e-9);
    const rows = new Map(b.rows);
    assert.equal(rows.get("the step's work (events, system, logic)"), 10 / 3);
    assert.equal(rows.get("waiting for the frame slot - the device (vk_slot_wait)"), 5 / 3);
    // recording: render 22 + present 3 + extra 8 = 33, less the slot waits 5 and the acquires 1
    const record = rows.get("the frames' recording on the CPU (render + present + extra_frame, less the waits)")!;
    assert.ok(Math.abs(record - 27 / 3) < 1e-9);
    assert.deepEqual(b.parts, [["rt_record", 2]]);
    assert.deepEqual(b.device, [
        ["the frame's span on the device (gpu)", 6],
        ["the passes' own times summed (marked work)", 7.5],
    ]);
});
