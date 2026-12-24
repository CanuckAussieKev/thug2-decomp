import assert from "node:assert/strict";
import { test } from "node:test";
import {
    convertCommand,
    failingTests,
    needsBuild,
    parsePlan,
    pinMessage,
    pinnedRepos,
    releaseOf,
    repin,
    repoName,
    shortName,
    unsafeLinks,
} from "./round_lib.ts";

const pkg = `{
  "dependencies": {
    "thug2-level-converter-core": "git+https://git@github.com/O/thug2-level-converter-core.git#aaaa1111",
    "thug2-thaw-level-converter": "git+https://git@github.com/O/thug2-thaw-level-converter.git#bbbb2222"
  }
}`;

test("short names", () => {
    assert.equal(repoName("core"), "thug2-level-converter-core");
    assert.equal(repoName("thps3"), "thug2-thps3-level-converter");
    assert.equal(repoName("pipeline"), "thug2-content-pipeline");
    assert.equal(shortName("thug2-thugpro-compat"), "compat");
    assert.equal(shortName("thug2-thp8-level-converter"), "thp8");
    assert.throws(() => repoName("thps9"));
});

test("pins found and moved", () => {
    assert.deepEqual(pinnedRepos(pkg), ["thug2-level-converter-core", "thug2-thaw-level-converter"]);
    const out = repin(pkg, { "thug2-level-converter-core": "cccc3333" });
    assert.match(out, /core\.git#cccc3333"/);
    assert.match(out, /thaw-level-converter\.git#bbbb2222"/);
});

test("a repo releases for its own change or a moved pin, else not", () => {
    const plan = parsePlan({
        label: "X",
        summary: "s",
        repos: { thps3: { source: "c:/x", branch: "x", bump: "minor", message: "m" } },
    });
    const core = "thug2-level-converter-core" as const;
    assert.equal(releaseOf("thug2-thps4-level-converter", plan, [core], new Set()), null);
    assert.deepEqual(releaseOf("thug2-thps4-level-converter", plan, [core], new Set([core])), {
        bump: "patch",
        message: "core pin",
    });
    assert.equal(releaseOf("thug2-thps3-level-converter", plan, [core], new Set())?.bump, "minor");
    assert.equal(pinMessage(["thug2-level-converter-core", "thug2-thaw-level-converter"]), "core + thaw pins");
});

test("plans are checked", () => {
    assert.throws(() => parsePlan({ summary: "s" }), /label/);
    assert.throws(
        () =>
            parsePlan({
                label: "X",
                summary: "s",
                repos: { core: { source: "a", branch: "b", bump: "huge", message: "m" } },
            }),
        /bump/,
    );
    assert.throws(() => parsePlan({ label: "X", summary: "s", reconvert: ["thps9"] }), /reconvert/);
    assert.deepEqual(parsePlan({ label: "X", summary: "s", reconvert: ["thps4"] }).reconvert, ["thps4"]);
});

test("failing tests without the ignored ones", () => {
    const out = "✔ a\n✖ z-fighting gate (3ms)\n✖ failing tests:\n✖ real one\n✖ real one\n";
    assert.deepEqual(failingTests(out, ["z-fighting gate"]), ["✖ real one"]);
});

test("engine changes need a build", () => {
    assert.equal(needsBuild(["tools/x.ts", "docs/a.md", "README.md"]), false);
    assert.equal(needsBuild(["tools/x.ts", "src/game/a.cpp"]), true);
    assert.equal(needsBuild(["CMakeLists.txt"]), true);
});

test("only links into the round's folders are unlinked", () => {
    const links = [
        { at: "C:/w/node_modules/a", target: "C:/r/a" },
        { at: "C:/w/node_modules/b", target: "C:/w/tools/pipeline" },
        { at: "C:/w/node_modules/c", target: "C:/elsewhere/c" },
    ];
    assert.deepEqual(
        unsafeLinks(links, ["C:/w", "C:/r"]).map((l) => l.at),
        ["C:/w/node_modules/c"],
    );
});

test("convert commands", () => {
    assert.equal(convertCommand("thp8"), "thp8/thp8_levels.ts");
    assert.equal(convertCommand("thps3"), "thps3_levels/thps3_levels.ts");
});
