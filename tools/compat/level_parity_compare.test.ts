// NOT ORIGINAL - tests of level_parity_compare.ts on hand-made data: the script normaliser, the line diff, the verdict
// and the restart / crown checks.
import assert from "node:assert/strict";
import { test } from "node:test";
import {
    type Check,
    ck,
    type LevelSide,
    lineDiff,
    type NodeRec,
    restartChecks,
    splitScripts,
    verdictOf,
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
