// NOT ORIGINAL - tools/career_bugscan.ts (round BUGSCAN): goals found as the game adds them (wrapper, CreateGoalName,
// generic parameters, `if GotParam`, FormatText), the parameters' references by kind, and each check's rule on a career
// built by hand.
import assert from "node:assert/strict";
import { test } from "node:test";
import {
    type Career,
    cameraNames,
    checkChapters,
    checkGoalList,
    checkGoalRefs,
    checkHooks,
    checkNodes,
    checkSourceScripts,
    type Goal,
    goalsAdded,
    keyKind,
    type Level,
    nodeNames,
} from "./career_bugscan.ts";
import { checksum, type Params, scriptsIn } from "./pipeline/menu_level/qb_walk.ts";

// --- a tiny .qb writer (src/engine/script/qb.h's tokens) ---
const u32 = (v: number): number[] => [v & 255, (v >>> 8) & 255, (v >>> 16) & 255, v >>> 24];
const n = (s: string): number[] => [0x16, ...u32(checksum(s))];
const str = (s: string): number[] => [0x1b, ...u32(s.length + 1), ...Buffer.from(s, "latin1"), 0];
const int = (v: number): number[] => [0x17, ...u32(v)];
const EOL = [0x01];
const EQ = [0x07];
const param = (s: string): number[] => [0x2d, ...n(s)];
const ALL = [0x2c];
const OPEN = [0x03];
const CLOSE = [0x04];
const IF = [0x47, 0, 0];
const ELSE = [0x48, 0, 0];
const ENDIF = [0x28];
const script = (name: string, ...lines: number[][]): number[] => [
    0x23,
    ...n(name),
    ...EOL,
    ...lines.flat(),
    0x24,
    ...EOL,
];

function file(): Buffer {
    return Buffer.from([
        // Generic = { init=lv_init restart_node=TRG_Restart }
        ...n("Generic"),
        ...EQ,
        ...OPEN,
        ...n("init"),
        ...EQ,
        ...n("lv_init"),
        ...n("restart_node"),
        ...EQ,
        ...n("TRG_Restart"),
        ...CLOSE,
        ...EOL,
        ...script(
            "AddGoal_Thing",
            // if GotParam version / FormatText TextName=goal_type "Thing%v" v=<version> / else / <goal_type> = "Thing"
            [...IF, ...n("GotParam"), ...n("version"), ...EOL],
            [
                ...n("FormatText"),
                ...n("TextName"),
                ...EQ,
                ...n("goal_type"),
                ...str("Thing%v"),
                ...n("v"),
                ...EQ,
                ...param("version"),
                ...EOL,
            ],
            [...ELSE, ...EOL],
            [...param("goal_type"), ...EQ, ...str("Thing"), ...EOL],
            [...ENDIF, ...EOL],
            [...n("GoalManager_CreateGoalName"), ...ALL, ...EOL],
            [
                ...n("GoalManager_AddGoal"),
                ...n("name"),
                ...EQ,
                ...param("goal_id"),
                ...n("params"),
                ...EQ,
                ...OPEN,
                ...n("Generic"),
                ...ALL,
                ...CLOSE,
                ...EOL,
            ],
        ),
        ...script(
            "lv_goals",
            [...n("AddGoal_Thing"), ...n("trigger_obj_id"), ...EQ, ...n("TRG_Pro"), ...EOL],
            [
                ...n("AddGoal_Thing"),
                ...n("version"),
                ...EQ,
                ...int(2),
                ...n("trigger_obj_id"),
                ...EQ,
                ...n("TRG_Pro2"),
                ...EOL,
            ],
        ),
        0x00,
    ]);
}

test("goals added as the game adds them: wrapper, generated id, generic parameters, GotParam branch, FormatText", () => {
    const d = file();
    const goals = goalsAdded(scriptsIn(d), [d], checksum("lv_goals"), "lv", false);
    assert.deepEqual(
        goals.map((g) => g.id),
        [checksum("lv_goal_Thing"), checksum("lv_goal_Thing2")],
    );
    const g = goals[0]!;
    assert.equal((g.params.get(checksum("init")) as { value: number }).value, checksum("lv_init"));
    assert.equal((g.params.get(checksum("trigger_obj_id")) as { value: number }).value, checksum("TRG_Pro"));
    assert.equal(g.origin.get(checksum("init"))?.generic, checksum("Generic"));
    assert.equal(g.origin.get(checksum("trigger_obj_id"))?.generic, null);
});

