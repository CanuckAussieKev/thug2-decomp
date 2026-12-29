// NOT ORIGINAL - (round QEDIT) the level editor's script file in Q (NeverScript's text, docs/q-editing.md): the two
// languages kept in step give the same .qb.
//   - Round trip, over every compiling text the editor's corpora type (typing_corpus.txt, typing_corpus_vscode.txt,
//     typing_corpus_q.txt) and the editor's own samples (tools/editor_script_sample.txt / _q.ns - every kind of region):
//     TypeScript -> .qb -> Q -> .qb gives the same program (the definitions' code: core's and NeverScript's compilers
//     lay the name records and line ends out each their own way, and the game reads neither), Q -> .qb -> TypeScript
//     -> .qb likewise, and each made again from its own output is the same text and NeverScript's bytes the same bytes.
//     A text core's reader can't say again (KNOWN_UNSAID) has no Q: the editor keeps its .qb and says so.
//   - The editor's Q sample compiles in NeverScript to the TypeScript sample's program, byte for byte.
//   - Every Q corpus case compiles with NeverScript (a nocompile one is a fragment).
// Needs NeverScript's ns (lib/neverscript.ts findNs: NEVERSCRIPT, the decomp's out\neverscript, a fetched release);
// skipped without it.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import { compileQb } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { findNs } from "thug2-level-converter-core/lib/neverscript.ts";
import { CORPUS_FOLDER, readCorpus } from "./editor_corpus.ts";
import { compileQ, programBytes, qbToQ, qbToTs } from "./qbjs/q_text.ts";

const ns = findNs() ?? undefined;
const skip = ns
    ? false
    : "NeverScript's ns isn't here (NEVERSCRIPT, out\\neverscript or `npx thug2-neverscript fetch`)";
const SCRATCH = path.join(import.meta.dirname, "..", "out", "editor_q_test");
const near = path.join(SCRATCH, "q");
const options = { ...(ns ? { ns } : {}), near };

// The texts core's reader refuses to read back from core's own .qb (not Q's doing - the reader's literal arrays):
// the editor keeps such a file's .qb and says the other language wasn't made.
const KNOWN_UNSAID = new Set([
    "typing_corpus.txt: values: numbers, floats, strings, localised text, pairs, structures with names",
    "typing_corpus.txt: a value wrapped in brackets by typing a bracket over it",
]);

const corpusText = (name: string, lang: "ts" | "q"): [string, string][] => {
    const { header, cases } = readCorpus(fs.readFileSync(path.join(CORPUS_FOLDER, name), "utf8"));
    return cases
        .filter((c) => !c.options.includes("nocompile") && !c.options.includes("text"))
        .map((c): [string, string] => [
            `${name}: ${c.name}`,
            (c.options.includes("bare") ? "" : header) +
                (c.sections.get("expect")?.[0] ?? "") +
                (lang === "q" ? "\n" : ""),
        ]);
};

test("round trip: TypeScript -> Q -> TypeScript and Q -> TypeScript -> Q give the same .qb", { skip }, () => {
    fs.mkdirSync(SCRATCH, { recursive: true });
    const ts: [string, string][] = [
        [
            "editor_script_sample.txt",
            fs.readFileSync(path.join(import.meta.dirname, "editor_script_sample.txt"), "utf8"),
        ],
        ...corpusText("typing_corpus.txt", "ts"),
        ...corpusText("typing_corpus_vscode.txt", "ts"),
    ];
    const q: [string, string][] = [
        [
            "editor_script_sample_q.ns",
            fs.readFileSync(path.join(import.meta.dirname, "editor_script_sample_q.ns"), "utf8"),
        ],
        ...corpusText("typing_corpus_q.txt", "q"),
    ];
    const unsaid: string[] = [];
    let proved = 0;
    for (const [name, text] of ts) {
        const qb = compileQb(text.replaceAll("\r\n", "\n"), null, { file: "CASE.editor.ts" });
        let made: string;
        try {
            made = qbToQ(qb, options);
        } catch (e) {
            unsaid.push(name);
            assert.ok(KNOWN_UNSAID.has(name), `${name}: no Q - ${(e as Error).message.split("\n")[0]}`);
            continue;
        }
        const back = compileQ(made, options);
        assert.ok(programBytes(readIR(qb)).equals(programBytes(readIR(back))), `${name}: TypeScript -> Q -> .qb`);
        const ts2 = qbToTs(back);
        const qb2 = compileQb(ts2, null, { file: "CASE.editor.ts" });
        assert.ok(programBytes(readIR(qb2)).equals(programBytes(readIR(qb))), `${name}: Q -> TypeScript -> .qb`);
        assert.equal(qbToQ(qb2, options), made, `${name}: Q made again from its own .qb is the same text`);
        assert.ok(compileQ(made, options).equals(back), `${name}: NeverScript's bytes the same`);
        proved++;
    }
    for (const [name, text] of q) {
        const qb = compileQ(text.replaceAll("\r\n", "\n"), options);
        const made = qbToTs(qb);
        const back = compileQb(made, null, { file: "CASE.editor.ts" });
        assert.ok(programBytes(readIR(qb)).equals(programBytes(readIR(back))), `${name}: Q -> TypeScript -> .qb`);
        const q2 = qbToQ(back, options);
        const qb2 = compileQ(q2, options);
        assert.ok(programBytes(readIR(qb2)).equals(programBytes(readIR(qb))), `${name}: TypeScript -> Q -> .qb`);
        assert.equal(qbToTs(qb2), made, `${name}: TypeScript made again from its own .qb is the same text`);
        proved++;
    }
    assert.deepEqual(new Set(unsaid), KNOWN_UNSAID, "the texts with no Q are the known ones");
    assert.ok(proved > 130, `${proved} texts proved`);
    fs.rmSync(SCRATCH, { recursive: true, force: true });
});

test("the editor's Q sample compiles to the TypeScript sample's program", { skip }, () => {
    fs.mkdirSync(SCRATCH, { recursive: true });
    const ts = fs
        .readFileSync(path.join(import.meta.dirname, "editor_script_sample.txt"), "utf8")
        .replaceAll("\r\n", "\n");
    const q = fs
        .readFileSync(path.join(import.meta.dirname, "editor_script_sample_q.ns"), "utf8")
        .replaceAll("\r\n", "\n");
    const a = programBytes(readIR(compileQb(ts, null, { file: "SAMPLE.editor.ts" })));
    const b = programBytes(readIR(compileQ(q, { ...options, file: "SAMPLE.editor.ns" })));
    assert.ok(a.length > 1000 && a.equals(b));
    const names = (text: string, re: RegExp) => [...text.matchAll(re)].map((m) => m[1]);
    assert.deepEqual(names(q, /^script (\w+)/gm), names(ts, /^script\("([^"]+)"/gm));
});

test("a Q fault is said with its file and line, as the TypeScript compiler says one", { skip }, () => {
    fs.mkdirSync(SCRATCH, { recursive: true });
    assert.throws(
        () =>
            compileQ("script ok {\n    Wait 1 gameframe\n}\nscript bad {\n    x =\n}\n", {
                ...options,
                file: "LEVEL.editor.ns",
            }),
        (e: Error) => /^LEVEL\.editor\.ns:6: Incomplete assignment$/.test(e.message), // (ns names the line the statement ends on)
    );
});
