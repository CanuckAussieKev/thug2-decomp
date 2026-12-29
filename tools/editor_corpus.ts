// NOT ORIGINAL - the Script panel's typing corpora (src/editor/check/typing_corpus*.txt) read as typing_checks.cpp
// reads them: tools/editor_typing.test.ts compiles their texts, tools/editor_hints.test.ts type-checks them with VS
// Code's typings (round EDHINTS).
import assert from "node:assert/strict";
import * as path from "node:path";

export const CORPUS_FOLDER = path.join(import.meta.dirname, "..", "src", "editor", "check");

export type Case = { name: string; sections: Map<string, string[]>; options: string[] };

// The corpus as typing_checks.cpp reads it: `=== header` / `=== case <name>`, `--- <section>`, # lines comments, a
// section's trailing blank lines dropped.
export function readCorpus(text: string): { header: string; cases: Case[] } {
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

// A case's text as typed: the header (unless `bare`) and its expected text.
export const textOf = (c: Case, header: string): string =>
    (c.options.includes("bare") ? "" : header) + (c.sections.get("expect")?.[0] ?? "");
