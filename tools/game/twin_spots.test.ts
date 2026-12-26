// NOT ORIGINAL - tests of tools/game/twin_spots.ts's pure parts (no game).

import assert from "node:assert/strict";
import { test } from "node:test";
import {
    cameraCommand,
    compareObjects,
    differences,
    headingTowards,
    iniSection,
    type OriginalRecord,
    overLimits,
    parseObjects,
    parseSpots,
    parseTods,
    parseWhere,
    recorderSpotsText,
    replaceIniSection,
    todSuffix,
} from "./twin_spots.ts";

test("headings follow ours' convention: 0 faces +z, 90 faces +x", () => {
    assert.equal(headingTowards([0, 0, 0], [0, 10]), 0);
    assert.equal(headingTowards([0, 0, 0], [10, 0]), 90);
    assert.equal(Math.abs(headingTowards([0, 0, 0], [0, -10])), 180);
    assert.equal(headingTowards([5, 9, 5], [0, 5]), -90);
    assert.throws(() => headingTowards([1, 2, 3], [1, 3]));
});

test("spots: lines, cameras and the lighting session's JSON", () => {
    const lines = parseSpots("# a comment\nwall_a -100 20.5 300 90\nhall 0 0 0 -45 camera 1 2 3 0 0 1\n");
    assert.deepEqual(lines[0], { name: "wall_a", x: -100, y: 20.5, z: 300, heading: 90 });
    assert.deepEqual(lines[1]!.camera, { pos: { x: 1, y: 2, z: 3 }, dir: { x: 0, y: 0, z: 1 } });
    const json = parseSpots(JSON.stringify([{ name: "start", at: [-4061, 140, -4604], look_towards_xz: [-4061, 0] }]));
    assert.equal(json[0]!.heading, 0);
    assert.throws(() => parseSpots("a 1 2 3\n"));
    assert.throws(() => parseSpots("a 1 2 3 4\na 1 2 3 4\n"), /twice/);
    assert.throws(() => parseSpots("a 1 2 3 4 lens 1 2 3 4 5 6\n"));
    assert.equal(recorderSpotsText(lines), "wall_a -100 20.5 300 90\r\nhall 0 0 0 -45 camera 1 2 3 0 0 1\r\n");
});

test("times of day", () => {
    assert.deepEqual(parseTods(undefined), [""]);
    assert.deepEqual(parseTods("noon, Night,21:30"), ["noon", "night", "21:30"]);
    assert.throws(() => parseTods("day"));
    assert.equal(todSuffix("21:30"), "_2130");
    assert.equal(todSuffix(""), "");
});

test("ours' where and the differences", () => {
    const where = parseWhere(
        "skater 1.0000 2.0000 3.0000 heading 90.5000 at 1 0 0; camera 10 20 30 dir 0 0 1 up 0 1 0 fov 72.0000; build abc123",
    );
    assert.deepEqual(where.skater, { pos: [1, 2, 3], heading: 90.5, at: [1, 0, 0] });
    assert.equal(where.build, "abc123");
    const original: OriginalRecord = {
        game: "THPS3",
        ok: true,
        spot: { name: "s", x: 1, y: 2, z: 3, heading: 90 },
        skater: { pos: [1, 2.5, 3], heading: 90, state: 0 },
        camera: {
            pos: [10, 20, 30],
            dir: [0, 0, 1],
            up: [0, 1, 0],
            tan_x: 1,
            tan_y: 0.5625,
            hfov: 72,
            vfov: 0,
            view_aspect: 0,
        },
    };
    const d = differences(original, where)!;
    assert.equal(d.skater_pos, 0.5);
    assert.equal(d.skater_across, 0);
    assert.equal(d.skater_heading, 0.5);
    assert.equal(d.camera_pos, 0);
    assert.deepEqual(overLimits(d), []);
    assert.equal(overLimits({ ...d, skater_pos: 1.5 }).length, 1);
    assert.equal(differences(original, { ...where, camera: null }), null);
    assert.equal(
        cameraCommand(original.camera!),
        "camera 10.000000 20.000000 30.000000 0.000000 0.000000 1.000000 fov 72.000000 up 0.000000 1.000000 0.000000",
    );
});

test("an ini's section read and replaced", () => {
    const ini = "[features]\r\na=1\r\n[Graphics]\r\nx=1\r\ny=2\r\n[debug]\r\nz=3\r\n";
    assert.equal(iniSection(ini, "graphics"), "x=1\r\ny=2");
    const out = replaceIniSection(ini, "Graphics", "q=9");
    assert.equal(iniSection(out, "Graphics"), "q=9");
    assert.equal(iniSection(out, "debug"), "z=3");
    assert.equal(iniSection(replaceIniSection("[a]\r\nb=1", "Graphics", "q=9"), "Graphics"), "q=9");
});

test("moving objects compared by id", () => {
    const ours = parseObjects("5 0 0 0; 6 10 0 0; 7 1 1 1");
    assert.deepEqual(ours.get(6), [10, 0, 0]);
    const c = compareObjects(
        [
            [0, 1, 2, 3],
            [5, 0, 0.5, 0],
            [6, 0, 0, 0],
            [8, 0, 0, 0],
        ],
        ours,
        [0],
    );
    assert.equal(c.both, 2);
    assert.deepEqual(c.apart, [{ id: "0x00000006", units: 10 }]);
    assert.deepEqual(c.original_only, ["0x00000008"]);
    assert.deepEqual(c.ours_only, ["0x00000007"]);
});
