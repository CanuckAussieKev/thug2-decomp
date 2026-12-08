// NOT ORIGINAL - usage: node tools/compat/tp_edits_items.ts <game folder> <items.json>
// The items for level_parity_where.ts from thug2-thugpro-compat's register (thugpro/*.json: TP-42 for THUG2's own
// levels, TP-n for the ports): every enabled entry that removes or changes something you could see or skate (collision
// objects / faces removed, face flags changed, nodes absent / present / created at the start / killed, rails added or
// removed, terrain, restarts moved) as { level, group, re, note }. <game folder> only supplies the level catalogue
// (its load names); run level_parity_where.ts with PARITY_OURS=<that folder> to read the before state from it.
import * as fs from "node:fs";
import * as compat from "thug2-thugpro-compat/profile.ts";
import { readOursCatalogue } from "./level_parity_load.ts";

type Item = { level: string; group: string; re: string; note: string };
type Dict = Record<string, unknown>;
const BEFORE = " In C:\\Games\\THUG2-5 you see the original (before).";
const game = process.argv[2]!;
const defs = new Set(readOursCatalogue(game).defs.keys());
const read = (tool: string): Dict => JSON.parse(fs.readFileSync(compat.profileFile(tool), "utf8")) as Dict;
const body = (x: unknown): Dict => (x && typeof x === "object" ? (x as Dict) : {});
const levels = (x: unknown): [string, unknown][] => Object.entries(body(x)).filter(([k]) => !k.startsWith("_"));
const esc = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
const items: Item[] = [];

function add(level: string, reg: string, desc: string, names: string[], note: string) {
    const uniq = [...new Set(names.filter((n) => typeof n === "string" && n))];
    if (!level || !uniq.length) return;
    items.push({
        level,
        group: `${reg} ${desc} (${uniq.length})`,
        re: `^(${uniq.map(esc).join("|")})$`,
        note: note + BEFORE,
    });
}
function key(file: string, k: string, names: Dict): string {
    const lk = k.toLowerCase();
    const cand = file === "thug1_levels" ? [`thug1_${lk}`, lk] : file === "thps3_levels" ? [lk, `thps3_${lk}`] : [lk];
    const mapped = names[k];
    if (typeof mapped === "string") cand.unshift(mapped.toLowerCase());
    for (const c of cand) if (defs.has(`load_${c}`)) return c;
    return cand[cand.length - 1]!;
}
const strs = (x: unknown): string[] =>
    Array.isArray(x)
        ? x.flatMap((v) =>
              typeof v === "string"
                  ? [v]
                  : v && typeof v === "object"
                    ? strs([(v as Dict).name ?? (v as Dict).Name ?? (v as Dict).node])
                    : [],
          )
        : [];
const keysOf = (x: unknown): string[] => Object.keys(body(x)).filter((k) => !k.startsWith("_"));
const reg = (sec: unknown, fallback: string) => String(body(sec)._register ?? fallback).split(" ")[0]!;
const flagNote = (x: unknown) => {
    const a = new Map<string, number>();
    for (const v of Object.values(body(x))) {
        const b = body(v);
        for (const f of strs(b.add as unknown[])) a.set(`+${f}`, (a.get(`+${f}`) ?? 0) + 1);
        for (const f of strs(b.remove as unknown[])) a.set(`-${f}`, (a.get(`-${f}`) ?? 0) + 1);
    }
    return [...a].map(([f, n]) => `${f} x${n}`).join(", ");
};

// --- THUG2's own levels (TP-42) ---
{
    const d = read("thug2_levels");
    for (const [L, v] of levels(d.levels)) {
        for (const e of (body(v).entries as Dict[]) ?? []) {
            if (!e.enabled || !e.edits) continue;
            const ed = body(e.edits);
            const names = strs(e.nodes as unknown[]);
            const lvl = L.toLowerCase();
            const id = String(e.id);
            const what = `${e.kind}/${e.what}`;
            const note = `THUGPRO's edit ${id}: ${String(e.description)}`;
            let desc: string | null = null;
            if (ed.collision_removed)
                desc = ed.collision_removed && names.length ? "collision faces / objects removed" : null;
            else if (ed.face_values) desc = "collision face flags changed";
            else if (ed.created_at_start) desc = "nodes not created at start (CreatedAtStart off)";
            else if (ed.net_presence && !/sounds/.test(String(e.what)))
                desc = "nodes present in net games (AbsentInNetGames off)";
            else if (ed.rails && body(ed.rails).added) desc = "geometry / rails added";
            else if (ed.node_values && !/trigger/.test(String(e.kind))) desc = "node values changed";
            if (!desc) continue;
            let n = names;
            if (ed.rails) n = strs(body(ed.rails).added as unknown[]);
            if (!n.length) n = Object.keys(body(Object.values(ed)[0]));
            add(lvl, id, `${desc} - ${what}`, n, note);
        }
    }
}

