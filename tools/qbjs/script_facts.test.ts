// NOT ORIGINAL - (round EDHINTS) tools/qbjs/script_facts.ts: what the game's scripts say of each command, from .qb
// files compiled here from small TypeScript sources (core's compile_qb) and read back as the game's would be.
import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import {
    commandsDts,
    FACTS_HEADER,
    factsText,
    levelOnly,
    QB_DTS,
    scriptFacts,
    TSCONFIG,
    waitsByName,
    writeFacts,
} from "./script_facts.ts";

const HEAD = 'import { script, on, cmd, call, N, f, vec } from "qb";\n';
const qb = (ts: string) => compileQb(HEAD + ts, null, { file: "x.ts" });
const ir = (ts: string, source: string) => readIR(qb(ts), source);

const GAME = ir(
    `const { Wait, Obj_MoveToNode, helper, idle, plain, SpawnScript } = cmd;
script("helper", { speed: 10, name: N.Ped01 }, function* (p) {
    yield* Wait(1, N.seconds);
    yield* plain({ x: p.time });
});
script("plain", function* (p) {
    yield* SpawnScript({ name: N.helper });
});
script("idle", function* (p) {
    yield* call(p.what);
});
script("caller", function* (p) {
    yield* helper({ speed: f(2) });
    yield* helper({ speed: 3, extra: "x" }, N.quiet);
    yield* on(N.Ped01).Obj_MoveToNode({ name: N.Path01, Speed: 20 }, N.Orient);
    yield* idle();
});
`,
    "scripts\\game\\game.qb",
);
const LEVEL = ir(
    `const { Wait } = cmd;
script("nj_thing", function* (p) {
    yield* Wait(2, N.frames);
});
`,
    "levels\\nj\\nj.qb",
);

test("each command: its kind, calls, fields with their types, values and flags", () => {
    const { commands } = scriptFacts([GAME, LEVEL]);
    const byName = new Map([...commands.values()].map((c) => [c.name, c]));
    const wait = byName.get("Wait")!;
    assert.equal(wait.kind, "cfunc");
    assert.equal(wait.calls, 2);
    assert.deepEqual(Object.fromEntries(wait.values), { int: 2 });
    assert.equal(wait.flags.size, 2);
    const helper = byName.get("helper")!;
    assert.equal(helper.kind, "script");
    assert.deepEqual(helper.where, ["scripts\\game\\game.qb"]);
    assert.equal(helper.calls, 2);
    const fields = new Map([...helper.fields.values()].map((x) => [x.name, x]));
    assert.deepEqual(Object.fromEntries(fields.get("speed")!.types), { int: 2, float: 1 });
    assert.equal(fields.get("speed")!.calls, 2);
    assert.equal(fields.get("speed")!.value, "10");
    assert.equal(fields.get("name")!.value, "N.Ped01");
    assert.equal(fields.get("extra")!.calls, 1);
    assert.ok(fields.get("time")!.read, "a parameter the script reads");
    const move = byName.get("Obj_MoveToNode")!;
    assert.equal(move.kind, "member");
    assert.ok(move.components.length > 0);
    assert.equal(byName.get("SpawnScript")!.kind, "cfunc");
});

test("waits: by name for a command, through the scripts it calls for a script; maybe through a call named at run time", () => {
    const { commands } = scriptFacts([GAME, LEVEL]);
    const waits = (name: string) => [...commands.values()].find((c) => c.name === name)!.waits;
    assert.equal(waits("Wait"), "yes");
    assert.equal(waits("helper"), "yes");
    assert.equal(waits("plain"), "no");
    assert.equal(waits("idle"), "maybe");
    assert.equal(waits("caller"), "yes");
    assert.ok(waitsByName("Obj_WaitMove") && waitsByName("Block") && !waitsByName("SpawnScript"));
});

