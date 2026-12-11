// NOT ORIGINAL - (round WORLDPAINT2) the world-paint rule (src/engine/gfx/rt_world_paint.h) checked surface by surface
// against the original's frames. The game is the one implementation: with `[debug] world_paint_regions=1` its log lists
// every region the rule looks at (`rt: world paint region` lines - sector, material, colour, measures, verdict, and where
// to look at it: its largest triangle's centre, normal and inner radius). This tool reads those lines, writes the
// automation commands that hold the camera in front of each painted surface and capture one frame, and compares the
// three runs of those commands - the original (`[Graphics] ray_tracing=0`), ours without the paint (`[debug]
// world_paint=0`) and ours with it - at the centre of each frame.
//
//   node tools/game/world_paint_check.ts plan --log <thug2-decomp.log> --variant <name> --out <commands.txt>
//       [--levels a,b] [--quit]
//     every painted surface (its region with the largest triangle) and every region left as light for being in water
//     or (round WORLDPAINT3) a shade,
//     a camera along its triangle's normal (far enough for the triangle to cover the centre patch), `wait`, `capture 1
//     wp_<variant>_<level>_<n>`; the levels in the order the log loaded them (`level <name>` and `waitfor level` first).
//   node tools/game/world_paint_check.ts measure --log <log> --shots <Screenshots folder> [--variants orig,off,on]
//       [--json <out>] [--table <out.md>]
//     each surface's centre patch in the three runs: its mean linear colour's chromaticity, and along the paint's own
//     direction (the region's vertex colour's chromaticity from white) how saturated each run is. The verdict:
//       - unseen: the paint changes nothing there (the surface hidden in this state, behind something, seen from behind,
//         or too dark) - not measured;
//       - toward: ours with the paint is nearer the original's chromaticity than ours without it;
//       - doubled: ours without the paint already as saturated in the paint's hue as the original (the light makes it),
//         and the paint goes past it - a false positive (light read as paint);
//       - away: the paint moves ours further from the original - a false positive, or a surface the original doesn't
//         show the vertex colour on.
//   node tools/game/world_paint_check.ts regions --log <log> [--level <name>]
//     the regions as the game listed them (counts per level: looked at, painted, a lamp's, in water).
import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { helpFromHeader, isMain, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng } from "../pbr_maps/png.ts";

type Vec3 = [number, number, number];
type Chroma = [number, number];

export interface LoggedRegion {
    level: string;
    sector: string;
    material: string;
    texture: string;
    textureChroma: number;
    vertices: number;
    colour: Vec3;
    saturation: number;
    spread: number;
    share: number;
    lamp: boolean;
    water: boolean;
    paint: boolean;
    aim: Vec3;
    normal: Vec3;
    radius: number;
    least: Vec3;
    most: Vec3;
    // (round WORLDPAINT3) a see-through layer's shade verdict and the paint's brightness (absent in older logs)
    shade: boolean;
    brightness: number;
}

const kWhite = 1 / 3;
const kDisplayGamma = 2.2; // (rt_display.h kDisplayGamma)
// The camera: the triangle's inner circle at least kLeastPixels across the centre patch's half width, assuming a
// horizontal field of view no wider than kAssumedFov over the frame's width.
export const kAssumedFov = 80; // degrees
export const kAimPixels = 10; // the inner radius on screen (pixels)
export const kLeastDistance = 12; // world units
export const kMostDistance = 500;
export const kPatchHalf = 3; // the centre patch: 7 x 7 pixels
export const kWaitFrames = 24; // frames after a camera cut (the denoiser's history)
// The verdicts' measures (chromaticity units - linear rg, as rt_world_paint.h)
// The paint's change at the patch, measured along its own hue (with - without): less than kSeen is unseen. Two runs differ
// by more than the paint (the rays' noise, moving water, peds, scripts' states): round WORLDPAINT2's regions left as light
// for being in water - the same in both runs - moved -0.013 - +0.013 along their colour's hue (5th - 95th percentile).
export const kSeen = 0.02;
export const kDoubledMargin = 0.015; // ours without the paint within this of the original's saturation: the light gives it

const vec = (s: string): Vec3 => s.split(",").map(Number) as Vec3;