// --- the ports ---
const section = (file: string, sec: string, fn: (level: string, v: unknown, r: string) => void, names: Dict) => {
    const d = read(file);
    const s = d[sec];
    for (const [k, v] of levels(s)) fn(key(file, k, names), v, reg(s, "TP"));
};
{
    const f = "thps3_levels";
    const d = read(f);
    const nm = body(d.level_names);
    section(
        f,
        "moved",
        (l, v, r) => add(l, r, "nodes moved", keysOf(v), "THUGPRO moves these nodes (position / angles)."),
        nm,
    );
    section(
        f,
        "flags",
        (l, v, r) => add(l, r, "node flags changed", keysOf(v), `THUGPRO changes node flags (${flagNote(v)}).`),
        nm,
    );
    section(
        f,
        "terrain",
        (l, v, r) =>
            add(
                l,
                r,
                "terrain type changed",
                keysOf(v),
                "THUGPRO changes the terrain type of these rails / ledges (what they grind as).",
            ),
        nm,
    );
    section(
        f,
        "removed",
        (l, v, r) => add(l, r, "nodes removed", strs(v as unknown[]), "THUGPRO removes these nodes."),
        nm,
    );
    section(f, "rails", (l, v, r) => add(l, r, "rails added", strs(v as unknown[]), "THUGPRO adds these rails."), nm);
    section(
        f,
        "collision",
        (l, v, r) =>
            add(l, r, "collision faces removed", keysOf(v), "THUGPRO takes triangles out of these collision objects."),
        nm,
    );
    section(
        f,
        "spawns",
        (l, v, r) =>
            add(
                l,
                r,
                "restarts changed",
                [...keysOf(body(v).changed), ...strs(body(v).removed as unknown[])],
                "THUGPRO changes / removes these restart nodes (position, types).",
            ),
        nm,
    );
    section(
        f,
        "hand_edits",
        (l, v, r) => {
            for (const [kind, o] of Object.entries(body(v)))
                add(
                    l,
                    r,
                    `hand edit ${kind}`,
                    keysOf(o),
                    `THUGPRO's collision ${kind.replace(/_/g, " ")} on these objects.`,
                );
        },
        nm,
    );
}
{
    const f = "thps4_levels";
    const nm = body(read(f).load_names);
    section(
        f,
        "node_moves",
        (l, v, r) => add(l, r, "nodes moved", keysOf(v), "THUGPRO moves these nodes (position / angles)."),
        nm,
    );
    section(
        f,
        "node_flags",
        (l, v, r) => add(l, r, "node flags changed", keysOf(v), `THUGPRO changes node flags (${flagNote(v)}).`),
        nm,
    );
    section(
        f,
        "trick_objects",
        (l, v, r) =>
            add(l, r, "trick objects changed", keysOf(v), "THUGPRO makes these skatable objects (TrickObject) or not."),
        nm,
    );
    section(
        f,
        "rail_terrains",
        (l, v, r) => add(l, r, "rail terrain changed", keysOf(v), "THUGPRO changes the terrain these rails grind as."),
        nm,
    );
    section(
        f,
        "removed_nodes",
        (l, v, r) => add(l, r, "nodes removed", strs(v as unknown[]), "THUGPRO removes these nodes."),
        nm,
    );
    section(
        f,
        "added_nodes",
        (l, v, r) => add(l, r, "nodes added", strs(v as unknown[]), "THUGPRO adds these nodes."),
        nm,
    );
    section(
        f,
        "collision_duplicates",
        (l, v, r) =>
            add(
                l,
                r,
                "duplicate collision removed",
                strs(v as unknown[]),
                "THUGPRO removes the duplicate collision of these objects.",
            ),
        nm,
    );
    section(
        f,
        "hand_edits",
        (l, v, r) => {
            for (const [kind, o] of Object.entries(body(v)))
                add(
                    l,
                    r,
                    `hand edit ${kind}`,
                    keysOf(o),
                    `THUGPRO's collision ${kind.replace(/_/g, " ")} on these objects.`,
                );
        },
        nm,
    );
}
{
    const f = "thug1_levels";
    const nm = body(read(f).level_names);
    section(
        f,
        "moved_nodes",
        (l, v, r) => add(l, r, "nodes moved", keysOf(v), "THUGPRO moves these nodes (position / angles)."),
        nm,
    );
    section(
        f,
        "net_presence",
        (l, v, r) => {
            add(
                l,
                r,
                "nodes absent in net games",
                strs(body(v).absent as unknown[]),
                "THUGPRO: AbsentInNetGames on these nodes (not there online).",
            );
            add(
                l,
                r,
                "nodes present in net games",
                strs(body(v).present as unknown[]),
                "THUGPRO: AbsentInNetGames off on these nodes (there online).",
            );
        },
        nm,
    );
    section(
        f,
        "created_at_start",
        (l, v, r) => {
            add(l, r, "nodes not created at start", strs(body(v).off as unknown[]), "THUGPRO: CreatedAtStart off.");
            add(l, r, "nodes created at start", strs(body(v).on as unknown[]), "THUGPRO: CreatedAtStart on.");
        },
        nm,
    );
    section(
        f,
        "node_values",
        (l, v, r) =>
            add(
                l,
                r,
                "node values changed",
                keysOf(v),
                "THUGPRO changes node values (CollisionMode, Type, TerrainType...).",
            ),
        nm,
    );
    section(
        f,
        "rails",
        (l, v, r) => add(l, r, "rails added", strs(body(v).added as unknown[]), "THUGPRO adds these rails."),
        nm,
    );
    section(
        f,
        "face_values",
        (l, v, r) =>
            add(
                l,
                r,
                "collision face flags changed",
                keysOf(v),
                "THUGPRO changes face flags (terrain) of these collision objects.",
            ),
        nm,
    );
    section(
        f,
        "collision_removed",
        (l, v, r) =>
            add(
                l,
                r,
                "collision faces / objects removed",
                keysOf(v),
                "THUGPRO takes faces (or whole objects) out of the collision.",
            ),
        nm,
    );
    section(
        f,
        "collision_reshaped",
        (l, v, r) => add(l, r, "collision reshaped", keysOf(v), "THUGPRO moves vertices of these collision objects."),
        nm,
    );
}
{
    const f = "thaw_levels";
    const nm = body(read(f).level_names);
    section(
        f,
        "spawns",
        (l, v, r) =>
            add(
                l,
                r,
                "restarts edited",
                strs(body(v).edits as unknown[]),
                "THUGPRO edits these restarts (position / types).",
            ),
        nm,
    );
    section(
        f,
        "node_edits",
        (l, v, r) =>
            add(
                l,
                r,
                "nodes moved",
                [...strs(body(v).moved as unknown[]), ...keysOf(body(v).geometry)],
                "THUGPRO moves these nodes / geometry.",
            ),
        nm,
    );
    section(
        f,
        "node_flags",
        (l, v, r) =>
            add(
                l,
                r,
                "node flags changed",
                strs(body(v).nodes as unknown[]),
                "THUGPRO removes CreatedAtStart / CollisionMode etc. from these nodes.",
            ),
        nm,
    );
    section(
        f,
        "removed",
        (l, v, r) => {
            add(l, r, "nodes removed", strs(body(v).nodes as unknown[]), "THUGPRO removes these nodes.");
            add(
                l,
                r,
                "collision objects removed",
                strs(body(v).collision as unknown[]),
                "THUGPRO removes these collision objects.",
            );
        },
        nm,
    );
    section(
        f,
        "added",
        (l, v, r) => {
            const names: string[] = [];
            for (const n of (body(v).nodes as Dict[]) ?? [])
                for (const e of (n.entries as unknown[][]) ?? [])
                    if (e[0] === "Name") names.push(String(body(e[1]).n ?? ""));
            add(l, r, "nodes added", names, "THUGPRO adds these nodes.");
        },
        nm,
    );
    section(
        f,
        "collision",
        (l, v, r) =>
            add(
                l,
                r,
                "collision faces changed",
                keysOf(body(v).faces),
                "THUGPRO edits the faces of these collision objects.",
            ),
        nm,
    );
    section(
        f,
        "hand_edits",
        (l, v, r) => {
            for (const [kind, o] of Object.entries(body(v)))
                add(
                    l,
                    r,
                    `hand edit ${kind}`,
                    keysOf(o),
                    `THUGPRO's collision ${kind.replace(/_/g, " ")} on these objects.`,
                );
        },
        nm,
    );
}
fs.writeFileSync(process.argv[3]!, JSON.stringify(items, null, 1));
console.error(`${items.length} items`);
