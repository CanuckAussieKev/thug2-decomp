import assert from "node:assert/strict";
import { test } from "node:test";
import { insideAsks, proximNodes } from "./proxim_audit.ts";

test("proximNodes: a node of class ProximNode, its own or its included structure's; other nodes not", () => {
    const json = JSON.stringify({
        format: 1,
        globals: {
            lon_inc_265: { class: "ProximNode", CreatedAtStart: true, Type: "Camera", radius: 2400 },
            lon_inc_1: { class: "LevelGeometry" },
            lon_NodeArray: [
                { name: "TRG_Lon_Proxim01", class: "ProximNode", Type: "Camera", radius: 4500 },
                { name: "TRG_Lon_Proxim_fountain", lon_inc_265: true, TriggerScript: "S" },
                { name: "Lon_SB_Floor01", lon_inc_1: true },
                { name: "TRG_Ghost", Class: "GameObject", Type: "Ghost" },
            ],
        },
    });
    assert.equal(proximNodes(json), 2);
    assert.equal(proximNodes(JSON.stringify({ globals: {} })), 0);
});

test("insideAsks: the Inside command and the GotParam Inside a node's script can never see", () => {
    const ts = `script("Lon_Proxim_SB", function* (p) {
    if (yield* inside()) {
        yield* Visible({ prefix: "Lon_SB_cafe" });
    }
});
script("Old", function* (p) {
    if (yield* GotParam(N.Inside)) {
    }
});`;
    assert.deepEqual(insideAsks(ts), { insideCommands: 1, gotParamInside: 1 });
});