export function parseRegions(text: string): LoggedRegion[] {
    const out: LoggedRegion[] = [];
    let level = "";
    const lineRe =
        /rt: world paint region - sector (\w+) material (\w+) texture (\w+) texC ([\d.]+) verts (\d+) colour ([\d,]+) sat ([\d.]+) spread ([\d.]+) share ([\d.]+) lamp (\d) water (\d) paint (\d) aim ([-\d.,]+) normal ([-\d.,]+) radius ([\d.]+) least ([-\d,]+) most ([-\d,]+)(?: layer \d beneath \S+ on \S+ over \S+ shade (\d) bright ([\d.]+))?/;
    for (const line of text.split(/\r?\n/)) {
        const load = /start level: Load_(\w+)/.exec(line) ?? /automation: level (\w+)$/.exec(line);
        if (load) {
            level = load[1]!;
            continue;
        }
        const m = lineRe.exec(line);
        if (!m) continue;
        out.push({
            level: level || "front_end",
            sector: m[1]!,
            material: m[2]!,
            texture: m[3]!,
            textureChroma: Number(m[4]),
            vertices: Number(m[5]),
            colour: vec(m[6]!),
            saturation: Number(m[7]),
            spread: Number(m[8]),
            share: Number(m[9]),
            lamp: m[10] === "1",
            water: m[11] === "1",
            paint: m[12] === "1",
            aim: vec(m[13]!),
            normal: vec(m[14]!),
            radius: Number(m[15]),
            least: vec(m[16]!),
            most: vec(m[17]!),
            shade: m[18] === "1",
            brightness: m[19] === undefined ? 1 : Number(m[19]),
        });
    }
    return out;
}

// A level's surfaces to look at: each painted surface (sector + material) once - its region with the largest triangle -
// and each surface with regions left as light for being in water, or (round WORLDPAINT3) for being a shade that would
// otherwise be paint (rare, no lamp's), once too.
export type TargetKind = "paint" | "water" | "shade";
export const kTargetKinds: readonly TargetKind[] = ["paint", "water", "shade"];
export const kRareShare = 0.01; // (rt_world_paint.h kPaintRareShare)
export interface Target {
    level: string;
    key: string; // sector material
    kind: TargetKind;
    region: LoggedRegion;
    regions: number;
}
export function targets(regions: readonly LoggedRegion[]): Target[] {
    const by = new Map<string, Target>();
    for (const r of regions) {
        const shade = r.shade && !r.water && !r.lamp && r.share < kRareShare;
        if (r.level === "front_end" || !(r.paint || r.water || shade)) continue;
        const kind: TargetKind = r.paint ? "paint" : r.water ? "water" : "shade";
        const key = `${r.level} ${kind} ${r.sector} ${r.material}`;
        const t = by.get(key);
        if (!t) by.set(key, { level: r.level, key: `${r.sector} ${r.material}`, kind, region: r, regions: 1 });
        else {
            t.regions++;
            if (r.radius > t.region.radius) t.region = r;
        }
    }
    return [...by.values()];
}

const norm = (v: Vec3): Vec3 => {
    const l = Math.hypot(...v);
    return l > 0 ? [v[0] / l, v[1] / l, v[2] / l] : [0, 0, 1];
};
const focalPixels = (width: number): number => width / 2 / Math.tan((kAssumedFov * Math.PI) / 360);

// The camera before a region: along its triangle's normal (nudged off the vertical - a straight-down view has no
// heading), at the distance that shows its inner circle kAimPixels wide on a 1280-pixel frame.
export function cameraFor(r: LoggedRegion, width = 1280): { at: Vec3; look: Vec3; distance: number } {
    let n = norm(r.normal);
    if (Math.abs(n[1]) > 0.98) n = norm([n[0] + 0.05, n[1], n[2]]);
    const distance = Math.min(kMostDistance, Math.max(kLeastDistance, (r.radius * focalPixels(width)) / kAimPixels));
    const at: Vec3 = [r.aim[0] + n[0] * distance, r.aim[1] + n[1] * distance, r.aim[2] + n[2] * distance];
    return { at, look: [-n[0], -n[1], -n[2]], distance };
}

const shotName = (variant: string, level: string, n: number): string => `wp_${variant}_${level}_${n}`;
const f = (x: number, d = 2): string => x.toFixed(d);

export function plan(
    regions: readonly LoggedRegion[],
    variant: string,
    levels: readonly string[],
    quit: boolean,
): string[] {
    const all = targets(regions);
    const order = levels.length ? levels : [...new Set(all.map((t) => t.level))];
    const lines: string[] = [];
    for (const level of order) {
        const list = all.filter((t) => t.level === level);
        if (!list.length) continue;
        lines.push(`level ${level}`, `waitfor level ${level} 300`, "wait 180");
        list.forEach((t, i) => {
            const c = cameraFor(t.region);
            lines.push(
                `camera ${c.at.map((x) => f(x)).join(" ")} ${c.look.map((x) => f(x, 4)).join(" ")}`,
                `wait ${kWaitFrames}`,
                `capture 1 ${shotName(variant, level, i + 1)}`,
            );
        });
        lines.push("camera off");
    }
    if (quit) lines.push("quit");
    return lines;
}

