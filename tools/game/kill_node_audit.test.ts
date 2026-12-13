// NOT ORIGINAL - tools/game/kill_node_audit.ts: kill calls found with their scripts, those with a node of their own told
// apart, and scripts a node names as its TriggerScript (round SHPRETRY).
import assert from "node:assert/strict";
import { test } from "node:test";
import { killCalls, onNodeScripts, reportFile, triggerScripts } from "./kill_node_audit.ts";

const SOURCE = [
    'script("ZoneScript", function* (p) {',
    "    yield* SK3_KillSkater_Water();",
    "});",
    "",
    'script("GoalScript", function* (p) {',
    "    yield* Sk3_KillSkater(",
    "        N.Bail,",
    '        { message1: tr("a(b)"), NodeName: N.TRG_Restart01 },',
    "    );",
    "    yield* KillSkater();",
    "    yield* KillSkaterCamAnim(N.all);",
    "});",
].join("\n");

test("kill calls, with their scripts and arguments", () => {
    const calls = killCalls(SOURCE);
    assert.deepEqual(
        calls.map((c) => [c.script, c.line]),
        [
            ["ZoneScript", 2],
            ["GoalScript", 6],
            ["GoalScript", 10],
        ],
    );
    assert.match(calls[1]?.args ?? "", /NodeName: N\.TRG_Restart01/);
});

test("a kill with its own node isn't counted; one in a script no node runs is", () => {
    const triggers = triggerScripts('{"nodes": [{"name": "Zone01", "TriggerScript": "zonescript"}]}');
    const report = reportFile("x.ts", SOURCE, onNodeScripts([SOURCE], triggers));
    assert.equal(report.kills, 3);
    assert.deepEqual(
        report.withoutNode.map((k) => k.line),
        [2, 10],
    );
    assert.deepEqual(
        report.offNode.map((k) => k.script),
        ["GoalScript"],
    );
});

test("a script a node's script calls in line runs on that node", () => {
    const source = ['script("ZoneScript", function* (p) {', "    yield* GoalScript();", "});", SOURCE].join("\n");
    const triggers = triggerScripts('{"nodes": [{"name": "Zone01", "TriggerScript": "ZoneScript"}]}');
    const onNode = onNodeScripts([source], triggers);
    assert.ok(onNode.has("goalscript"));
    assert.equal(reportFile("x.ts", source, onNode).offNode.length, 0);
});
