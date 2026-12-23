// NOT ORIGINAL - tools/engine_read_globals.ts (round TWIN7): the globals src/ reads by name, and the pipeline's list is
// what src/ gives (run `node tools/engine_read_globals.ts --write` after changing a global the engine reads by name).
import assert from "node:assert/strict";
import * as fs from "node:fs";
import { test } from "node:test";
import { engineReads, LIST, listText } from "./engine_read_globals.ts";

test("the engine's reads by name: TWIN6CAM's walk camera parameters among them, a structure's own field not", () => {
    const names = new Set(engineReads().map((r) => r.name));
    // (game/rider/walk_camera.cpp: script::read_sub_struct(kWalkCameraParameters) - THUG1's flush_slerp_factor 12)
    assert.ok(names.has("walk_camera_parameters"));
    // (game/rider/walk_fields.h: script::read_sub_struct(kWalkParameters)->fetch_float(name, ...))
    assert.ok(names.has("walk_parameters"));
});

test("the pipeline's engine_read_globals.json is src/'s list", () => {
    const have = fs.readFileSync(LIST, "utf-8").replace(/\r\n/g, "\n");
    assert.ok(have === listText(engineReads()), "run node tools/engine_read_globals.ts --write");
});
