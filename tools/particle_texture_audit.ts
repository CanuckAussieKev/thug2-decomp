// NOT ORIGINAL - the particle texture audit (round OWNPARTICLES, the user's decision D-153): every particle texture a
// converted port names (a `texture = <name>` / `Texture = <name>` in its compiled .qb files - a script's
// CreateParticleSystem, a particle structure, a ParticleObject node: the same tokens in all of them), by class:
//
//   own          the source game's own picture by core's rule (<game>_<name>, its .img.xbx beside the file - the level's
//                folder, or anywhere in the folder searched)
//   stand-in     THUG2's picture of a name the source game has a picture of its own of - the class D-153 takes to 0
//   thug2        THUG2's picture of a name the source game has none of
//   none         a name neither THUG2 nor the port has a picture of (a screen element's sprite, a missing texture)
//
// (round ENGINEPARTICLES, D-155) A string given as a texture counts too - `name = "blood_01"` / `texture = "..."`: THPS4's
// and THUG1's TextureSplat name="blood_01" (bails), Name="skidtrail" (ground tricks) - by its name after the last slash
// (the dictionary's key, texture_dict.cpp filename_key); a string the source game has no picture of isn't counted.
//
// The source game's pictures: THUG1 Data\images\Particles + Bits (*.img); THAW data\images\particles (*.img.wpc) and
// the pictures in data\worlds\global\global.pak.wpc (.pimg entries, keyed by their name's checksum); THP8
// DATA\COMPRESSED\TEX\PARTICLES (*.img.xen); THPS4 Data\images\Bits (<name>img.dat).
//
//   node tools/particle_texture_audit.ts <staged or overlay folder> --game thug1|thaw|thp8|thps4 --source <install>
//        --thug2 <THUG2 game folder> [--list]

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { isMain } from "thug2-level-converter-core/lib/cli.ts";
import { findCaseless } from "thug2-level-converter-core/lib/install.ts";

const TEXTURE = qb.checksum("texture");
const NAME = qb.checksum("name");
const PIMG = qb.checksum(".pimg");
const LAST = qb.checksum(".last");

// The pictures of a folder (file name endings `suffix`) by checksum of their name.
function pictures(dir: string | null, suffix: RegExp, out: Map<number, string>): void {
    if (dir === null || !fs.existsSync(dir)) return;
    for (const f of fs.readdirSync(dir)) {
        const name = f.replace(suffix, "");
        if (name !== f) out.set(qb.checksum(name), name);
    }
}

// THAW's archive's .pimg entries (u32 extension checksum, u32 offset, u32 size, u32 name checksum, ..., u32 flags: 0x20
// a 160-byte path after the 32 bytes) by name checksum.
function pakPictures(pak: string | null, out: Map<number, string>): void {
    if (pak === null || !fs.existsSync(pak)) return;
    const data = fs.readFileSync(pak);
    for (let at = 0; at + 32 <= data.length; ) {
        const ext = data.readUInt32LE(at);
        if (ext === LAST) break;
        if (ext === PIMG) out.set(data.readUInt32LE(at + 12), "(global.pak)");
        at += data.readUInt32LE(at + 28) & 0x20 ? 192 : 32;
    }
}

export function sourcePictures(game: string, install: string): Map<number, string> {
    const out = new Map<number, string>();
    if (game === "thug1") {
        const data = findCaseless(install, "Game", "Data") ?? findCaseless(install, "Data");
        if (data === null) throw new Error(`${install}: no Data`);
        for (const sub of ["Particles", "Bits"]) pictures(findCaseless(data, "images", sub), /\.img$/i, out);
    } else if (game === "thaw") {
        const data = findCaseless(install, "Game", "data") ?? findCaseless(install, "data");
        if (data === null) throw new Error(`${install}: no data`);
        pictures(findCaseless(data, "images", "particles"), /\.img\.wpc$/i, out);
        pakPictures(findCaseless(data, "worlds", "global", "global.pak.wpc"), out);
    } else if (game === "thps4") {
        const data = findCaseless(install, "Game", "Data") ?? findCaseless(install, "Data");
        if (data === null) throw new Error(`${install}: no Data`);
        pictures(findCaseless(data, "images", "Bits"), /img\.dat$/i, out);
    } else if (game === "thp8") {
        const tex =
            findCaseless(install, "game", "DATA", "COMPRESSED", "TEX", "PARTICLES") ??
            findCaseless(install, "DATA", "COMPRESSED", "TEX", "PARTICLES");
        pictures(tex, /\.img\.xen$/i, out);
    } else throw new Error(`unknown game ${game}`);
    return out;
}

export type ReferenceClass = "own" | "stand-in" | "thug2" | "none";

