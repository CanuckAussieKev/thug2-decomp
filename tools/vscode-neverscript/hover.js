// NOT ORIGINAL - (round EDOCS) the Q hover's text, without VS Code (extension.js shows it; tools/vscode_neverscript.test.ts
// checks it): what a word of a .ns file is - a statement's command, one of its fields (`name=`), a flag, a command or
// script named as a value - and the lines the level editor's facts tool wrote for it into types\q-commands.json beside
// the level script files (tools/qbjs/script_facts.ts qCommandsJson). No language server: the file is read as it is.
"use strict";

const fs = require("node:fs");
const path = require("node:path");

const FILE = path.join("types", "q-commands.json");
const VERSION = 1;
// Statement words that lead to the command (it comes after them) and those that are no call.
const LEADS = new Set(["if", "else", "elseif", "not", "while"]);
const KEYWORDS = new Set([
    "script",
    "endscript",
    "begin",
    "repeat",
    "break",
    "return",
    "switch",
    "case",
    "default",
    "endswitch",
    "random",
    "random2",
    "random3",
    "randomrange",
    "and",
    "or",
]);

const cache = new Map(); // file -> { mtime, data }

// The q-commands.json for a file: in its folder's types\ or a folder above (null: none, or not this version).
function findCommands(file) {
    for (let folder = path.dirname(file); ; folder = path.dirname(folder)) {
        const candidate = path.join(folder, FILE);
        if (fs.existsSync(candidate)) return readCommands(candidate);
        if (path.dirname(folder) === folder) return null;
    }
}

function readCommands(file) {
    const mtime = fs.statSync(file).mtimeMs;
    const had = cache.get(file);
    if (had && had.mtime === mtime) return had.data;
    let data = null;
    try {
        const parsed = JSON.parse(fs.readFileSync(file, "utf8"));
        data = parsed && parsed.version === VERSION && parsed.commands ? parsed.commands : null;
    } catch {
        data = null;
    }
    cache.set(file, { mtime, data });
    return data;
}

const isWord = (c) => /[A-Za-z0-9_]/.test(c);

// The statement's command on a line: its first word after `if`, `else`, `not`, `!`, and an object's `obj:`.
function statementCommand(line) {
    const code = line.replace(/\/\/.*$/, "");
    const words = [...code.matchAll(/(!?)([A-Za-z_][A-Za-z0-9_]*)(\s*:(?!:))?/g)];
    for (const m of words) {
        const word = m[2];
        const lower = word.toLowerCase();
        if (LEADS.has(lower)) continue;
        if (KEYWORDS.has(lower)) return null;
        if (m[3]) continue; // (obj: - the command comes next)
        const after = code.slice(m.index + m[0].length).trimStart();
        if (after.startsWith("=")) return null; // (an assignment)
        return { name: word, start: m.index + m[1].length };
    }
    return null;
}

// The hover's Markdown paragraphs for the word at `column` of `line` (null: nothing to tell).
function hoverLines(commands, line, column) {
    if (!commands) return null;
    let start = Math.min(column, line.length);
    if ((start >= line.length || !isWord(line[start])) && start > 0 && isWord(line[start - 1])) --start;
    if (start >= line.length || !isWord(line[start])) return null;
    while (start > 0 && isWord(line[start - 1])) --start;
    let end = start;
    while (end < line.length && isWord(line[end])) ++end;
    const word = line.slice(start, end);
    if (/^[0-9]/.test(word)) return null;
    const before = line.slice(0, start);
    if (before.includes("//") || (before.match(/"/g) || []).length % 2 === 1) return null; // (a comment, a string)
    if (before.endsWith("<") || before.endsWith("#")) return null; // (a parameter, a checksum)
    const statement = statementCommand(line);
    const own = statement ? commands[statement.name.toLowerCase()] : undefined;
    const after = line.slice(end).trimStart();
    if (after.startsWith("=") && !after.startsWith("==")) {
        const field = own && own.fields[word.toLowerCase()];
        return field ? [field, `A field of ${own.name}`] : null;
    }
    if (statement && start !== statement.start && own) {
        const flag = own.flags[word.toLowerCase()];
        if (flag) return [flag, `A flag of ${own.name}`];
    }
    const command = commands[word.toLowerCase()];
    return command ? command.hover : null;
}

module.exports = { findCommands, hoverLines, statementCommand, FILE, VERSION };
