// NOT ORIGINAL - (round RR2) the blended surfaces that write depth, counted over the levels' scene files: the class the
// per-surface lighting draws by coverage (engine/gfx/rt_coverage.h - a mesh whose material's first pass is an alpha
// blend, choose_blend_mode's modes 5 and 0xC, and whose pass doesn't turn the depth write off, pass flag 0x10 - the flag
// render_pc copies to the mesh, pc_mesh_load.cpp).
//
//   node tools/game/coverage_census.ts <levels folder>... [--top 12] [--json out.json] [--level <name>]
//
// --level: that level's eight largest sheets under 0.95, each with its centre and size (where to look at one).
//
// Per level (a folder with <name>.scn.xbx; the levels' sky scenes left out): the class's meshes, triangles and area, and
// of those the sheets - meshes every vertex of which is less than opaque (a vertex alpha under 0x80: a floor over a
// mirrored room, a pane, a fading sheet; the largest single one's area and alpha named) - against the meshes whose
// vertices are opaque somewhere (their coverage is their texture's: fences, nets, foliage, painted markings). A scene's
// units are inches; areas are in square metres.
import * as fs from "node:fs";
import * as path from "node:path";
import { type Mesh, readScene } from "thug2-level-converter-core/level_port/thug2_scene.ts";
import { exitWith, isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";

const USAGE = "usage: coverage_census.ts <levels folder>... [--top 12] [--json out.json] [--level <name>]";

const kBlendAlpha = 5; // engine/gfx/mesh_formats.h kBlendModeAlpha
const kBlendLerpPrevious = 0xc; // ... kBlendModeLerpPrevious - the same device blend (render_pc/render_state.cpp)
const kPassNoDepthWrite = 0x10; // render_pc/pc_mesh_load.cpp kPassFlagCopiedToMesh
const kFullAlpha = 0x80; // a vertex colour's alpha at full (the game's colours are doubled)
const kSquareMetre = 39.37 * 39.37;

export interface LevelCount {
    level: string;
    file: string;
    meshes: number; // every mesh of the scene
    blended: number; // the class
    triangles: number;
    area: number; // square metres
    sheets: number; // ... of which every vertex is less than opaque
    sheetArea: number;
    // the sheets' area by their most opaque vertex: under a half, a half to 0.95, over 0.95 (nearly opaque: 0x7F of 0x80)
    sheetAreaBy: [number, number, number];
    largestSheet: Sheet | undefined;
    largestSheets: Sheet[]; // the eight largest under 0.95, largest first
}

export interface Sheet {
    area: number;
    alpha: number; // its most opaque vertex's, 0 - 1
    material: string;
    centre: [number, number, number]; // its box's, in the scene's units
    size: [number, number, number];
}

const kSheetsKept = 8;

function meshBox(mesh: Mesh): { centre: [number, number, number]; size: [number, number, number] } {
    const buffer = mesh.buffers[0]?.[1];
    const low: [number, number, number] = [Infinity, Infinity, Infinity];
    const high: [number, number, number] = [-Infinity, -Infinity, -Infinity];
    for (let i = 0; buffer && i < mesh.vertexCount; i++) {
        for (let axis = 0; axis < 3; axis++) {
            const v = buffer.readFloatLE(i * mesh.stride + axis * 4);
            low[axis] = Math.min(low[axis]!, v);
            high[axis] = Math.max(high[axis]!, v);
        }
    }
    return {
        centre: [(low[0] + high[0]) / 2, (low[1] + high[1]) / 2, (low[2] + high[2]) / 2],
        size: [high[0] - low[0], high[1] - low[1], high[2] - low[2]],
    };
}

function triangles(mesh: Mesh): [number, number, number][] {
    const strip = mesh.strips[0] ?? [];
    const out: [number, number, number][] = [];
    for (let i = 2; i < strip.length; i++) {
        const a = strip[i - 2]!;
        const b = strip[i - 1]!;
        const c = strip[i]!;
        if (a !== b && b !== c && a !== c) out.push([a, b, c]);
    }
    return out;
}

function meshArea(mesh: Mesh): number {
    const buffer = mesh.buffers[0]?.[1];
    if (!buffer) return 0;
    const at = (i: number): [number, number, number] => [
        buffer.readFloatLE(i * mesh.stride),
        buffer.readFloatLE(i * mesh.stride + 4),
        buffer.readFloatLE(i * mesh.stride + 8),
    ];
    let area = 0;
    for (const [a, b, c] of triangles(mesh)) {
        if (Math.max(a, b, c) >= mesh.vertexCount) continue;
        const p = at(a);
        const q = at(b);
        const r = at(c);
        const u = [q[0] - p[0], q[1] - p[1], q[2] - p[2]];
        const v = [r[0] - p[0], r[1] - p[1], r[2] - p[2]];
        area +=
            0.5 *
            Math.hypot(u[1]! * v[2]! - u[2]! * v[1]!, u[2]! * v[0]! - u[0]! * v[2]!, u[0]! * v[1]! - u[1]! * v[0]!);
    }
    return area / kSquareMetre;
}

// The most opaque vertex's alpha (0 - 0x80 and over; -1: the mesh has no vertex colours).
function mostAlpha(mesh: Mesh): number {
    const buffer = mesh.buffers[0]?.[1];
    const offset = mesh.offsets[1] ?? 0;
    if (!buffer || offset === 0) return -1;
    let most = 0;
    for (let i = 0; i < mesh.vertexCount; i++) most = Math.max(most, buffer.readUInt8(i * mesh.stride + offset + 3));
    return most;
}

export function countScene(level: string, file: string): LevelCount {
    const scene = readScene(fs.readFileSync(file), file);
    const materials = new Map(scene.materials.map((m) => [m.checksum, m]));
    const out: LevelCount = {
        level,
        file,
        meshes: 0,
        blended: 0,
        triangles: 0,
        area: 0,
        sheets: 0,
        sheetArea: 0,
        sheetAreaBy: [0, 0, 0],
        largestSheet: undefined,
        largestSheets: [],
    };
    for (const sector of scene.sectors) {
        for (const mesh of sector.meshes) {
            out.meshes++;
            const first = materials.get(mesh.material)?.passes[0];
            if (!first) continue;
            if (first.blendMode !== kBlendAlpha && first.blendMode !== kBlendLerpPrevious) continue;
            if ((first.flags & kPassNoDepthWrite) !== 0) continue;
            const area = meshArea(mesh);
            out.blended++;
            out.triangles += triangles(mesh).length;
            out.area += area;
            const alpha = mostAlpha(mesh);
            if (alpha >= 0 && alpha < kFullAlpha) {
                out.sheets++;
                out.sheetArea += area;
                const share = alpha / kFullAlpha;
                out.sheetAreaBy[share < 0.5 ? 0 : share < 0.95 ? 1 : 2] += area;
                // (the largest that is plainly see-through: under 0.95)
                if (share < 0.95) {
                    out.largestSheets.push({
                        area,
                        alpha: alpha / kFullAlpha,
                        material: (mesh.material >>> 0).toString(16).padStart(8, "0"),
                        ...meshBox(mesh),
                    });
                    out.largestSheets.sort((a, b) => b.area - a.area);
                    out.largestSheets.length = Math.min(out.largestSheets.length, kSheetsKept);
                    out.largestSheet = out.largestSheets[0];
                }
            }
        }
    }
    return out;
}

export function levelScenes(folder: string): { level: string; file: string }[] {
    const out: { level: string; file: string }[] = [];
    if (!fs.existsSync(folder)) return out;
    for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
        if (!entry.isDirectory() || /_sky$/i.test(entry.name)) continue;
        const file = path.join(folder, entry.name, `${entry.name}.scn.xbx`);
        if (fs.existsSync(file)) out.push({ level: entry.name, file });
    }
    return out;
}

