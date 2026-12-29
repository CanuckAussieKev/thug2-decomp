// NOT ORIGINAL - (round QEDIT) the NeverScript (Q) TextMate grammar (tools/vscode-neverscript/syntaxes/neverscript.tmLanguage.json - VS Code's
// colours for a .ns): every case of colours.txt coloured as it says, by a small TextMate engine of our own (the rules
// VS Code's has: at each place the pattern matching earliest wins, the first listed on a tie; begin / end rules run
// over lines; a match's captures scope its groups). The level editor's check program reads the same file for the
// Script panel's colours (src/editor/check/q_checks.cpp), so the two colourings agree. Also: the extension's files
// say the same language, extensions and grammar.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";

const HERE = path.join(import.meta.dirname, "vscode-neverscript");

interface Rule {
    name?: string;
    match?: string;
    begin?: string;
    end?: string;
    captures?: Record<string, { name?: string }>;
    beginCaptures?: Record<string, { name?: string }>;
    endCaptures?: Record<string, { name?: string }>;
    patterns?: Rule[];
    include?: string;
}
interface Grammar {
    scopeName: string;
    patterns: Rule[];
    repository: Record<string, Rule>;
}

// A run of text and its scope ("" none).
interface Run {
    text: string;
    scope: string;
}

// The rules a list stands for, includes followed.
function flatten(rules: Rule[], grammar: Grammar): Rule[] {
    const out: Rule[] = [];
    for (const rule of rules) {
        if (rule.include?.startsWith("#")) {
            const named = grammar.repository[rule.include.slice(1)];
            assert.ok(named, `no repository rule ${rule.include}`);
            if (named.match || named.begin) out.push(named);
            else out.push(...flatten(named.patterns ?? [], grammar));
        } else {
            out.push(rule);
        }
    }
    return out;
}

const regex = (source: string): RegExp => new RegExp(source, "dgu");

// The runs of a match: its captures' groups scoped, the rest the rule's own scope.
function matchRuns(m: RegExpExecArray, scope: string, captures: Rule["captures"]): Run[] {
    const whole = m[0];
    const start = m.index;
    const marks = new Array<string>(whole.length).fill(scope);
    for (const [group, value] of Object.entries(captures ?? {})) {
        const span = m.indices?.[Number(group)];
        if (!span || !value.name) continue;
        for (let i = span[0]; i < span[1]; i++) marks[i - start] = value.name;
    }
    const runs: Run[] = [];
    for (let i = 0; i < whole.length; i++) {
        const last = runs.at(-1);
        if (last && last.scope === marks[i]) last.text += whole[i];
        else runs.push({ text: whole[i] ?? "", scope: marks[i] ?? "" });
    }
    return runs;
}

// Each line's runs, lines coloured in order (a begin / end rule carried over).
export function tokenize(text: string, grammar: Grammar): Run[][] {
    const top = flatten(grammar.patterns, grammar);
    const out: Run[][] = [];
    let open: Rule | null = null; // a begin / end rule running over lines
    for (const line of text.split("\n")) {
        const runs: Run[] = [];
        let at = 0;
        while (at < line.length) {
            if (open) {
                const end = regex(open.end ?? "$");
                end.lastIndex = at;
                const m = end.exec(line);
                const stop = m ? m.index + m[0].length : line.length;
                runs.push({ text: line.slice(at, stop), scope: open.name ?? "" });
                at = stop;
                if (m) open = null;
                continue;
            }
            let best: { m: RegExpExecArray; rule: Rule } | null = null;
            for (const rule of top) {
                const r = regex(rule.match ?? rule.begin ?? "");
                r.lastIndex = at;
                const m = r.exec(line);
                if (m && m[0].length > 0 && (!best || m.index < best.m.index)) best = { m, rule };
            }
            if (!best) {
                runs.push({ text: line.slice(at), scope: "" });
                break;
            }
            if (best.m.index > at) runs.push({ text: line.slice(at, best.m.index), scope: "" });
            if (best.rule.match) {
                runs.push(...matchRuns(best.m, best.rule.name ?? "", best.rule.captures));
                at = best.m.index + best.m[0].length;
            } else {
                runs.push({ text: best.m[0], scope: best.rule.name ?? "" });
                at = best.m.index + best.m[0].length;
                // the rest of the rule on this line: its inner patterns (an escape) are its scope too
                const rule = best.rule;
                const end = regex(rule.end ?? "$");
                const inner = flatten(rule.patterns ?? [], grammar);
                let closed = false;
                while (at <= line.length) {
                    end.lastIndex = at;
                    const e = end.exec(line);
                    let skip: RegExpExecArray | null = null;
                    for (const p of inner) {
                        const r = regex(p.match ?? "");
                        r.lastIndex = at;
                        const m = r.exec(line);
                        if (m && (!skip || m.index < skip.index)) skip = m;
                    }
                    if (skip && (!e || skip.index < e.index)) {
                        runs.push({ text: line.slice(at, skip.index + skip[0].length), scope: rule.name ?? "" });
                        at = skip.index + skip[0].length;
                        continue;
                    }
                    if (e) {
                        runs.push({ text: line.slice(at, e.index + e[0].length), scope: rule.name ?? "" });
                        at = e.index + e[0].length;
                        closed = true;
                    } else {
                        runs.push({ text: line.slice(at), scope: rule.name ?? "" });
                        at = line.length;
                    }
                    break;
                }
                if (!closed) open = rule;
                if (at >= line.length) break;
            }
        }
        out.push(runs);
    }
    return out;
}

