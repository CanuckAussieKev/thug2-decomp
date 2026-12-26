import assert from "node:assert/strict";
import { test } from "node:test";
import {
    bitsToFloats,
    frameDifferences,
    objectSplits,
    originalLabel,
    readBitFrames,
    readObjectFrames,
    writtenKinds,
    writtenLabels,
} from "./twin_bits.ts";

test("the K lines' rows and notes read by frame, the notes in the order written", () => {
    const frames = readBitFrames(
        [
            "F 0 5 1 2 3 0000 0 0 v=0,0,0 sticks=80808080",
            "K 0 5 speed_stat=13 pb=3f800000,0,0 ub=0,3f800000,0 fb=0,0,3f800000 vb=cap_in:1,2,3 vb=fsf:4,5,6 " +
                "wa=pos:1,2,3>4,5,6;skatable:1",
            "K 0 5 pb=ffffffff,0,0",
        ].join("\n"),
    );
    const frame = frames.get(5);
    assert.ok(frame);
    assert.equal(frame.rows.get("pb"), "3f800000,0,0");
    assert.deepEqual(
        frame.notes.map((n) => n.kind),
        ["vb", "vb", "wa"],
    );
    assert.equal(frame.notes[1]?.items.get("fsf"), "4,5,6");
    assert.equal(frame.notes[2]?.items.get("pos"), "1,2,3>4,5,6");
});

test("a frame's differences: a row, the n-th note of a kind item by item, a count", () => {
    const [a, b] = ["K 0 1 pb=1,2,3 vb=fsf:1,2,3 vb=x:0", "K 0 1 pb=1,2,4 vb=fsf:1,2,3 vb=x:1 gc=hit:0"].map((t) =>
        readBitFrames(t).get(1),
    );
    assert.ok(a && b);
    assert.deepEqual(frameDifferences(a, b), [
        "pb: T1 1,2,3 / ours 1,2,4",
        "gc: T1 0 notes / ours 1",
        "vb[1].x: T1 0 / ours 1",
    ]);
    assert.deepEqual(frameDifferences(a, a), []);
});

test("the original's label: T1 for THUG1's trace (and an older header), else its game's name (round TWINTH4)", () => {
    assert.equal(originalLabel("# twin-trace 1 game=THUG1 session=s\n"), "T1");
    assert.equal(originalLabel("# twin-trace 1 session=s\n"), "T1");
    assert.equal(originalLabel("# twin-trace 1 game=THPS4 session=s\n"), "THPS4");
    const frames = readBitFrames("K 0 5 pb=1,2,3\n");
    const other = readBitFrames("K 0 5 pb=1,2,4\n");
    assert.deepEqual(frameDifferences(frames.get(5)!, other.get(5)!, "THPS3"), ["pb: THPS3 1,2,3 / ours 1,2,4"]);
});

test("only the note kinds the original writes are compared (round TWINTH7)", () => {
    const original = readBitFrames("K 0 5 gc=hit_at:1,2,3 pb=1,2,3\n");
    const ours = readBitFrames("K 0 5 wa=pos:9 gc=hit_at:1,2,4 vb=cap_in:1 pb=1,2,3\n");
    const kinds = writtenKinds(original);
    assert.deepEqual(kinds, ["gc"]);
    assert.deepEqual(frameDifferences(original.get(5)!, ours.get(5)!, "THPS4", kinds), [
        "gc[0].hit_at: THPS4 1,2,3 / ours 1,2,4",
    ]);
});

test("the O lines by object and frame; where each object's position parts (round TWINTH12)", () => {
    const original = readObjectFrames(
        [
            "O 0 3 0x00000001 3f800000 0 0",
            "O 0 3 0x00000002 0 0 0",
            "O 0 4 0x00000001 3f800000 0 0",
            "O 0 5 0x00000001 40000000 0 0",
            "O 1 5 0x00000001 0 0 0",
        ].join("\n"),
    );
    assert.equal(original.get("0x00000001")?.get(5), "40000000,0,0");
    const ours = readObjectFrames(
        [
            "O 0 4 0x00000001 3f800000 0 0",
            "O 0 5 0x00000001 40400000 0 0",
            "O 0 6 0x00000003 0 0 0",
            "O 0 9 0x00000002 0 0 0",
        ].join("\n"),
    );
    const splits = objectSplits(original, ours);
    assert.deepEqual(
        splits.map((s) => [s.id, s.first, s.before, s.original, s.ours]),
        [
            ["0x00000001", 5, 4, [3, 5], [4, 5]],
            ["0x00000002", undefined, undefined, [3, 3], [9, 9]],
        ],
    );
    assert.deepEqual(bitsToFloats("3f800000,c0000000"), [1, -2]);
});

test("the velocity row vl= compared only where the original writes it (round TWINTH12)", () => {
    const [a, b, c] = ["K 0 1 pb=1,2,3 vl=4,5,6", "K 0 1 pb=1,2,3 vl=4,5,7", "K 0 1 pb=1,2,3"].map((t) =>
        readBitFrames(t).get(1),
    );
    assert.ok(a && b && c);
    assert.deepEqual(frameDifferences(a, b, "THPS4"), ["vl: THPS4 4,5,6 / ours 4,5,7"]);
    assert.deepEqual(frameDifferences(c, b, "T1"), []);
});

test("a labelled note the original never writes is left out before pairing (round TWINTH15)", () => {
    const original = readBitFrames("K 0 5 vb=cap_in:1 vb=gravity:2 pb=1,2,3\n");
    const ours = readBitFrames("K 0 5 vb=cap_in:1 vb=fric:7 vb=gravity:3 pb=1,2,3\n");
    const kinds = writtenKinds(original);
    const labels = writtenLabels(original);
    assert.deepEqual([...labels], ["vb:cap_in", "vb:gravity"]);
    assert.deepEqual(frameDifferences(original.get(5)!, ours.get(5)!, "T1", kinds, labels), [
        "vb[1].gravity: T1 2 / ours 3",
    ]);
});
