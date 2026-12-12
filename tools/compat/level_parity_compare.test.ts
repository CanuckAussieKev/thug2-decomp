// NOT ORIGINAL - tests of level_parity_compare.ts on hand-made data: the script normaliser, the line diff, the verdict
// and the restart / crown checks.
import assert from "node:assert/strict";
import { test } from "node:test";
import {
    adoptGlobals,
    alignLevelKeyed,
    type Check,
    ck,
    isOwnOverlayScript,
    type LevelSide,
    lineDiff,
    type NodeRec,
    onlyBackFacesDiffer,
    onlyTriggerFacesDiffer,
    restartChecks,
    scriptRec,
    splitScripts,
    verdictOf,
    withoutOwnScripts,
} from "./level_parity_compare.ts";

function side(label: string, nodes: NodeRec[]): LevelSide {
    return {
        label,
        key: "load_x",
        loadScript: "load_x",
        names: new Map(),
        nodeArrayName: "X_NodeArray",
        nodes,
        scripts: new Map(),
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

const restart = (name: string, x: number, index: number): NodeRec => ({
    index,
    name: ck(name),
    cls: ck("Restart"),
    type: 0,
    pos: [x, 0, 0],
    flags: new Set(),
    trigger: 0,
    restartTypes: [ck("multiplayer")],
    cluster: 0,
    // biome-ignore lint/suspicious/noExplicitAny: the check never reads the structure
    struct: undefined as any,
});

test("line diff counts changed lines", () => {
    assert.deepEqual(lineDiff(["a", "b", "c"], ["a", "b", "c"]), { removed: 0, added: 0, first: -1 });
    const d = lineDiff(["a", "b", "c"], ["a", "x", "c"]);
    assert.equal(d.removed, 1);
    assert.equal(d.added, 1);
    assert.equal(d.first, 1);
});

test("scripts are split and spelled names compare equal to hashed ones", () => {
    const a = splitScripts('script("Foo", function* (p) {\n    yield* Bar();\n});\n', "a.ts");
    const b = splitScripts(
        `script("Foo", function* (p) {\n    yield* ${"_0x" + ck("Bar").toString(16)}();\n});\n`,
        "b.ts",
    );
    const s = a.get(ck("Foo"));
    const t = b.get(ck("Foo"));
    assert.ok(s && t);
    assert.deepEqual(s.keys, t.keys);
});

test("verdict: a single cant-play wins over desync", () => {
    const mk = (status: Check["status"]): Check => ({
        item: "x",
        status,
        ours: "",
        theirs: "",
        consequence: "",
        detail: [],
    });
    assert.equal(verdictOf([mk("match"), mk("benign")]), "plays the same");
    assert.equal(verdictOf([mk("match"), mk("desync")]), "desyncs");
    assert.equal(verdictOf([mk("desync"), mk("cant-play")]), "can't play together");
});

test("restart order matters: swapped slots are a desync, equal lists match", () => {
    const o = side("ours", [restart("A", 0, 0), restart("B", 100, 1)]);
    const same = side("thugpro", [restart("A", 0, 0), restart("B", 100, 1)]);
    const swapped = side("thugpro", [restart("B", 100, 0), restart("A", 0, 1)]);
    assert.ok(restartChecks(o, same).every((c) => c.status === "match"));
    assert.ok(restartChecks(o, swapped).some((c) => c.status === "desync" || c.status === "cant-play"));
});

test("a script kept in the other side's global file is found, not 'ours only'", () => {
    const src = (body: string) => `script("Helper", function* (p) {
    ${body}
});
`;
    const own = splitScripts(src("yield* A();"), "level.ts");
    const glob = splitScripts(src("yield* A();"), "thugpro_utils.qb");
    const o = side("ours", []);
    o.scripts = own;
    const t = side("thugpro", []);
    t.globalScripts = glob; // the level's file lacks Helper, the always-loaded file has it
    const [o2, t2] = adoptGlobals(o, t);
    assert.equal(o2, o);
    assert.ok(t2.scripts.has(ck("Helper")));
    assert.deepEqual(t2.scripts.get(ck("Helper"))?.keys, o2.scripts.get(ck("Helper"))?.keys);
    // a global script the other side does not define is not pulled in (it would show as "theirs only")
    const u = side("thugpro", []);
    u.globalScripts = glob;
    assert.equal(adoptGlobals(side("ours", []), u)[1].scripts.size, 0);
});

test("the site number of random(k, ...) is where the call sits in its file, not data", () => {
    const f = (k: number) => `script("S", function* (p) {
    yield* wait(random(${k}, [7, 8, 9]), N.seconds);
});
`;
    const a = splitScripts(f(20), "a.ts").get(ck("S"));
    const b = splitScripts(f(1), "b.ts").get(ck("S"));
    assert.deepEqual(a?.keys, b?.keys);
    const c = splitScripts(f(1).replace("[7, 8, 9]", "[7, 8]"), "c.ts").get(ck("S"));
    assert.notDeepEqual(a?.keys, c?.keys);
});

test("the overlay's own setup wrapper is not a script THUGPRO should have", () => {
    const rec = (name: string) =>
        splitScripts(`script("${name}", function* (p) {\n    yield* A();\n});\n`, "x.ts").get(ck(name))!;
    assert.equal(isOwnOverlayScript(rec("thug2decomp_thugpro_BE_setup")), true);
    for (const own of ["alc_ported_setup", "z_sr_thugpro_setup", "hof_thugpro_new", "thps4_tp_proxim"])
        assert.equal(isOwnOverlayScript(rec(own)), true, own);
    assert.equal(isOwnOverlayScript(rec("BE_Setup")), false);
    assert.equal(isOwnOverlayScript(rec("THUGPRO_SafeKill")), false);
});

test("an own wrapper is dropped only when THUGPRO has no script of that name", () => {
    const mk = (name: string) =>
        splitScripts(
            `script("${name}", function* (p) {
    yield* A();
});
`,
            "x.ts",
        );
    const o = side("ours", []);
    o.scripts = new Map([...mk("alc_ported_setup"), ...mk("AU_thugpro_Setup")]);
    const t = side("thugpro", []);
    t.scripts = mk("AU_thugpro_Setup");
    const kept = withoutOwnScripts(o, t);
    assert.equal(kept.scripts.has(ck("alc_ported_setup")), false);
    assert.equal(kept.scripts.has(ck("AU_thugpro_Setup")), true);
});

test("onlyTriggerFacesDiffer: only faces both non-collidable and trigger (0x10 | 0x40) may differ", () => {
    const vertices = [
        [0, 0, 0],
        [1, 0, 0],
        [0, 1, 0],
    ];
    const face = (flags: number, a = 0, b = 1, c = 2) => [flags, 0, a, b, c];
    const both = { vertices, faceList: [face(0x1), face(0x50), face(0x50, 0, 2, 1)] };
    // (the back of a two-sided non-collidable trigger face taken out: benign)
    assert.equal(onlyTriggerFacesDiffer(both, { vertices, faceList: [face(0x1), face(0x50)] }), true);
    // (a trigger face that collides - 0x40 alone - or a solid face: not)
    assert.equal(
        onlyTriggerFacesDiffer(
            { vertices, faceList: [face(0x40), face(0x40, 0, 2, 1)] },
            { vertices, faceList: [face(0x40)] },
        ),
        false,
    );
    assert.equal(onlyTriggerFacesDiffer(both, { vertices, faceList: [face(0x50), face(0x50, 0, 2, 1)] }), false);
    // (nothing differs: not this rule's to rate)
    assert.equal(onlyTriggerFacesDiffer(both, both), false);
});

test("alignLevelKeyed: ours' level-keyed toggles compared under theirs' level prefix", () => {
    const o = side("ours", []);
    const t = side("thugpro", []);
    o.levelPrefix = "thps4_skateshop";
    t.levelPrefix = "practice";
    const name = "thps4_skateshop_LEVEL_CHANGE_01";
    o.names.set(ck(name), name);
    o.names.set(ck("Other"), "Other");
    o.scripts.set(
        ck(name),
        scriptRec(`script("${name}", function* (p) {\n    yield* Kill({ name: N.Door });\n});`, "x"),
    );
    t.names.set(ck("PRACTICE_LEVEL_CHANGE_01"), "PRACTICE_LEVEL_CHANGE_01");
    const a = alignLevelKeyed(o, t);
    assert.equal(a.levelPrefix, "practice");
    assert.ok(a.scripts.has(ck("PRACTICE_LEVEL_CHANGE_01")));
    assert.ok(!a.scripts.has(ck(name)));
    assert.match(a.scripts.get(ck("PRACTICE_LEVEL_CHANGE_01"))!.raw, /PRACTICE_LEVEL_CHANGE_01/);
    // (the same prefix, or none: as it was)
    assert.equal(alignLevelKeyed(o, { ...t, levelPrefix: "thps4_skateshop" }), o);
    assert.equal(alignLevelKeyed(o, side("thugpro", [])), o);
});

test("onlyBackFacesDiffer: theirs lacks the back of a two-sided face and keeps the front (round RAILFACES)", () => {
    const vertices = [
        [0, 0, 0],
        [1, 0, 0],
        [0, 1, 0],
        [0, 0, 1],
    ];
    const f = (flags: number, a: number, b: number, c: number) => [flags, 0, a, b, c];
    const ours = { vertices, faceList: [f(0x1100, 0, 1, 2), f(0x1100, 0, 2, 1), f(0x1100, 0, 1, 3)] };
    assert.equal(onlyBackFacesDiffer(ours, { vertices, faceList: [ours.faceList[0]!, ours.faceList[2]!] }), true);
    // a one-sided face gone whole: not the rule's
    assert.equal(onlyBackFacesDiffer(ours, { vertices, faceList: [ours.faceList[0]!, ours.faceList[1]!] }), false);
    // both sides gone: not the rule's
    assert.equal(onlyBackFacesDiffer(ours, { vertices, faceList: [ours.faceList[2]!] }), false);
    // identical: nothing differs
    assert.equal(onlyBackFacesDiffer(ours, ours), false);
});
