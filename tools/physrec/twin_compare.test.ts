// The twin session's comparer (twin_compare.ts) on two small traces in the format both games write.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { encodePng } from "../pbr_maps/png.ts";
import {
    compareScores,
    compareTraces,
    composePair,
    decodeShotName,
    findShots,
    pairShots,
    parseTrace,
    reportText,
} from "./twin_compare.ts";

const THUG1 = [
    "# twin-trace 1 game=THUG1 session=t seed=1 rng=frame calls=Goal*",
    "E 0 1 synced level=0x11111111 pass=10",
    "F 0 0 1 2 3 0000 0 0",
    "S 0 0 0xAAAA0001 0x00000000 {}",
    "F 0 1 1 2 4 0040 1 0",
    "C 0 1 GoalManager_ActivateGoal {0x12345678=#0x00000001}",
    "F 0 2 1 2 5 0040 0 0",
    "S 0 2 0xaaaa0003 0x00000000 {}",
].join("\n");

const OURS = [
    "# twin-trace 1 game=ours session=t seed=1 rng=frame calls=Goal*",
    "N 0xaaaa0001 start_goal",
    "E 0 1 synced level=0x11111111 pass=12",
    "F 0 0 1 2 3 0000 0 0",
    "F 0 1 1 2 4 0040 1 0",
    "S 0 1 0xaaaa0001 0x00000000 {}",
    "C 0 1 GoalManager_ActivateGoal {0x12345678=#0x00000002}",
    "F 0 2 1 2 9 0000 0 0",
    "S 0 2 0xaaaa0004 0x00000000 {}",
].join("\n");

test("the traces read: epochs, frames, events, names", () => {
    const trace = parseTrace(OURS);
    assert.equal(trace.header.game, "ours");
    assert.deepEqual(trace.epochs, [{ index: 0, seq: 1, synced: true, level: "0x11111111" }]);
    assert.equal(trace.frames.size, 3);
    assert.equal(trace.events.length, 3);
    assert.equal(trace.names.get("0xaaaa0001"), "start_goal");
    assert.equal(trace.events[1]?.name, "GoalManager_ActivateGoal");
});

test("events match within the window; the others are reported with the frame's context", () => {
    const result = compareTraces(parseTrace(THUG1), parseTrace(OURS));
    assert.equal(result.epochs.length, 1);
    const epoch = result.epochs[0]!;
    assert.equal(epoch.matched, 2); // (the script a frame later, the command - checksum case ignored)
    assert.equal(epoch.onlyThug1, 1);
    assert.equal(epoch.onlyOurs, 1);
    assert.equal(epoch.buttonsDiffer, 1);
    assert.equal(epoch.firstButtonsDiffer, 2);
    assert.equal(epoch.maxDrift, 4);
    assert.equal(result.passed, false);
    assert.deepEqual(
        result.divergences.map((d) => d.what),
        ["only in THUG1", "only in ours"],
    );
    assert.match(reportText(result), /4\.0 apart/);
});

test("--params reports matched events whose parameters differ; --ignore drops events", () => {
    const result = compareTraces(parseTrace(THUG1), parseTrace(OURS), { params: true, ignore: /^0xaaaa000[34]$/ });
    assert.equal(result.divergences.length, 1);
    assert.equal(result.divergences[0]?.what, "params differ");
    assert.equal(result.divergences[0]?.other, "{0x12345678=#0x00000002}");
});

test("draws are compared by consumer, in order: the first that differs, or the counts", () => {
    const thug1 = parseTrace(
        `${THUG1}\nD 0 0 0xaaaa0001 0x00000010 0 100 17\nD 0 1 0xaaaa0001 0x00000010 0 100 5\nD 0 1 0x00000000 0x00000020 0 8 3`,
    );
    const ours = parseTrace(
        `${OURS}\nD 0 0 0xaaaa0001 0x00000010 0 100 17\nD 0 0 0x00000000 0xffffffff 0 4 1\n` +
            "D 0 1 0xaaaa0001 0x00000010 0 100 6\nD 0 1 0x00000000 0x00000020 0 8 3",
    );
    const result = compareTraces(thug1, ours);
    assert.equal(result.epochs[0]?.consumers, 3);
    assert.equal(result.epochs[0]?.consumersDiffer, 2);
    assert.deepEqual(
        result.draws.map((d) => [d.frame, d.consumer, d.what]),
        [
            [0, "(no script) on (no object)", "THUG1 drew 0, ours 1 (the first 0 the same)"],
            [1, "start_goal on 0x00000010", "draw 2 (THUG1 frame 1, ours 1): THUG1 5 of 100, ours 6 of 100"],
        ],
    );
});

test("an epoch only one game ran is listed, not compared", () => {
    const result = compareTraces(parseTrace(`${THUG1}\nE 1 5 alone level=0x2 pass=99`), parseTrace(OURS));
    assert.deepEqual(result.alone, [{ side: "thug1", seq: 5, level: "0x2" }]);
});