const linear = (c: number): number => (c / 255) ** kDisplayGamma;
export function chromaOfLinear(c: readonly number[]): Chroma {
    const sum = c[0]! + c[1]! + c[2]!;
    return sum > 0 ? [c[0]! / sum, c[1]! / sum] : [kWhite, kWhite];
}
// A vertex colour's chromaticity as the engine's paint_chroma (scaled to its brightest channel, decoded).
export function paintChroma(bytes: readonly number[]): Chroma {
    const most = Math.max(bytes[0]!, bytes[1]!, bytes[2]!);
    if (!(most > 0)) return [kWhite, kWhite];
    return chromaOfLinear(bytes.map((b) => (b / most) ** kDisplayGamma));
}

export interface Patch {
    chroma: Chroma;
    luma: number;
}
export function patchOf(png: { width: number; height: number; data: Uint8Array }): Patch {
    const channels = png.data.length / (png.width * png.height);
    const cx = Math.floor(png.width / 2);
    const cy = Math.floor(png.height / 2);
    const sum = [0, 0, 0];
    for (let y = cy - kPatchHalf; y <= cy + kPatchHalf; y++)
        for (let x = cx - kPatchHalf; x <= cx + kPatchHalf; x++) {
            const o = (y * png.width + x) * channels;
            for (let k = 0; k < 3; k++) sum[k]! += linear(png.data[o + k]!);
        }
    const n = (2 * kPatchHalf + 1) ** 2;
    const mean = sum.map((s) => s / n);
    return { chroma: chromaOfLinear(mean), luma: 0.2126 * mean[0]! + 0.7152 * mean[1]! + 0.0722 * mean[2]! };
}

export type Verdict = "unseen" | "toward" | "doubled" | "away" | "missing";
export interface Measured {
    target: Target;
    patches: Record<string, Patch | null>;
    along: Record<string, number>; // saturation along the paint's direction
    offOriginal: number; // ours without the paint - the original (chromaticity distance)
    onOriginal: number; // ours with it - the original
    change: number; // with - without, along the paint's hue
    verdict: Verdict;
}

const dist = (a: Chroma, b: Chroma): number => Math.hypot(a[0] - b[0], a[1] - b[1]);

export function judge(
    target: Target,
    patches: { orig: Patch | null; off: Patch | null; on: Patch | null },
): Omit<Measured, "target" | "patches"> {
    const p = paintChroma(target.region.colour);
    const u = norm([p[0] - kWhite, p[1] - kWhite, 0]);
    const along = (x: Patch | null): number =>
        x ? (x.chroma[0] - kWhite) * u[0] + (x.chroma[1] - kWhite) * u[1] : NaN;
    const a = { orig: along(patches.orig), off: along(patches.off), on: along(patches.on) };
    if (!patches.orig || !patches.off || !patches.on)
        return { along: a, offOriginal: NaN, onOriginal: NaN, change: NaN, verdict: "missing" };
    const offOriginal = dist(patches.off.chroma, patches.orig.chroma);
    const onOriginal = dist(patches.on.chroma, patches.orig.chroma);
    const change = a.on - a.off;
    let verdict: Verdict;
    if (change < kSeen) verdict = "unseen";
    else if (a.off >= a.orig - kDoubledMargin && a.on > a.off) verdict = "doubled";
    else if (onOriginal < offOriginal) verdict = "toward";
    else verdict = "away";
    return { along: a, offOriginal, onOriginal, change, verdict };
}

function readPatch(shots: string, name: string): Patch | null {
    const file = path.join(shots, name, "frame_0001.png");
    if (!fs.existsSync(file)) return null;
    return patchOf(decodePng(fs.readFileSync(file)));
}

