import assert from "node:assert/strict";
import { test } from "node:test";
import { padBytes, padsFromTrace } from "./twin_pads.ts";

test("a trace's F line rebuilt into the record's 21 control bytes (buttons clear while down, full pressure)", () => {
    // neutral: the buttons' bytes all up, sticks centred
    assert.equal(
        padBytes(0, "80808080")
            .map((b) => b.toString(16).padStart(2, "0"))
            .join(""),
        "0070ffff8080808000000000000000000000000000",
    );
    // cross down (the low byte's bit 6 = the wire word's bit 14): its bit cleared, its pressure (byte 14) full
    const cross = padBytes(0x4000, "7f7f7fff");
    assert.equal(cross[3], 0xbf);
    assert.equal(cross[14], 0xff);
    assert.deepEqual(cross.slice(4, 8), [0x7f, 0x7f, 0x7f, 0xff]);
    // up on the d-pad (the high byte's bit 4) and the white button (bit 17)
    const up = padBytes(0x20010, "80808080");
    assert.equal(up[2], 0xef);
    assert.equal(up[10], 0xff);
    assert.equal(up[20], 2);
});

test("only sim frames' F lines become P lines, keyed by the trace's epoch and frame", () => {
    const lines = padsFromTrace(
        [
            "# twin-trace 1 game=ours",
            "E 1 2 synced level=0xf6c822d4 pass=301",
            "F 1 276 2628.71 149.769 4018.7 5000 0 0 v=-529.55,500,-32.3727 sticks=7f7f7f00",
            "K 1 276 speed_stat=13",
            "F -1 -1 0 0 0 0000 0 0 v=0,0,0 sticks=80808080",
        ].join("\n"),
    );
    assert.equal(lines.length, 2);
    assert.equal(lines[1], "P 1 276 0070ffaf7f7f7f0000000000ff00ff000000000000");
});
