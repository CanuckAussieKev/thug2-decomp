// The sky-seen step's audit (round REMASTER4): what the step that takes the sky away behind the world's surfaces
// (src/gpu_vulkan/vulkan_rt_sky_pass.cpp, kSeenBody) changes, counted over many camera poses of a level - poses a
// player's camera reaches (street level) and poses outside the world (under the floor, behind a wall, above the roofs),
// where the game shows the sky through the faces it culls.
//
//   node tools/game/sky_seen.ts plan <samples.json> --tag <name> --out <commands.txt> [--settle 30] [--only id,id]
//   node tools/game/sky_seen.ts plan --level <name> --places "x,y,z;x,y,z" --tag <name> --out <commands.txt>
//     the automation commands of the sweep (run them in a game in that level): per place of a lighting sample set
//     (tools/game/light_samples.ts) - or of the eye points given - six poses: `street` (its longest sight line), `up`,
//     `under` (300 units under the eye, level), `underup` (the same, looking up), `behind` (1500 units to the side, looking
//     back) and `above` (1500 units over it, looking down). Each pose is captured twice: the picture
//     (Screenshots\<tag>\<id>_<pose>_off) and the debug view `rt_debug_view sky_seen` (..._on), which paints the sky
//     samples the step takes - red at a crack of the draws, green behind a blended surface over the world's back - and,
//     blue, the sky it leaves where a ray that took every triangle as two-sided would be blocked (round REMASTER3's rule).
//   node tools/game/sky_seen.ts count <Screenshots\<tag> folder> [--json <file>]
//     per pose the painted pixels (those the view changed, by their hue): crack, behind, kept - and the totals by pose
//     kind. `crack + behind` is what the step takes from the picture the draws alone give; `crack + behind + kept` what
//     round REMASTER3's rule took.
import * as fs from "node:fs";
import * as path from "node:path";
import { exitWith, isMain, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng } from "thug2-level-converter-core/lib/frame_diff.ts";

type Vec3 = [number, number, number];
export interface Place {
    id: string;
    eye: Vec3;
    long: Vec3; // its longest sight line (unit; level if none known)
}
export interface Pose {
    name: string; // <id>_<kind>
    kind: string;
    eye: Vec3;
    dir: Vec3;
}
export const kKinds = ["street", "up", "under", "underup", "behind", "above"] as const;
export const kUnder = 300; // world units under the eye: under the floor it stands on
export const kAside = 1500; // to the side / over it: past a wall, over the roofs

function unit(v: Vec3): Vec3 {
    const l = Math.hypot(v[0], v[1], v[2]) || 1;
    return [v[0] / l, v[1] / l, v[2] / l];
}

export function posesOf(place: Place): Pose[] {
    const flat = unit([place.long[0], 0, place.long[2]]);
    const forward: Vec3 = flat[0] === 0 && flat[2] === 0 ? [1, 0, 0] : flat;
    const side: Vec3 = [-forward[2], 0, forward[0]];
    const [x, y, z] = place.eye;
    const pose = (kind: string, eye: Vec3, dir: Vec3): Pose => ({
        name: `${place.id}_${kind}`,
        kind,
        eye,
        dir: unit(dir),
    });
    return [
        pose("street", place.eye, [forward[0], -0.1, forward[2]]),
        pose("up", place.eye, [forward[0] * 0.5, 0.87, forward[2] * 0.5]),
        pose("under", [x, y - kUnder, z], forward),
        pose("underup", [x, y - kUnder, z], [forward[0], 0.6, forward[2]]),
        pose("behind", [x + side[0] * kAside, y + 150, z + side[2] * kAside], [-side[0], -0.1, -side[2]]),
        pose("above", [x, y + kAside, z], [forward[0], -1, forward[2]]),
    ];
}

const number = (v: number): string => String(Math.round(v * 1000) / 1000);

export function plan(level: string, places: Place[], tag: string, settle: number): string[] {
    const out = [`waitfor level ${level} 300`, "wait 60", "console measure on"];
    for (const place of places) {
        for (const pose of posesOf(place)) {
            out.push(`camera ${pose.eye.map(number).join(" ")} ${pose.dir.map(number).join(" ")}`);
            out.push("console set rt_debug_view off", `wait ${settle}`, `capture 1 ${tag}/${pose.name}_off`, "wait 3");
            out.push("console set rt_debug_view sky_seen", "wait 8", `capture 1 ${tag}/${pose.name}_on`, "wait 3");
        }
    }
    out.push("console set rt_debug_view off", "camera off", "console measure off");
    return out;
}

export interface Counts {
    crack: number;
    behind: number;
    kept: number;
}
// The painted pixels of a pose: those the view changed (a channel by more than `kChanged`) whose colour in the view is
// one of the paints' and in the picture is not - one channel well over the two others (red three times: a lamp-lit
// interior is orange, and the meter moves between the two captures), or blue over green (the blue paint keeps some red
// through the display transfer).
export const kChanged = 40;
function paintOf(r: number, g: number, b: number): keyof Counts | undefined {
    if (r > 3 * g && r > 3 * b) return "crack";
    if (g > 1.25 * r && g > 1.25 * b) return "behind";
    if (b > 2 * g && b > 1.6 * r) return "kept";
    return undefined;
}
export function countPainted(off: Uint8Array, on: Uint8Array): Counts {
    const counts: Counts = { crack: 0, behind: 0, kept: 0 };
    for (let i = 0; i + 2 < on.length; i += 3) {
        const r = on[i]!;
        const g = on[i + 1]!;
        const b = on[i + 2]!;
        if (Math.max(Math.abs(r - off[i]!), Math.abs(g - off[i + 1]!), Math.abs(b - off[i + 2]!)) <= kChanged) continue;
        const hue = paintOf(r, g, b);
        if (hue !== undefined && hue !== paintOf(off[i]!, off[i + 1]!, off[i + 2]!)) ++counts[hue];
    }
    return counts;
}

