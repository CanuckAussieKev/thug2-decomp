// NOT ORIGINAL - (round EDUI) the level editor's own text: every English string its code shows, gathered from src/editor
// into the string table a translation starts from - src/editor/editor_text_en.txt, shipped beside the plugin
// (plugins\editor_text_en.txt; the editor reads plugins\editor_text_<language>.txt for the game's language -
// src/editor/level_editor_lang.h).
//
//     node tools/editor_text.ts [--write] [--check]
//
// Prints how many texts it found; --write puts them in the table; --check fails when the table isn't what src/editor
// gives (npm test runs it: editor_text.test.ts). A translation is a copy of the table with the second cell filled
// (TAB between the cells; \t \n \\ escapes; a printf conversion - %s, %d, %.1f - in the English text stands for what
// is put in at run time and goes into the translation's own conversions in the same order).
//
// What is gathered: the string literals given to lang::tr; the editor's text sinks (gui::text / text_disabled /
// text_colored / text_wrapped / tooltip, hud::get_message, show_message, log_panel::error, the action registry's
// get_make / add_action names, categories and tips, get_menu and a menu item's .label); the messages put in
// `*message = "..."` / `state.message = "..."`; and a table's `.title = "..."` entries. A literal of no letters (an id, a
// format of holes) isn't a text.

import * as fs from "node:fs";
import * as path from "node:path";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const ROOT = path.join(import.meta.dirname, "..");
const EDITOR = path.join(ROOT, "src", "editor");
export const TABLE = path.join(EDITOR, "editor_text_en.txt");

// A C++ string literal at `at` (its opening quote): its text (escapes read - \xHH bytes as the UTF-8 they spell, as
// the compiler puts them in the plugin) and where it ends.
export function literalAt(text: string, at: number): { value: string; end: number } | null {
    if (text[at] !== '"') {
        return null;
    }
    const bytes: number[] = [];
    const put = (part: string): void => {
        bytes.push(...Buffer.from(part, "utf8"));
    };
    let i = at + 1;
    while (i < text.length && text[i] !== '"') {
        if (text[i] === "\\") {
            const next = text[i + 1] ?? "";
            const hex = /^x([0-9A-Fa-f]{1,2})/.exec(text.slice(i + 1, i + 4));
            if (hex !== null) {
                bytes.push(Number.parseInt(hex[1] ?? "0", 16));
                i += 1 + hex[0].length;
                continue;
            }
            put(next === "n" ? "\n" : next === "t" ? "\t" : next);
            i += 2;
        } else {
            put(text[i] ?? "");
            i += 1;
        }
    }
    return { value: Buffer.from(bytes).toString("utf8"), end: i + 1 };
}

// The literals from `open` (just after a call's '(') to the call's ')': the arguments that are literals alone, adjacent
// ones joined ("a" "b" -> "ab"). A literal in an expression ("Gap " + name) is left out: the text shown is made at run
// time, and no key fits it. `skipFirst`: the first argument isn't text (an action's id).
export function callLiterals(text: string, open: number, skipFirst = false): string[] {
    const out: string[] = [];
    let depth = 0;
    let argument = 0;
    let pending: string | null = null;
    let other = false; // (the argument holds more than literals)
    const flush = (): void => {
        if (pending !== null && !other && !(skipFirst && argument === 0)) {
            out.push(pending);
        }
        pending = null;
        other = false;
    };
    for (let i = open; i < text.length; i += 1) {
        const c = text[i] ?? "";
        if (c === '"') {
            const literal = literalAt(text, i);
            if (literal === null) {
                break;
            }
            pending = (pending ?? "") + literal.value;
            i = literal.end - 1;
            continue;
        }
        if (c === "/" && text[i + 1] === "/") {
            i = text.indexOf("\n", i);
            if (i < 0) {
                break;
            }
            continue;
        }
        if (/\s/.test(c)) {
            continue;
        }
        if (c === "(" || c === "{" || c === "[") {
            depth += 1;
        } else if (c === ")" || c === "}" || c === "]") {
            if (depth === 0) {
                flush();
                break;
            }
            depth -= 1;
        } else if (c === "," && depth === 0) {
            flush();
            argument += 1;
            continue;
        }
        if (depth === 0) {
            other = true;
        } else if (pending === null) {
            other = true; // (a call or a brace before any literal of this argument)
        }
    }
    return out;
}

