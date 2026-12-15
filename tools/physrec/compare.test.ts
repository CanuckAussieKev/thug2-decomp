// The physrec comparer (compare.ts) on a recorded run: tools/physrec/fixtures/thps3_ollie.physrec is 41 frames recorded
// in THPS3.exe by the recorder (Foundry, the skater rolling, cross held from frame 10 to 21 - the ollie at frame 22).

import assert from "node:assert/strict";
import * as path from "node:path";
import { test } from "node:test";
import { buttonsText, compareRuns, reportText, stateName, stepOf } from "./compare.ts";
import { type PhysrecRun, parsePhysrec, readPhysrec, writePhysrec } from "./physrec_file.ts";

const FIXTURE = path.join(import.meta.dirname, "fixtures", "thps3_ollie.physrec");

function copyOf(run: PhysrecRun): PhysrecRun {
    return { ...run, header: { ...run.header, game: "THUG2" }, rows: run.rows.map((row) => [...row]) };
}

function setCell(run: PhysrecRun, frame: number, column: string, value: string): void {
    const at = run.columns.indexOf(column);
    assert.ok(at >= 0, column);
    const row = run.rows.find((r) => Number(r[0]) === frame);
    assert.ok(row, `frame ${frame}`);
    row[at] = value;
}

test("the recorded fixture reads: header, columns, 41 frames, the ollie in it", () => {
    const run = readPhysrec(FIXTURE);
    assert.equal(run.header.game, "THPS3");
    assert.equal(run.header.level, "load_foun");
    assert.equal(run.rows.length, 41);
    const state = run.columns.indexOf("state");
    assert.equal(run.rows[20]?.[state], "0");
    assert.equal(run.rows[24]?.[state], "1"); // (in the air after the release)
});

test("a run compared with itself passes", () => {
    const run = readPhysrec(FIXTURE);
    const result = compareRuns(run, copyOf(run));
    assert.equal(result.passed, true);
    assert.equal(result.first, null);
    assert.equal(result.frames, 41);
    assert.match(reportText(result), /PASS/);
});

test("a run replayed in another game type than it was recorded in says so on its verdict line", () => {
    const run = readPhysrec(FIXTURE);
    const original = { ...run, header: { ...run.header, game_type: "freeskate" } };
    const ours = copyOf(run);
    ours.header.game_type = "career";
    const report = reportText(compareRuns(original, ours));
    assert.match(report, /PASS: .* \(NOTE: recorded in freeskate, replayed in career - physrec_mode\)\n$/);
    ours.header.game_type = "freeskate";
    assert.doesNotMatch(reportText(compareRuns(original, ours)), /NOTE/);
    assert.equal(compareRuns(run, copyOf(run)).gameTypes, null); // (neither header has one: not checked)
    // (round PHYS21) a recording without one, ours with one: the verdict says which type ours ran in
    assert.match(
        reportText(compareRuns(run, ours)),
        /\(NOTE: the recording doesn't say its game type, replayed in freeskate - physrec_mode\)\n$/,
    );
});

test("the first frame each field leaves its tolerance, and what the skater was doing then", () => {
    const run = readPhysrec(FIXTURE);
    const ours = copyOf(run);
    // pos.y off by 0.005 from frame 5 (within the default 0.01), by 2 from frame 23; the state late by a frame at 22
    for (let frame = 5; frame <= 40; frame++) {
        const y = Number(run.rows[frame]?.[run.columns.indexOf("pos.y")]);
        setCell(ours, frame, "pos.y", String(y + (frame >= 23 ? 2 : 0.005)));
    }
    setCell(ours, 22, "state", "0");
    const result = compareRuns(run, ours);
    assert.equal(result.passed, false);
    const posY = result.fields.find((f) => f.field === "pos.y");
    assert.equal(posY?.firstFrame, 23);
    assert.equal(posY?.failed, 18);
    const state = result.fields.find((f) => f.field === "state");
    assert.equal(state?.firstFrame, 22);
    assert.match(state?.context ?? "", /original air step 0x004A25A0, ours ground/);
    assert.equal(result.first?.field, "state");
    assert.equal(result.fields.find((f) => f.field === "pos.x")?.firstFrame, null);
    assert.match(reportText(result), /FAIL: the runs part at frame 22: state 1 \/ ours 0/);
});

test("tolerances by field or by name; --fields; frames missing fail", () => {
    const run = readPhysrec(FIXTURE);
    const ours = copyOf(run);
    setCell(ours, 30, "vel.z", "0");
    assert.equal(compareRuns(run, ours).first?.field, "vel.z");
    assert.equal(compareRuns(run, ours, { tolerances: { vel: 1e9 } }).passed, true);
    assert.equal(compareRuns(run, ours, { tolerances: { "vel.z": 1e9 } }).passed, true);
    assert.equal(compareRuns(run, ours, { fields: ["pos"] }).passed, true);
    const short = copyOf(run);
    short.rows = short.rows.slice(0, 30);
    const result = compareRuns(run, short);
    assert.equal(result.missing, 11);
    assert.equal(result.passed, false);
});

test("segments: each one's first failure", () => {
    const run = readPhysrec(FIXTURE);
    const ours = copyOf(run);
    setCell(ours, 3, "vel.x", "999");
    setCell(ours, 35, "pos.z", "0");
    const result = compareRuns(run, ours, { segmentFrames: 20 });
    assert.deepEqual(
        result.segments.map((s) => [s.segment, s.firstFrame, s.firstField]),
        [
            [0, 3, "vel.x"],
            [1, 35, "pos.z"],
            [2, null, null],
        ],
    );
});

test("the file format round-trips; names", () => {
    const run = readPhysrec(FIXTURE);
    assert.deepEqual(parsePhysrec(writePhysrec(run)), run);
    assert.throws(() => parsePhysrec("demo 1\n{}\nframe\n"), /not a physrec file/);
    assert.equal(buttonsText(0x4000 | 0x10), "up+cross");
    assert.equal(stateName(4), "rail");
    assert.equal(stepOf("THPS4", 1), "air step 0x004C0B70");
});