export function measure(regions: readonly LoggedRegion[], shots: string, variants: readonly string[]): Measured[] {
    const [orig, off, on] = variants as [string, string, string];
    const all = targets(regions);
    const out: Measured[] = [];
    const index = new Map<string, number>();
    for (const t of all) {
        const n = (index.get(t.level) ?? 0) + 1;
        index.set(t.level, n);
        const patches = {
            orig: readPatch(shots, shotName(orig, t.level, n)),
            off: readPatch(shots, shotName(off, t.level, n)),
            on: readPatch(shots, shotName(on, t.level, n)),
        };
        out.push({
            target: t,
            patches: { [orig]: patches.orig, [off]: patches.off, [on]: patches.on },
            ...judge(t, patches),
        });
    }
    return out;
}

function table(measured: readonly Measured[]): string {
    const rows: string[] = [];
    const levels = [...new Set(measured.map((m) => m.target.level))];
    rows.push(
        "| level | kind | surfaces | unseen | toward | doubled | away | missing |",
        "|---|---|---|---|---|---|---|---|",
    );
    for (const level of levels)
        for (const kind of kTargetKinds) {
            const list = measured.filter((m) => m.target.level === level && m.target.kind === kind);
            if (!list.length) continue;
            const count = (v: Verdict): number => list.filter((m) => m.verdict === v).length;
            rows.push(
                `| ${level} | ${kind} | ${list.length} | ${count("unseen")} | ${count("toward")} | ${count("doubled")} | ${count("away")} | ${count("missing")} |`,
            );
        }
    rows.push(
        "",
        "| level | kind | sector material | regions | colour | bright | along orig / off / on | off-orig | on-orig | luma orig / off / on | verdict |",
    );
    rows.push("|---|---|---|---|---|---|---|---|---|---|---|");
    for (const m of measured) {
        const a = m.along;
        const keys = Object.keys(a);
        const lumas = Object.values(m.patches).map((p) => (p ? f(p.luma, 4) : "-"));
        rows.push(
            `| ${m.target.level} | ${m.target.kind} | ${m.target.key} | ${m.target.regions} | ${m.target.region.colour.join(",")} | ${f(m.target.region.brightness, 3)} | ${keys.map((k) => f(a[k]!, 3)).join(" / ")} | ${f(m.offOriginal, 3)} | ${f(m.onOriginal, 3)} | ${lumas.join(" / ")} | ${m.verdict} |`,
        );
    }
    return `${rows.join("\n")}\n`;
}

async function main(): Promise<number> {
    helpFromHeader(import.meta.url);
    const [command, ...rest] = process.argv.slice(2);
    const { values } = parseArgs({
        args: rest,
        options: {
            log: { type: "string" },
            variant: { type: "string" },
            out: { type: "string" },
            levels: { type: "string" },
            level: { type: "string" },
            quit: { type: "boolean" },
            shots: { type: "string" },
            variants: { type: "string" },
            json: { type: "string" },
            table: { type: "string" },
        },
    });
    if (!values.log) throw new Error("--log <thug2-decomp.log> is needed");
    const regions = parseRegions(fs.readFileSync(values.log, "utf-8"));
    if (command === "regions") {
        const levels = [...new Set(regions.map((r) => r.level))].filter((l) => !values.level || l === values.level);
        for (const level of levels) {
            const list = regions.filter((r) => r.level === level);
            const surfaces = new Set(list.filter((r) => r.paint).map((r) => `${r.sector} ${r.material}`));
            print(
                `${level}: ${list.length} regions looked at, ${list.filter((r) => r.paint).length} painted on ${surfaces.size} surfaces, ${list.filter((r) => r.lamp).length} a lamp's light, ${list.filter((r) => r.water).length} in water, ${list.filter((r) => r.shade).length} a shade`,
            );
        }
        return 0;
    }
    if (command === "plan") {
        if (!values.variant || !values.out) throw new Error("plan needs --variant and --out");
        const lines = plan(
            regions,
            values.variant,
            values.levels ? values.levels.split(",") : [],
            values.quit ?? false,
        );
        fs.writeFileSync(values.out, `${lines.join("\n")}\n`);
        print(`${lines.length} commands, ${targets(regions).length} surfaces -> ${values.out}`);
        return 0;
    }
    if (command === "measure") {
        if (!values.shots) throw new Error("measure needs --shots <Screenshots folder>");
        const measured = measure(regions, values.shots, (values.variants ?? "orig,off,on").split(","));
        const text = table(measured);
        if (values.table) fs.writeFileSync(values.table, text);
        if (values.json) fs.writeFileSync(values.json, `${JSON.stringify(measured, null, 1)}\n`);
        print(text.split("\n\n")[0]);
        return 0;
    }
    throw new Error(`unknown command ${command ?? ""} (plan, measure, regions)`);
}

if (isMain(import.meta.url)) await runMain(main);
