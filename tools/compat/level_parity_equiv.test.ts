// NOT ORIGINAL - tests of level_parity_equiv.ts: kills and THUGPRO's create / kill wrappers compared by what they do.
import assert from "node:assert/strict";
import { test } from "node:test";
import { Name, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { ck, diffScript, type LevelSide, type NodeRec, splitScripts } from "./level_parity_compare.ts";
import { killCanonical, linkedRestart } from "./level_parity_equiv.ts";

function node(index: number, name: string, cls: string, trigger = "", links: number[] = []): NodeRec {
    const entries: [Name | null, unknown][] = [[new Name(ck("Name")), new Name(ck(name))]];
    if (links.length) entries.push([new Name(ck("Links")), links]);
    return {
        index,
        name: ck(name),
        cls: ck(cls),
        type: 0,
        pos: [0, 0, 0],
        flags: new Set(),
        trigger: trigger ? ck(trigger) : 0,
        restartTypes: [],
        cluster: 0,
        struct: new Struct(entries as never),
    };
}

function side(nodes: NodeRec[], scripts: string): LevelSide {
    const names = new Map<number, string>();
    for (const n of ["Restart", "LevelGeometry", "TRG_Restart_A", "TRG_Restart_B", "Zone", "Zone2"])
        names.set(ck(n), n);
    return {
        label: "x",
        key: "load_x",
        loadScript: "load_x",
        names,
        nodeArrayName: null,
        nodes,
        scripts: splitScripts(scripts, "x.ts"),
        globals: new Map(),
        bigLevel: false,
        tallLevel: false,
        levelScripts: [],
        flagValues: new Map(),
        col: null,
        scn: null,
        sources: [],
        problems: [],
    };
}

const canon = (s: LevelSide, name: string) =>
    killCanonical(s.scripts.get(ck(name))!, s, ck(name), (n) => s.scripts.get(ck(n)));

test("a kill with no node is KillSkater's own choice: the restart the trigger node links", () => {
    const nodes = [node(0, "TRG_Restart_A", "Restart"), node(1, "Zone", "LevelGeometry", "ZoneScript", [0])];
    const ours = side(
        nodes,
        'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater({ nodename: N.TRG_Restart_A });\n});\n',
    );
    const theirs = side(
        nodes,
        'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater(N.Bail, { message1: "Out!" });\n});\n',
    );
    assert.equal(linkedRestart(theirs, ck("ZoneScript")), "trg_restart_a");
    assert.equal(diffScript(canon(ours, "ZoneScript"), canon(theirs, "ZoneScript"), 0).state, "same");
});

test("another restart, or water against land, is a difference", () => {
    const nodes = [node(0, "TRG_Restart_A", "Restart"), node(1, "Zone", "LevelGeometry", "ZoneScript", [0])];
    const theirs = side(nodes, 'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater();\n});\n');
    const other = side(
        nodes,
        'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater({ nodename: N.TRG_Restart_B });\n});\n',
    );
    const water = side(nodes, 'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater_Water();\n});\n');
    assert.equal(diffScript(canon(other, "ZoneScript"), canon(theirs, "ZoneScript"), 0).state, "differs");
    assert.equal(diffScript(canon(water, "ZoneScript"), canon(theirs, "ZoneScript"), 0).state, "differs");
});

test("a level's kill wrapper is followed, its GotParam branches decided by the caller's parameters", () => {
    const nodes = [node(0, "TRG_Restart_A", "Restart"), node(1, "Zone", "LevelGeometry", "ZoneScript", [0])];
    const wrapper =
        'script("RU_KillSkater", function* (p) {\n    yield* RU_KillSkater2(N.Bail, all(p));\n});\n' +
        'script("RU_KillSkater2", function* (p) {\n    if (yield* GotParam(N.Water)) {\n        yield* SK3_KillSkater_Water(all(p));\n    } else {\n        yield* SK3_KillSkater(all(p));\n    }\n});\n';
    const theirs = side(
        nodes,
        `script("ZoneScript", function* (p) {\n    yield* RU_KillSkater({ nodename: N.TRG_Restart_B });\n});\n${wrapper}`,
    );
    const land = side(
        nodes,
        'script("ZoneScript", function* (p) {\n    yield* SK3_KillSkater(N.Bail, { nodename: N.TRG_Restart_B });\n});\n',
    );
    const wet = side(
        nodes,
        `script("ZoneScript", function* (p) {\n    yield* RU_KillSkater(N.Water, { nodename: N.TRG_Restart_B });\n});\n${wrapper}`,
    );
    assert.equal(diffScript(canon(land, "ZoneScript"), canon(theirs, "ZoneScript"), 0).state, "same");
    assert.match(canon(wet, "ZoneScript").raw, /KILL_water_trg_restart_b/);
});

test("THUGPRO's SafeKill / ForceCreate are Kill / Create", () => {
    const ours = side(
        [],
        'script("S", function* (p) {\n    yield* Kill({ name: N.Zone });\n    yield* Create({ name: N.Zone2 });\n});\n',
    );
    const theirs = side(
        [],
        'script("S", function* (p) {\n    yield* THUGPRO_SafeKill({ name: N.Zone });\n    yield* THUGPRO_ForceCreate({ name: N.Zone2 });\n});\n',
    );
    assert.equal(diffScript(canon(ours, "S"), canon(theirs, "S"), 0).state, "same");
});