test("velocities (v=) and sticks read; the first frame they part is reported with ours' physics line", () => {
    const t1 = parseTrace(
        [
            "E 0 1 synced level=0x1 pass=1",
            "F 0 0 0 0 0 0000 0 0 v=0,0,0 sticks=80808080",
            "F 0 1 0 0 0 0000 0 0 v=11.7,0,0 sticks=80808000",
            "F 0 2 0.2 0 0 0000 0 0 unsynced v=23.4,0,0 sticks=80808000",
        ].join("\n"),
    );
    const ours = parseTrace(
        [
            "E 0 1 synced level=0x1 pass=1",
            "F 0 0 0 0 0 0000 0 0 v=0,0,0 sticks=80808080",
            "F 0 1 0 0 0 0000 0 0 v=1,0,0 sticks=80808000",
            "K 0 1 speed_stat=5 kick_speed=445 push=664 auto_kick=1 no_kick=0 crouched=0 state=0 can_push=0",
            "F 0 2 0.02 0 0 0000 0 0 v=2,0,0 sticks=80808001",
        ].join("\n"),
    );
    assert.equal(t1.frames.get("0:2")?.unsynced, true);
    assert.deepEqual(t1.frames.get("0:1")?.velocity, [11.7, 0, 0]);
    const result = compareTraces(t1, ours);
    assert.equal(result.epochs[0]?.thug1Unsynced, 1);
    assert.equal(result.epochs[0]?.buttonsDiffer, 1); // (frame 2's sticks)
    assert.equal(result.partings.length, 1);
    assert.equal(result.partings[0]?.frame, 1);
    assert.match(result.partings[0]?.physics ?? "", /can_push=0/);
    assert.match(reportText(result), /velocities part in epoch 1 at frame 1/);
});

test("paired shots: found by name, made side by side, the nearest named in the report", () => {
    const folder = fs.mkdtempSync(path.join(os.tmpdir(), "twin-shots-"));
    try {
        const red = new Uint8Array(4 * 2 * 2).fill(255);
        const blue = new Uint8Array(4 * 3 * 1).fill(128);
        fs.writeFileSync(path.join(folder, "e1_f00300_timer_thug1.png"), encodePng(2, 2, red));
        fs.writeFileSync(path.join(folder, "e1_f00300_timer_ours.png"), encodePng(3, 1, blue));
        fs.writeFileSync(path.join(folder, "e1_f00600_apart_ours.png"), encodePng(3, 1, blue));
        assert.deepEqual(decodeShotName("e1_f00300_timer_ours.png"), {
            epoch: 1,
            frame: 300,
            stem: "e1_f00300_timer",
            side: "ours",
        });
        assert.equal(findShots(folder).length, 2);
        const ours = parseTrace("E 1 7 synced level=0x1 pass=1\nF 1 0 0 0 0 0000 0 0");
        const pairs = pairShots(folder, ours);
        assert.equal(pairs[0]?.seq, 7);
        assert.ok(pairs[0]?.pair && fs.existsSync(pairs[0].pair));
        assert.equal(pairs[1]?.pair, undefined); // (one side only)
        const composed = composePair(fs.readFileSync(pairs[0]!.thug1!), fs.readFileSync(pairs[0]!.ours!));
        assert.equal(composed.readUInt32BE(16), 2 + 8 + 3); // (the IHDR width: both and the gap)
        const t1 = parseTrace("E 1 7 synced level=0x1 pass=1\nF 1 0 0 0 0 0000 0 0\nS 1 0 0xaaaa0001 0x00000000 {}");
        const result = compareTraces(t1, parseTrace("E 1 7 synced level=0x1 pass=1\nF 1 0 0 0 0 0000 0 0"));
        result.shots = pairs;
        assert.match(reportText(result), /\[shots: e1_f00300_timer_pair\.png \(frame 300\)\]/);
    } finally {
        fs.rmSync(folder, { recursive: true, force: true });
    }
});

test("the scores: T lines read by epoch, the first change the games part at reported (round TWIN6)", () => {
    const one = parseTrace("E 0 1 synced level=x\nT 0 10 0 100 0\nT 0 40 68100 0 68100\n");
    const two = parseTrace("E 0 1 synced level=x\nT 0 10 0 100 0\nT 0 41 62454 0 62454\n");
    assert.equal(one.scores?.get(0)?.length, 2);
    assert.deepEqual(compareScores(one.scores!.get(0)!, one.scores!.get(0)!, 1), null);
    const d = compareScores(one.scores!.get(0)!, two.scores!.get(0)!, 1);
    assert.equal(d?.index, 1);
    assert.equal(d?.thug1?.total, 68100);
    assert.equal(d?.ours?.total, 62454);
    const c = compareTraces(one, two);
    assert.equal(c.scores?.length, 1);
    assert.match(reportText(c), /the scores part in epoch 1 at change 1: THUG1 frame 40: total 68100/);
    // (a change a frame apart parts; a line repeating the state - THUG1's epoch-start line - is no change)
    const late = parseTrace("E 0 1 synced level=x\nT 0 0 0 0 0\nT 0 11 0 100 0\nT 0 40 68100 0 68100\n");
    assert.equal(compareScores(one.scores!.get(0)!, late.scores!.get(0)!, 1)?.index, 0);
    const start = parseTrace("E 0 1 synced level=x\nT 0 0 0 0 0\nT 0 10 0 100 0\nT 0 40 68100 0 68100\n");
    assert.equal(compareScores(start.scores!.get(0)!, one.scores!.get(0)!, 1), null);
    // (one game has a change the other hasn't)
    assert.equal(compareScores(one.scores!.get(0)!, one.scores!.get(0)!.slice(0, 1), 1)?.ours, undefined);
});

test("the report names the original game its trace's header gives (round TWINTH4)", () => {
    const thps4 = THUG1.replace("game=THUG1", "game=THPS4");
    const result = compareTraces(parseTrace(thps4), parseTrace(OURS));
    assert.equal(result.original, "THPS4");
    const text = reportText(result);
    assert.match(text, /frames THPS4 3 \/ ours 3/);
    assert.match(text, /only in THPS4/);
    assert.doesNotMatch(text, /THUG1/);
    assert.equal(compareTraces(parseTrace(THUG1), parseTrace(OURS)).original, "THUG1");
    assert.equal(decodeShotName("e0_f00010_start_thps4.png")?.side, "thug1");
    assert.equal(decodeShotName("e0_f00010_start_thps3.png")?.side, "thug1");
});
