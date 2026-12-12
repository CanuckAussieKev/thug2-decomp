import assert from "node:assert/strict";
import { test } from "node:test";
import { countLevel, expandNode, key, LIGHT_COMMANDS, scriptNames, scriptsReaching } from "./career_node_flags.ts";

const LEVEL_TS = `script("Garage_Lighting", function* (p) {
    yield* Obj_EnableAmbientLight();
    yield* Obj_EnableDiffuseLight({ index: 0 });
});

script("TRG_PedScript", function* (p) {
    yield* Garage_Lighting();
    yield* Obj_PlayAnim({ anim: N.Ped_Idle }, N.cycle);
});

script("TRG_SpawnerScript", function* (p) {
    yield* SpawnScript(N.Garage_Lighting);
});

script("TRG_HandlerScript", function* (p) {
    yield* Obj_SetException({ ex: N.SkaterInRadius, scr: N.Garage_Lighting });
});

script("TRG_OtherScript", function* (p) {
    yield* RunScriptOnObject({ id: N.TRG_Ped, script: N.Garage_Lighting });
});
`;

test("scriptNames: a script's calls, the scripts it spawns and its handlers on its object, nothing else", () => {
    const calls = scriptNames(LEVEL_TS);
    assert.ok(calls.get(key("TRG_PedScript"))!.has(key("Garage_Lighting")));
    assert.ok(!calls.get(key("TRG_PedScript"))!.has(key("Ped_Idle")));
    assert.ok(calls.get(key("TRG_SpawnerScript"))!.has(key("Garage_Lighting")));
    assert.ok(calls.get(key("TRG_HandlerScript"))!.has(key("Garage_Lighting")));
    // (a script run on another object: not followed)
    assert.ok(!calls.get(key("TRG_OtherScript"))!.has(key("Garage_Lighting")));
});

test("scriptsReaching: the scripts that set the model's lights, directly or through a script they run", () => {
    const reach = scriptsReaching(scriptNames(LEVEL_TS), LIGHT_COMMANDS);
    assert.deepEqual(
        [...reach].sort(),
        [key("Garage_Lighting"), key("TRG_HandlerScript"), key("TRG_PedScript"), key("TRG_SpawnerScript")].sort(),
    );
});

test("expandNode: an included structure's fields merged in", () => {
    const globals = { inc_1: { Class: "Vehicle", UseModelLights: true } };
    assert.deepEqual(expandNode({ Name: "car", inc_1: true }, globals), {
        Name: "car",
        Class: "Vehicle",
        UseModelLights: true,
    });
});

test("countLevel: a career copy of a level node without the level's UseModelLights is counted", () => {
    const level = [{ Name: "TRG_Ped", Class: "Pedestrian", UseModelLights: true, TriggerScript: "TRG_PedScript" }];
    const career = [
        { Name: "TRG_Ped", Class: "Pedestrian", TriggerScript: "TRG_PedScript" },
        { Name: "TRG_Lit", Class: "Pedestrian", UseModelLights: true, TriggerScript: "TRG_PedScript" },
        { Name: "TRG_Other", Class: "Pedestrian", TriggerScript: "TRG_OtherScript" },
    ];
    const count = countLevel("lvl", level, career, scriptNames(LEVEL_TS));
    assert.deepEqual(count.lights, [{ node: "TRG_Ped", script: "TRG_PedScript", replaces: true, levelHadIt: true }]);
    assert.deepEqual(count.levelLights, []);
    assert.deepEqual(count.streams, []);
});
