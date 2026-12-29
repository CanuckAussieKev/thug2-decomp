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
    type CommandDoc,
    commandsDts,
    type Docs,
    FACTS_HEADER,
    factsText,
    levelOnly,
    NOT_FULLY_CHECKED,
    QB_DTS,
    qCommandsJson,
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
    assert.match(text, /\nfield\tspeed\tint 2, float 1\t2\t10\t0\t\n/);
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

// --- the documentation (round EDOCS) ---------------------------------------------------------------------------------

const DOCS: Docs = new Map<string, CommandDoc>([
    [
        "Obj_MoveToNode",
        {
            summary: "Moves the object in a straight line to a node.",
            params: { name: "The node.", Deceleration: "Not read by the game." },
            flags: { Orient: "Take the node's angles." },
            waits: "No - use Obj_WaitMove.",
            notes: "Stops path following.",
            source: "src/engine/objects/motion_component.cpp:192",
            confidence: "high",
        },
    ],
    [
        "Wait",
        {
            summary: "Pauses the script.",
            values: ["Duration: milliseconds."],
            returns: "Always true.",
            source: "src/engine/script/script_cfuncs.cpp:397",
            confidence: "medium",
        },
    ],
    [
        "Not_Here",
        { summary: "Not a command of this game.", kind: "missing", source: "src/x.cpp:1", confidence: "high" },
    ],
    ["helper", { summary: "Not a command of this game.", kind: "missing", confidence: "high" }],
]);

test("the documentation merged: on a command and its fields, a command no script calls added, a game script's own facts kept", () => {
    const { commands } = scriptFacts([GAME, LEVEL], new Map(), DOCS);
    const byName = new Map([...commands.values()].map((c) => [c.name, c]));
    const move = byName.get("Obj_MoveToNode")!;
    assert.equal(move.doc?.summary, "Moves the object in a straight line to a node.");
    const fields = new Map([...move.fields.values()].map((x) => [x.name, x]));
    assert.equal(fields.get("name")!.doc, "The node.");
    assert.equal(fields.get("name")!.calls, 1, "a field's calls kept");
    assert.equal(fields.get("Deceleration")!.calls, 0, "a documented field no call passes is added");
    const added = byName.get("Not_Here")!;
    assert.equal(added.calls, 0);
    assert.equal(added.doc?.kind, "missing");
    assert.equal(
        byName.get("helper")!.doc,
        undefined,
        "a script the game files define: a 'missing' entry not put on it",
    );
    assert.equal(byName.get("helper")!.kind, "script");
});

test("facts.txt: the documentation's lines after the command, a field's text in its seventh cell", () => {
    const text = factsText(scriptFacts([GAME, LEVEL], new Map(), DOCS), "abc");
    assert.match(
        text,
        /\ncommand\tObj_MoveToNode\tmember\tno\t1\t\t[^\n]*\ndoc\tMoves the object in a straight line to a node\.\thigh\t\tsrc\/engine\/objects\/motion_component\.cpp:192\nwaitsdoc\tNo - use Obj_WaitMove\.\nnotes\tStops path following\.\nflagdoc\tOrient\tTake the node's angles\.\nfield\tname\tname 1\t1\t\t0\tThe node\.\n/,
    );
    assert.match(text, /\nfield\tDeceleration\t\t0\t\t0\tNot read by the game\.\n/);
    assert.match(
        text,
        /\ncommand\tWait\tcfunc\tyes\t2\t\t\ndoc\tPauses the script\.\tmedium\t\t[^\n]*\nreturns\tAlways true\.\nvaluedoc\tDuration: milliseconds\.\n/,
    );
    assert.match(text, /\ndoc\tNot a command of this game\.\thigh\tmissing\tsrc\/x\.cpp:1\n/);
});

test("commands.d.ts: JSDoc from the documentation - summary, not fully checked, waits, flags, @param, @returns, notes, source", () => {
    const dts = commandsDts(scriptFacts([GAME, LEVEL], new Map(), DOCS));
    const block = (name: string) => {
        const at = dts.indexOf(`        ${name}(...args`);
        return dts.slice(dts.lastIndexOf("/**", at), at);
    };
    const move = block("Obj_MoveToNode");
    assert.match(
        move,
        /^\/\*\*\n {9}\* Moves the object in a straight line to a node\.\n {9}\*\n {9}\* Member function\. On: /,
    );
    assert.match(move, /\n {9}\* Waits: No - use Obj_WaitMove\.\n/);
    assert.doesNotMatch(move, /Returns at once/, "the documentation's waits, not the name rule's");
    assert.match(move, /\n {9}\* - `N\.Orient` - Take the node's angles\.\n/);
    assert.match(
        move,
        /\n {9}\* @param args\.name The node\.\n {9}\* @param args\.Deceleration Not read by the game\.\n/,
    );
    assert.match(move, /\n {9}\* Engine: src\/engine\/objects\/motion_component\.cpp:192\n/);
    assert.doesNotMatch(move, new RegExp(NOT_FULLY_CHECKED));
    const wait = block("Wait");
    assert.match(wait, new RegExp(`Pauses the script\\.\\n {9}\\* ${NOT_FULLY_CHECKED.replaceAll(".", "\\.")}\\n`));
    assert.match(wait, /\n {9}\* Values:\n {9}\* - Duration: milliseconds\.\n/);
    assert.match(wait, /\n {9}\* @returns Always true\.\n/);
    assert.match(dts, /\/\*\* The node\. - passed 1 time \*\/ name\?: Name/, "a field's member carries its text");
    const missing = block("Not_Here");
    assert.match(missing, /Not a command of this game\./);
    assert.doesNotMatch(missing, /Engine:/, "a missing name has no engine source");
    assert.match(
        dts,
        /\/\*\* Script\. Waits\. Defined in scripts\\game\\game\.qb\./,
        "an undocumented script: its facts as before",
    );
});

test("q-commands.json: the Q hover's lines - summary, not fully checked, fields, flags, what it is", () => {
    const q = JSON.parse(qCommandsJson(scriptFacts([GAME, LEVEL], new Map(), DOCS))) as {
        version: number;
        commands: Record<
            string,
            { name: string; hover: string[]; fields: Record<string, string>; flags: Record<string, string> }
        >;
    };
    assert.equal(q.version, 1);
    const move = q.commands.obj_movetonode!;
    assert.equal(move.hover[0], "```\nObj_MoveToNode name= speed= Deceleration=\n```");
    assert.equal(move.hover[1], "Moves the object in a straight line to a node.");
    assert.match(
        move.hover[2]!,
        /^Member function \(.*\) - Waits: No - use Obj\\_WaitMove\. - the game calls it once$/,
    );
    assert.equal(move.fields.name, "`name=` name - passed once - The node.");
    assert.equal(move.flags.orient, "`Orient` - Take the node's angles.");
    assert.equal(q.commands.wait!.hover[2], `_${NOT_FULLY_CHECKED}_`);
    assert.match(q.commands.not_here!.hover[2]!, /^Not a command of this game/);
    assert.equal(q.commands.nj_thing, undefined, "a level's script left out");
});
