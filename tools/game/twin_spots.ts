// NOT ORIGINAL - spot pictures (round TWINSPOT): an original game (a twin side - tools/game/twin.ts GAME_SIDES) and ours
// photographed at the same spots with the same camera, so a lighting round can measure the original's look against
// ours at the same places. The original is the truth: its camera (position, direction, up, field of view) as drawn is
// read and ours is put there.
//
//   node tools/game/twin.ts --game-side thps3 --spots <file> [--out <folder>] [--tod noon,night] [--settle-frames 300]
//        [--graphics-from <ini>] [--size 1280x720] [--monitor N] [--level foun] [--original-level load_foun]
//   node tools/game/twin.ts --game-side thps3 --ours-only <an earlier run's folder> [--tod ...] [--settle-frames ...]
//
// The spots file: a line a spot, `<name> <x> <y> <z> <heading>` (heading in degrees, 0 = +z, 90 = +x - ours'
// `teleport`), `#` comments; after the heading `camera <x> <y> <z> <dx> <dy> <dz>` gives the spot a camera of its own
// (the original's profile must be able to put its camera - THPS3's can't yet: refused). Or a JSON list of
// {name, at: [x, y, z], look_towards_xz: [x, z]} (the skater at `at`, facing the point: heading = atan2(dx, dz)).
//
// The run, one game at a time:
// 1. The original (the side's copy, the recorder's [spots] section - tools/physrec/recorder/twin_spots.h): each spot's
//    skater put standing (position, last position, both matrices, no velocity) `lift` above the spot, let down onto
//    the ground, held there while its camera settles behind it, the world held by the game's own pause, the HUD off,
//    its drawn camera read, the window's picture taken: original\<spot>_original.png + .json. A spot that slid, fell or
//    left the ground is recorded as failed and skipped.
// 2. Ours (the game folder, -level, the automation channel): per spot `teleport ... board` (on its board, still, put on
//    the ground below), `console measure on` (the world frozen, every frame drawn), `camera` at the original's camera
//    with its field of view and up, `console hud off`; per time of day (`console rt tod <t>`) --settle-frames frames
//    drawn (the exposure, white balance and light build up), then `screenshot <path>` (the frame itself, PNG).
// 3. Per spot and time of day: <spot>[_<tod>]_original.png (a copy of the original's), _ours.png, _pair.png
//    (original left) and _pair.json: both games' skater and camera, the differences, our build, the time of day, our
//    [Graphics] settings and the light file's hash. A pair whose skaters are more than 1 unit apart, or whose cameras
//    differ, is reported and not saved as good (bad\ instead).
// --ours-only <run>: step 2 and 3 again at that run's stored cameras, against its saved originals (after a light
// change). report.txt lists every spot's differences.

import { createHash } from "node:crypto";
import * as fs from "node:fs";
import * as path from "node:path";
import { composePair } from "../physrec/twin_compare.ts";

export interface Vec3 {
    x: number;
    y: number;
    z: number;
}
export interface Spot {
    name: string;
    x: number;
    y: number;
    z: number;
    heading: number;
    camera?: { pos: Vec3; dir: Vec3 };
}

const DEGREES = 180 / Math.PI;

// The heading (degrees, 0 = +z, 90 = +x) that faces from `at` toward (x, z): ours' convention (test_view.h
// standing_rows - the at row is (sin, 0, cos)).
export function headingTowards(at: readonly number[], look: readonly number[]): number {
    const dx = look[0]! - at[0]!;
    const dz = look[1]! - at[2]!;
    if (dx === 0 && dz === 0) throw new Error("look_towards_xz is the spot itself: no heading");
    return Math.atan2(dx, dz) * DEGREES;
}

const NAME = /^[A-Za-z0-9_.-]+$/;

