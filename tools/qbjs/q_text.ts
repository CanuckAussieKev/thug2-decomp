// NOT ORIGINAL - (round QEDIT) a QB module as Q text - NeverScript's syntax (docs/neverscript.md), what players of vanilla
// THUG2 and THUGPRO write - and back, for the level editor's script file (docs/q-editing.md): a level's scripts are kept
// in step as <key>.editor.ts and <key>.editor.ns, either one edited, the other made again from the .qb the edited one
// compiles to.
//
//   Q -> QB: NeverScript's own compiler (`ns -c`). Its fault, "ERROR <file>(line <n>) - <message>", is said as the
//            TypeScript compiler's is - "<file>:<n>: <message>" - so the editor reads both alike.
//   QB -> Q: NeverScript's own decompiler (`ns -d`) on the module written canonically (core's qb_writer, the IR's
//            definitions) with its checksum-name records at the end as NeverScript and the game's tools write them
//            (one after another, no line ends between). Core's compiler puts a record on a line of its own and, for a
//            file with a layout, where the original had it - ns stops at the first one ("Did not finish decompiling"),
//            so it is never given a .qb as compiled. Its `__register_checksums__` line (the records' order, for a
//            byte-identical recompile) is left out: the game never reads the records (docs/qb-ts.md), and ns
//            writes them again in the order the text first names each checksum. Trailing blanks go; a blank line
//            goes between definitions.
//   QB -> TS: core's emitter (level_port/qbts/emit_ts.ts), the globals inline as global(...) - the editor's file has
//            no .json - and no layout record or manifest (the editor's file is written, not translated).
//   TS -> QB: core's compile_qb.
//
//   node tools/qbjs/q_text.ts --from <x.ts|x.ns> --qb <out.qb> [--other <out.ns|out.ts>] [--lang <en.json>] [--ns <ns>]
//
// compiles <from> into <out.qb> and writes the other language's text, plain (its scripts in order - the editor puts
// its header and regions round them: src/editor/level_editor_script_rules.h `regenerate`), to <out.other>. Exit 1 and
// the fault on stderr when <from> doesn't compile (nothing written); exit 3 when the .qb is written but the other
// language can't say it (core's reader refuses a few literal arrays: docs/q-editing.md). Bundled into the editor's tools beside the facts
// tool (editor-tools\pipeline\script_facts\q_text.ts - tools/editor_tools.ts FACTS_FILES); the editor runs it for
// every save of a level's script file.
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { basename, dirname, join } from "node:path";
import { compileQb, textTable } from "thug2-level-converter-core/level_port/qbts/compile_qb.ts";
import { emitTS } from "thug2-level-converter-core/level_port/qbts/emit_ts.ts";
import type { ModuleIR } from "thug2-level-converter-core/level_port/qbts/ir.ts";
import { definitionBytes, moduleNames } from "thug2-level-converter-core/level_port/qbts/qb_writer.ts";
import { readIR } from "thug2-level-converter-core/level_port/qbts/reader.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";
import { findNs } from "thug2-level-converter-core/lib/neverscript.ts";

export class QFault extends Error {}

// The module's bytes as ns reads them: its definitions canonically, then its name records with no line ends between,
// then the end token.
export function nsLayout(ir: ModuleIR): Buffer {
    const records = moduleNames(ir).map(([n, text]) => {
        const head = Buffer.alloc(5);
        head[0] = 0x2b;
        head.writeUInt32LE(n >>> 0, 1);
        return Buffer.concat([head, Buffer.from(text, "latin1"), Buffer.from([0])]);
    });
    return Buffer.concat([...ir.definitions.map(definitionBytes), ...records, Buffer.from([0])]);
}

// The definitions' code alone (no name records, no line ends between definitions): what two compilers of one program
// must agree on - core's and NeverScript's lay a file's line ends and name records out each their own way, and the
// game reads neither.
export const programBytes = (ir: ModuleIR): Buffer => Buffer.concat(ir.definitions.map(definitionBytes));

function ns(explicit?: string): string {
    const found = explicit ?? findNs();
    if (!found) throw new QFault("NeverScript's ns isn't there (the editor's tools: editor-tools\\ns.exe)");
    return found;
}

// A scratch file beside `near` (never %TEMP%), removed after.
function scratch<T>(near: string, suffix: string, use: (file: string) => T): T {
    const file = join(dirname(near), `.${basename(near)}.${process.pid}${suffix}`);
    try {
        return use(file);
    } finally {
        rmSync(file, { force: true });
    }
}

// Q text from the .qb's bytes.
export function qbToQ(bytes: Uint8Array, options: { ns?: string; near?: string } = {}): string {
    const ir = readIR(bytes, "editor.qb");
    const near = options.near ?? join(process.cwd(), "q");
    return scratch(near, ".qb", (qb) =>
        scratch(near, ".ns", (out) => {
            writeFileSync(qb, nsLayout(ir));
            const said = run(ns(options.ns), ["-d", qb, "-o", out]);
            if (!existsSync(out)) throw new QFault(`ns didn't decompile the module: ${said.trim()}`);
            return tidyQ(readFileSync(out, "latin1"));
        }),
    );
}

