// NOT ORIGINAL - usage: node tools/compat/tp_edits_doc.ts <where.json> <spots.json> <out.md> [list name, default tpedits]
// From level_parity_where.ts's output for the THUGPRO edits' items (tp_edits_items.ts, run with PARITY_OURS = the
// before-state game folder): the list `tpedits` in tools/game/spots.json (one spot per group, up to 3 per object for
// spread-out groups) and the document of positions. Items whose nodes neither side has are left out and listed at
// the end of the document (and printed).
import * as fs from "node:fs";

type F = { name: string; pos: number[] | null; bbox: number[] | null; faces: number; flags: string[]; cls: string };
type R = {
    level: string;
    group: string;
    note: string;
    box: { min: number[]; max: number[] } | null;
    at: number[] | null;
    each: { name: string; at: number[] | null }[];
    ours: F[];
    thugpro: F[];
};
const [whereFile, spotsFile, mdFile, listName = "tpedits"] = process.argv.slice(2) as string[];
const rows = JSON.parse(fs.readFileSync(whereFile!, "utf8")) as R[];
const spots = JSON.parse(fs.readFileSync(spotsFile!, "utf8")) as Record<string, unknown>;
const CAP = 12; // table rows per side
const list: unknown[] = [];
const skipped: string[] = [];
const md: string[] = [
    "# Where THUGPRO's edits change our levels: the before state (2026-12-08)",
    "",
    "Start the before-state copy at a spot: `node tools/game/try_spot.ts --game C:\\Games\\THUG2-5 --list tpedits <n>` (or the coordinates with `try_spot.ts --game C:\\Games\\THUG2-5 <level> x,y,z,h`). C:\\Games\\THUG2-5 has every level converted WITHOUT THUGPRO's edits (`--compat none`, our own port changes kept); the main install has them. The list: `node tools/game/try_spot.ts --game C:\\Games\\THUG2-5 --list tpedits`.",
    "",
    "Spots were picked from the collision data, not tried in the game: if one lands badly, use the area box. Positions are world coordinates (x, y, z; y is up). A spot is a place to stand beside the object, facing it (heading in degrees: 0 = +z, 90 = +x); the game puts the skater on the ground below it. THUGPRO has no teleport: use the coordinates. In the tables `before` is the C:\\Games\\THUG2-5 copy; a group whose `before` rows are empty is something THUGPRO adds (nothing there before). Nodes only THUGPRO's edit touches online (AbsentInNetGames) show in net games only.",
    "",
];
const fmt = (f: F) =>
    `| ${f.name} | ${f.cls || "-"} | ${f.pos ? f.pos.join(", ") : "-"} | ${f.faces || "-"} | ${f.flags.join(", ") || "-"} |`;
let n = 0;
for (const r of rows) {
    const found = r.ours.length + r.thugpro.length;
    if (!found || (!r.at && !r.each.some((e) => e.at))) {
        skipped.push(`${r.level}: ${r.group}${found ? " (no ground beside it)" : " (no node found on either side)"}`);
        continue;
    }
    n++;
    const at = r.at ?? r.each.find((e) => e.at)!.at!;
    const head = `${r.level} - ${r.group}`;
    list.push({ level: r.level, name: r.group, at, note: `${r.group}: ${r.note}`.slice(0, 400) });
    const idx = list.length;
    for (const e of r.each.filter((e) => e.at).slice(0, 3))
        list.push({
            level: r.level,
            name: `${r.group} - ${e.name}`,
            at: e.at,
            note: `${e.name}: ${r.note}`.slice(0, 400),
        });
    md.push(`## ${head}`, "", r.note, "");
    if (r.box) md.push(`Area: min (${r.box.min.join(", ")}), max (${r.box.max.join(", ")})`, "");
    md.push(
        `Spot: \`node tools/game/try_spot.ts --game C:\\Games\\THUG2-5 ${r.level} ${at.join(",")}\` (list #${idx})`,
        "",
    );
    if (r.each.filter((e) => e.at).length)
        md.push(
            "More spots (list):",
            ...r.each
                .filter((e) => e.at)
                .slice(0, 3)
                .map((e) => `- ${e.name}: ${e.at!.join(",")}`),
            "",
        );
    md.push("| Side | Object | Class | Position | Collision faces | Flags |", "|---|---|---|---|---|---|");
    for (const [side, fs_] of [
        ["before", r.ours],
        ["THUGPRO", r.thugpro],
    ] as const) {
        for (const f of fs_.slice(0, CAP)) md.push(`| ${side} ${fmt(f)}`.replace("| " + side + " |", `| ${side} |`));
        if (fs_.length > CAP) md.push(`| ${side} | (${fs_.length - CAP} more) | | | | |`);
    }
    md.push("");
}
md.push("## Left out", "", ...(skipped.length ? skipped.map((s) => `- ${s}`) : ["(none)"]), "");
spots[listName] = list;
const about = String(spots._about ?? "");
if (!about.includes(`${listName}:`))
    spots._about = `${about} ${listName}: beside every place where a THUGPRO edit (the register's TP-n entries: collision removed / face flags, node flags and presence, rails, restarts) changes a level - start it from the before-state workspace: try_spot.ts --game C:\\Games\\THUG2-5 --list ${listName} (notes docs/pending/tp-edits-where.md; tools/compat/tp_edits_items.ts + level_parity_where.ts + tp_edits_doc.ts).`;
fs.writeFileSync(spotsFile!, JSON.stringify(spots, null, 4));
fs.writeFileSync(mdFile!, md.join("\n"));
console.error(`${n} groups, ${list.length} spots, ${skipped.length} skipped`);
for (const s of skipped) console.error(`  skipped ${s}`);
