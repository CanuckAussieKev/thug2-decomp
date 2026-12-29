// NOT ORIGINAL - the Script panel's typing corpus (src/editor/check/typing_corpus.txt, round EDTYPING) compiled: the
// editor's check program types every case into the panel's own widget and proves the text comes out as the case says
// (src/editor/check/typing_checks.cpp); this compiles each case's text with core's compile_qb - as the editor's tools
// compile a level's <key>.editor.ts - so what typing gives is a file the game loads. A case marked `nocompile` shows
// a typing rule on text that isn't a whole script (its fragment is still read here, and must stay refused).
// typing_corpus_vscode.txt (round EDTYPING2, an independent VS Code user's cases) likewise; a case marked `text` there
// shows one key's rule on a line or two that is no script at all, and is not compiled.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";

const FOLDER = path.join(import.meta.dirname, "..", "src", "editor", "check");
const CORPUS = path.join(FOLDER, "typing_corpus.txt");
const VSCODE = path.join(FOLDER, "typing_corpus_vscode.txt");

type Case = { name: string; sections: Map<string, string[]>; options: string[] };

// The corpus as typing_checks.cpp reads it: `=== header` / `=== case <name>`, `--- <section>`, # lines comments, a
// section's trailing blank lines dropped.
function readCorpus(text: string): { header: string; cases: Case[] } {
    let header = "";
    const cases: Case[] = [];
    let section = "";
    let current: Case | undefined;
    let headerLines: string[] = [];
    for (const line of text.replaceAll("\r", "").split("\n")) {
        const marker = /^(===|---) (\S+)(?: (.*))?$/.exec(line);
        if (marker) {
            const [, kind, word, rest] = marker;
            section = word ?? "";
            if (kind === "===" && word === "case") {
                current = { name: rest ?? "", sections: new Map(), options: [] };
                cases.push(current);
            } else if (kind === "===" && word === "header") {
                headerLines = [];
            } else if (current && word === "options") {
                current.options = (rest ?? "").split(/\s+/).filter(Boolean);
            } else if (current) {
                assert.ok(!current.sections.has(section), `${current.name}: a second --- ${section}`);
                current.sections.set(section, []);
            }
            continue;
        }
        if (section === "" || line.startsWith("#")) continue;
        if (section === "header" && !current) headerLines.push(line);
        else current?.sections.get(section)?.push(line);
    }
    const joined = (lines: string[]) => {
        const kept = [...lines];
        while (kept.length > 0 && kept.at(-1) === "") kept.pop();
        return kept.join("\n");
    };
    header = `${joined(headerLines)}\n\n`;
    for (const c of cases) for (const [k, v] of c.sections) c.sections.set(k, [joined(v)]);
    return { header, cases };
}

const { header, cases } = readCorpus(fs.readFileSync(CORPUS, "utf8"));
const vscode = readCorpus(fs.readFileSync(VSCODE, "utf8"));
const textOf = (c: Case, head = header) =>
    (c.options.includes("bare") ? "" : head) + (c.sections.get("expect")?.[0] ?? "");

test("the typing corpus has its cases, each with keys and the text they give", () => {
    assert.ok(cases.length >= 40, `${cases.length} cases`);
    for (const c of cases) {
        assert.ok(c.sections.has("keys") && c.sections.has("expect"), `${c.name}: keys and expect`);
    }
});

test("every form of the script language is typed somewhere in the corpus", () => {
    const all = cases.map((c) => textOf(c)).join("\n");
    const forms: [string, RegExp][] = [
        ["an import", /^import \{[^}]*\} from "qb";$/m],
        ["a binding", /^const \{[^}]*\} = cmd;$/m],
        ["a binding below a script", /\}\);\n\nconst \{ Wait \} = cmd;/],
        ["a script with defaults", /script\("[^"]+", \{[^}]+\}, function\* \(p\) \{/],
        ["a global", /^global\("[^"]+", /m],
        ["code() in a global", /code\(function\* \(p\) \{/],
        ["on(...).Command", /yield\* on\(N\.\w+\)\.\w+\(/],
        ["callOn", /yield\* callOn\(/],
        ["call", /yield\* call\(/],
        ["run", /yield\* run\(/],
        ["else if", /\} else if \(/],
        ["else", /\} else \{/],
        ["do ... while", /\} while \(loop\.again\(\d+\)\);/],
        ["while (true)", /while \(true\) \{/],
        ["break", /break;/],
        ["a Random among statements", /const pick0 = random\(/],
        ["a Random among fields", /\.\.\.random\(/],
        ["a switch", /is\(p\.x, 2\) \|\| is\(p\.x, 3\)/],
        ["return", /return \{ speed: 1\.5 \};/],
        ["an assignment", /p\.\w+ = /],
        ["vec", /vec\(/],
        ["f", /f\(\d+\)/],
        ["fbits", /fbits\(0x/],
        ["s", /s\(\{/],
        ["L", /L\("/],
        ["pair", /pair\(/],
        ["N.", /N\.\w+/],
        ["G.", /G\.\w+/],
        ["an escaped quote", /\\"/],
        ["a single-quoted string", /'[^']*'/],
        ["a line comment", /\/\/ /],
        ["a block comment", /\/\*.*\*\//],
        ["nested brackets", /\[\[\{/],
        ["a structure over lines", /\(\{\n\s+\w+: /],
        ["a trailing comma", /,\n\s*[\])}]/],
    ];
    for (const [name, form] of forms) assert.match(all, form, `the corpus types ${name}`);
});

for (const c of cases) {
    const compiles = !c.options.includes("nocompile");
    test(`typed text ${compiles ? "compiles" : "is refused (a fragment)"}: ${c.name}`, () => {
        const ts = textOf(c);
        if (compiles) assert.ok(compileQb(ts, null, { file: "TYPED.editor.ts" }).length > 0);
        else assert.throws(() => compileQb(ts, null, { file: "TYPED.editor.ts" }));
    });
}

test("the VS Code user's corpus has its cases, each with keys and the text they give", () => {
    assert.ok(vscode.cases.length >= 100, `${vscode.cases.length} cases`);
    for (const c of vscode.cases) {
        assert.ok(c.sections.has("keys") && c.sections.has("expect"), `${c.name}: keys and expect`);
    }
    assert.ok(vscode.cases.filter((c) => !c.options.includes("text")).length >= 40, "whole scripts among them");
});

for (const c of vscode.cases) {
    if (c.options.includes("text")) continue;
    const compiles = !c.options.includes("nocompile");
    test(`typed text ${compiles ? "compiles" : "is refused (a fragment)"}: ${c.name}`, () => {
        const ts = textOf(c, vscode.header);
        if (compiles) assert.ok(compileQb(ts, null, { file: "TYPED.editor.ts" }).length > 0);
        else assert.throws(() => compileQb(ts, null, { file: "TYPED.editor.ts" }));
    });
}
