import assert from "node:assert/strict";
import { test } from "node:test";
import { frameDifferences, originalLabel, readBitFrames, writtenKinds } from "./twin_bits.ts";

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