test("the recording's waits and types are added", () => {
    const hex = (s: string) =>
        [...scriptFacts([GAME]).commands]
            .find(([, c]) => c.name === s)![0]
            .toString(16)
            .padStart(8, "0");
    const recorded = new Map([[`wait ${hex("plain")}`, new Map([["waited", 2]])]]);
    const plain = [...scriptFacts([GAME], recorded).commands.values()].find((c) => c.name === "plain")!;
    assert.equal(plain.waits, "yes");
});

test("facts.txt: the panel's lines (script_assist::parse_facts reads them)", () => {
    const text = factsText(scriptFacts([GAME, LEVEL]), "abc");
    const lines = text.split("\n");
    assert.equal(lines[0], FACTS_HEADER);
    assert.equal(lines[1], "key\tabc");
    const at = lines.findIndex((l) => l.startsWith("command\thelper\t"));
    assert.equal(lines[at], "command\thelper\tscript\tyes\t2\tscripts\\game\\game.qb\t");
    assert.match(text, /\nfield\tspeed\tint 2, float 1\t2\t10\t0\n/);
    assert.match(text, /\nflag\tquiet\t1\n/);
    assert.match(text, /\ncommand\tWait\tcfunc\tyes\t2\t\t\nvalue\tint 2\nflag\t/);
});

test("VS Code's typings: a level's scripts left out, each command's fields typed as seen", () => {
    const facts = scriptFacts([GAME, LEVEL]);
    const nj = [...facts.commands.values()].find((c) => c.name === "nj_thing")!;
    assert.ok(levelOnly(nj));
    const dts = commandsDts(facts);
    assert.doesNotMatch(dts, /nj_thing/);
    assert.match(dts, /helper\(\.\.\.args: Arg<\{ [^}]*speed\?: Int \| Float[^}]*\}>\[\]\): Command;/);
    assert.match(dts, / Wait\(\.\.\.args: Value\[\]\): Command;/);
    assert.match(
        dts,
        /\/\*\* C function\. Waits\. The game's scripts call it 2 times\. Values: Int\. Flags: N\.\w+, N\.\w+\. \*\//,
    );
    assert.match(QB_DTS, /declare module "qb"/);
    assert.deepEqual(JSON.parse(TSCONFIG).include, ["*.editor.ts", "types/*.d.ts"]);
});

test("a game folder: Anteara Mod's and a converter's source scripts left out; made again only when the files change", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "facts-"));
    try {
        fs.mkdirSync(path.join(root, "Data", "scripts", "game"), { recursive: true });
        fs.writeFileSync(
            path.join(root, "Data", "scripts", "game", "a.qb"),
            qb('const { Wait } = cmd;\nscript("mine", function* (p) {\n    yield* Wait(1);\n});\n'),
        );
        fs.mkdirSync(path.join(root, "thug2-decomp-data", "anteara", "scripts"), { recursive: true });
        fs.writeFileSync(
            path.join(root, "thug2-decomp-data", "anteara", "scripts", "b.qb"),
            qb('const { Wait } = cmd;\nscript("anteara_only", function* (p) {\n    yield* Wait(1);\n});\n'),
        );
        const out = path.join(root, "out");
        const layouts = path.join(root, "layouts");
        const first = writeFacts(root, { out, layouts });
        assert.ok(first.made);
        const text = fs.readFileSync(first.factsFile, "utf8");
        assert.match(text, /\ncommand\tmine\tscript\t/);
        assert.doesNotMatch(text, /anteara_only/);
        assert.ok(fs.existsSync(path.join(layouts, "types", "qb.d.ts")));
        assert.ok(fs.existsSync(path.join(layouts, "types", "commands.d.ts")));
        assert.ok(fs.existsSync(path.join(layouts, "tsconfig.json")));
        assert.equal(writeFacts(root, { out, layouts }).made, false, "nothing changed: not made again");
        fs.writeFileSync(
            path.join(root, "Data", "scripts", "game", "a.qb"),
            qb('const { Wait } = cmd;\nscript("mine2", function* (p) {\n    yield* Wait(1);\n});\n'),
        );
        assert.equal(writeFacts(root, { out, layouts }).made, true, "a script changed: made again");
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
});