test("parameter kinds and the names they reference", () => {
    assert.equal(keyKind("trigger_obj_id"), "node");
    assert.equal(keyKind("race_waypoints"), "node");
    assert.equal(keyKind("horse_spots"), "node");
    assert.equal(keyKind("goal_start_script"), "script");
    assert.equal(keyKind("success"), "script");
    assert.equal(keyKind("start_cam_anim"), "camera");
    assert.equal(keyKind("view_goals_cameras"), "camera");
    assert.equal(keyKind("reward_goal"), "goal");
    assert.equal(keyKind("goal_id"), null);
    assert.equal(keyKind("goal_text"), null);
    const name = (s: string) => ({ kind: "name" as const, value: checksum(s) });
    // a race waypoint: its id, not its scr / flag
    const wp: Params = new Map([
        [checksum("id"), name("TRG_Nav01")],
        [checksum("scr"), name("Nullscript")],
        [checksum("flag"), name("got_1")],
    ]);
    assert.deepEqual(nodeNames([wp, name("TRG_Nav02")]), [checksum("TRG_Nav01"), checksum("TRG_Nav02")]);
    // a camera entry: its Anim / name, not targetId
    const cam: Params = new Map([
        [checksum("Anim"), name("G_Intro")],
        [checksum("targetId"), name("world")],
    ]);
    assert.deepEqual(cameraNames([cam]), [checksum("G_Intro")]);
});

function level(over: Partial<Level> = {}): Level {
    return {
        level: "lv",
        nodes: new Map(),
        cameras: new Set(),
        scripts: new Set(),
        goals: [],
        listed: [],
        triggerScripts: new Map(),
        sourceNodes: new Map(),
        sourceScripts: new Set(),
        mentioned: new Set(),
        ...over,
    };
}

function career(levels: Level[], over: Partial<Career> = {}): Career {
    return {
        id: "src",
        prefix: null,
        levels,
        scripts: new Set(),
        globals: new Set(),
        mentioned: new Set(),
        names: new Map(),
        sourceScripts: new Set(),
        sourceNames: new Map(),
        chapters: [],
        calls: [],
        elementIds: [],
        prefixKills: [],
        installed: new Set(),
        ...over,
    };
}

function goal(id: string, params: [string, number][]): Goal {
    const p: Params = new Map(params.map(([k, v]) => [checksum(k), { kind: "name", value: v }]));
    const origin = new Map([...p.keys()].map((k) => [k, { generic: null, shared: false }]));
    return { id: checksum(id), level: "lv", adder: checksum("lv_goals"), params: p, origin };
}

test("goal_list: a listed goal no script adds", () => {
    const c = career([level({ listed: ["lv_goal_a", "lv_goal_b"], goals: [goal("lv_goal_a", [])] })]);
    assert.deepEqual(
        checkGoalList(c).map((f) => f.what),
        ["listed goal lv_goal_b: no script adds it"],
    );
});

test("goal_refs: a node / script the converted level lacks, told apart by the source game", () => {
    const g = goal("lv_goal_a", [
        ["trigger_obj_id", checksum("TRG_Gone")],
        ["restart_node", checksum("TRG_Here")],
        ["goal_start_script", checksum("lv_start")],
    ]);
    const l = level({
        goals: [g],
        nodes: new Map([[checksum("TRG_Here"), new Map()]]),
        sourceNodes: new Map([[checksum("TRG_Gone"), "GameObject"]]),
    });
    const names = new Map(["trigger_obj_id", "restart_node", "goal_start_script"].map((k) => [checksum(k), k]));
    const c = career([l], { sourceScripts: new Set([checksum("lv_start")]), names });
    const found = checkGoalRefs(c).map((f) => f.what);
    assert.equal(found.length, 2);
    assert.ok(found.every((w) => w.includes("SOURCE HAS IT")));
});

test("chapters: a stage's goal its level doesn't add, a missing completion script", () => {
    const c = career([level({ goals: [goal("lv_goal_a", [])] })], {
        chapters: [{ title: "ONE", level: "lv", stage: 0, goals: ["lv_goal_a", "lv_goal_x"], completion: "lv_next" }],
    });
    assert.equal(checkChapters(c).length, 2);
    c.scripts.add(checksum("lv_next"));
    assert.equal(checkChapters(c).length, 1);
});

test("hooks: the source's engine hook neither brought under the prefix nor installed", () => {
    const c = career([], { prefix: "src_", sourceScripts: new Set([checksum("goal_hook")]) });
    assert.equal(checkHooks(c, ["goal_hook", "goal_other"]).length, 1);
    c.installed.add(checksum("goal_hook"));
    assert.equal(checkHooks(c, ["goal_hook"]).length, 0);
    c.installed.clear();
    assert.equal(checkHooks(c, ["goal_hook"], () => true).length, 0); // (alike: the same code)
});

test("source_scripts and nodes: what the source level has that the converted one lacks", () => {
    const l = level({
        mentioned: new Set([checksum("lv_gone"), checksum("Wait")]),
        sourceScripts: new Set([checksum("lv_gone"), checksum("Wait")]),
        nodes: new Map([[checksum("TRG_Kept"), new Map()]]),
        sourceNodes: new Map([
            [checksum("TRG_Kept"), "Waypoint"],
            [checksum("TRG_Dropped"), "Waypoint"],
        ]),
    });
    const c = career([l]);
    assert.equal(checkSourceScripts(c, new Set([checksum("Wait")])).length, 1);
    assert.deepEqual(
        checkNodes(c).map((f) => f.what),
        ["1 Waypoint node(s) of the source level missing: #" + checksum("TRG_Dropped").toString(16).padStart(8, "0")],
    );
});