function main(): number {
    const { values, positionals } = parseCli(USAGE, {
        options: {
            top: { type: "string", default: "12" },
            json: { type: "string" },
            level: { type: "string" },
        },
        allowPositionals: true,
    });
    if (positionals.length === 0) exitWith(USAGE);
    // (a level found in several folders - the game's own and an overlay's - is counted once: the last folder's)
    const byLevel = new Map<string, LevelCount>();
    let unread = 0;
    for (const folder of positionals) {
        for (const { level, file } of levelScenes(folder)) {
            try {
                byLevel.set(level.toLowerCase(), countScene(level, file));
            } catch {
                unread++;
            }
        }
    }
    const rows = [...byLevel.values()];
    const total = rows.reduce(
        (sum, r) => ({
            levels: sum.levels + (r.blended > 0 ? 1 : 0),
            blended: sum.blended + r.blended,
            triangles: sum.triangles + r.triangles,
            area: sum.area + r.area,
            sheets: sum.sheets + r.sheets,
            sheetArea: sum.sheetArea + r.sheetArea,
        }),
        { levels: 0, blended: 0, triangles: 0, area: 0, sheets: 0, sheetArea: 0 },
    );
    print(
        `${rows.length} scenes read (${unread} not read): ${total.levels} hold blended meshes that write depth - ` +
            `${total.blended} meshes, ${total.triangles} triangles, ${total.area.toFixed(0)} m2; of those ` +
            `${total.sheets} meshes (${total.sheetArea.toFixed(0)} m2) are less than opaque at every vertex`,
    );
    const line = (r: LevelCount): string =>
        `  ${r.level.padEnd(16)} ${String(r.blended).padStart(5)} of ${String(r.meshes).padStart(6)} meshes ` +
        `${String(r.triangles).padStart(7)} tris ${r.area.toFixed(0).padStart(7)} m2 | sheets ${String(r.sheets).padStart(4)} ` +
        `${r.sheetArea.toFixed(0).padStart(6)} m2 (alpha < 0.5: ${r.sheetAreaBy[0].toFixed(0)}, 0.5 - 0.95: ${r.sheetAreaBy[1].toFixed(0)}, ` +
        `over: ${r.sheetAreaBy[2].toFixed(0)})` +
        (r.largestSheet
            ? ` (largest under 0.95: ${r.largestSheet.area.toFixed(0)} m2 at alpha ${r.largestSheet.alpha.toFixed(2)}, material ${r.largestSheet.material})`
            : "");
    const top = Number(values.top);
    print(`by the class's area (the first ${top}):`);
    for (const r of [...rows].sort((a, b) => b.area - a.area).slice(0, top)) print(line(r));
    print(`by the area of the sheets between a half and 0.95 (the first ${top}):`);
    const mid = (r: LevelCount): number => r.sheetAreaBy[1];
    for (const r of [...rows]
        .filter((r) => mid(r) > 0)
        .sort((a, b) => mid(b) - mid(a))
        .slice(0, top))
        print(line(r));
    const wanted = values.level as string | undefined;
    const named = wanted ? byLevel.get(wanted.toLowerCase()) : undefined;
    if (wanted && !named) exitWith(`no level ${wanted} in the folders given`);
    if (named) {
        print(
            `${named.level}: its largest sheets under 0.95 (area, alpha, material, centre, size - the scene's units):`,
        );
        const xyz = (v: [number, number, number]): string => v.map((n) => n.toFixed(0)).join(", ");
        for (const sheet of named.largestSheets) {
            print(
                `  ${sheet.area.toFixed(0).padStart(7)} m2  alpha ${sheet.alpha.toFixed(2)}  ${sheet.material}  ` +
                    `at ${xyz(sheet.centre)}  size ${xyz(sheet.size)}`,
            );
        }
    }
    if (values.json) fs.writeFileSync(values.json as string, JSON.stringify(rows, null, 1));
    return 0;
}

if (isMain(import.meta.url)) await runMain(() => main());