// A spots file: the lines or the JSON list (file header comment).
export function parseSpots(text: string): Spot[] {
    const spots: Spot[] = [];
    const trimmed = text.trim();
    if (trimmed.startsWith("[")) {
        const list = JSON.parse(trimmed) as {
            name: string;
            at: number[];
            look_towards_xz?: number[];
            heading?: number;
        }[];
        for (const e of list) {
            if (!NAME.test(e.name) || e.at.length !== 3)
                throw new Error(`spot ${JSON.stringify(e.name)}: name and at [x, y, z]`);
            const heading = e.heading ?? (e.look_towards_xz ? headingTowards(e.at, e.look_towards_xz) : NaN);
            if (!Number.isFinite(heading)) throw new Error(`spot ${e.name}: a heading or look_towards_xz`);
            spots.push({ name: e.name, x: e.at[0]!, y: e.at[1]!, z: e.at[2]!, heading });
        }
    } else {
        text.split(/\r?\n/).forEach((raw, i) => {
            const line = raw.replace(/#.*$/, "").trim();
            if (!line) return;
            const w = line.split(/\s+/);
            const n = w.slice(1).map(Number);
            const bad = () =>
                new Error(`line ${i + 1}: <name> <x> <y> <z> <heading> [camera <x> <y> <z> <dx> <dy> <dz>]`);
            if (!NAME.test(w[0]!) || w.length < 5 || n.slice(0, 4).some((v) => !Number.isFinite(v))) throw bad();
            const spot: Spot = { name: w[0]!, x: n[0]!, y: n[1]!, z: n[2]!, heading: n[3]! };
            if (w.length > 5) {
                const c = w.slice(6).map(Number);
                if (w[5] !== "camera" || c.length !== 6 || c.some((v) => !Number.isFinite(v))) throw bad();
                spot.camera = { pos: { x: c[0]!, y: c[1]!, z: c[2]! }, dir: { x: c[3]!, y: c[4]!, z: c[5]! } };
            }
            spots.push(spot);
        });
    }
    const seen = new Set<string>();
    for (const s of spots) {
        if (seen.has(s.name)) throw new Error(`spot ${s.name} twice`);
        seen.add(s.name);
    }
    if (!spots.length) throw new Error("no spots");
    return spots;
}

// The recorder's spots file (twin_spots.cpp load_spots).
export function recorderSpotsText(spots: readonly Spot[]): string {
    const f = (v: number) => String(Math.round(v * 10000) / 10000);
    return spots
        .map((s) => {
            const cam = s.camera
                ? ` camera ${[s.camera.pos.x, s.camera.pos.y, s.camera.pos.z, s.camera.dir.x, s.camera.dir.y, s.camera.dir.z].map(f).join(" ")}`
                : "";
            return `${s.name} ${f(s.x)} ${f(s.y)} ${f(s.z)} ${f(s.heading)}${cam}`;
        })
        .join("\r\n")
        .concat("\r\n");
}

// The original's record of a spot (<spot>_original.json - twin_spots.cpp shoot / fail).
export interface OriginalCamera {
    pos: number[];
    dir: number[];
    up: number[];
    tan_x: number;
    tan_y: number;
    hfov: number;
    vfov: number;
    view_aspect: number;
}
export interface OriginalRecord {
    game: string;
    ok: boolean;
    failed?: string;
    picture?: string;
    spot: { name: string; x: number; y: number; z: number; heading: number };
    skater: { pos: number[]; heading?: number; at?: number[]; state: number; landed_after?: number };
    camera?: OriginalCamera;
    display?: string;
    moving?: string;
    objects?: [number, number, number, number][]; // [id, x, y, z] as the picture was taken
}

// Ours' `objects` result: id -> position.
export function parseObjects(text: string): Map<number, number[]> {
    const out = new Map<number, number[]>();
    for (const part of text.split(";")) {
        const w = part.trim().split(/\s+/).map(Number);
        if (w.length === 4 && w.every(Number.isFinite)) out.set(w[0]!, w.slice(1));
    }
    return out;
}

// The two games' moving objects at a picture: those both have (by id), how far apart; those only one has.
export interface ObjectComparison {
    both: number;
    apart: { id: string; units: number }[]; // more than 1 unit apart
    original_only: string[];
    ours_only: string[];
}
export function compareObjects(
    original: readonly (readonly number[])[],
    ours: Map<number, number[]>,
    skip: readonly number[],
): ObjectComparison {
    const hex = (id: number) => `0x${(id >>> 0).toString(16).padStart(8, "0")}`;
    const out: ObjectComparison = { both: 0, apart: [], original_only: [], ours_only: [] };
    const seen = new Set<number>();
    for (const [id, x, y, z] of original) {
        if (skip.includes(id!)) continue;
        seen.add(id!);
        const p = ours.get(id!);
        if (!p) {
            out.original_only.push(hex(id!));
            continue;
        }
        out.both += 1;
        const units = Math.hypot(p[0]! - x!, p[1]! - y!, p[2]! - z!);
        if (units > 1) out.apart.push({ id: hex(id!), units: Math.round(units * 100) / 100 });
    }
    for (const id of ours.keys()) if (!seen.has(id) && !skip.includes(id)) out.ours_only.push(hex(id));
    return out;
}

// Ours' `where` (test_view::where_text + the build).
export interface OursWhere {
    skater: { pos: number[]; heading: number; at: number[] } | null;
    camera: { pos: number[]; dir: number[]; up: number[]; fov: number } | null;
    build: string;
}
export function parseWhere(text: string): OursWhere {
    const nums = (s: string) => s.trim().split(/\s+/).map(Number);
    const n = "[-+0-9.eE]+";
    const three = `(${n} ${n} ${n})`;
    const sk = new RegExp(`skater ${three} heading (${n}) at ${three}`).exec(text);
    const cam = new RegExp(`camera ${three} dir ${three} up ${three} fov (${n})`).exec(text);
    const build = /; build (.+)$/.exec(text.trim());
    return {
        skater: sk ? { pos: nums(sk[1]!), heading: Number(sk[2]), at: nums(sk[3]!) } : null,
        camera: cam ? { pos: nums(cam[1]!), dir: nums(cam[2]!), up: nums(cam[3]!), fov: Number(cam[4]) } : null,
        build: build?.[1] ?? "",
    };
}

const sub = (a: readonly number[], b: readonly number[]) => a.map((v, i) => v - b[i]!);
const len = (a: readonly number[]) => Math.hypot(...a);
const angleBetween = (a: readonly number[], b: readonly number[]) => {
    const dot = a.reduce((s, v, i) => s + v * b[i]!, 0) / (len(a) * len(b));
    return Math.acos(Math.max(-1, Math.min(1, dot))) * DEGREES;
};
const headingDiff = (a: number, b: number) => ((((a - b) % 360) + 540) % 360) - 180;

export interface Differences {
    skater_pos: number; // units apart
    skater_across: number; // ... across (x, z)
    skater_heading: number; // degrees
    camera_pos: number;
    camera_dir: number; // degrees between the view directions
    camera_up: number; // degrees between the ups (the roll)
    fov: number; // degrees, ours - the original's horizontal
}
export function differences(o: OriginalRecord, ours: OursWhere): Differences | null {
    if (!o.camera || !ours.skater || !ours.camera) return null;
    return {
        skater_pos: len(sub(ours.skater.pos, o.skater.pos)),
        skater_across: Math.hypot(ours.skater.pos[0]! - o.skater.pos[0]!, ours.skater.pos[2]! - o.skater.pos[2]!),
        skater_heading: headingDiff(ours.skater.heading, o.skater.heading ?? 0),
        camera_pos: len(sub(ours.camera.pos, o.camera.pos)),
        camera_dir: angleBetween(ours.camera.dir, o.camera.dir),
        camera_up: angleBetween(ours.camera.up, o.camera.up),
        fov: ours.camera.fov - o.camera.hfov,
    };
}
// The limits a good pair keeps (the task: skaters within 1 unit, the cameras the same).
export const LIMITS: Readonly<Differences> = {
    skater_pos: 1,
    skater_across: 1,
    skater_heading: 1,
    camera_pos: 0.01,
    camera_dir: 0.01,
    camera_up: 0.01,
    fov: 0.01,
};
export function overLimits(d: Differences): string[] {
    return (Object.keys(LIMITS) as (keyof Differences)[])
        .filter((k) => !(Math.abs(d[k]) <= LIMITS[k]))
        .map((k) => `${k} ${d[k].toFixed(4)} (limit ${LIMITS[k]})`);
}
export function differencesText(d: Differences): string {
    return (
        `skater ${d.skater_pos.toFixed(3)} apart (${d.skater_across.toFixed(3)} across), heading ${d.skater_heading.toFixed(3)} deg; ` +
        `camera ${d.camera_pos.toFixed(4)} apart, direction ${d.camera_dir.toFixed(4)} deg, up ${d.camera_up.toFixed(4)} deg, fov ${d.fov.toFixed(4)} deg`
    );
}

// Ours' camera command for the original's camera: its position, direction, up (the roll) and the horizontal field of
// view drawn (automation `camera ... fov <deg> up <x> <y> <z>`).
export function cameraCommand(c: OriginalCamera): string {
    const f = (v: number) => v.toFixed(6);
    return `camera ${[...c.pos, ...c.dir].map(f).join(" ")} fov ${f(c.hfov)} up ${c.up.map(f).join(" ")}`;
}

// The times of day: `level` (the level's own) or ours' rt tod words / HH:MM.
const TODS = new Set(["level", "dawn", "morning", "noon", "afternoon", "dusk", "night"]);
export function parseTods(list: string | undefined): string[] {
    if (!list) return [""];
    const tods = list.split(",").map((t) => t.trim().toLowerCase());
    for (const t of tods)
        if (!TODS.has(t) && !/^\d{1,2}:\d{2}$/.test(t)) throw new Error(`--tod ${t}: ${[...TODS].join(", ")} or HH:MM`);
    return tods;
}
export const todSuffix = (tod: string) => (tod ? `_${tod.replace(":", "")}` : "");

// An ini's [section] lines (none: "").
export function iniSection(text: string, section: string): string {
    const out: string[] = [];
    let inside = false;
    for (const line of text.split(/\r?\n/)) {
        const h = /^\s*\[(.+)\]\s*$/.exec(line);
        if (h) {
            inside = h[1]!.trim().toLowerCase() === section.toLowerCase();
            continue;
        }
        if (inside && line.trim()) out.push(line.trim());
    }
    return out.join("\r\n");
}
// `text` with [section]'s lines replaced by `lines` (the section added at the end if it has none).
export function replaceIniSection(text: string, section: string, lines: string): string {
    const out: string[] = [];
    let inside = false;
    let done = false;
    for (const line of text.split(/\r?\n/)) {
        const h = /^\s*\[(.+)\]\s*$/.exec(line);
        if (h) {
            if (inside) inside = false;
            if (h[1]!.trim().toLowerCase() === section.toLowerCase()) {
                inside = true;
                done = true;
                out.push(line, ...lines.split(/\r?\n/).filter((l) => l));
                continue;
            }
        }
        if (!inside) out.push(line);
    }
    if (!done) out.push(`[${section}]`, ...lines.split(/\r?\n/).filter((l) => l));
    return out.join("\r\n");
}

export const sha256 = (file: string) => createHash("sha256").update(fs.readFileSync(file)).digest("hex");

// --- the automation channel (src/devtools/automation.h) ---
interface Status {
    lines_done: number;
    result: string;
    where?: string;
    level?: string;
}
export class Channel {
    private lines = 0;
    private readonly game: string;
    private readonly alive: () => boolean;
    constructor(game: string, alive: () => boolean) {
        this.game = game;
        this.alive = alive;
    }
    private status(): Status | null {
        try {
            const text = fs.readFileSync(path.join(this.game, "thug2-decomp-status.json"), "utf8");
            return text.trim().endsWith("}") ? (JSON.parse(text) as Status) : null;
        } catch {
            return null;
        }
    }
    // One command: its result (throws when it failed, was refused, the game went or the time ran out).
    run(command: string, seconds = 120): Promise<string> {
        return this.runAll([command], seconds);
    }
    // Commands written at once (run on consecutive frames): the last one's result (only its failure is seen - the
    // caller checks what the others did, e.g. with `where`).
    async runAll(commands: readonly string[], seconds = 120): Promise<string> {
        fs.appendFileSync(path.join(this.game, "thug2-decomp-commands.txt"), commands.map((c) => `${c}\n`).join(""));
        this.lines += commands.length;
        const command = commands.join(" / ");
        const end = Date.now() + seconds * 1000;
        while (Date.now() < end) {
            const s = this.status();
            if (s && s.lines_done >= this.lines) {
                if (/^(error|refused):/.test(s.result)) throw new Error(`${command}: ${s.result}`);
                return s.result;
            }
            if (!this.alive()) throw new Error(`${command}: the game has gone`);
            await new Promise((r) => setTimeout(r, 100));
        }
        throw new Error(`${command}: no answer in ${seconds} s`);
    }
}

// A PNG written by another thread: there, and its size the same twice 200 ms apart.
export async function settledFile(file: string, seconds = 30): Promise<boolean> {
    const end = Date.now() + seconds * 1000;
    let last = -1;
    while (Date.now() < end) {
        const size = fs.existsSync(file) ? fs.statSync(file).size : -1;
        if (size > 0 && size === last) return true;
        last = size;
        await new Promise((r) => setTimeout(r, 200));
    }
    return false;
}

export function pairPicture(original: string, ours: string, out: string): void {
    fs.writeFileSync(out, composePair(fs.readFileSync(original), fs.readFileSync(ours)));
}

// The PNG's size (its IHDR).
export function pngSize(file: string): { width: number; height: number } {
    const b = fs.readFileSync(file);
    return { width: b.readUInt32BE(16), height: b.readUInt32BE(20) };
}