// The calls whose literal arguments are shown, and whether their first argument is an id.
const SINKS: ReadonlyArray<{ call: RegExp; skipFirst: boolean }> = [
    { call: /\blang::tr\(/g, skipFirst: false },
    { call: /\bgui::(?:text|text_disabled|text_colored|text_wrapped|tooltip)\(/g, skipFirst: false },
    { call: /\bhud::get_message\(/g, skipFirst: false },
    { call: /\bshow_message\(/g, skipFirst: false },
    { call: /\blog_panel::error\(/g, skipFirst: false },
    { call: /\bget_make\(/g, skipFirst: true },
    { call: /\badd_action\(/g, skipFirst: true },
    { call: /\bget_menu\(/g, skipFirst: false },
    { call: /\bop_button\(/g, skipFirst: false }, // (the Chains panel's buttons: label, tip, why not - each through tr)
];
const ASSIGNED = /(?:\*message|state\.message|\.label)\s*=\s*(?="|std::string\(")/g;
// A table's shown name: a designated initializer `.title = "..."` (the menus' When / Do steps, goal types - the code
// shows them through lang::tr, so the literal is the key).
const TITLED = /\.title\s*=\s*(?=")/g;

// Whether a literal is a text: a letter outside its ImGui id ("Log###editorLog": "Log"), and not a log line's.
export function isText(value: string): boolean {
    const shown = shownPart(value);
    const words = shown.replace(/%%|%[-+ #0]*[\d*]*(?:\.[\d*]+)?(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfFgGaAcsp]/g, "");
    return /[A-Za-z]{2}/.test(words) && !shown.startsWith("level editor:");
}

// The shown part of a label (its ImGui id left off: lang::tr translates only that).
export function shownPart(value: string): string {
    return value.split("##")[0] ?? "";
}

// The texts of one source file, in the order they appear.
export function textsOf(source: string): string[] {
    const out: string[] = [];
    for (const sink of SINKS) {
        for (const match of source.matchAll(sink.call)) {
            for (const value of callLiterals(source, (match.index ?? 0) + match[0].length, sink.skipFirst)) {
                if (isText(value)) {
                    out.push(shownPart(value));
                }
            }
        }
    }
    for (const match of source.matchAll(ASSIGNED)) {
        let at = (match.index ?? 0) + match[0].length;
        const wrapped = source.startsWith("std::string(", at);
        if (wrapped) {
            at += "std::string(".length;
        }
        const literal = literalAt(source, at);
        const after = literal === null ? "" : source.slice(literal.end).trimStart();
        const alone = wrapped ? /^\)\s*;/.test(after) : after.startsWith(";");
        if (literal !== null && alone && isText(literal.value)) {
            out.push(shownPart(literal.value));
        }
    }
    for (const match of source.matchAll(TITLED)) {
        const literal = literalAt(source, (match.index ?? 0) + match[0].length);
        const after = literal === null ? "" : source.slice(literal.end).trimStart();
        if (literal !== null && (after.startsWith(",") || after.startsWith("}")) && isText(literal.value)) {
            out.push(shownPart(literal.value));
        }
    }
    return out;
}

// A cell as the table writes it (level_editor_ui_rules.h escape_cell).
export function escapeCell(text: string): string {
    return text.replaceAll("\\", "\\\\").replaceAll("\t", "\\t").replaceAll("\n", "\\n");
}

// Every text of src/editor (its .cpp files, sorted by name; each text once, sorted).
export function editorTexts(): string[] {
    const files = fs
        .readdirSync(EDITOR)
        .filter((name) => name.endsWith(".cpp"))
        .sort();
    const texts = new Set<string>();
    for (const name of files) {
        for (const value of textsOf(fs.readFileSync(path.join(EDITOR, name), "utf8"))) {
            texts.add(value);
        }
    }
    return [...texts].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
}

export function tableText(texts: readonly string[]): string {
    const head = [
        "# The level editor's text in English - made by node tools/editor_text.ts --write; don't edit by hand.",
        "# A translation: copy this file to editor_text_<language>.txt (fr, de, es, it, nl, pt, ja) beside the plugin",
        "# and put the translation after each TAB. %s, %d, %.1f... are filled in at run time, in the same order.",
        "# An empty translation shows the English.",
    ];
    return [...head, ...texts.map((value) => `${escapeCell(value)}\t`)].join("\n") + "\n";
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values } = parseCli("editor_text.ts [--write] [--check]", {
        args: argv,
        options: {
            write: { type: "boolean", default: false },
            check: { type: "boolean", default: false },
        },
    });
    const texts = editorTexts();
    const text = tableText(texts);
    if (values.write) {
        fs.writeFileSync(TABLE, text, "utf8");
        print(`editor_text: ${texts.length} texts -> ${path.relative(ROOT, TABLE)}`);
        return 0;
    }
    if (values.check) {
        const now = fs.existsSync(TABLE) ? fs.readFileSync(TABLE, "utf8").replaceAll("\r\n", "\n") : "";
        if (now !== text) {
            exitWith(
                "editor_text: src/editor/editor_text_en.txt isn't what src/editor gives - run node tools/editor_text.ts --write",
            );
        }
        print(`editor_text: ${texts.length} texts, the table is up to date`);
        return 0;
    }
    print(`editor_text: ${texts.length} texts`);
    return 0;
}

if (isMain(import.meta.url)) {
    void runMain(() => main());
}