// A scope's kind as colours.txt names it ("" not listed: names, fields, parameters, punctuation).
function kindOf(scope: string): string {
    if (scope.startsWith("comment")) return "com";
    if (scope.startsWith("string") || scope.startsWith("constant.character.escape")) return "str";
    if (scope.startsWith("constant.numeric")) return "num";
    if (scope.startsWith("keyword.control")) return "key";
    if (scope.startsWith("support.function")) return "cmd";
    if (scope.startsWith("entity.name.function")) return "scr";
    if (scope.startsWith("variable.other.object")) return "node";
    return "";
}

// A line's coloured words as colours.txt writes them: each run of one kind trimmed, its spaces as "·"; a keyword,
// command or number run split at its blanks.
export function described(runs: Run[]): string {
    const merged: { text: string; kind: string }[] = [];
    for (const run of runs) {
        const kind = kindOf(run.scope);
        const last = merged.at(-1);
        if (last && last.kind === kind) last.text += run.text;
        else merged.push({ text: run.text, kind });
    }
    const words: string[] = [];
    for (const { text, kind } of merged) {
        if (!kind) continue;
        if (kind === "str" || kind === "com") words.push(`${text.trim().replaceAll(" ", "·")}=${kind}`);
        else for (const w of text.trim().split(/\s+/)) if (w) words.push(`${w}=${kind}`);
    }
    return words.join(" ");
}

// colours.txt's cases: each line and what it colours.
export function cases(text: string): { line: string; want: string }[] {
    const out: { line: string; want: string }[] = [];
    for (const l of text.replaceAll("\r", "").split("\n")) {
        if (l.startsWith("#") || l === "") continue;
        const last = out.at(-1);
        if (l.startsWith("=> ") && last) last.want = l.slice(3);
        else out.push({ line: l, want: "" });
    }
    return out;
}

const grammar = JSON.parse(
    fs.readFileSync(path.join(HERE, "syntaxes", "neverscript.tmLanguage.json"), "utf8"),
) as Grammar;

test("the Q grammar colours every case of colours.txt as it says", () => {
    const all = cases(fs.readFileSync(path.join(HERE, "colours.txt"), "utf8"));
    assert.ok(all.length > 15);
    const lines = tokenize(all.map((c) => c.line).join("\n"), grammar);
    all.forEach((c, i) => {
        assert.equal(described(lines[i] ?? []), c.want, c.line);
    });
});

test("the Q grammar colours the editor's own Q sample: every script's name, no command left plain at a line's start", () => {
    const sample = fs
        .readFileSync(path.join(import.meta.dirname, "editor_script_sample_q.ns"), "utf8")
        .replaceAll("\r", "");
    const lines = tokenize(sample, grammar);
    const names = [...sample.matchAll(/^script (\w+)/gm)].map((m) => m[1]);
    const coloured = lines.flatMap((runs) => runs.filter((r) => kindOf(r.scope) === "scr").map((r) => r.text));
    assert.deepEqual(coloured, names);
    sample.split("\n").forEach((line, i) => {
        const m = /^ {4}([A-Za-z_]\w*)(?:\s|$)/.exec(line);
        if (!m || ["if", "else", "while", "return", "break"].includes(m[1] ?? "")) return;
        const first = (lines[i] ?? []).find((r) => r.text.trim() !== "");
        assert.equal(kindOf(first?.scope ?? ""), "cmd", line);
    });
});

test("the extension says one language: its id, its extensions, the grammar's scope", () => {
    const manifest = JSON.parse(fs.readFileSync(path.join(HERE, "package.json"), "utf8")) as {
        contributes: {
            languages: { id: string; extensions: string[]; configuration: string }[];
            grammars: { language: string; scopeName: string; path: string }[];
        };
    };
    const [language] = manifest.contributes.languages;
    const [syntax] = manifest.contributes.grammars;
    assert.ok(language && syntax);
    assert.equal(syntax.language, language.id);
    assert.equal(syntax.scopeName, grammar.scopeName);
    assert.ok(language.extensions.includes(".ns"));
    assert.ok(fs.existsSync(path.join(HERE, syntax.path)) && fs.existsSync(path.join(HERE, language.configuration)));
});
