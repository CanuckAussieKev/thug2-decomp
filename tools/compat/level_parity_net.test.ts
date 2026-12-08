// NOT ORIGINAL - tests of the network view of tools/compat/level_parity (level_parity_net.ts and the checks' network
// counting in level_parity_compare.ts): conditions, pruning, and one fixture per rule - a difference in something a
// network game does not have is a match, the same difference in something it has is not.
import assert from "node:assert/strict";
import { test } from "node:test";
import { Name, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import {
    type Check,
    type ColSummary,
    ck,
    compareLevel,
    type LevelSide,
    type NodeRec,
    netGoals,
    netWorld,
    splitScripts,
} from "./level_parity_compare.ts";
import { evalCondition, nodeOps, pruneForNet } from "./level_parity_net.ts";

function side(label: string, nodes: Node[], scripts = ""): LevelSide {
    const names = new Map<number, string>();
    for (const n of ["LevelGeometry", "LevelObject", "RailNode", "Trigger", "Restart", ...nodes.map((x) => x.label)])
        names.set(ck(n), n);
    return {
        label,
        key: "load_x",
        loadScript: "load_x",
        names,
        nodeArrayName: "X_NodeArray",
        nodes,
        scripts: splitScripts(scripts, `${label}.ts`),
        globals: new Map(),
        bigLevel: false,
        tallLevel: false,
        levelScripts: scripts.includes('script("X_Setup"') ? [ck("X_Setup")] : [],
        goalsScript: scripts.includes('script("X_Goals"') ? ck("X_Goals") : 0,
        flagValues: new Map(),
        col: null,
        scn: null,
        sources: [],
        problems: [],
    };
}

type Node = NodeRec & { label: string };
function node(name: string, cls: string, flags: string[] = [], extra: Partial<NodeRec> = {}): Node {
    return {
        label: name,
        index: 0,
        name: ck(name),
        cls: ck(cls),
        type: 0,
        pos: [0, 0, 0],
        flags: new Set(flags.map(ck)),
        trigger: 0,
        restartTypes: [],
        cluster: 0,
        struct: new Struct([]),
        ...extra,
    };
}

/** A collision file of square objects, each `faces` faces at height `y`. */
function col(objects: [string, number][]): ColSummary {
    const map: ColSummary["objects"] = new Map();
    for (const [name, y] of objects) {
        const vertices = [
            [0, y, 0],
            [10, y, 0],
            [0, y, 10],
        ];
        map.set(ck(name), {
            bbox: [0, y, 0, 0, 10, y, 10, 0],
            faces: 1,
            verts: 3,
            digest: `${name}@${y}`,
            triggerFaces: 0,
            vertices,
            faceList: [[1, 0, 0, 1, 2]],
        });
    }
    return {
        file: "x.col",
        bytes: objects.length,
        digest: objects.map(([n, y]) => `${n}@${y}`).join(","),
        objects: map,
        min: [0, 0, 0],
        max: [10, 10, 10],
        ground: () => 0,
    };
}

const find = (checks: Check[], start: string) => checks.find((c) => c.item.startsWith(start));

test("conditions: a network game's answers, and both branches kept when it does not decide", () => {
    assert.equal(evalCondition("yield* InNetGame()"), true);
    assert.equal(evalCondition("!(yield* InNetGame())"), false);
    assert.equal(evalCondition("yield* GameModeEquals(N.is_career)"), false);
    assert.equal(evalCondition("yield* GameModeEquals(N.is_ctf)"), null);
    assert.equal(evalCondition("!(yield* InSplitScreenGame())"), true);
    assert.equal(evalCondition("test(or(fn.GameModeEquals(N.is_classic), G.InNetGame))"), true);
    assert.equal(evalCondition("!test(or(G.InMultiplayerGame, G.InNetGame))"), false);
    assert.equal(evalCondition("test(eq(p.level, 1))"), null);
    assert.equal(evalCondition("(yield* IsObserving()) && (yield* InNetGame())"), null);
    assert.equal(evalCondition("(yield* GotParam(N.on))", new Map([["gotparam:on", false]])), false);
    assert.equal(evalCondition("yield* GotParam(N.thps3_port_never)"), false);
    assert.equal(evalCondition("yield* IsCareerMode()"), false);
});

test("pruning keeps the branch a network game takes", () => {
    const raw = `script("S", function* (p) {
    if (yield* GameModeEquals(N.is_career)) {
        yield* A();
    } else if (yield* InNetGame()) {
        yield* B();
    } else {
        yield* C();
    }
    if (yield* IsHost()) {
        yield* D();
    }
});`;
    const out = pruneForNet(raw);
    assert.ok(!out.includes("A()") && out.includes("B()") && !out.includes("C()") && out.includes("D()"));
    assert.ok(out.includes("IsHost"));
});

test("Create / Kill names and prefixes", () => {
    const ops = nodeOps(
        'yield* Create({ name: N.Foo });\nyield* Kill({ prefix: "Bar_" });\nyield* THUGPRO_SafeKill({ Name: N.Baz });\nyield* Create({ name: p.x });',
    );
    assert.ok(ops.create.has(ck("Foo")) && ops.kill.has(ck("Baz")));
    assert.deepEqual(ops.killPrefix, ["bar_"]);
    assert.equal(ops.unresolved, 1);
});

test("collision: an AbsentInNetGames object's collision that differs is a match in a network game", () => {
    const nodes = (flags: string[]) => [
        node("Floor", "LevelGeometry", ["CreatedAtStart"]),
        node("Tram", "LevelObject", flags),
    ];
    const o = side("ours", nodes(["CreatedAtStart", "AbsentInNetGames"]));
    const t = side("thugpro", nodes(["CreatedAtStart", "AbsentInNetGames"]));
    o.col = col([
        ["Floor", 0],
        ["Tram", 5],
    ]);
    t.col = col([
        ["Floor", 0],
        ["Tram", 5.6],
    ]);
    const c = find(compareLevel(o, t), "collision");
    assert.equal(c?.status, "match");
    assert.equal(c?.single?.status, "desync");
    // the same object present in a network game: a desync
    const o2 = side("ours", nodes(["CreatedAtStart"]));
    const t2 = side("thugpro", nodes(["CreatedAtStart"]));
    o2.col = o.col;
    t2.col = t.col;
    assert.equal(find(compareLevel(o2, t2), "collision")?.status, "desync");
});

test("collision: a sector not CreatedAtStart counts once a setup script creates it", () => {
    const setup = `script("X_Setup", function* (p) {
    if (!(yield* InNetGame())) {
        yield* Create({ name: N.Ramp });
    }
});
`;
    const created = setup.replace("!(yield* InNetGame())", "yield* InNetGame()");
    const nodes = () => [node("Floor", "LevelGeometry", ["CreatedAtStart"]), node("Ramp", "LevelGeometry")];
    const mk = (label: string, s: string, y: number) => {
        const x = side(label, nodes(), s);
        x.col = col([
            ["Floor", 0],
            ["Ramp", y],
        ]);
        return x;
    };
    // created only outside a network game: not there online, the difference does not count
    assert.equal(find(compareLevel(mk("ours", setup, 5), mk("thugpro", setup, 5.6)), "collision")?.status, "match");
    // created in a network game too: counted
    assert.equal(
        find(compareLevel(mk("ours", created, 5), mk("thugpro", created, 5.6)), "collision")?.status,
        "desync",
    );
});

test("an AbsentInNetGames NetEnabled trigger and trick object on one side only do not count", () => {
    const tr = node("TRG_Gap", "Trigger", ["NetEnabled", "AbsentInNetGames"], { trigger: ck("GapScript") });
    const trick = node("Wall", "LevelGeometry", ["CreatedAtStart", "AbsentInNetGames", "TrickObject"], {
        cluster: ck("Wall"),
    });
    const o = side("ours", [tr, trick]);
    const t = side("thugpro", []);
    const checks = compareLevel(o, t);
    assert.equal(find(checks, "NetEnabled")?.status, "match");
    const g = find(checks, "graffiti");
    assert.ok(!g || g.status === "match");
});

test("existence: a rail there online on one side only is a desync; an absent one is not", () => {
    const rail = (flags: string[]) => node("Rail01", "RailNode", flags);
    const there = compareLevel(side("ours", [rail(["CreatedAtStart"])]), side("thugpro", [rail([])]));
    assert.equal(find(there, "what a network game has")?.status, "desync");
    const absent = compareLevel(
        side("ours", [rail(["CreatedAtStart", "AbsentInNetGames"])]),
        side("thugpro", [rail([])]),
    );
    assert.equal(find(absent, "what a network game has")?.status, "match");
});

test("option toggles run off at a network game's start: what their off branch kills is not there", () => {
    const toggle = `script("X_LEVEL_CHANGE_01", function* (p) {
    if (yield* GotParam(N.on)) {
        yield* Create({ name: N.Box });
    } else {
        yield* Kill({ name: N.Box });
    }
});
`;
    const t = side("thugpro", [node("Box", "LevelObject", ["CreatedAtStart"])], toggle);
    const w = netWorld(t, true);
    assert.equal(w.live.has(ck("Box")), false);
    assert.equal(w.later.has(ck("Box")), true);
    // ours too: the engine runs every toggle off at a network level's start (thugpro_peer.cpp apply_level_flags)
    const o = netWorld(side("ours", [node("Box", "LevelObject", ["CreatedAtStart"])], toggle), false);
    assert.equal(o.live.has(ck("Box")), false);
    assert.equal(o.later.has(ck("Box")), true);
});

test("goals: the goals a network game adds, by kind", () => {
    const goals = `script("X_Goals", function* (p) {
    if (yield* GameModeEquals(N.is_career)) {
        yield* AddGoal_Gaps();
    }
    if (yield* InMultiplayerGame()) {
        yield* AddGoal_Combo({ version: 2 });
    }
});
`;
    assert.deepEqual(netGoals(side("ours", [], goals)), ["addgoal_combo v2"]);
});

test("THUGPRO: a THAW node CreatedFromVariable = a true global is there at the start (thugpro_handleAdditionalNodeData)", () => {
    const mk = (variable: string, extra: string[] = []) =>
        node("Rail_A", "RailNode", extra, {
            struct: new Struct([[new Name(ck("CreatedFromVariable")), new Name(ck(variable))]]),
        });
    const t = side("thugpro", [mk("FLAG_ON"), { ...mk("FLAG_OFF"), label: "Rail_B", name: ck("Rail_B") }]);
    t.globals.set(ck("FLAG_ON"), 1);
    t.globals.set(ck("FLAG_OFF"), 0);
    const w = netWorld(t, true);
    assert.equal(w.live.has(ck("Rail_A")), true);
    assert.equal(w.live.has(ck("Rail_B")), false);
    const absent = side("thugpro", [mk("FLAG_ON", ["AbsentInNetGames"])]);
    absent.globals.set(ck("FLAG_ON"), 1);
    assert.equal(netWorld(absent, true).live.has(ck("Rail_A")), false);
});

test("<level>_LevelChanges kill at a network game's start, on both sides (ours: thugpro_peer.cpp run_level_changes)", () => {
    const changes = `script("X_Setup", function* (p) {
});
`;
    const t = side("thugpro", [node("Plank", "LevelGeometry", ["CreatedAtStart"])], changes);
    t.globals.set(ck("X_LevelChanges"), [
        new Struct([
            [new Name(ck("kill")), 1],
            [new Name(ck("nodes")), [new Name(ck("Plank"))]],
        ]),
    ]);
    t.names.set(ck("X_LevelChanges"), "X_LevelChanges");
    const w = netWorld(t, true);
    assert.equal(w.live.has(ck("Plank")), false);
    const o = side("ours", [node("Plank", "LevelGeometry", ["CreatedAtStart"])], changes);
    assert.equal(netWorld(o, false).live.has(ck("Plank")), true);
    o.globals = t.globals;
    o.names.set(ck("X_LevelChanges"), "X_LevelChanges");
    assert.equal(netWorld(o, false).live.has(ck("Plank")), false);
});

test("collision: an AbsentInNetGames Vehicle with collision geometry does not count online (THPS4 trams)", () => {
    const nodes = (cls: string) => [
        node("Floor", "LevelGeometry", ["CreatedAtStart"]),
        node("Tram", cls, ["CreatedAtStart", "AbsentInNetGames"]),
    ];
    const o = side("ours", nodes("LevelObject"));
    const t = side("thugpro", nodes("Vehicle"));
    o.col = col([
        ["Floor", 0],
        ["Tram", 5],
    ]);
    t.col = col([["Floor", 0]]);
    assert.equal(find(compareLevel(o, t), "collision")?.status, "match");
});
