// The twin session's comparer (twin_compare.ts) on two small traces in the format both games write.

import assert from "node:assert/strict";
import { test } from "node:test";
import { compareTraces, parseTrace, reportText } from "./twin_compare.ts";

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
