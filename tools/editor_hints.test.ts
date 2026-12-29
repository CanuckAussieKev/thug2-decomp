// NOT ORIGINAL - (round EDHINTS) VS Code's typings for the level script files (tools/qbjs/script_facts.ts: qb.d.ts,
// commands.d.ts, tsconfig.json - what the editor writes beside the .editor.ts files) checked with tsc (the root's
// typescript): every text of the typing corpora that core's compiler accepts, and the editor's own file header, type-check
// with no error - commands.d.ts made from those texts' own calls, so typed members are in play - and what both refuse
// (a command the file doesn't bind, a value no .qb holds, an import "qb" doesn't have) tsc refuses too. What tsc
// can't express (it accepts, the compiler refuses) is docs/qb-ts.md's list.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { CORPUS_FOLDER, readCorpus, textOf } from "./editor_corpus.ts";
import { commandsDts, docsFile, QB_DTS, readDocs, scriptFacts, TSCONFIG } from "./qbjs/script_facts.ts";

const ROOT = path.join(import.meta.dirname, "..");
const TSC = path.join(ROOT, "node_modules", "typescript", "bin", "tsc");

// The editor's header for a new TypeScript file (level_editor_script_rules.cpp file_header): its string literals
// joined - those of its Q branch (round QEDIT) left out.
function editorHeader(): string {
    const cpp = fs.readFileSync(path.join(ROOT, "src", "editor", "level_editor_script_rules.cpp"), "utf8");
    const at = cpp.indexOf("std::string file_header(const std::string& title, Lang lang)");
    assert.ok(at >= 0, "file_header in level_editor_script_rules.cpp");
    const end = cpp.slice(at).search(/\r?\n\}\r?\n/);
    const body = cpp.slice(at, at + end).replace(/if \(lang == Lang::kQ\) \{[\s\S]*?\r?\n {4}\}/, "");
    const literals = [...body.matchAll(/"((?:[^"\\]|\\.)*)"/g)].map((m) => JSON.parse(`"${m[1]}"`) as string);
    return `${literals[0]}Edited level 00000000${literals.slice(1).join("")}`;
}

// The file as the editor writes it next (level_editor_script.cpp write_regions): its commands region leaves out the
// commands the file's own lines bind - the compiler takes a name bound twice, TypeScript refuses it. (A corpus text
// is what was typed, the region as the editor last wrote it: older ones bound Wait twice.)
function asWrittenNext(text: string): string {
    const region =
        /(\/\/ editor:begin commands editor[^\n]*\n)const \{([^}]*)\} = cmd;\n(?=\/\/ editor:end commands editor)/;
    const outside = text.replace(/\/\/ editor:begin [\s\S]*?\/\/ editor:end [^\n]*\n?/g, "");
    const own = new Set(
        [...outside.matchAll(/const \{([^}]*)\} = cmd;/g)].flatMap((m) =>
            (m[1] ?? "")
                .split(",")
                .map((n) => n.trim())
                .filter((n) => n !== ""),
        ),
    );
    return text.replace(region, (_all, begin: string, names: string) => {
        const left = names
            .split(",")
            .map((n) => n.trim())
            .filter((n) => n !== "" && !own.has(n));
        return left.length === 0 ? begin : `${begin}const { ${left.join(", ")} } = cmd;\n`;
    });
}

// The texts the compiler accepts, by name.
function validTexts(): Map<string, string> {
    const out = new Map<string, string>();
    for (const name of ["typing_corpus.txt", "typing_corpus_vscode.txt"]) {
        const { header, cases } = readCorpus(fs.readFileSync(path.join(CORPUS_FOLDER, name), "utf8"));
        for (const c of cases) {
            if (c.options.includes("text") || c.options.includes("nocompile")) continue;
            out.set(`${name}: ${c.name}`, asWrittenNext(textOf(c, header)));
        }
    }
    out.set("the editor's header", editorHeader());
    return out;
}

function tsc(files: Map<string, string>, dts: string): { status: number | null; output: string; names: string[] } {
    const folder = fs.mkdtempSync(path.join(os.tmpdir(), "edhints-"));
    try {
        fs.mkdirSync(path.join(folder, "types"));
        fs.writeFileSync(path.join(folder, "types", "qb.d.ts"), QB_DTS);
        fs.writeFileSync(path.join(folder, "types", "commands.d.ts"), dts);
        fs.writeFileSync(path.join(folder, "tsconfig.json"), TSCONFIG);
        const names: string[] = [];
        [...files.values()].forEach((text, i) => {
            names.push(`case${i}.editor.ts`);
            fs.writeFileSync(path.join(folder, `case${i}.editor.ts`), text);
        });
        const r = spawnSync(process.execPath, [TSC, "-p", path.join(folder, "tsconfig.json"), "--pretty", "false"], {
            encoding: "utf8",
        });
        return { status: r.status, output: `${r.stdout}${r.stderr}`, names };
    } finally {
        fs.rmSync(folder, { recursive: true, force: true });
    }
}

test("every text the compiler accepts type-checks with VS Code's typings", () => {
    const texts = validTexts();
    assert.ok(texts.size >= 100, `${texts.size} texts`);
    for (const [name, text] of texts) assert.ok(compileQb(text, null, { file: "X.editor.ts" }).length > 0, name);
    // (the reader refuses a few the game never has - a literal array of mixed types: left out, as script_facts.ts does)
    const modules = [...texts.values()].flatMap((t, i) => {
        try {
            return [readIR(compileQb(t, null, { file: "X.editor.ts" }), `case${i}.qb`)];
        } catch {
            return [];
        }
    });
    assert.ok(modules.length >= texts.size - 5, `${modules.length} of ${texts.size} read back`);
    // (round EDOCS) with the documentation's JSDoc, as the editor writes it
    const dts = commandsDts(scriptFacts(modules, new Map(), readDocs(docsFile())));
    assert.match(dts, /Obj_MoveToNode\(\.\.\.args: Arg<\{/, "typed members in play");
    assert.match(
        dts,
        /\n {9}\* Moves the object in a straight line to a node\.\n/,
        "the documentation's JSDoc in play",
    );
    assert.match(dts, /\n {9}\* @param args\.\w+ /, "@param lines in play");
    const r = tsc(texts, dts);
    const keys = [...texts.keys()];
    const named = r.output.replace(/case(\d+)\.editor\.ts/g, (_m, i: string) => `[${keys[Number(i)]}]`);
    assert.equal(r.status, 0, named);
    assert.equal(r.output.trim(), "");
});

test("what the compiler refuses and tsc can express, tsc refuses too", () => {
    const bad = new Map([
        ["unbound", 'import { script, cmd } from "qb";\nscript("a", function* (p) {\n    yield* Wait(1);\n});\n'],
        [
            "a boolean",
            'import { script, cmd } from "qb";\nconst { Wait } = cmd;\nscript("a", function* (p) {\n    yield* Wait(true);\n});\n',
        ],
        ["no such helper", 'import { script, nope } from "qb";\nscript("a", function* (p) {\n    nope();\n});\n'],
        [
            "a script's function takes p",
            'import { script } from "qb";\nscript("a", function (p) {\n    return 1;\n});\n',
        ],
    ]);
    for (const [name, text] of bad) assert.throws(() => compileQb(text, null, { file: "X.editor.ts" }), name);
    const facts = scriptFacts([]);
    for (const [name, text] of bad) {
        const r = tsc(new Map([[name, text]]), commandsDts(facts));
        assert.notEqual(r.status, 0, `${name}: tsc refuses it`);
        assert.match(r.output, /error TS\d+/, name);
    }
});
