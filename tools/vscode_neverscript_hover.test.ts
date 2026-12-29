// NOT ORIGINAL - (round EDOCS) the Q hover in VS Code (tools/vscode-neverscript/hover.js): the word at a place of a .ns
// line told from the q-commands.json the facts tool writes (tools/qbjs/script_facts.ts qCommandsJson) - a statement's
// command, an object's command, a field, a flag, a script named as a value; nothing in a comment, a string, a parameter
// or for an unknown word - and the file found from a script file's folder; the extension registers it for Q.
import assert from "node:assert/strict";
import * as fs from "node:fs";
import { createRequire } from "node:module";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { type CommandDoc, qCommandsJson, scriptFacts } from "./qbjs/script_facts.ts";

const FOLDER = path.join(import.meta.dirname, "vscode-neverscript");
type Commands = Record<string, { name: string; hover: string[] }>;
const hover = createRequire(import.meta.url)(path.join(FOLDER, "hover.js")) as {
    findCommands(file: string): Commands | null;
    hoverLines(commands: Commands | null, line: string, column: number): string[] | null;
    FILE: string;
};

const DOCS = new Map<string, CommandDoc>([
    [
        "Obj_MoveToNode",
        {
            summary: "Moves the object in a straight line to a node.",
            params: { name: "The node." },
            flags: { Orient: "Take the node's angles." },
            confidence: "high",
            source: "src/engine/objects/motion_component.cpp:192",
        },
    ],
    [
        "Wait",
        { summary: "Pauses the script.", confidence: "medium", source: "src/engine/script/script_cfuncs.cpp:397" },
    ],
]);
const json = qCommandsJson(scriptFacts([], new Map(), DOCS));
const commands = (JSON.parse(json) as { commands: Commands }).commands;
const at = (line: string, word: string, offset = 0) => hover.hoverLines(commands, line, line.indexOf(word) + offset);

test("a command, an object's command, a field, a flag", () => {
    const line = "    if Ped01:Obj_MoveToNode name=Path01 Orient // Wait";
    assert.equal(at(line, "Obj_MoveToNode")?.[1], "Moves the object in a straight line to a node.");
    assert.equal(
        at(line, "Obj_MoveToNode", 14)?.[1],
        "Moves the object in a straight line to a node.",
        "just after the word",
    );
    assert.deepEqual(at(line, "name"), ["`name=` - The node.", "A field of Obj_MoveToNode"]);
    assert.deepEqual(at(line, "Orient"), ["`Orient` - Take the node's angles.", "A flag of Obj_MoveToNode"]);
    assert.equal(at("    Wait 1 seconds", "Wait")?.[1], "Pauses the script.");
    assert.match(at("    Wait 1 seconds", "Wait")![2]!, /^_Not fully checked/);
    assert.equal(at("    SpawnScript Wait", "Wait")?.[1], "Pauses the script.", "a command named as a value");
});

test("nothing for a comment, a string, a parameter, a keyword, an unknown word or a number", () => {
    const line = '    Obj_MoveToNode name=<Wait> text="Wait" 12 // Wait';
    assert.equal(hover.hoverLines(commands, line, line.lastIndexOf("Wait")), null);
    assert.equal(hover.hoverLines(commands, line, line.indexOf('"Wait"') + 1), null);
    assert.equal(at(line, "<Wait>", 1), null);
    assert.equal(at(line, "12"), null);
    assert.equal(at("script Wait_test {", "script"), null);
    assert.equal(at("    nothing_known", "nothing"), null);
    assert.equal(hover.hoverLines(null, "Wait", 0), null);
});

test("q-commands.json found from a script file's folder (types\\ beside it); the extension registers the hover", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "qhover-"));
    try {
        fs.mkdirSync(path.join(root, "types"));
        fs.writeFileSync(path.join(root, hover.FILE), json);
        const found = hover.findCommands(path.join(root, "nj.editor.ns"));
        assert.ok(found?.wait, "beside the file");
        fs.mkdirSync(path.join(root, "sub"));
        assert.ok(hover.findCommands(path.join(root, "sub", "x.ns"))?.wait, "a folder above");
        fs.writeFileSync(path.join(root, hover.FILE), JSON.stringify({ version: 99, commands: {} }));
        assert.equal(hover.findCommands(path.join(root, "nj.editor.ns")), null, "another version: none");
    } finally {
        fs.rmSync(root, { recursive: true, force: true });
    }
    const pkg = JSON.parse(fs.readFileSync(path.join(FOLDER, "package.json"), "utf8")) as {
        main?: string;
        activationEvents?: string[];
    };
    assert.equal(pkg.main, "./extension.js");
    assert.deepEqual(pkg.activationEvents, ["onLanguage:neverscript"]);
    const extension = fs.readFileSync(path.join(FOLDER, "extension.js"), "utf8");
    assert.match(extension, /registerHoverProvider\("neverscript"/);
});