// Each `texture = <name>` of a compiled .qb's tokens: the name's checksum and its text (the file's checksum table); and
// each `texture = "<text>"` / `name = "<text>"` (by the string's name after its last slash), marked `string`.
export function textureReferences(data: Uint8Array): { value: number; text: string; string?: boolean }[] {
    const toks = [...qb.tokens(data, true)];
    const names = new Map<number, string>();
    for (const [, t, p] of toks)
        if (t === 0x2b) names.set(p.readUInt32LE(0), p.subarray(4).toString("latin1").replace(/\0.*$/s, ""));
    const out: { value: number; text: string; string?: boolean }[] = [];
    toks.forEach(([, t, p], k) => {
        if (k < 2) return;
        const [, t1] = toks[k - 1]!;
        const [, t2, p2] = toks[k - 2]!;
        if ((t === 0x1b || t === 0x1c) && t1 === 0x07 && t2 === 0x16) {
            const key = p2.readUInt32LE(0);
            if (key !== TEXTURE && key !== NAME) return;
            const text = p.toString("latin1").replace(/\0.*$/s, "").split(/[\\/]/).at(-1) ?? "";
            if (!/^[\x20-\x7e]+$/.test(text)) return; // (no file name: a screen text)
            out.push({ value: qb.checksum(text), text, string: true });
            return;
        }
        if (t !== 0x16) return;
        if (t1 === 0x07 && t2 === 0x16 && p2.readUInt32LE(0) === TEXTURE) {
            const value = p.readUInt32LE(0);
            out.push({ value, text: names.get(value) ?? `#${value.toString(16).padStart(8, "0")}` });
        }
    });
    return out;
}

function* qbFiles(dir: string): Generator<string> {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) yield* qbFiles(p);
        else if (e.name.toLowerCase().endsWith(".qb")) yield p;
    }
}

export interface Audit {
    counts: Record<ReferenceClass, number>;
    rows: { file: string; text: string; cls: ReferenceClass }[];
}

export function audit(folder: string, game: string, source: ReadonlyMap<number, string>, thug2: string): Audit {
    const thug2Pictures = new Map<number, string>();
    const images = findCaseless(thug2, "Data", "images");
    for (const sub of ["particles", "Bits"])
        pictures(images === null ? null : findCaseless(images, sub), /\.img\.xbx$/i, thug2Pictures);
    // the port's own pictures (<game>_<name>.img.xbx) anywhere in the folder
    const own = new Map<number, string>();
    const walk = (dir: string): void => {
        for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
            if (e.isDirectory()) walk(path.join(dir, e.name));
            else if (e.name.toLowerCase().startsWith(`${game}_`) && e.name.toLowerCase().endsWith(".img.xbx"))
                own.set(qb.checksum(e.name.slice(0, -".img.xbx".length)), e.name);
        }
    };
    walk(folder);
    const counts: Record<ReferenceClass, number> = { own: 0, "stand-in": 0, thug2: 0, none: 0 };
    const rows: Audit["rows"] = [];
    for (const file of qbFiles(folder)) {
        for (const r of textureReferences(fs.readFileSync(file))) {
            if (r.string && !own.has(r.value) && !source.has(r.value)) continue; // (a name, none of the game's textures)
            const cls: ReferenceClass = own.has(r.value)
                ? "own"
                : thug2Pictures.has(r.value)
                  ? source.has(r.value)
                      ? "stand-in"
                      : "thug2"
                  : "none";
            counts[cls]++;
            rows.push({ file: path.relative(folder, file), text: r.string ? `"${r.text}"` : r.text, cls });
        }
    }
    return { counts, rows };
}

function main(): void {
    const { values, positionals } = parseArgs({
        allowPositionals: true,
        options: {
            game: { type: "string" },
            source: { type: "string" },
            thug2: { type: "string" },
            list: { type: "boolean", default: false },
        },
    });
    const folder = positionals[0];
    if (folder === undefined || !values.game || !values.source || !values.thug2) {
        console.error(
            "usage: particle_texture_audit.ts <folder> --game thug1|thaw|thp8|thps4 --source <install> --thug2 <game folder> [--list]",
        );
        process.exit(2);
    }
    const result = audit(folder, values.game, sourcePictures(values.game, values.source), values.thug2);
    console.log(
        `${values.game}: ${result.rows.length} texture references - own ${result.counts.own}, THUG2's where ${values.game} has its own (stand-in) ${result.counts["stand-in"]}, THUG2's (${values.game} has none) ${result.counts.thug2}, no picture ${result.counts.none}`,
    );
    if (values.list) {
        const grouped = new Map<string, number>();
        for (const r of result.rows) {
            const k = `${r.cls}\t${r.text}`;
            grouped.set(k, (grouped.get(k) ?? 0) + 1);
        }
        for (const [k, n] of [...grouped].sort()) console.log(`${n}\t${k}`);
    }
}

if (isMain(import.meta.url)) main();