// ns's decompiled text tidied: its __register_checksums__ line out, trailing blanks off, a blank line between
// definitions (a line that starts a new one after a line that ends one at the left margin).
export function tidyQ(text: string): string {
    const lines = text
        .replaceAll("\r", "")
        .split("\n")
        .filter((line) => !line.startsWith("__register_checksums__"))
        .map((line) => line.trimEnd());
    while (lines.length > 0 && lines.at(-1) === "") lines.pop();
    const out: string[] = [];
    for (const line of lines) {
        const previous = out.at(-1);
        if (previous !== undefined && previous !== "" && line !== "" && /^[}\]]$/.test(previous) && !/^\s/.test(line))
            out.push("");
        else if (
            previous !== undefined &&
            previous !== "" &&
            !/^\s/.test(previous) &&
            !/^script\s/.test(previous) &&
            !/[{[]$/.test(previous) &&
            /^script\s/.test(line)
        )
            out.push(""); // (a one-line global before a script)
        out.push(line);
    }
    return `${out.join("\n")}\n`;
}

function run(program: string, args: string[]): string {
    try {
        return execFileSync(program, args, {
            encoding: "latin1",
            stdio: ["ignore", "pipe", "pipe"],
            windowsHide: true,
        });
    } catch (e) {
        const error = e as { stdout?: string; stderr?: string; message: string };
        throw new QFault(`${error.stdout ?? ""}${error.stderr ?? ""}`.trim() || error.message);
    }
}

// ns's fault as "<file>:<line>: <message>" (the TypeScript compiler's form); the whole output when it names no line.
export function qFault(output: string, file: string): string {
    const m = /ERROR [^\r\n]*?\(line (\d+)\)\s*-\s*([^\r\n]*)/.exec(output);
    if (m) return `${file}:${m[1]}: ${m[2]}`;
    const lines = output
        .replaceAll("\r", "")
        .split("\n")
        .filter((l) => l.trim() !== "");
    return `${file}: ${lines.at(-1) ?? "ns didn't compile it"}`;
}

// The .qb's bytes of Q text (`file`: its name in a fault).
export function compileQ(text: string, options: { ns?: string; near?: string; file?: string } = {}): Buffer {
    const near = options.near ?? join(process.cwd(), "q");
    const file = options.file ?? "SCRIPT.ns";
    return scratch(near, ".ns", (source) =>
        scratch(near, ".qb", (out) => {
            writeFileSync(source, text, "latin1");
            let said = "";
            try {
                said = run(ns(options.ns), ["-c", source, "-o", out, "-targetGame", "thug2"]);
            } catch (e) {
                throw new QFault(qFault((e as Error).message, file));
            }
            // (ns says ERROR and still exits 0 on some faults)
            if (/ERROR/.test(said) || !existsSync(out)) throw new QFault(qFault(said, file));
            return readFileSync(out);
        }),
    );
}

// TypeScript from the .qb's bytes: the editor's form - globals inline, no layout record, no manifest; the emitter's
// header comment out.
export function qbToTs(bytes: Uint8Array): string {
    const ir = readIR(bytes, "editor.qb");
    const body = emitTS(ir);
    const lines = body.replaceAll("\r", "").split("\n");
    while (lines.length > 0 && lines[0]?.startsWith("//")) lines.shift();
    return `${lines.join("\n").replace(/\n+$/, "")}\n`;
}

export type Language = "ts" | "q";
export const languageOf = (file: string): Language => (/\.ns$/i.test(file) ? "q" : "ts");

// `text` compiled (its .qb's bytes).
export function compile(
    text: string,
    language: Language,
    options: { ns?: string; near?: string; file?: string; lang?: string } = {},
): Buffer {
    if (language === "q") return compileQ(text, options);
    const lookup = options.lang ? textTable(options.lang) : undefined;
    return compileQb(text, null, { file: options.file ?? "SCRIPT.editor.ts", ...(lookup ? { text: lookup } : {}) });
}

// The other language's text, plain, of a .qb compiled from `language`.
export function otherText(qb: Uint8Array, language: Language, options: { ns?: string; near?: string } = {}): string {
    return language === "q" ? qbToTs(qb) : qbToQ(qb, options);
}

// `from` compiled: its .qb, and the other language's text made from it.
export function sync(
    text: string,
    language: Language,
    options: { ns?: string; near?: string; file?: string; lang?: string } = {},
): { qb: Buffer; other: string } {
    const qb = compile(text, language, options);
    return { qb, other: otherText(qb, language, options) };
}

if (isMain(import.meta.url)) {
    const args = process.argv.slice(2);
    const value = (flag: string) => {
        const i = args.indexOf(flag);
        return i >= 0 ? args[i + 1] : undefined;
    };
    const from = value("--from");
    const qbOut = value("--qb");
    if (!from || !qbOut) {
        console.error(
            "Usage: node q_text.ts --from <x.ts|x.ns> --qb <out.qb> [--other <out>] [--lang <en.json>] [--ns <ns>]",
        );
        process.exit(2);
    }
    const language = languageOf(from);
    const other = value("--other");
    const nsPath = value("--ns");
    const lang = value("--lang");
    // (both languages' files are UTF-8, as the editor's panel writes them; a Q string's characters go to NeverScript as
    // the game's 8-bit text - compileQ - and come back from it so)
    const text = readFileSync(from, "utf8").replaceAll("\r\n", "\n");
    const options = { near: qbOut, file: basename(from), ...(nsPath ? { ns: nsPath } : {}), ...(lang ? { lang } : {}) };
    let qb: Buffer;
    try {
        qb = compile(text, language, options);
    } catch (e) {
        console.error(e instanceof QFault ? e.message : (e as Error).message);
        process.exit(1);
    }
    writeFileSync(qbOut, qb);
    if (other !== undefined) {
        // (the .qb is made: a fault now - a module the other language can't say - exits 3, the .qb kept)
        try {
            writeFileSync(other, otherText(qb, language, options), "utf8");
        } catch (e) {
            console.error(`q_text: the other language not made: ${(e as Error).message.split("\n")[0]}`);
            process.exit(3);
        }
    }
}
