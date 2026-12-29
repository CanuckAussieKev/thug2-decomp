// NOT ORIGINAL - (round EDOCS) data/script_docs/commands.json, the script commands' documentation (its README): it
// parses, every entry has a summary and a valid confidence and kind, its texts are plain non-empty strings, its fields'
// and flags' names are names, its source is a file:line of this repo - and its names are what it says: an engine
// command is in core's command tables or registered by our engine (its name or checksum in src/), a "missing" or
// "script" one is neither.
import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import { checksum } from "thug2-level-converter-core/level_port/qbts/checksum.ts";
import { CFUNC_NAMES, ENGINE_CFUNC_NAMES } from "thug2-level-converter-core/level_port/thug2_cfuncs.ts";
import { NAMED_MEMBERS, TABLE_MEMBERS } from "thug2-level-converter-core/level_port/thug2_members.ts";
import { CONFIDENCES, type CommandDoc, DOCS_FILES, docChecksum, parseDocs } from "./qbjs/script_facts.ts";

const ROOT = path.join(import.meta.dirname, "..");
const FILE = path.join(ROOT, "data", "script_docs", "commands.json");
const hex = (n: number) => (n >>> 0).toString(16).padStart(8, "0");
const NAME = /^[A-Za-z_][A-Za-z0-9_]*$/;

const docs = parseDocs(fs.readFileSync(FILE, "utf8"));

// The engine's names: every string literal and checksum constant under src/ (lower case).
function sourceNames(): Set<string> {
    const out = new Set<string>();
    const walk = (folder: string) => {
        for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
            const p = path.join(folder, entry.name);
            if (entry.isDirectory()) walk(p);
            else if (/\.(cpp|h|inc)$/.test(entry.name)) {
                const text = fs.readFileSync(p, "utf8");
                for (const m of text.matchAll(/"([A-Za-z_][A-Za-z0-9_]*)"/g)) out.add(m[1]!.toLowerCase());
                for (const m of text.matchAll(/0x([0-9A-Fa-f]{8})\b/g)) out.add(`0x${m[1]!.toLowerCase()}`);
            }
        }
    };
    walk(path.join(ROOT, "src"));
    return out;
}

test("the documentation is the repo's file, found by the facts tool", () => {
    assert.ok(DOCS_FILES.some((f) => path.resolve(f) === path.resolve(FILE)));
    assert.ok(docs.size > 2000, `${docs.size} entries`);
});

test("every entry: a summary, a valid confidence and kind, plain texts, names as names, a source line that exists", () => {
    const text = (s: unknown, what: string) => {
        assert.equal(typeof s, "string", what);
        assert.ok((s as string).trim() !== "" && !/[\t\r\n]/.test(s as string), `${what}: a plain non-empty text`);
    };
    const lines = new Map<string, number>();
    for (const [name, doc] of docs) {
        assert.match(name, NAME, name);
        text(doc.summary, `${name}: summary`);
        assert.ok(CONFIDENCES.includes(doc.confidence), `${name}: confidence ${doc.confidence}`);
        assert.ok(
            doc.kind === undefined || doc.kind === "missing" || doc.kind === "script",
            `${name}: kind ${doc.kind}`,
        );
        const known = new Set<keyof CommandDoc>([
            "summary",
            "kind",
            "params",
            "values",
            "flags",
            "returns",
            "waits",
            "notes",
            "source",
            "confidence",
        ]);
        for (const key of Object.keys(doc)) assert.ok(known.has(key as keyof CommandDoc), `${name}: field ${key}`);
        for (const [field, t] of Object.entries(doc.params ?? {})) {
            assert.match(field, NAME, `${name}: field ${field}`);
            text(t, `${name}.${field}`);
        }
        for (const [flag, t] of Object.entries(doc.flags ?? {})) {
            assert.match(flag, NAME, `${name}: flag ${flag}`);
            text(t, `${name} flag ${flag}`);
        }
        for (const v of doc.values ?? []) text(v, `${name}: a value`);
        for (const key of ["returns", "waits", "notes"] as const)
            if (doc[key] !== undefined) text(doc[key], `${name}: ${key}`);
        if (doc.kind !== "script") assert.ok(doc.source, `${name}: a source`);
        if (doc.source) {
            const m = /^(src\/[^:]+):(\d+)$/.exec(doc.source);
            assert.ok(m, `${name}: source ${doc.source} is src/<file>:<line>`);
            const file = path.join(ROOT, m[1]!);
            if (!lines.has(file)) {
                assert.ok(fs.existsSync(file), `${name}: ${m[1]} exists`);
                lines.set(file, fs.readFileSync(file, "utf8").split("\n").length);
            }
            assert.ok(Number(m[2]) >= 1 && Number(m[2]) <= lines.get(file)!, `${name}: line ${m[2]} of ${m[1]}`);
        }
    }
});

test("its names are what it says: engine commands registered, missing ones and scripts not", () => {
    const tables = new Set<number>();
    for (const s of [...CFUNC_NAMES, ...ENGINE_CFUNC_NAMES]) tables.add(checksum(s) >>> 0);
    for (const [s] of NAMED_MEMBERS) tables.add(checksum(s) >>> 0);
    for (const [n] of TABLE_MEMBERS) tables.add(n >>> 0);
    const engine = sourceNames();
    const seen = new Set<number>();
    for (const [name, doc] of docs) {
        const n = docChecksum(name);
        assert.ok(!seen.has(n), `${name}: one entry per name (QB names have no case)`);
        seen.add(n);
        const registered = tables.has(n) || engine.has(name.toLowerCase()) || engine.has(`0x${hex(n)}`);
        if (doc.kind === undefined) assert.ok(registered, `${name}: an engine command - not in the tables nor src/`);
        else assert.ok(!tables.has(n), `${name}: ${doc.kind}, but in the command tables`);
        if (doc.kind === "missing") assert.match(doc.summary, /^Not a command of this game/, name);
    }
});
