import assert from "node:assert/strict";
import { test } from "node:test";
import { segmentsOf, sharedMarks, tableOf } from "./pass_segments.ts";

const report = (a: number, b: number): string =>
    `gpu passes: 300 frames timed (own time)\ngpu pass: the Gpu: pass A ${a + 1} ms (own ${a}) a frame, 1.00 calls a frame\n` +
    `gpu pass: the Gpu: pass B ${b} ms (own ${b}) a frame, 1.00 calls a frame\n`;
const kLog =
    `${report(9, 9)}automation: echo seg base\nautomation: echo seg base -> seg base\n${report(5, 5)}${report(1, 2)}${report(3, 2)}` +
    `automation: echo seg cut\n${report(7, 7)}${report(1, 0.5)}` +
    `automation: echo seg base\n${report(8, 8)}${report(4, 2)}automation: echo seg end\n${report(6, 6)}`;

test("segments: each one's reports after the skipped ones, a repeated segment's runs averaged", () => {
    const segments = segmentsOf(kLog, 1);
    assert.deepEqual(
        segments.map((s) => [s.name, s.runs, s.reports]),
        [
            ["base", 2, 3],
            ["cut", 1, 1],
        ],
    );
    const base = segments[0]!;
    // (run 1: A (1 + 3) / 2 = 2, B 2; run 2: A 4, B 2)
    assert.equal(base.passes.get("the Gpu: pass A"), 3);
    assert.equal(base.passes.get("the Gpu: pass B"), 2);
    assert.deepEqual(base.totals, [4, 6]);
    assert.equal(segments[1]!.passes.get("the Gpu: pass B"), 0.5);
});

test("the table: the passes by the baseline's time, the sum and its difference", () => {
    const lines = tableOf(segmentsOf(kLog, 1), 0.05, "base");
    assert.match(lines[1]!, /^all passes\s+5\.00\s+1\.50$/);
    assert.match(lines[2]!, /less base\s+0\.00\s+-3\.50$/);
    assert.match(lines[3]!, /4\.0-6\.0\s+1 rep$/);
    assert.match(lines[4]!, /^the Gpu: pass A\s+3\.00\s+1\.00$/);
    assert.deepEqual(tableOf([], 0.05, undefined).length, 1);
});

test("a segment during which another program drew on the GPU is left out", () => {
    const shared = sharedMarks("18:00:00,99,9000,60,2800,220.1,1,\n18:00:05,99,9000,60,2800,220.1,3,other_check\n");
    assert.deepEqual([...shared], [3]);
    const segments = segmentsOf(kLog, 1, shared);
    assert.deepEqual(
        segments.map((s) => [s.name, s.runs, s.reports]),
        [
            ["base", 1, 2],
            ["cut", 1, 1],
        ],
    );
});