// A capture's frame (the first of Screenshots\<tag>\<name>\frame_NNNN.png).
function frameOf(folder: string): string | undefined {
    if (!fs.existsSync(folder)) return undefined;
    const frame = fs
        .readdirSync(folder)
        .filter((f) => /^frame_\d+\.png$/.test(f))
        .sort()[0];
    return frame ? path.join(folder, frame) : undefined;
}

interface Row extends Counts {
    name: string;
    kind: string;
    pixels: number;
}
export function count(folder: string): Row[] {
    const rows: Row[] = [];
    for (const entry of fs.readdirSync(folder).sort()) {
        if (!entry.endsWith("_on")) continue;
        const name = entry.slice(0, -3);
        const onFile = frameOf(path.join(folder, entry));
        const offFile = frameOf(path.join(folder, `${name}_off`));
        if (!onFile || !offFile) continue;
        const on = decodePng(fs.readFileSync(onFile));
        const off = decodePng(fs.readFileSync(offFile));
        if (on.width !== off.width || on.height !== off.height) continue;
        rows.push({
            name,
            kind: name.slice(name.lastIndexOf("_") + 1),
            pixels: on.width * on.height,
            ...countPainted(off.rgb, on.rgb),
        });
    }
    return rows;
}

export function report(rows: Row[]): string {
    const lines: string[] = [];
    const kinds = [...new Set(rows.map((r) => r.kind))];
    lines.push(
        "| pose kind | poses | sky taken now (crack + behind) | of them at a crack | taken by round REMASTER3's rule | poses with sky taken now |",
        "|---|---|---|---|---|---|",
    );
    for (const kind of [...kinds, "all"]) {
        const of = rows.filter((r) => kind === "all" || r.kind === kind);
        const sum = (f: (r: Row) => number): number => of.reduce((a, r) => a + f(r), 0);
        lines.push(
            `| ${kind} | ${of.length} | ${sum((r) => r.crack + r.behind)} | ${sum((r) => r.crack)} | ${sum((r) => r.crack + r.behind + r.kept)} | ${of.filter((r) => r.crack + r.behind > 0).length} |`,
        );
    }
    lines.push("", "worst by the sky taken now:");
    for (const r of [...rows].sort((a, b) => b.crack + b.behind - (a.crack + a.behind)).slice(0, 8)) {
        if (r.crack + r.behind === 0) break;
        lines.push(`  ${r.name}: crack ${r.crack}, behind ${r.behind}, kept ${r.kept}`);
    }
    lines.push("worst by the sky round REMASTER3's rule took and this one leaves:");
    for (const r of [...rows].sort((a, b) => b.kept - a.kept).slice(0, 8)) {
        if (r.kept === 0) break;
        lines.push(
            `  ${r.name}: kept ${r.kept} (${((100 * r.kept) / r.pixels).toFixed(1)} % of the picture), crack ${r.crack}, behind ${r.behind}`,
        );
    }
    return lines.join("\n");
}

function option(args: string[], name: string): string | undefined {
    const at = args.indexOf(name);
    return at >= 0 ? args[at + 1] : undefined;
}

export function main(args: string[] = process.argv.slice(2)): number {
    const verb = args[0];
    if (verb === "plan") {
        const tag = option(args, "--tag");
        const out = option(args, "--out");
        if (!tag || !out) exitWith("plan: --tag <name> --out <file>");
        const settle = Number(option(args, "--settle") ?? 30);
        let level = option(args, "--level");
        let places: Place[];
        const given = option(args, "--places");
        if (given) {
            if (!level) exitWith("plan --places: --level <name>");
            places = given.split(";").map((text, k) => {
                const [x, y, z] = text.split(",").map(Number);
                if (![x, y, z].every((v) => Number.isFinite(v))) exitWith(`plan: a place is x,y,z - "${text}"`);
                return { id: `${level}p${String(k + 1).padStart(2, "0")}`, eye: [x!, y!, z!], long: [1, 0, 0] };
            });
        } else {
            const set = JSON.parse(fs.readFileSync(args[1]!, "utf8")) as {
                level: string;
                places: { id: string; eye: Vec3; views: { name: string; dir: Vec3 }[] }[];
            };
            level ??= set.level;
            const only = option(args, "--only")?.split(",");
            places = set.places
                .filter((p) => !only || only.includes(p.id))
                .map((p) => ({ id: p.id, eye: p.eye, long: p.views.find((v) => v.name === "long")?.dir ?? [1, 0, 0] }));
        }
        const commands = plan(level, places, tag, settle);
        fs.writeFileSync(out, commands.join("\n") + "\n");
        print(`${out}: ${places.length} places, ${places.length * kKinds.length} poses, ${commands.length} commands`);
        return 0;
    }
    if (verb === "count" && args[1]) {
        const rows = count(args[1]);
        const json = option(args, "--json");
        if (json) fs.writeFileSync(json, JSON.stringify(rows, null, 1) + "\n");
        print(report(rows));
        return 0;
    }
    print("usage: sky_seen.ts plan | count ... (see the file's head)");
    return 1;
}

if (isMain(import.meta.url)) await runMain(() => main());
