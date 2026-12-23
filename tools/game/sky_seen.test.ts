// sky_seen.ts: the poses a place gets and the painted pixels' count.
import assert from "node:assert/strict";
import { test } from "node:test";
import { countPainted, kAside, kKinds, kUnder, plan, posesOf } from "./sky_seen.ts";

test("a place gets six poses: at the eye, under it, beside it and over it", () => {
    const poses = posesOf({ id: "p1", eye: [100, 50, -20], long: [0, -0.1, 1] });
    assert.deepEqual(
        poses.map((p) => p.kind),
        [...kKinds],
    );
    const by = Object.fromEntries(poses.map((p) => [p.kind, p]));
    assert.deepEqual(by.street!.eye, [100, 50, -20]);
    assert.deepEqual(by.under!.eye, [100, 50 - kUnder, -20]);
    assert.equal(by.under!.dir[1], 0);
    assert.ok(by.underup!.dir[1] > 0.4);
    assert.equal(by.above!.eye[1], 50 + kAside);
    assert.ok(by.above!.dir[1] < -0.6);
    // beside: 1500 units along the level perpendicular of the sight line, looking back at the place
    const aside = by.behind!;
    assert.ok(Math.abs(Math.hypot(aside.eye[0] - 100, aside.eye[2] + 20) - kAside) < 1e-6);
    assert.ok(aside.dir[0] * (100 - aside.eye[0]) + aside.dir[2] * (-20 - aside.eye[2]) > 0);
    for (const pose of poses) assert.ok(Math.abs(Math.hypot(...pose.dir) - 1) < 1e-9, pose.name);
});

test("the plan captures each pose as the picture and as the painted view", () => {
    const lines = plan("xx", [{ id: "p1", eye: [0, 0, 0], long: [1, 0, 0] }], "tag", 30);
    assert.equal(lines.filter((l) => l.startsWith("capture 1 tag/p1_")).length, 2 * kKinds.length);
    assert.equal(lines.filter((l) => l === "console set rt_debug_view sky_seen").length, kKinds.length);
    assert.equal(lines.at(-3), "console set rt_debug_view off");
});

test("painted pixels are those the view changed, told by their hue", () => {
    const px = (...values: number[]): Uint8Array => Uint8Array.from(values);
    //           unchanged red   a crack      behind (under a blended floor)  kept          a changed grey
    const off = px(250, 10, 10, 200, 210, 255, 40, 35, 30, /*          */ 255, 255, 255, 10, 10, 10);
    const on = px(250, 10, 10, 255, 20, 20, 70, 130, 60, /*            */ 93, 25, 255, 200, 200, 200);
    assert.deepEqual(countPainted(off, on), { crack: 1, behind: 1, kept: 1 });
});
