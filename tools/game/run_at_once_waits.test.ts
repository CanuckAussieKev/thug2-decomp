// NOT ORIGINAL - tools/game/run_at_once_waits.ts: a goal's scripts found in its params, the chain to a timed wait
// through called scripts, waits on Updates told apart (round RIOHANG).
import assert from "node:assert/strict";
import { test } from "node:test";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import type { Expr, ModuleIR, Statement } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { addModule, careerRoots, chainTo, newModel } from "./run_at_once_waits.ts";

const c = qb.checksum;
const name = (n: string): Expr => ({ kind: "global", offset: 0, name: c(n) });
const call = (n: string, ...bare: string[]): Statement => ({
    kind: "call",
    offset: 0,
    name: c(n),
    fields: bare.map((b) => ({ name: 0, value: name(b), offset: 0 })),
});
const script = (n: string, body: Statement[]) => ({
    kind: "script" as const,
    offset: 0,
    name: c(n),
    defaults: [],
    body,
});

const IR: ModuleIR = {
    format: 2,
    source: "test.qb",
    definitions: [
        {
            kind: "global",
            offset: 0,
            name: c("Goal_Test_GenericParams"),
            value: {
                kind: "structure",
                offset: 0,
                fields: [
                    { name: c("activate"), value: name("test_activate"), offset: 0 },
                    { name: c("deactivate"), value: name("test_deactivate"), offset: 0 },
                    { name: c("success"), value: name("test_success"), offset: 0 },
                ],
            },
        },
        script("test_activate", [call("goal_start"), call("wait", "seconds")]),
        script("test_deactivate", [
            { kind: "loop", offset: 0, body: [call("helper")], repeatOffset: 0, repeatFields: [] },
        ]),
        script("helper", [call("wait", "frames")]),
        script("test_success", [call("wait", "gameframes"), call("SpawnScript")]),
        script("goal_start", []),
    ],
};

test("goal scripts are found and their timed waits reached through calls", () => {
    const model = newModel();
    addModule(model, IR);
    assert.deepEqual(
        [...model.roots].sort(),
        [c("test_activate"), c("test_deactivate"), c("test_success")].map((n) => n >>> 0).sort(),
    );
    assert.deepEqual(chainTo(model, c("test_activate") >>> 0, "timed"), [c("test_activate") >>> 0]);
    assert.deepEqual(
        chainTo(model, c("test_deactivate") >>> 0, "timed"),
        [c("test_deactivate"), c("helper")].map((n) => n >>> 0),
    );
    assert.equal(chainTo(model, c("test_success") >>> 0, "timed"), null);
    assert.deepEqual(chainTo(model, c("test_success") >>> 0, "updates"), [c("test_success") >>> 0]);
});

test("a career's roots: its own goals' scripts and those of the params it names", () => {
    const model = newModel();
    addModule(model, IR);
    addModule(
        model,
        {
            format: 2,
            source: "career.qb",
            definitions: [
                script("career_goals", [
                    {
                        kind: "call",
                        offset: 0,
                        name: c("GoalManager_AddGoal"),
                        fields: [{ name: c("params"), value: name("Goal_Test_GenericParams"), offset: 0 }],
                    },
                ]),
            ],
        },
        true,
    );
    assert.deepEqual(
        [...careerRoots(model)].sort(),
        [c("test_activate"), c("test_deactivate"), c("test_success")].map((n) => n >>> 0).sort(),
    );
});
