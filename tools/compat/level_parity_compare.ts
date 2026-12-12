// NOT ORIGINAL - the comparison half of tools/compat/level_parity.ts: two sides' view of one level (ours, THUGPRO's) as
// plain data, and what network play refers to inside a level, checked item by item. No file is read here: the loaders
// (level_parity_load.ts) fill a LevelSide, the tests fill one by hand.
//
// What the checks cover, and the code that makes each item travel (src/ of this repository):
//   position scale   IsBigLevel / IsTallLevel pick the 16-bit packing of every skater position in a network game
//                    (game/online/thugpro_compat.cpp pack_horizontal / pack_height)
//   restarts         the host draws 8 start slots (game/online/gamenet_members.cpp choose_start_points); every machine
//                    puts its own skater at the slot'th Class=Restart node whose restart_types holds `multiplayer`, in
//                    node-array order, modulo the count (engine/objects/proximity.cpp get_spawn_node; game/skate/
//                    skate_module_skaters.cpp warp_to_restart); `team`, `horse` and TRG_CTF_Restart_<colour> the same way
//   crown            the host sends a slot 0-9 (0x58); each machine takes the slot'th node whose Type is Crown, in
//                    node-array order (game/online/gamenet_game_handlers.cpp handle_crown_spawn)
//   CTF              the flag scripts create / kill TRG_Flag_<colour>, TRG_Flag_<colour>_Base, TRG_CTF_<colour>,
//                    TRG_CTF_<colour>_Base by name (game scripts: SK4_Scripts.ts, net/ctf.ts)
//   triggers         a NetEnabled trigger node's TriggerScript is sent as 0x49 {script, node name}; the peer runs it only
//                    when that node exists there with the same NetEnabled TriggerScript, or a NetEnabled EndGap names it
//                    as gapscript (game/online/remote_scripts.cpp admit_spawn; engine/objects/trigger_component.cpp)
//   graffiti         a tag is the name of a trick object, which names its cluster through the node's Cluster; the
//                    observer's state is a cluster index (game/world/trick_objects.cpp)
//   absent nodes     AbsentInNetGames nodes (rails, objects) are left out in a network game (game/skate/
//                    skate_module_state.cpp should_be_absent)
//   server options   pro-set bits (0x63 / 0x70, the session brief's option bits) name a level's option toggle scripts
//   collision        every machine simulates its own skater on its own collision; positions go out as 16-bit numbers

import { expandIncludes } from "thug2-level-converter-core/level_port/nodes.ts";
import { Name, type QbValue, Struct, Vector } from "thug2-level-converter-core/level_port/qb.ts";
import { nameChecksum } from "thug2-level-converter-core/level_port/qb_data.ts";
import { killCanonical } from "./level_parity_equiv.ts";
import {
    type Assume,
    emptyOps,
    type NodeOps,
    nodeOps,
    PRO_SET_LEVELS,
    proSetsOff,
    pruneForNet,
} from "./level_parity_net.ts";

// --- what a side holds ------------------------------------------------------------------------------------------------

export interface NodeRec {
    index: number;
    name: number; // checksum of the node's Name (0: none)
    cls: number;
    type: number;
    pos: [number, number, number] | null;
    flags: ReadonlySet<number>; // the unnamed names (NetEnabled, AbsentInNetGames, ...)
    trigger: number; // TriggerScript (0: none)
    restartTypes: readonly number[];
    cluster: number;
    struct: Struct;
}

export interface ScriptRec {
    lines: string[]; // as written (trimmed, no blank lines)
    keys: string[]; // the same lines with every identifier folded to its checksum
    refs: ReadonlySet<number>; // identifiers it mentions (checksums)
    file: string;
    raw: string;
}

export interface ColSummary {
    file: string;
    bytes: number;
    digest: string;
    unparsed?: string; // why the file was not read further (only its bytes are compared)
    objects: Map<
        number,
        {
            bbox: readonly number[];
            faces: number;
            verts: number;
            digest: string;
            triggerFaces: number;
            vertices: readonly (readonly number[])[];
            faceList: readonly (readonly number[])[];
        }
    >;
    min: [number, number, number];
    max: [number, number, number];
    /** the highest collidable face under (x, z) at or below y + 30, or null (`only`: the objects to look at) */
    ground(x: number, y: number, z: number, only?: (object: number) => boolean): number | null;
}

export interface LevelSide {
    label: string; // "ours" | "thugpro"
    key: string; // the level's load script, lower case
    loadScript: string;
    names: Map<number, string>;
    nodeArrayName: string | null;
    nodes: NodeRec[] | null;
    triggerAlias?: Map<number, number>; // ours: a scoped script / dispatcher -> the one a network game runs (0: none)
    scripts: Map<number, ScriptRec>;
    /** Scripts of the side's always-loaded global files (THUGPRO's thugpro_utils.qb ...), by name. A level's own file may
     * hold a script the other side keeps there: see adoptGlobals. */
    globalScripts?: Map<number, ScriptRec>;
    globals: Map<number, QbValue>;
    bigLevel: boolean;
    tallLevel: boolean;
    levelScripts: number[]; // startup / setup / goals scripts the level structure names
    /** the level structure's `level` (lower case): the prefix both sides' option toggles (`<prefix>_LEVEL_CHANGE_0n`) and
     * level changes (`<prefix>_LevelChanges`) are found by - THUGPRO's HandleLevelOptionObjects /
     * thugpro_init_dynamic_level_changes, ours game/online/thugpro_peer.cpp. Missing: any prefix (made-up sides) */
    levelPrefix?: string;
    /** level-keyed names moved to the other side's prefix (alignLevelKeyed): old checksum -> new */
    rekeyed?: ReadonlyMap<number, number>;
    goalsScript?: number; // the goals script the level structure names (0 / missing: none)
    flagValues: Map<number, number>; // numeric values of the level-option flag globals this side knows
    col: ColSummary | null;
    scn: { file: string; bytes: number; digest: string } | null;
    sources: string[]; // where each part came from (for the record)
    problems: string[]; // what could not be read
    /** scripts a level file defines that this tool could not read (level_parity_load readThugproFile): a script the
     * other side has and this one lacks is "unread" only when its name is here */
    unreadScripts?: Set<number>;
    /** a level file whose scripts could not be listed at all: every script this side lacks is "unread" */
    unreadAll?: boolean;
    /** set for the network view (netView): what exists and runs in a network game; the checks then count only that */
    world?: NetWorld;
}

// --- results ----------------------------------------------------------------------------------------------------------

/** match: the same; benign: differs, no effect on a network game (why in `why`); desync: players see different worlds
 * or states; cant-play: the two games cannot share a session in this level. */
export type Status = "match" | "benign" | "desync" | "cant-play";

export interface Check {
    item: string;
    status: Status;
    ours: string;
    theirs: string;
    consequence: string; // what the players see (desync / cant-play) or why it doesn't matter (benign)
    detail: string[]; // more lines (kept short; the tool prints at most DETAIL_LINES)
    /** the same item counted as a single-player game has it (everything in the files): informational, never the verdict */
    single?: { status: Status; ours: string; theirs: string };
}

export const DETAIL_LINES = 14;

export type Verdict = "plays the same" | "desyncs" | "can't play together";

export function verdictOf(checks: readonly Check[]): Verdict {
    if (checks.some((c) => c.status === "cant-play")) return "can't play together";
    if (checks.some((c) => c.status === "desync")) return "desyncs";
    return "plays the same";
}

// --- names ------------------------------------------------------------------------------------------------------------

export const ck = nameChecksum;
const K = {
    Class: ck("Class"),
    Type: ck("Type"),
    Name: ck("Name"),
    Pos: ck("Pos"),
    Position: ck("Position"),
    TriggerScript: ck("TriggerScript"),
    NetEnabled: ck("NetEnabled"),
    Permanent: ck("Permanent"),
    AbsentInNetGames: ck("AbsentInNetGames"),
    TrickObject: ck("TrickObject"),
    Cluster: ck("Cluster"),
    restart_types: ck("restart_types"),
    Restart: ck("Restart"),
    RailNode: ck("RailNode"),
    ClimbingNode: ck("ClimbingNode"),
    Crown: ck("Crown"),
    multiplayer: ck("multiplayer"),
    team: ck("team"),
    horse: ck("horse"),
    ctf: ck("ctf"),
    gapscript: ck("gapscript"),
};

const COLOURS = ["Red", "Blue", "Green", "Yellow"];
const CTF_NAMES = COLOURS.flatMap((c) => [`TRG_Flag_${c}`, `TRG_Flag_${c}_Base`, `TRG_CTF_${c}`, `TRG_CTF_${c}_Base`]);
const CTF_RESTARTS = COLOURS.map((c) => `TRG_CTF_Restart_${c}`);

/** Scripts and commands that make a script part of network play when it mentions them. */
const NET_MARKERS = [
    "InNetGame",
    "OnServer",
    "InMultiplayerGame",
    "InInternetMode",
    "IsObserving",
    "GameModeEquals",
    "NetEnabled",
    "IsHost",
    "StartCTFGame",
    "SpawnCrown",
].map(ck);

// --- reading a node array ---------------------------------------------------------------------------------------------

function nameValue(v: QbValue | undefined): number {
    return v instanceof Name ? v.value : 0;
}

function number3(v: QbValue | undefined): [number, number, number] | null {
    if (!(v instanceof Vector) || v.values.length < 3) return null;
    return [v.values[0]!, v.values[1]!, v.values[2]!];
}

export function readNodes(array: readonly QbValue[], globals: ReadonlyMap<number, QbValue>): NodeRec[] {
    const nodes: NodeRec[] = [];
    const expanded = expandIncludes(array, globals as Map<number, QbValue>);
    expanded.forEach((node, index) => {
        if (!(node instanceof Struct)) return;
        const flags = new Set<number>();
        for (const [key, value] of node.entries) if (key === null && value instanceof Name) flags.add(value.value);
        let pos = number3(node.get(K.Pos));
        if (!pos) {
            const p = number3(node.get(K.Position));
            if (p) pos = [p[0], p[1], -p[2]]; // THUG2's reading of Position= (game/world nodes.cpp fetch_place)
        }
        const types = node.get(K.restart_types);
        nodes.push({
            index,
            name: nameValue(node.get(K.Name)),
            cls: nameValue(node.get(K.Class)),
            type: nameValue(node.get(K.Type)),
            pos,
            flags,
            trigger: nameValue(node.get(K.TriggerScript)),
            restartTypes: Array.isArray(types) ? types.map((t) => nameValue(t as QbValue)) : [],
            cluster: nameValue(node.get(K.Cluster)),
            struct: node,
        });
    });
    return nodes;
}

/** The level's node array: the largest global array of structures that mostly hold a Class. */
export function findNodeArray(
    globals: ReadonlyMap<number, QbValue>,
    names: ReadonlyMap<number, string>,
): {
    name: string;
    array: QbValue[];
} | null {
    let best: { name: string; array: QbValue[] } | null = null;
    for (const [key, value] of globals) {
        if (!Array.isArray(value) || value.length < 4) continue;
        const sample = expandIncludes(value.slice(0, 40), globals as Map<number, QbValue>);
        const withClass = sample.filter((n) => n instanceof Struct && n.get(K.Class) !== undefined).length;
        if (withClass * 2 < sample.length) continue;
        if (!best || value.length > best.array.length)
            best = { name: names.get(key) ?? `_0x${key.toString(16).padStart(8, "0")}`, array: value };
    }
    return best;
}

// --- scripts ----------------------------------------------------------------------------------------------------------

const TOKEN = /"(?:[^"\\]|\\.)*"|[A-Za-z_$][\w$]*|\s+|[^\sA-Za-z_$"]+/g;
const HEX_NAME = /^_0x[0-9a-fA-F]{8}$/;

/** A script's lines as written, and the same lines with every identifier folded to its checksum (a name spelled in one
 * file and left as _0x<checksum> in the other is the same name; case folds as the game's checksum does). */
export function scriptRec(body: string, file: string): ScriptRec {
    // (the two emitters break lines at different places - the tokens are compared, cut into statements at ; { and };
    // text shown on screen - a translation key here, the English words there - never travels: every string is "S")
    const flat = body
        .split("\n")
        .filter((l) => !l.trim().startsWith("//"))
        .join("\n")
        .replace(/,\s*([)}\]])/g, "$1")
        .replace(/(^|[^A-Za-z0-9_$])tr[(]\s*("[^"]*")\s*[)]/g, "$1$2")
        // random(k, ...): k numbers the call's place in its module's file (emit_ts.ts randomDoc), not what it draws
        .replace(/\b(random|random2|randomNoRepeat|randomPermute)(\.twice)?\(\s*\d+\s*,/g, "$1$2(");
    const lines: string[] = [];
    const keys: string[] = [];
    const refs = new Set<number>();
    let text: string[] = [];
    let key: string[] = [];
    const flush = () => {
        if (key.length === 0) return;
        lines.push(text.join(" "));
        keys.push(key.join(" "));
        text = [];
        key = [];
    };
    const pieces = [...flat.matchAll(TOKEN)].flatMap((m) =>
        /^[A-Za-z_$"]/.test(m[0]) || /^\s/.test(m[0]) ? [m[0]] : [...m[0]],
    );
    for (const piece of pieces) {
        let t = piece;
        if (/^\s+$/.test(t)) continue;
        text.push(t);
        if (t.startsWith('"')) t = '"S"';
        if (/^[A-Za-z_$]/.test(t)) {
            const h = ck(t);
            refs.add(h);
            key.push(HEX_NAME.test(t) ? t.toLowerCase().replace("_0x", "#") : `#${h.toString(16).padStart(8, "0")}`);
        } else key.push(t);
        if (/[;{}]$/.test(t)) flush();
    }
    flush();
    return { lines, keys, refs, file, raw: body };
}

/** The scripts of an emitted TypeScript module (docs/qb-ts.md): `script("Name", ... function* (p) { ... });`. */
export function splitScripts(ts: string, file: string): Map<number, ScriptRec> {
    const out = new Map<number, ScriptRec>();
    let name: string | null = null;
    let body: string[] = [];
    for (const line of ts.split("\n")) {
        if (name === null) {
            const m = /^script\("((?:[^"\\]|\\.)*)"/.exec(line);
            if (m) {
                name = JSON.parse(`"${m[1]}"`) as string;
                body = [line];
            }
        } else {
            body.push(line);
            if (line === "});") {
                out.set(ck(name), scriptRec(body.join("\n"), file));
                name = null;
            }
        }
    }
    return out;
}

/** How many of a's lines are not in b's order (a longest-common-subsequence diff), and the first line that differs. */
export function lineDiff(
    a: readonly string[],
    b: readonly string[],
): { removed: number; added: number; first: number } {
    let first = 0;
    while (first < a.length && first < b.length && a[first] === b[first]) first++;
    if (first === a.length && first === b.length) return { removed: 0, added: 0, first: -1 };
    let end = 0;
    while (end < a.length - first && end < b.length - first && a[a.length - 1 - end] === b[b.length - 1 - end]) end++;
    const x = a.slice(first, a.length - end);
    const y = b.slice(first, b.length - end);
    if (x.length * y.length > 4_000_000) return { removed: x.length, added: y.length, first };
    const table: Uint32Array[] = Array.from({ length: x.length + 1 }, () => new Uint32Array(y.length + 1));
    for (let i = x.length - 1; i >= 0; i--)
        for (let j = y.length - 1; j >= 0; j--)
            table[i]![j] = x[i] === y[j] ? table[i + 1]![j + 1]! + 1 : Math.max(table[i + 1]![j]!, table[i]![j + 1]!);
    const common = table[0]![0]!;
    return { removed: x.length - common, added: y.length - common, first };
}

export interface ScriptDiff {
    name: number;
    state: "same" | "differs" | "ours only" | "theirs only";
    removed: number; // lines only in ours
    added: number; // lines only in theirs
    first: string; // the first differing pair, as written
}

export function diffScript(ours: ScriptRec | undefined, theirs: ScriptRec | undefined, name: number): ScriptDiff {
    if (!ours) return { name, state: "theirs only", removed: 0, added: theirs!.lines.length, first: "" };
    if (!theirs) return { name, state: "ours only", removed: ours.lines.length, added: 0, first: "" };
    const d = lineDiff(ours.keys, theirs.keys);
    if (d.first < 0) return { name, state: "same", removed: 0, added: 0, first: "" };
    return {
        name,
        state: "differs",
        removed: d.removed,
        added: d.added,
        first: `ours: ${ours.lines[d.first] ?? "(end)"}  |  theirs: ${theirs.lines[d.first] ?? "(end)"}`,
    };
}

/** The scripts a script starts from `root` reaches through names that are scripts of either side. */
export function closure(
    roots: Iterable<number>,
    a: ReadonlyMap<number, ScriptRec>,
    b: ReadonlyMap<number, ScriptRec>,
): Set<number> {
    const seen = new Set<number>();
    const todo = [...roots];
    while (todo.length) {
        const s = todo.pop()!;
        if (seen.has(s)) continue;
        if (!a.has(s) && !b.has(s)) continue;
        seen.add(s);
        for (const side of [a, b]) for (const r of side.get(s)?.refs ?? []) if (a.has(r) || b.has(r)) todo.push(r);
    }
    return seen;
}

/** The EndGap calls of a script that are NetEnabled, by their gapscript. */
export function netGapScripts(script: ScriptRec): number[] {
    const out: number[] = [];
    for (const m of script.raw.matchAll(/EndGap\(([\s\S]*?)\);/g)) {
        const call = m[1]!;
        if (!/\bN\.NetEnabled\b/i.test(call)) continue;
        const g = /gapscript:\s*(?:N\.)?([A-Za-z_$][\w$]*)/i.exec(call);
        if (g) out.push(ck(g[1]!));
    }
    return out;
}

// --- the checks -------------------------------------------------------------------------------------------------------

const POS_NEAR = 1.0;

function nm(side: LevelSide, h: number): string {
    return side.names.get(h) ?? `_0x${h.toString(16).padStart(8, "0")}`;
}
function fmtPos(p: readonly number[] | null): string {
    return p ? `(${p.map((v) => Math.round(v * 100) / 100).join(", ")})` : "(none)";
}
function dist(a: readonly number[], b: readonly number[]): number {
    return Math.hypot(a[0]! - b[0]!, a[1]! - b[1]!, a[2]! - b[2]!);
}
function check(
    item: string,
    status: Status,
    ours: string,
    theirs: string,
    consequence: string,
    detail: string[] = [],
): Check {
    return { item, status, ours, theirs, consequence, detail };
}
const match = (item: string, what: string): Check => check(item, "match", what, what, "", []);

const byNameCache = new WeakMap<readonly NodeRec[], Map<number, NodeRec>>();
function byName(nodes: readonly NodeRec[]): Map<number, NodeRec> {
    const had = byNameCache.get(nodes);
    if (had) return had;
    const m = new Map<number, NodeRec>();
    byNameCache.set(nodes, m);
    for (const n of nodes) if (n.name && !m.has(n.name)) m.set(n.name, n);
    return m;
}

function isNet(n: NodeRec): boolean {
    return !n.flags.has(K.AbsentInNetGames);
}

/** The nodes that a network game spawns / places by order: [index in the list, node] in node-array order. */
function restartsOf(nodes: readonly NodeRec[], type: number): NodeRec[] {
    return nodes.filter((n) => n.cls === K.Restart && n.restartTypes.includes(type));
}

function sideNodes(s: LevelSide): NodeRec[] {
    return s.nodes ?? [];
}

export function positionScale(o: LevelSide, t: LevelSide): Check {
    const item = "position scale (IsBigLevel / IsTallLevel)";
    const text = (s: LevelSide) => `big=${s.bigLevel} tall=${s.tallLevel}`;
    const extent = (s: LevelSide): [number, number] => {
        let h = 0;
        let v = 0;
        for (const n of sideNodes(s)) {
            if (n.pos) {
                h = Math.max(h, Math.abs(n.pos[0]), Math.abs(n.pos[2]));
                v = Math.max(v, Math.abs(n.pos[1]));
            }
        }
        if (s.col) {
            h = Math.max(h, ...[s.col.min[0], s.col.max[0], s.col.min[2], s.col.max[2]].map(Math.abs));
            v = Math.max(v, Math.abs(s.col.min[1]), Math.abs(s.col.max[1]));
        }
        return [h, v];
    };
    const detail: string[] = [];
    for (const s of [o, t]) {
        const [h, v] = extent(s);
        const hLimit = s.bigLevel ? 32767 : 16383.5;
        const vLimit = s.tallLevel ? 32767 : 8191.75;
        detail.push(
            `${s.label}: horizontal reach ${Math.round(h)} of ${hLimit}${h > hLimit ? " - PAST THE RANGE" : ""}, vertical reach ${Math.round(v)} of ${vLimit}${v > vLimit ? " - PAST THE RANGE" : ""}`,
        );
    }
    if (o.bigLevel !== t.bigLevel || o.tallLevel !== t.tallLevel)
        return check(
            item,
            "cant-play",
            text(o),
            text(t),
            "every skater position crosses the wire in a different unit (halves / quarters against whole units): each player sees the others at half / double their place, or at a quarter of their height",
            detail,
        );
    const over = detail.some((d) => d.includes("PAST THE RANGE"));
    if (over)
        return check(
            item,
            "benign",
            text(o),
            text(t),
            "the level reaches past the 16-bit range on both sides alike (every machine wraps the same way, so players agree; only skaters out there appear on the far side of the map)",
            detail,
        );
    return { ...match(item, text(o)), detail };
}

export function restartChecks(o: LevelSide, t: LevelSide): Check[] {
    const out: Check[] = [];
    for (const [label, type] of [
        ["multiplayer", K.multiplayer],
        ["team", K.team],
        ["horse", K.horse],
        ["ctf", K.ctf],
    ] as const) {
        const item = `restarts of type ${label} (spawn by slot, node-array order)`;
        const a = restartsOf(sideNodes(o), type);
        const b = restartsOf(sideNodes(t), type);
        if (a.length === 0 && b.length === 0) continue;
        const detail: string[] = [];
        let bad = 0;
        let nameBad = 0;
        const n = Math.max(a.length, b.length);
        for (let i = 0; i < n; i++) {
            const x = a[i];
            const y = b[i];
            // (a slot is the nth node: names never travel - only order and place count)
            const same = x && y && x.pos && y.pos && dist(x.pos, y.pos) <= POS_NEAR;
            if (x && y && x.name !== y.name) nameBad++;
            if (!same) {
                bad++;
                detail.push(
                    `slot ${i}: ours ${x ? `${nm(o, x.name)} ${fmtPos(x.pos)}` : "-"} | theirs ${y ? `${nm(t, y.name)} ${fmtPos(y.pos)}` : "-"}`,
                );
            }
        }
        const text = (l: NodeRec[], s: LevelSide) =>
            `${l.length} nodes: ${l
                .slice(0, 8)
                .map((x) => nm(s, x.name))
                .join(" ")}${l.length > 8 ? " ..." : ""}`;
        if (bad === 0) out.push({ ...match(item, `${a.length} nodes, same names, order, places`), detail: [] });
        else
            out.push(
                check(
                    item,
                    "desync",
                    text(a, o),
                    text(b, t),
                    a.length !== b.length
                        ? "the host's slot lands on a different node on each machine (slot modulo a different count): players start at places the host did not give them and two skaters can start on the same spot"
                        : nameBad === 0
                          ? "the same slot is at a different place on each machine: players start away from the spot the host gave them"
                          : "the same slot is a different node on each machine: players start at other spots than the host gave them, possibly on top of each other",
                    detail,
                ),
            );
    }
    // the named CTF restarts
    const item = "CTF restarts (TRG_CTF_Restart_<colour>, by name)";
    const detail: string[] = [];
    let worst: Status = "match";
    const oByName = byName(sideNodes(o));
    const tByName = byName(sideNodes(t));
    for (const c of CTF_RESTARTS) {
        const h = ck(c);
        const x = oByName.get(h);
        const y = tByName.get(h);
        if (!x && !y) continue;
        if (!x || !y) {
            worst = "desync";
            detail.push(`${c}: ${x ? "ours only" : "theirs only"}`);
        } else if (x.pos && y.pos && dist(x.pos, y.pos) > POS_NEAR) {
            worst = "desync";
            detail.push(`${c}: ours ${fmtPos(x.pos)} | theirs ${fmtPos(y.pos)}`);
        }
    }
    if (worst === "match") {
        if (detail.length === 0 && !CTF_RESTARTS.some((c) => oByName.has(ck(c)) || tByName.has(ck(c)))) return out;
        out.push(match(item, "same nodes, same places"));
    } else
        out.push(
            check(
                item,
                worst,
                "see detail",
                "see detail",
                "a capture-the-flag team starts at another place (or none) on one machine: teams start mixed or players start at the origin",
                detail,
            ),
        );
    return out;
}

export function crownCheck(o: LevelSide, t: LevelSide): Check | null {
    const item = "crown spawn nodes (Type Crown, slot by node order)";
    const a = sideNodes(o).filter((n) => n.type === K.Crown);
    const b = sideNodes(t).filter((n) => n.type === K.Crown);
    if (a.length === 0 && b.length === 0) return null;
    const detail: string[] = [];
    let bad = 0;
    for (let i = 0; i < Math.max(a.length, b.length); i++) {
        const x = a[i];
        const y = b[i];
        if (!(x && y && x.pos && y.pos && dist(x.pos, y.pos) <= POS_NEAR)) {
            bad++;
            detail.push(
                `slot ${i}: ours ${x ? `${nm(o, x.name)} ${fmtPos(x.pos)}` : "-"} | theirs ${y ? `${nm(t, y.name)} ${fmtPos(y.pos)}` : "-"}`,
            );
        }
    }
    if (bad === 0) return match(item, `${a.length} nodes, same order and places (names may differ: they never travel)`);
    return check(
        item,
        "desync",
        `${a.length} nodes`,
        `${b.length} nodes`,
        "king of the hill: the crown reappears at a different place on each machine (the host sends a slot, each machine takes its own node), or on a map with none the game stops",
        detail,
    );
}

export function ctfCheck(o: LevelSide, t: LevelSide): Check | null {
    const item = "CTF flag and base nodes (TRG_Flag_*, TRG_CTF_*)";
    const x = byName(sideNodes(o));
    const y = byName(sideNodes(t));
    const detail: string[] = [];
    let any = false;
    for (const name of CTF_NAMES) {
        const h = ck(name);
        const a = x.get(h);
        const b = y.get(h);
        if (!a && !b) continue;
        any = true;
        if (!a || !b) {
            // (the other side may spell the node's name differently, e.g. a level prefix: then it is found by place)
            const have = (a ?? b)!;
            const others = sideNodes(a ? t : o);
            const moved = others.some(
                (n) => n.cls === have.cls && n.pos && have.pos && dist(n.pos, have.pos) <= POS_NEAR,
            );
            if (!moved) detail.push(`${name}: ${a ? "ours only" : "theirs only"}`);
        } else if (a.pos && b.pos && dist(a.pos, b.pos) > POS_NEAR)
            detail.push(`${name}: ours ${fmtPos(a.pos)} | theirs ${fmtPos(b.pos)}`);
        else if (a.cls !== b.cls || a.type !== b.type)
            detail.push(`${name}: class/type ${nm(o, a.cls)}/${nm(o, a.type)} | ${nm(t, b.cls)}/${nm(t, b.type)}`);
    }
    if (!any) return null;
    if (detail.length === 0) return match(item, "same nodes, same places");
    return check(
        item,
        "desync",
        "see detail",
        "see detail",
        "capture the flag: a flag or base is missing or in another place on one machine, so players capture / return at different spots and the scored captures disagree",
        detail,
    );
}

export function triggerChecks(o: LevelSide, t: LevelSide): Check[] {
    const out: Check[] = [];
    // (an AbsentInNetGames node's trigger never runs in a network game: trigger_component.cpp)
    const net = (s: LevelSide) =>
        sideNodes(s).filter((n) => n.flags.has(K.NetEnabled) && n.trigger !== 0 && !s.world?.absent.has(n.name));
    const a = net(o);
    const b = net(t);
    const x = byName(sideNodes(o));
    const y = byName(sideNodes(t));
    const detail: string[] = [];
    let status: Status = "match";
    const bump = (s: Status) => {
        if (s === "desync" || (s === "benign" && status === "match")) status = s;
    };
    const roots = new Set<number>();
    for (const n of [...a, ...b]) roots.add(n.trigger);
    // each NetEnabled node of either side
    const seen = new Set<number>();
    const missing: string[] = [];
    for (const [mine, theirs, label, other, otherLabel] of [
        [a, y, "ours", t, "theirs"],
        [b, x, "theirs", o, "ours"],
    ] as const) {
        for (const n of mine) {
            if (seen.has(n.name * 2 + (label === "ours" ? 0 : 1))) continue;
            const m = theirs.get(n.name);
            if (!m) {
                bump("desync");
                missing.push(
                    `${nm(label === "ours" ? o : t, n.name)} (${nm(label === "ours" ? o : t, n.trigger)}): NetEnabled on ${label}, no such node on ${otherLabel}`,
                );
            } else if (!m.flags.has(K.NetEnabled)) {
                bump("desync");
                missing.push(`${nm(label === "ours" ? o : t, n.name)}: NetEnabled on ${label} only`);
            } else if (m.trigger !== n.trigger) {
                bump("desync");
                missing.push(
                    `${nm(label === "ours" ? o : t, n.name)}: TriggerScript ${nm(label === "ours" ? o : t, n.trigger)} (${label}) against ${nm(other, m.trigger)} (${otherLabel})`,
                );
            } else if (n.flags.has(K.Permanent) !== m.flags.has(K.Permanent)) {
                bump("desync");
                missing.push(
                    `${nm(label === "ours" ? o : t, n.name)}: Permanent on ${n.flags.has(K.Permanent) ? label : otherLabel} only`,
                );
            }
        }
    }
    // dedupe (a node differing both ways is listed twice)
    const uniq = [...new Set(missing)];
    detail.push(...uniq);
    // the scripts a NetEnabled trigger runs, and the gap scripts its EndGaps name
    const reach = closure(roots, o.scripts, t.scripts);
    const gapRoots: number[] = [];
    for (const s of reach)
        for (const side of [o, t])
            for (const g of netGapScripts(side.scripts.get(s) ?? scriptRec("", ""))) gapRoots.push(g);
    const all = closure([...reach, ...gapRoots], o.scripts, t.scripts);
    const diffs: ScriptDiff[] = [];
    for (const s of all) {
        const d = diffScript(o.scripts.get(s), t.scripts.get(s), s);
        if (d.state !== "same") diffs.push(d);
    }
    for (const d of diffs.slice(0, 6)) {
        bump("desync");
        detail.push(
            `script ${nm(o.scripts.has(d.name) ? o : t, d.name)}: ${d.state}${d.state === "differs" ? ` (-${d.removed} +${d.added} lines; first: ${d.first.slice(0, 160)})` : ""}`,
        );
    }
    if (diffs.length > 6) detail.push(`... ${diffs.length - 6} more scripts differ`);
    const item = "NetEnabled triggers and gap scripts (0x49 spawn-script)";
    const ours = `${a.length} NetEnabled nodes, ${all.size} scripts reached`;
    const theirs = `${b.length} NetEnabled nodes`;
    if (status === "match" && a.length === 0 && b.length === 0 && diffs.length === 0)
        return [match(item, "none on either side")];
    if (status === "match")
        return [{ ...match(item, `${a.length} nodes, ${all.size} scripts reached, all the same`), detail: [] }];
    out.push(
        check(
            item,
            status,
            ours,
            theirs,
            "a trigger one player fires (gap, spawned object, level event) is refused on the other machine (the node or script is not its own: logged, nothing runs) or runs different code: the event happens on one screen only",
            detail,
        ),
    );
    return out;
}

export function graffitiCheck(o: LevelSide, t: LevelSide): Check | null {
    const item = "graffiti trick objects (TrickObject name -> Cluster)";
    // In a network game only the trick objects ParseNodeArray registers: LevelGeometry nodes and rails (rail_manager
    // add_from_node_array), not AbsentInNetGames (node_object_cfuncs.cpp set_up_level_geometry).
    const objs = (s: LevelSide) =>
        sideNodes(s).filter(
            (n) =>
                (n.flags.has(K.TrickObject) || n.struct.get(K.TrickObject) !== undefined) &&
                (!s.world ||
                    (!s.world.absent.has(n.name) &&
                        (n.cls === C.LevelGeometry || n.cls === K.RailNode || n.cls === K.ClimbingNode))),
        );
    const a = objs(o);
    const b = objs(t);
    if (a.length === 0 && b.length === 0) return null;
    const am = new Map(a.map((n) => [n.name, n.cluster]));
    const bm = new Map(b.map((n) => [n.name, n.cluster]));
    const detail: string[] = [];
    for (const [h, c] of am) {
        if (!bm.has(h))
            detail.push(
                `${nm(o, h)}: ours only (cluster ${nm(o, c)})${byName(sideNodes(t)).has(h) ? ", node present in theirs without TrickObject" : ""}`,
            );
        else if (bm.get(h) !== c)
            detail.push(`${nm(o, h)}: cluster ${nm(o, c)} (ours) | ${nm(t, bm.get(h)!)} (theirs)`);
    }
    for (const [h, c] of bm)
        if (!am.has(h))
            detail.push(
                `${nm(t, h)}: theirs only (cluster ${nm(t, c)})${byName(sideNodes(o)).has(h) ? ", node present in ours without TrickObject" : ", no such node in ours"}`,
            );
    const order = (l: NodeRec[]) => {
        const seen: number[] = [];
        for (const n of l) if (n.cluster && !seen.includes(n.cluster)) seen.push(n.cluster);
        return seen;
    };
    const oa = order(a);
    const ob = order(b);
    const orderSame = oa.length === ob.length && oa.every((v, i) => v === ob[i]);
    if (detail.length === 0 && orderSame)
        return match(item, `${a.length} trick objects, ${oa.length} clusters, same order`);
    if (detail.length === 0)
        return check(
            item,
            "benign",
            `${oa.length} clusters in order ${oa
                .slice(0, 4)
                .map((c) => nm(o, c))
                .join(" ")}...`,
            `${ob.length} clusters in order ${ob
                .slice(0, 4)
                .map((c) => nm(t, c))
                .join(" ")}...`,
            "same objects and clusters; only the node order differs, which matters only to an observer joining a graffiti game (cluster indexes in 0x5C) and only if the table order follows it",
            [],
        );
    return check(
        item,
        "desync",
        `${a.length} objects, ${oa.length} clusters`,
        `${b.length} objects, ${ob.length} clusters`,
        "graffiti: a tag a player lands on one machine names an object / cluster the other machine does not have (the tag is not shown, the score is not given there) or colours another one",
        detail,
    );
}

export function absentCheck(o: LevelSide, t: LevelSide): Check | null {
    const item = "AbsentInNetGames nodes (left out of a network game)";
    const a = new Set(
        sideNodes(o)
            .filter((n) => !isNet(n))
            .map((n) => n.name),
    );
    const b = new Set(
        sideNodes(t)
            .filter((n) => !isNet(n))
            .map((n) => n.name),
    );
    if (a.size === 0 && b.size === 0) return null;
    const x = byName(sideNodes(o));
    const y = byName(sideNodes(t));
    const detail: string[] = [];
    let rails = 0;
    for (const h of a) {
        if (!b.has(h) && y.has(h)) {
            detail.push(`${nm(o, h)}: absent in net games on ours only`);
            if (y.get(h)!.cls === K.RailNode || y.get(h)!.cls === K.ClimbingNode) rails++;
        }
    }
    for (const h of b) {
        if (!a.has(h) && x.has(h)) {
            detail.push(`${nm(t, h)}: absent in net games on theirs only`);
            if (x.get(h)!.cls === K.RailNode || x.get(h)!.cls === K.ClimbingNode) rails++;
        }
    }
    if (detail.length === 0) return match(item, `${a.size} nodes, the same`);
    return check(
        item,
        "desync",
        `${a.size} nodes`,
        `${b.size} nodes`,
        `${rails} rail / climb nodes${rails ? "" : " (objects only)"} exist in the network game on one machine and not on the other: a skater grinding or climbing there is in the air on the other screen; absent objects are solid on one machine only`,
        detail,
    );
}

export function nodeSetChecks(o: LevelSide, t: LevelSide): Check[] {
    const x = byName(sideNodes(o));
    const y = byName(sideNodes(t));
    const only = (a: Map<number, NodeRec>, b: Map<number, NodeRec>) => [...a.keys()].filter((h) => !b.has(h));
    const ours = only(x, y);
    const theirs = only(y, x);
    const moved: string[] = [];
    let movedRails = 0;
    for (const [h, n] of x) {
        const m = y.get(h);
        if (m?.pos && n.pos && dist(m.pos, n.pos) > POS_NEAR) {
            moved.push(
                `${nm(o, h)} [${nm(o, n.cls)}]: ${fmtPos(n.pos)} -> ${fmtPos(m.pos)} (${Math.round(dist(m.pos, n.pos))})`,
            );
            if (n.cls === K.RailNode || n.cls === K.ClimbingNode) movedRails++;
        }
    }
    const classMix = (s: LevelSide, names: number[], from: Map<number, NodeRec>) => {
        const c = new Map<string, number>();
        for (const h of names) {
            const k = nm(s, from.get(h)!.cls);
            c.set(k, (c.get(k) ?? 0) + 1);
        }
        return [...c]
            .sort((p, q) => q[1] - p[1])
            .map(([k, v]) => `${v} ${k}`)
            .join(", ");
    };
    const out: Check[] = [];
    const item = "node array (every node by name)";
    const counts = `${sideNodes(o).length} nodes, ${x.size} named`;
    const countsT = `${sideNodes(t).length} nodes, ${y.size} named`;
    const detail: string[] = [];
    if (ours.length)
        detail.push(
            `only in ours (${ours.length}): ${classMix(o, ours, x)}; e.g. ${ours
                .slice(0, 5)
                .map((h) => nm(o, h))
                .join(" ")}`,
        );
    if (theirs.length)
        detail.push(
            `only in theirs (${theirs.length}): ${classMix(t, theirs, y)}; e.g. ${theirs
                .slice(0, 5)
                .map((h) => nm(t, h))
                .join(" ")}`,
        );
    if (moved.length)
        detail.push(
            `moved by more than ${POS_NEAR} (${moved.length}${movedRails ? `, ${movedRails} rails` : ""}): ${moved.slice(0, 5).join("; ")}`,
        );
    if (!ours.length && !theirs.length && !moved.length) {
        out.push(match(item, counts));
        return out;
    }
    // Which differences touch what a player stands on or rides: rails, climbing, level geometry objects, kill / restart
    // (network view: a rail counts only when it is there in a network game - CreatedAtStart or created, not absent;
    // restarts always: the spawn walk takes absent ones too)
    const touching = (names: number[], from: Map<number, NodeRec>, s: LevelSide) =>
        names.filter((h) => {
            const c = from.get(h)!.cls;
            if (c === K.Restart) return true;
            return (c === K.RailNode || c === K.ClimbingNode) && (!s.world || onlineState(s, h) !== "off");
        }).length;
    const movedCounted = o.world
        ? [...x].filter(([h, n]) => {
              const m = y.get(h);
              return (
                  m?.pos &&
                  n.pos &&
                  dist(m.pos, n.pos) > POS_NEAR &&
                  (n.cls === K.RailNode || n.cls === K.ClimbingNode) &&
                  (onlineState(o, h) !== "off" || onlineState(t, h) !== "off")
              );
          }).length
        : movedRails;
    const sync = touching(ours, x, o) + touching(theirs, y, t) + movedCounted;
    out.push(
        check(
            item,
            sync > 0 ? "desync" : "benign",
            counts,
            countsT,
            sync > 0
                ? `${sync} rails / climbs / restarts exist in one game only or sit elsewhere: grinds and climbs seen on one screen have no rail on the other`
                : "the differences are scenery, lights, particles, peds, cars and goal / sound nodes: each machine runs its own (none of them travels in a message), so a player sees other props, never another player's state",
            detail,
        ),
    );
    return out;
}

/** A level's host options: each `*_option_items` global's FLAGs and on / off toggle scripts. */
export function optionItemsOf(s: LevelSide): { key: string; flags: number[]; scripts: number[] }[] {
    const out: { key: string; flags: number[]; scripts: number[] }[] = [];
    for (const [key, value] of s.globals) {
        if (!Array.isArray(value) || value.length === 0) continue;
        if (
            !value.every(
                (v) => v instanceof Struct && v.get("FLAG") !== undefined && v.get("toggle_script") !== undefined,
            )
        )
            continue;
        const flags = value.map((v) => nameValue((v as Struct).get("FLAG")));
        const scripts = value.flatMap((v) => {
            const ts = (v as Struct).get("toggle_script");
            if (!(ts instanceof Struct)) return [];
            return [nameValue(ts.get("on_script")), nameValue(ts.get("off_script"))].map((h) => s.rekeyed?.get(h) ?? h);
        });
        out.push({ key: s.names.get(key) ?? String(key), flags, scripts });
    }
    return out;
}

export function optionChecks(o: LevelSide, t: LevelSide): Check | null {
    const items = optionItemsOf;
    const a = items(o);
    const b = items(t);
    if (a.length === 0 && b.length === 0) return null;
    const item = "server options (pro-set bits: *_option_items FLAG and toggle scripts)";
    const detail: string[] = [];
    const af = a.flatMap((l) => l.flags);
    const bf = b.flatMap((l) => l.flags);
    if (af.length !== bf.length || af.some((f, i) => f !== bf[i]))
        detail.push(
            `flags ours [${af.map((f) => nm(o, f)).join(" ")}] | theirs [${bf.map((f) => nm(t, f)).join(" ")}]`,
        );
    else
        for (const f of af) {
            const x = o.flagValues.get(f);
            const y = t.flagValues.get(f);
            if (x !== y) detail.push(`${nm(o, f)}: flag number ${x ?? "?"} (ours) | ${y ?? "?"} (theirs)`);
        }
    const scripts = new Set([...a.flatMap((l) => l.scripts), ...b.flatMap((l) => l.scripts)].filter((s) => s !== 0));
    const reach = closure(scripts, o.scripts, t.scripts);
    let diffs = 0;
    for (const s of reach) {
        const d = diffScript(o.scripts.get(s), t.scripts.get(s), s);
        if (d.state !== "same") {
            diffs++;
            if (diffs <= 4)
                detail.push(
                    `toggle script ${nm(o.scripts.has(s) ? o : t, s)}: ${d.state}${d.state === "differs" ? ` (-${d.removed} +${d.added}; ${d.first.slice(0, 140)})` : ""}`,
                );
        }
    }
    if (detail.length === 0) return match(item, `${af.length} options, same flags, same toggle scripts`);
    return check(
        item,
        "desync",
        `${af.length} options`,
        `${bf.length} options`,
        "the host switches a level change (rails, ramps, barriers) on with a bit that means another change - or none - on the other machine: the level differs between the players after the host's choice",
        detail,
    );
}

/** The lines of a and b outside their longest common subsequence (as written): what differs between two scripts. */
export function changedLines(a: ScriptRec | undefined, b: ScriptRec | undefined): string[] {
    if (!a || !b) return [...(a?.lines ?? []), ...(b?.lines ?? [])];
    const x = a.keys;
    const y = b.keys;
    if (x.length * y.length > 4_000_000) return [...a.lines, ...b.lines];
    const table: Uint32Array[] = Array.from({ length: x.length + 1 }, () => new Uint32Array(y.length + 1));
    for (let i = x.length - 1; i >= 0; i--)
        for (let j = y.length - 1; j >= 0; j--)
            table[i]![j] = x[i] === y[j] ? table[i + 1]![j + 1]! + 1 : Math.max(table[i + 1]![j]!, table[i]![j + 1]!);
    const out: string[] = [];
    let i = 0;
    let j = 0;
    while (i < x.length && j < y.length) {
        if (x[i] === y[j]) {
            i++;
            j++;
        } else if (table[i + 1]![j]! >= table[i]![j + 1]!) out.push(a.lines[i++]!);
        else out.push(b.lines[j++]!);
    }
    while (i < x.length) out.push(a.lines[i++]!);
    while (j < y.length) out.push(b.lines[j++]!);
    return out;
}

/** What a script difference does in a game, from the commands in its changed lines (the most serious one). */
export type Effect =
    | "world"
    | "skater"
    | "other"
    | "unread"
    | "goals"
    | "gaps / score"
    | "sound / effects"
    | "structure";
export const EFFECT_ORDER: Effect[] = [
    "world",
    "skater",
    "other",
    "unread",
    "goals",
    "gaps / score",
    "sound / effects",
    "structure",
];
const DESYNC_EFFECTS = new Set<Effect>(["world", "skater", "other"]);
const EFFECT_RULES: [Effect, RegExp][] = [
    [
        "world",
        /\b(?:Create|Kill|Shatter\w*|THUGPRO_ForceCreate|THUGPRO_SafeKill|SafeKill|ForceCreate|Obj_MoveTo\w*|Obj_Move\w*|Obj_FollowPath\w*|Obj_Rotate\w*|Obj_Rot[XYZ]|Obj_WaitRotate|Obj_SetPosition|Obj_SetOrientation|SetTerrain\w*|Die|Obj_Visible|Obj_Invisible|Obj_ClearGeoms|Obj_EnableCollision|Obj_DisableCollision|Obj_\w*Collision\w*|Hide|Show|SetFlag|UnSetFlag|SetGlobalFlag|UnSetGlobalFlag|Obj_SpawnScript\w*|SpawnScript\w*|RunScriptOnObject|Obj_KillSpawnedScript|KillSpawnedScript)\b/i,
    ],
    [
        "skater",
        /\b(?:\w*KillSkater\w*|Teleport\w*|ResetSkaters|MakeSkaterGo\w*|SetSpeed|BounceSkater\w*|Skater_\w*|SetSkaterVelocity|OverrideSkaterSpeed|Obj_ApplyImpulse|Vibrate\w*|DoAnim|\w*Exception\w*|SetTrickName|Jump|PauseSkaters|UnPauseSkaters|SetSlomo|StopSkitch|Obj_AllowSkitching|DoCarPlantBoost)\b|N\.Skater\b/i,
    ],
    ["goals", /\b(?:GoalManager_\w+|goal_\w+|AddGoal_\w+|StartGoal\w*|\w*_Goal\w*)\b/i],
    ["gaps / score", /\b(?:StartGap|EndGap|CheckGap|\w*Gap\w*|\w*Score\w*|\w*Points\w*|MoMoney|DuplicateTrigger)\b/i],
    [
        "sound / effects",
        /\b(?:\w*Sound\w*|\w*Stream\w*|\w*Music\w*|\w*Particle\w*|\w*Rumble\w*|\w*Shake\w*|\w*Camera\w*|Obj_PlayAnim|PlayAnim|\w*Anim\w*|printf|\w*Light\w*|\w*TOD\w*|\w*Fog\w*|\w*Texture\w*|\w*Splat\w*|\w*Blur\w*|\w*Message\w*|\w*ScreenElement\w*|\w*Text\w*|SetTags|GetTags|\w*Ped\w*|Obj_Set\w*Color\w*|\w*Emitter\w*|wait|Visible|Invisible|\w*DoFlash|PlayIGCCamScene|igc_\w+|Create3dArrowPointer|Display)\b/i,
    ],
];
// (lines compared without spaces: the tokens are joined by spaces)
const STRUCTURE =
    /^(?:\}|\}else\{|\{|\}\);|\);|\)|return;|\]|\],?|\},?|script\(.*|if\(.*\)\{|\}elseif\(.*\)\{|constloop=repeat\(\);|do\{|\}while\(.*)$/;
const CALL = /yield\*(\w+)\(/g;
/** Commands that only ask (flags, existence, random, the trigger list): no effect of their own. */
const QUERY =
    /^yield\*(?:Get\w*|IsAlive|ObjectExists|GotParam|\w*Exists|Is\w+|In\w+Game|OnServer|ProfileEquals|QueryFlag|IsHost|GameModeEquals|Random\w*|wait|nullscript)\(/i;
const LEAD = /^(?:if\(|\}elseif\(|while\(|const\w+=|!|\()*/;

/**
 * What a script difference does in a game, from the commands in its changed lines (the most serious one). A line that
 * calls another level script is rated by that script's own lines (`resolve`, followed a few calls deep); a line no
 * rule knows is "other".
 */
export function scriptEffect(
    changed: readonly string[],
    resolve?: (name: string) => ScriptRec | undefined,
    seen: Set<string> = new Set(),
): Effect {
    let best: Effect = "structure";
    for (const raw of changed) {
        // (`yield* on(N.X).Command(...)`: a command run on an object - the command rates it)
        const squeezed = raw.replace(/\s+/g, "");
        const l = squeezed.replace(/yield\*on\([^)]*\)\./g, "yield*");
        // a line that calls nothing (a call's argument lines, else, break...) or only asks something does nothing of
        // its own: the line with its statement's command rates it
        if (STRUCTURE.test(l) || !l.includes("yield*") || QUERY.test(l.replace(LEAD, ""))) continue;
        let e: Effect | null = null;
        for (const [effect, re] of EFFECT_RULES)
            if (re.test(squeezed)) {
                e = effect;
                break;
            }
        if (!e && resolve) {
            for (const m of l.matchAll(CALL)) {
                const callee = m[1]!;
                const rec = seen.size < 8 && !seen.has(callee.toLowerCase()) ? resolve(callee) : undefined;
                if (!rec) continue;
                seen.add(callee.toLowerCase());
                const ce = scriptEffect(rec.lines, resolve, seen);
                if (!e || EFFECT_ORDER.indexOf(ce) < EFFECT_ORDER.indexOf(e)) e = ce;
            }
        }
        e ??= "other";
        if (EFFECT_ORDER.indexOf(e) < EFFECT_ORDER.indexOf(best)) best = e;
    }
    return best;
}

/** A script a side lacks because a file of it could not be read (level_parity_load readThugproFile): the script is
 * one the file defines but the reader stopped on, or the file's scripts could not be listed at all. */
const unreadIn = (s: LevelSide, h: number) => s.unreadAll === true || (s.unreadScripts?.has(h) ?? false);

/** scriptEffect of one difference; a script one side lacks while that side has an unread script file is "unread":
 * the script may be in that file, the difference is not known. */
function rateDiff(o: LevelSide, t: LevelSide, d: ScriptDiff): Effect {
    const a = o.scripts.get(d.name);
    const b = t.scripts.get(d.name);
    if ((!a && unreadIn(o, d.name)) || (!b && unreadIn(t, d.name))) return "unread";
    return scriptEffect(changedLines(a, b), resolveIn(o, t));
}

/** A script by name for scriptEffect: ours' if it has one, else THUGPRO's. */
function resolveIn(o: LevelSide, t: LevelSide): (name: string) => ScriptRec | undefined {
    return (name) => o.scripts.get(ck(name)) ?? t.scripts.get(ck(name));
}

export function scriptChecks(o: LevelSide, t: LevelSide): Check[] {
    if (o.scripts.size === 0 || t.scripts.size === 0)
        return [
            check(
                "level scripts",
                "benign",
                `${o.scripts.size} scripts read`,
                `${t.scripts.size} scripts read`,
                "NOT ANALYSED: one side's scripts could not be read by this tool (see the reading notes); the node data above is compared in full",
                [],
            ),
        ];
    const names = new Set([...o.scripts.keys(), ...t.scripts.keys()]);
    const net = new Set<number>();
    for (const s of [...o.levelScripts, ...t.levelScripts]) net.add(s);
    if (o.world && t.world) {
        // network view: what a network game starts (netWorld's roots), followed through the scripts as it runs them;
        // the goals and what nodes made later run are a second set (goalOnly below)
        net.clear();
        for (const w of [o.world, t.world]) for (const r of [...w.roots.start, ...w.roots.triggers]) net.add(r);
    } else {
        const marked = (h: number) => [o, t].some((side) => NET_MARKERS.some((m) => side.scripts.get(h)?.refs.has(m)));
        for (const h of names) if (marked(h)) net.add(h);
    }
    const reach = closure(net, o.scripts, t.scripts);
    const goalReach =
        o.world && t.world
            ? closure(
                  [o.world, t.world].flatMap((w) => [...w.roots.goals, ...w.roots.later]),
                  o.scripts,
                  t.scripts,
              )
            : new Set<number>();
    let same = 0;
    const netDiffs: ScriptDiff[] = [];
    const goalDiffs: ScriptDiff[] = [];
    const otherDiffs: ScriptDiff[] = [];
    // (scripts that differ only in form - level_parity_equiv's rules - are listed apart; the others are rated by their
    // canonical form, so a kill written another way is not a difference of its own)
    const equivalent: ScriptDiff[] = [];
    const oScripts = new Map(o.scripts);
    const tScripts = new Map(t.scripts);
    const findIn = (a: LevelSide, b: LevelSide) => (name: string) =>
        a.scripts.get(ck(name)) ?? a.globalScripts?.get(ck(name)) ?? b.scripts.get(ck(name));
    for (const h of names) {
        const d0 = diffScript(o.scripts.get(h), t.scripts.get(h), h);
        let d = d0;
        const a = o.scripts.get(h);
        const b = t.scripts.get(h);
        if (d0.state === "differs" && a && b && (reach.has(h) || goalReach.has(h))) {
            const ca = killCanonical(a, o, h, findIn(o, t));
            const cb = killCanonical(b, t, h, findIn(t, o));
            d = diffScript(ca, cb, h);
            if (d.state === "same") {
                equivalent.push(d0);
                continue;
            }
            oScripts.set(h, ca);
            tScripts.set(h, cb);
        }
        if (d.state === "same") same++;
        else if (reach.has(h)) netDiffs.push(d);
        else if (goalReach.has(h)) goalDiffs.push(d);
        else otherDiffs.push(d);
    }
    const oc: LevelSide = { ...o, scripts: oScripts };
    const tc: LevelSide = { ...t, scripts: tScripts };
    const out: Check[] = [];
    const scriptName = (side: LevelSide, h: number) => {
        const rec = side.scripts.get(h);
        return (rec && /^script\("([^"]*)"/.exec(rec.raw.trimStart())?.[1]) || nm(side, h);
    };
    const line = (d: ScriptDiff, side: LevelSide) =>
        `${scriptName(side, d.name)}: ${d.state}${d.state === "differs" ? ` (-${d.removed} +${d.added}; ${d.first.slice(0, 140)})` : ""}`;
    if (o.world && netDiffs.length > 0) {
        // network view: each differing script by what its changed lines do (scriptEffect)
        const rated = netDiffs
            .map((d) => ({
                d,
                effect: rateDiff(oc, tc, d),
            }))
            .sort((p, q) => EFFECT_ORDER.indexOf(p.effect) - EFFECT_ORDER.indexOf(q.effect));
        const tally = new Map<Effect, number>();
        for (const r of rated) tally.set(r.effect, (tally.get(r.effect) ?? 0) + 1);
        const tallyText = EFFECT_ORDER.filter((e) => tally.has(e))
            .map((e) => `${tally.get(e)} ${e}`)
            .join(", ");
        const serious = rated.some((r) => DESYNC_EFFECTS.has(r.effect));
        out.push(
            check(
                "level scripts that run in a network game (startup / setup / goals, triggers of nodes it has, option toggles, what they call; branches it cannot take left out)",
                serious ? "desync" : "benign",
                `${reach.size} scripts reached, ${netDiffs.length} differ`,
                tallyText,
                serious
                    ? "a script a network game runs does something else on the two machines: it makes / kills / moves level pieces, kills or moves the skater, or something this tool cannot rate (other) - the event happens differently on each screen"
                    : "the differing scripts only change sounds / effects, gap or score handling (each player's own score) or goals (Goal Attack), or are in a file of the other side this tool cannot read (unread: not known): no known difference in the world or the skaters",
                rated.slice(0, 24).map((r) => `[${r.effect}] ${line(r.d, o.scripts.has(r.d.name) ? o : t)}`),
            ),
        );
    } else if (o.world)
        out.push(
            match(
                "level scripts that run in a network game (startup / setup / goals, triggers of nodes it has, option toggles, what they call; branches it cannot take left out)",
                `${reach.size} scripts, all the same`,
            ),
        );
    const item = o.world
        ? "level scripts that run in a network game (startup / setup / goals, triggers of nodes it has, option toggles, what they call; branches it cannot take left out)"
        : "level scripts that run in a network game (startup / setup / goals, anything that asks InNetGame / OnServer, what they call)";
    if (o.world) {
        const item2 =
            "level scripts a network game runs only in Goal Attack's goals or from nodes a script makes later (the goals script and what it names, those nodes' triggers)";
        if (goalDiffs.length === 0) out.push(match(item2, `${goalReach.size} scripts, all the same`));
        else {
            const rated = goalDiffs
                .map((d) => ({
                    d,
                    effect: rateDiff(oc, tc, d),
                }))
                .sort((p, q) => EFFECT_ORDER.indexOf(p.effect) - EFFECT_ORDER.indexOf(q.effect));
            const tally = new Map<Effect, number>();
            for (const r of rated) tally.set(r.effect, (tally.get(r.effect) ?? 0) + 1);
            out.push(
                check(
                    item2,
                    "benign",
                    `${goalReach.size} scripts reached, ${goalDiffs.length} differ`,
                    EFFECT_ORDER.filter((e) => tally.has(e))
                        .map((e) => `${tally.get(e)} ${e}`)
                        .join(", "),
                    "they run only while a goal is played (Goal Attack; the goal list itself is the goals check) or once a script has made their node: what differs is that goal's / event's own course",
                    rated.slice(0, 16).map((r) => `[${r.effect}] ${line(r.d, o.scripts.has(r.d.name) ? o : t)}`),
                ),
            );
        }
    } else if (netDiffs.length === 0) out.push(match(item, `${reach.size} scripts, all the same`));
    else
        out.push(
            check(
                item,
                "desync",
                `${reach.size} scripts reached`,
                `${netDiffs.length} of them differ`,
                "the level's own set-up runs different code on the two machines: objects, ambient events, kill / reset rules or game-mode set-up that exist on one machine and not the other",
                netDiffs.slice(0, 16).map((d) => line(d, o.scripts.has(d.name) ? o : t)),
            ),
        );
    if (o.world && equivalent.length > 0)
        out.push(
            check(
                "level scripts that differ only in form (kills written another way: the same restart, the same kind of kill; THUGPRO's SafeKill / SafeCreate / ForceCreate for Kill / Create)",
                "benign",
                `${equivalent.length} scripts`,
                "the same in what they do",
                "each kills the skater the same way and puts it back at the same restart on both machines (KillSkater's own choice read from each side's trigger node links), and leaves the same nodes killed / created; only the messages, sounds or the bail animation differ - each machine's own",
                equivalent.slice(0, 12).map((d) => line(d, o.scripts.has(d.name) ? o : t)),
            ),
        );
    const itemAll = o.world
        ? "all other level scripts (nothing a network game starts reaches them, or only branches it cannot take differ)"
        : "all other level scripts (ambience, peds, cars, goals, sound)";
    if (otherDiffs.length === 0) out.push(match(itemAll, `${names.size - reach.size} scripts, all the same`));
    else
        out.push(
            check(
                itemAll,
                "benign",
                `${names.size} scripts`,
                `${otherDiffs.length} differ, ${same} same`,
                "scripts no network message names and nothing in a network game starts: their effects are local scenery, sound and single-player goals",
                otherDiffs.slice(0, 8).map((d) => line(d, o.scripts.has(d.name) ? o : t)),
            ),
        );
    return out;
}

// The faces one object has and the other hasn't (by flags, terrain and corners, in any order or winding). True when
// there are some and every one is a non-collidable trigger face (0x10 | 0x40): a trigger surface the skater passes
// through, never one to hit.
export function onlyTriggerFacesDiffer(
    x: { vertices: readonly (readonly number[])[]; faceList: readonly (readonly number[])[] },
    y: { vertices: readonly (readonly number[])[]; faceList: readonly (readonly number[])[] },
): boolean {
    const keys = (c: typeof x) => {
        const out = new Map<string, number>();
        for (const f of c.faceList) {
            const corners = [f[2]!, f[3]!, f[4]!].map((i) => (c.vertices[i] ?? []).map((v) => v.toFixed(2)).join(","));
            const k = `${f[0]}|${f[1]}|${corners.sort().join(";")}`;
            out.set(k, (out.get(k) ?? 0) + 1);
        }
        return out;
    };
    const a = keys(x);
    const b = keys(y);
    let differ = 0;
    for (const k of new Set([...a.keys(), ...b.keys()])) {
        if ((a.get(k) ?? 0) === (b.get(k) ?? 0)) continue;
        differ++;
        const flags = Number(k.slice(0, k.indexOf("|")));
        if ((flags & 0x50) !== 0x50) return false;
    }
    return differ > 0;
}

// Faces by their corners in cyclic order (from the smallest corner on, so the winding counts), with flags and terrain.
function windedKeys(c: {
    vertices: readonly (readonly number[])[];
    faceList: readonly (readonly number[])[];
}): Map<string, number> {
    const out = new Map<string, number>();
    for (const f of c.faceList) {
        const corners = [f[2]!, f[3]!, f[4]!].map((i) => (c.vertices[i] ?? []).map((v) => v.toFixed(2)).join(","));
        const at = corners.indexOf([...corners].sort()[0]!);
        const k = `${f[0]}|${f[1]}|${[...corners.slice(at), ...corners.slice(0, at)].join(";")}`;
        out.set(k, (out.get(k) ?? 0) + 1);
    }
    return out;
}

// The one-sided surfaces THUGPRO's conversion made of two-sided ones (round RAILFACES, the user 2026-12-12: empirically
// wrong against the source games, never followed - in no mode): true when the faces ours has and theirs lacks are all
// solid (not trigger, not non-collidable) and each has its reverse winding, with the same flags, in theirs - THUGPRO took
// one side away and kept the other - and theirs has no face ours lacks. This is the rule thug2-thugpro-compat's
// hand_edits.ts backFacesKept applies when it declines such a removal; the differences left are what no rule decided.
export function onlyBackFacesDiffer(
    x: { vertices: readonly (readonly number[])[]; faceList: readonly (readonly number[])[] },
    y: { vertices: readonly (readonly number[])[]; faceList: readonly (readonly number[])[] },
): boolean {
    const a = windedKeys(x);
    const b = windedKeys(y);
    let differ = 0;
    for (const [k, n] of a) {
        const missing = n - (b.get(k) ?? 0);
        if (missing <= 0) continue;
        const [flags, terrain, ring] = k.split("|") as [string, string, string];
        if ((Number(flags) & 0x50) !== 0) return false;
        const corners = ring.split(";").reverse();
        const at = corners.indexOf([...corners].sort()[0]!);
        const reverse = `${flags}|${terrain}|${[...corners.slice(at), ...corners.slice(0, at)].join(";")}`;
        if (!b.has(reverse)) return false;
        differ += missing;
    }
    for (const [k, n] of b) if (n > (a.get(k) ?? 0)) return false;
    return differ > 0;
}

export function collisionCheck(o: LevelSide, t: LevelSide): Check {
    const item = "collision (the world each machine simulates its skater on)";
    if (!o.col || !t.col)
        return check(
            item,
            "cant-play",
            o.col ? "present" : "missing",
            t.col ? "present" : "missing",
            "no collision on one side: nobody can skate there",
            [],
        );
    if (o.col.digest === t.col.digest) return match(item, `identical (${o.col.bytes} bytes)`);
    if (o.col.unparsed || t.col.unparsed)
        return check(
            item,
            "desync",
            `${o.col.bytes} bytes`,
            `${t.col.bytes} bytes`,
            "the two collision files differ and this tool's reader could not open one of them, so HOW they differ is NOT ANALYSED: treat as a possible desync (surfaces present on one machine only)",
            [`unreadable: ${o.col.unparsed ?? t.col.unparsed}`],
        );
    // network view: only the objects that are there when a network game starts (colOnline)
    const online = (s: LevelSide) => {
        const all = s.col!.objects;
        if (!s.world)
            return {
                kept: all,
                off: [] as number[],
                later: [] as number[],
                ghost: [] as number[],
                local: [] as number[],
                tod: [] as number[],
            };
        const named = byName(sideNodes(s));
        const kept: typeof all = new Map();
        const off: number[] = [];
        const later: number[] = [];
        const ghost: number[] = []; // every face non-collidable (0x10: probe_ray / coll_sphere skip them)
        const local: number[] = []; // no node names it and it lies around the world's origin: a model's own collision
        const tod: number[] = []; // a time-of-day piece (existenceCheck's TOD rule): follows the host's time of day
        for (const [h, v] of all) {
            if (v.faces === 0) continue; // (an object without faces: nothing to hit)
            if (v.faceList.every((f) => (f[0]! & 0x10) !== 0)) {
                ghost.push(h);
                continue;
            }
            const node = named.get(h);
            if (node && (node.struct.get(TOD_FLAG) !== undefined || TOD_NAME.test(nm(s, h)))) {
                tod.push(h);
                continue;
            }
            const box = v.bbox;
            if (
                !named.has(h) &&
                box[0]! <= 0 &&
                box[4]! >= 0 &&
                box[1]! <= 0 &&
                box[5]! >= 0 &&
                box[2]! <= 0 &&
                box[6]! >= 0
            ) {
                local.push(h);
                continue;
            }
            const state = colOnline(s, h);
            if (state === "live") kept.set(h, v);
            else if (v.faces > 0) (state === "later" ? later : off).push(h);
        }
        return { kept, off, later, ghost, local, tod };
    };
    const ao = online(o);
    const bo = online(t);
    const a = ao.kept;
    const b = bo.kept;
    let only = 0;
    let onlyT = 0;
    let changed = 0;
    let triggerChanged = 0;
    let flagFaces = 0;
    let terrainFaces = 0;
    let shapeChanged = 0;
    // objects that differ only in non-collidable trigger faces, on nodes that aren't NetEnabled on either side: THUGPRO's
    // one-sided trigger walls, which the user rated empirically wrong and not physical (2026-12-08: the original's form
    // is kept, online too - nothing of a local trigger reaches the other machine)
    const triggerOnly: number[] = [];
    const backOnly: number[] = []; // objects that differ only in sides THUGPRO took off two-sided faces (onlyBackFacesDiffer)
    const netEnabled = (s: LevelSide, h: number) => byName(sideNodes(s)).get(h)?.flags.has(K.NetEnabled) === true;
    let maxDelta = 0;
    const bits = new Map<number, number>(); // face flag bit -> faces that differ in it
    const detail: string[] = [];
    for (const [h, x] of a) {
        const y = b.get(h);
        if (!y) {
            only++;
            if (detail.length < 5) detail.push(`object ${nm(o, h)}: ours only (${x.faces} faces)`);
            continue;
        }
        if (x.digest === y.digest) continue;
        if (!netEnabled(o, h) && !netEnabled(t, h) && onlyTriggerFacesDiffer(x, y)) {
            triggerOnly.push(h);
            continue;
        }
        if (onlyBackFacesDiffer(x, y)) {
            backOnly.push(h);
            continue;
        }
        changed++;
        if (x.triggerFaces !== y.triggerFaces) triggerChanged++;
        if (x.vertices.length !== y.vertices.length || x.faceList.length !== y.faceList.length) {
            shapeChanged++;
            if (detail.length < 5)
                detail.push(`object ${nm(o, h)}: faces ${x.faces} | ${y.faces}, vertices ${x.verts} | ${y.verts}`);
            continue;
        }
        let delta = 0;
        for (let i = 0; i < x.vertices.length; i++)
            for (let k = 0; k < 3; k++) delta = Math.max(delta, Math.abs(x.vertices[i]![k]! - y.vertices[i]![k]!));
        let fl = 0;
        let tr = 0;
        for (let i = 0; i < x.faceList.length; i++) {
            if (x.faceList[i]![0] !== y.faceList[i]![0]) {
                fl++;
                const xor = x.faceList[i]![0]! ^ y.faceList[i]![0]!;
                for (let b = 0; b < 16; b++) if (xor & (1 << b)) bits.set(1 << b, (bits.get(1 << b) ?? 0) + 1);
            }
            if (x.faceList[i]![1] !== y.faceList[i]![1]) tr++;
        }
        maxDelta = Math.max(maxDelta, delta);
        flagFaces += fl;
        terrainFaces += tr;
        if ((delta > 0.5 || fl > 0) && detail.length < 5)
            detail.push(
                `object ${nm(o, h)}: vertices moved up to ${delta.toFixed(2)}, ${fl} faces with other flags, ${tr} with other terrain`,
            );
    }
    for (const h of b.keys()) if (!a.has(h)) onlyT++;
    if (onlyT) detail.push(`${onlyT} objects only in theirs`);
    if (o.world) {
        const names = (s: LevelSide, l: number[]) =>
            l
                .slice(0, 4)
                .map((h) => nm(s, h))
                .join(" ");
        detail.push(
            `not counted, every face non-collidable (0x10: a trigger or camera surface, nothing to hit): ours ${ao.ghost.length}, theirs ${bo.ghost.length}; time-of-day pieces (NightOn / NightOff / CreatedFromTOD: they follow the host's time of day, not compared): ours ${ao.tod.length}, theirs ${bo.tod.length}; no node names it and it lies around the world's origin (a model's own collision, placed with its object - NOT VERIFIED where): ours ${ao.local.length}, theirs ${bo.local.length}${ao.local.length !== bo.local.length ? ` (${[...ao.local.filter((h) => !bo.local.includes(h)).map((h) => `ours ${nm(o, h)}`), ...bo.local.filter((h) => !ao.local.includes(h)).map((h) => `theirs ${nm(t, h)}`)].slice(0, 6).join(", ")})` : ""}`,
        );
        detail.push(
            `not in a network game at the start (AbsentInNetGames, or not created): ours ${ao.off.length + ao.later.length} objects, theirs ${bo.off.length + bo.later.length}; of them a script a network game runs may create later: ours ${ao.later.length}${ao.later.length ? ` (${names(o, ao.later)})` : ""}, theirs ${bo.later.length}${bo.later.length ? ` (${names(t, bo.later)})` : ""}`,
        );
    }
    detail.push(
        `changed objects: ${changed} (${shapeChanged} other face / vertex counts); largest vertex move ${maxDelta.toFixed(3)}; faces with other flags ${flagFaces}; with other terrain ${terrainFaces}`,
    );
    if (triggerOnly.length)
        detail.push(
            `empirically wrong, original kept: ${triggerOnly.length} objects differ only in non-collidable trigger faces, none NetEnabled (${triggerOnly
                .slice(0, 6)
                .map((h) => nm(o, h))
                .join(
                    ", ",
                )}${triggerOnly.length > 6 ? " ..." : ""}): what their triggers run stays on the machine that triggers them`,
        );
    if (backOnly.length)
        detail.push(
            `empirically wrong, original kept (round RAILFACES): ${backOnly.length} objects differ only in the back faces of two-sided surfaces THUGPRO took off (${backOnly
                .slice(0, 6)
                .map((h) => nm(o, h))
                .join(
                    ", ",
                )}${backOnly.length > 6 ? " ..." : ""}): the source game stops a skater from both sides, so ours does too`,
        );
    const FLAG_NAMES: Record<number, string> = {
        1: "skatable",
        2: "not skatable",
        4: "wall-ridable",
        8: "vert",
        16: "non-collidable",
        32: "decal",
        64: "trigger",
        128: "camera passes",
        256: "no skater shadow",
        512: "skater shadow",
        1024: "no shadow (wall)",
        2048: "no landing probe",
        4096: "no park edit",
        8192: "no tagging",
    };
    // (0x4000 / 0x8000: no code reads them - src/formats/collision_format.h FaceFlag)
    const COSMETIC = new Set([32, 128, 256, 512, 1024, 0x4000, 0x8000]);
    const bitText = [...bits]
        .sort((p, q) => q[1] - p[1])
        .map(([b, n]) => `${FLAG_NAMES[b] ?? `0x${b.toString(16)}`} ${n}`)
        .join(", ");
    if (bitText) detail.push(`face flag bits that differ (faces): ${bitText}`);
    const physical = [...bits.keys()].some((b) => !COSMETIC.has(b));
    let shared = 0;
    let movedShared = 0;
    for (const [h, x] of a) {
        const y = b.get(h);
        if (!y || x.faces === 0) continue;
        shared++;
        // (the same faces and vertices: not moved - the files' boxes may be padded differently)
        if (x.digest !== y.digest && x.bbox.some((v, i) => Math.abs(v - y.bbox[i]!) > 1)) movedShared++;
    }
    detail.push(`shared objects with faces: ${shared}, of them moved or resized by more than 1 unit: ${movedShared}`);
    detail.push(
        `world box: ours ${fmtPos(o.col.min)}..${fmtPos(o.col.max)} | theirs ${fmtPos(t.col.min)}..${fmtPos(t.col.max)}`,
    );
    const text = (s: LevelSide) =>
        s.world
            ? `${(s === o ? a : b).size} objects in a network game (${s.col!.objects.size} in the file)`
            : `${s.col!.objects.size} objects, ${s.col!.bytes} bytes`;
    if (o.world && only + onlyT + changed === 0 && backOnly.length)
        return check(
            item,
            "benign",
            text(o),
            text(t),
            `empirically wrong, original kept: ${backOnly.length} objects differ only in the back faces of two-sided surfaces THUGPRO took off (a known difference by rule, not an entry)${triggerOnly.length ? `; ${triggerOnly.length} more only in non-collidable trigger faces` : ""}: the source game's skater is stopped from both sides, and the original two-sided form is kept on purpose, in every mode`,
            detail,
        );
    if (o.world && only + onlyT + changed === 0 && triggerOnly.length)
        return check(
            item,
            "benign",
            text(o),
            text(t),
            `empirically wrong, original kept: ${triggerOnly.length} objects differ only in non-collidable trigger faces (no NetEnabled node): a skater passes through them on both machines, and what a local trigger runs reaches no other player`,
            detail,
        );
    if (o.world && only + onlyT + changed === 0)
        return {
            ...match(
                item,
                `${a.size} objects in a network game, the same (the files differ only in objects a network game does not have)`,
            ),
            detail,
        };
    if (shared > 0 && movedShared * 5 > shared)
        return check(
            item,
            "cant-play",
            text(o),
            text(t),
            `the two collisions are a different place (${movedShared} of ${shared} shared objects are elsewhere): players stand where the other sees only air`,
            detail,
        );
    if (only + onlyT + shapeChanged === 0 && !physical && maxDelta <= 0.5)
        return check(
            item,
            "benign",
            text(o),
            text(t),
            `the files differ only in terrain types (${terrainFaces} faces: footstep and landing sounds), in camera / shadow face flags (${flagFaces} faces) or in vertex rounding (at most ${maxDelta.toFixed(3)} units)${triggerOnly.length ? `, and ${triggerOnly.length} objects only in non-collidable trigger faces (empirically wrong, original kept)` : ""}: every surface is where it is on the other side`,
            detail,
        );
    return check(
        item,
        "desync",
        text(o),
        text(t),
        `${only + onlyT + changed} collision objects differ (${only} ours only, ${onlyT} theirs only, ${changed} changed${triggerChanged ? `, ${triggerChanged} with other trigger faces` : ""}): a surface one player rides or hits is not there for the other (grinds and lips seen in the air, bumps against nothing)`,
        detail,
    );
}

/** A spawn on solid ground: each restart / crown / flag place, on each side's own collision. */
export function groundChecks(o: LevelSide, t: LevelSide): Check | null {
    const item = "spawn places on solid ground (multiplayer / team / ctf restarts, on each side's own collision)";
    if (!o.col || !t.col || o.col.unparsed || t.col.unparsed) return null;
    const bad = new Map<string, string>(); // "side name" -> why
    const badNames = [new Set<number>(), new Set<number>()];
    let total = 0;
    [o, t].forEach((s, si) => {
        for (const n of sideNodes(s)) {
            const spawn =
                n.cls === K.Restart &&
                (n.restartTypes.includes(K.multiplayer) ||
                    n.restartTypes.includes(K.team) ||
                    n.restartTypes.includes(K.ctf));
            if (!spawn || !n.pos) continue;
            total++;
            const g = s.col!.ground(
                n.pos[0],
                n.pos[1],
                n.pos[2],
                s.world ? (h) => colOnline(s, h) === "live" : undefined,
            );
            if (g === null || n.pos[1] - g > 200) {
                badNames[si]!.add(n.name);
                bad.set(
                    `${s.label} ${n.name}`,
                    `${s.label}: ${nm(s, n.name)} ${fmtPos(n.pos)} - ${g === null ? "no ground under it" : `ground ${Math.round(g)}, ${Math.round(n.pos[1] - g)} above`}`,
                );
            }
        }
    });
    if (total === 0) return null;
    const onlyOne =
        [...badNames[0]!].filter((h) => !badNames[1]!.has(h)).length +
        [...badNames[1]!].filter((h) => !badNames[0]!.has(h)).length;
    if (bad.size === 0) return match(item, `${total} places, all over ground`);
    if (onlyOne === 0)
        return check(
            item,
            "benign",
            `${badNames[0]!.size} restarts without ground`,
            `${badNames[1]!.size} the same ones`,
            "the same restarts are over nothing on both sides (not used as spawns, or the original's own), so players meet the same fall everywhere",
            [...bad.values()].slice(0, 6),
        );
    return check(
        item,
        "desync",
        `${badNames[0]!.size} restarts without ground`,
        `${badNames[1]!.size} restarts without ground`,
        "a player is placed over nothing (or high above the ground) on one machine only: they fall away or start in the air there while the others see them at the right place",
        [...bad.values()],
    );
}

export function sceneCheck(o: LevelSide, t: LevelSide): Check {
    const item = "scene geometry (.scn, what is drawn)";
    if (!o.scn || !t.scn)
        return check(item, "benign", o.scn ? "present" : "missing", t.scn ? "present" : "missing", "drawing only", []);
    if (o.scn.digest === t.scn.digest) return match(item, `identical (${o.scn.bytes} bytes)`);
    return check(
        item,
        "benign",
        `${o.scn.bytes} bytes`,
        `${t.scn.bytes} bytes`,
        "what is drawn differs (the scene file is not read by any network message; each machine's collision and nodes decide where things are)",
        [],
    );
}

// --- the network game -------------------------------------------------------------------------------------------------

const C = {
    LevelGeometry: ck("LevelGeometry"),
    LevelObject: ck("LevelObject"),
    CreatedAtStart: ck("CreatedAtStart"),
    Pedestrian: ck("Pedestrian"),
    Vehicle: ck("Vehicle"),
    GameObject: ck("GameObject"),
    ParticleObject: ck("ParticleObject"),
    EmitterObject: ck("EmitterObject"),
};

/** Node classes whose thing exists only once made (CreatedAtStart or a Create): ParseNodeArray / create_from_node. */
const MADE = new Set([
    C.LevelGeometry,
    C.LevelObject,
    K.RailNode,
    K.ClimbingNode,
    ck("ProximNode"),
    C.EmitterObject,
    C.ParticleObject,
    C.Pedestrian,
    C.Vehicle,
    C.GameObject,
]);

/** What a network game has of one side's level (level_parity_net.ts has the engine rules). */
export interface NetWorld {
    absent: Set<number>; // AbsentInNetGames nodes
    live: Set<number>; // nodes whose object / sector / rail is there when a network game starts
    later: Set<number>; // nodes a script a network game runs may create afterwards (triggers, option on, goals)
    /** the scripts a network game starts: at the level's start (setup / startup, option toggles, THUGPRO's RunScript),
     * the TriggerScripts of the nodes it has, those of nodes made later, the goals script (Goal Attack) */
    roots: { start: number[]; triggers: number[]; later: number[]; goals: number[] };
    startToggles: number[]; // option toggles run `off` at the start
    unresolved: number; // Create / Kill of a name passed in: not followed
    triggerOverride: Map<number, number>; // THUGPRO's LevelChanges: a node's TriggerScript replaced (0: removed)
    changeNotes: string[]; // THUGPRO's LevelChanges entries, by what they do
}

const OFF_STATE: Assume = new Map([
    ["gotparam:on", false],
    ["gotparam:off", true],
]);
const ON_STATE: Assume = new Map([
    ["gotparam:on", true],
    ["gotparam:off", false],
]);

function scriptNameOf(rec: ScriptRec): string {
    return /^script\("([^"]*)"/.exec(rec.raw.trimStart())?.[1] ?? "";
}

/** A side's scripts as a network game runs them: branches it cannot take left out (pruneForNet). */
const pruned = new WeakMap<ScriptRec, Map<Assume | undefined, ScriptRec>>();
export function netScripts(s: LevelSide, assume?: Assume): Map<number, ScriptRec> {
    const out = new Map<number, ScriptRec>();
    for (const [k, v] of s.scripts) {
        let byAssume = pruned.get(v);
        if (!byAssume) {
            byAssume = new Map();
            pruned.set(v, byAssume);
        }
        let rec = byAssume.get(assume);
        if (!rec) {
            const text = pruneForNet(v.raw, assume);
            rec = text === v.raw ? v : scriptRec(text, v.file);
            byAssume.set(assume, rec);
        }
        out.set(k, rec);
    }
    return out;
}

/** The scripts reached from `roots` in one side's scripts, not entering `stop`. */
function reachOne(
    roots: Iterable<number>,
    scripts: ReadonlyMap<number, ScriptRec>,
    stop: ReadonlySet<number>,
): Set<number> {
    const seen = new Set<number>();
    const todo = [...roots];
    while (todo.length) {
        const h = todo.pop()!;
        if (seen.has(h) || !scripts.has(h)) continue;
        seen.add(h);
        for (const r of scripts.get(h)!.refs) if (scripts.has(r) && !stop.has(r) && !seen.has(r)) todo.push(r);
    }
    return seen;
}

/** Kills then creates of one group of scripts (a node a script both kills and creates ends created). */
function applyOps(
    s: LevelSide,
    live: Set<number>,
    ops: NodeOps,
    absent: ReadonlySet<number>,
    into?: Set<number>,
): void {
    const nodes = sideNodes(s);
    const text = new Map<number, string>();
    for (const n of nodes) if (n.name) text.set(n.name, (s.names.get(n.name) ?? "").toLowerCase());
    const has = new Set(text.keys());
    const prefixed = (p: string) => [...text].filter(([, t]) => t !== "" && t.startsWith(p)).map(([h]) => h);
    const created = new Set<number>();
    for (const h of ops.create) if (has.has(h)) created.add(h);
    for (const p of ops.createPrefix) for (const h of prefixed(p)) created.add(h);
    if (!into) {
        for (const h of ops.kill) if (!created.has(h)) live.delete(h);
        for (const p of ops.killPrefix) for (const h of prefixed(p)) if (!created.has(h)) live.delete(h);
    }
    for (const h of created) if (!absent.has(h)) (into ?? live).add(h);
}

/** What exists and runs in a network game, on one side (ours with its own wrapper scripts: before withoutOwnScripts). */
export function netWorld(s: LevelSide, thugpro: boolean): NetWorld {
    const nodes = sideNodes(s);
    const absent = new Set(nodes.filter((n) => n.flags.has(K.AbsentInNetGames)).map((n) => n.name));
    const live = new Set(
        nodes.filter((n) => n.flags.has(C.CreatedAtStart) && !n.flags.has(K.AbsentInNetGames)).map((n) => n.name),
    );
    if (thugpro) {
        // THUGPRO's load_level runs thugpro_handleAdditionalNodeData on every node after ParseNodeArray (Levels.q,
        // thugpro_dynamic.q): a THAW node with CreatedFromVariable = <a global that is true> and no CreatedFromTOD is
        // created (THUGPRO_ForceCreate; taken here as a create: an absent node stays out)
        const cfv = ck("CreatedFromVariable");
        const tod = ck("CreatedFromTOD");
        for (const n of nodes) {
            const v = n.struct.get(cfv);
            if (!(v instanceof Name) || absent.has(n.name) || n.struct.get(tod) !== undefined) continue;
            const value = s.globals.get(v.value) ?? s.flagValues.get(v.value);
            if (typeof value === "number" && value !== 0) live.add(n.name);
        }
    }
    const scripts = netScripts(s);
    const toggles = new Set<number>();
    const levelChange = new Set<number>();
    for (const [k, v] of s.scripts) {
        if (prefixed(s, scriptNameOf(v), /_level_change_0[1-8]$/i)) {
            toggles.add(k);
            levelChange.add(k);
        }
    }
    for (const it of optionItemsOf(s)) for (const h of it.scripts) if (h) toggles.add(h);
    let unresolved = 0;
    const opsOf = (names: Iterable<number>, from: ReadonlyMap<number, ScriptRec>): NodeOps => {
        const ops = emptyOps();
        for (const h of names) {
            const rec = from.get(h);
            if (rec) nodeOps(rec.raw, ops);
        }
        unresolved += ops.unresolved;
        return ops;
    };
    // 1. the level's own start: setup / startup / goals scripts and what they call (option toggles apart)
    // (one script after the other as load_level calls them - startup, ParseNodeArray, goals, setup: Levels.qb -,
    // each one's Create / Kill applied together)
    const start = reachOne(s.levelScripts, scripts, toggles);
    for (const h of s.levelScripts) applyOps(s, live, opsOf(reachOne([h], scripts, toggles), scripts), absent);
    // 2. the options' default (off) state at the start, both sides: every <prefix>_LEVEL_CHANGE_0n run `off` - THUGPRO's
    // HandleLevelOptionObjects, ours game/online/thugpro_peer.cpp apply_level_flags (every network game's level start);
    // ours also the toggles its own start calls (as before the engine ran them)
    const startToggles = thugpro
        ? [...levelChange]
        : [
              ...new Set([
                  ...levelChange,
                  ...[...toggles].filter((h) => [...start].some((x) => scripts.get(x)!.refs.has(h))),
              ]),
          ];
    if (startToggles.length) {
        const off = netScripts(
            { ...s, scripts: new Map(startToggles.flatMap((h) => (s.scripts.has(h) ? [[h, s.scripts.get(h)!]] : []))) },
            OFF_STATE,
        );
        const called = reachOne(
            [...off.values()].flatMap((r) => [...r.refs]),
            scripts,
            toggles,
        );
        const ops = opsOf(off.keys(), off);
        const more = opsOf(called, scripts);
        ops.create = new Set([...ops.create, ...more.create]);
        ops.kill = new Set([...ops.kill, ...more.kill]);
        ops.createPrefix.push(...more.createPrefix);
        ops.killPrefix.push(...more.killPrefix);
        applyOps(s, live, ops, absent);
    }
    // 3. the pro sets off (THPS4's levels and New York, both sides)
    if (PRO_SET_LEVELS.has(s.key)) {
        const p = proSetsOff();
        applyOps(s, live, { ...emptyOps(), killPrefix: p.kill, createPrefix: p.create }, absent);
    }
    // 4. <level>_LevelChanges at a network game's start: THUGPRO's GameFlow (thugpro_init_dynamic_level_changes,
    // thugpro_levelchanges_handle_objects - thugpro_dynamic.q); ours game/online/thugpro_peer.cpp run_level_changes,
    // where the level loads such an array (THUGPRO's level files of THUG1's levels, TPN-THUG1-4) - the converters apply
    // the other levels' as data
    const triggerOverride = new Map<number, number>();
    const changeNotes: string[] = [];
    const runScripts: number[] = [];
    levelChanges(s, live, absent, triggerOverride, changeNotes, runScripts);
    if (runScripts.length) {
        const ran = reachOne(runScripts, scripts, toggles);
        applyOps(s, live, opsOf(ran, scripts), absent);
    }
    // what may appear later: the triggers of the nodes a network game has, the options switched on, the goals
    const triggerOf = (n: NodeRec) => triggerOverride.get(n.name) ?? n.trigger;
    // (a node of a class that is made - sector, rail, object - runs its trigger only while it is there; restarts,
    // waypoints and other plain nodes whenever they are not absent)
    const there = nodes.filter((n) => !absent.has(n.name) && (!MADE.has(n.cls) || live.has(n.name)));
    const triggers = there.map(triggerOf).filter((h) => h !== 0);
    const later = new Set<number>();
    const goals = s.goalsScript ? [s.goalsScript] : [];
    applyOps(s, live, opsOf(reachOne([...triggers, ...goals], scripts, toggles), scripts), absent, later);
    const on = netScripts(
        { ...s, scripts: new Map([...toggles].flatMap((h) => (s.scripts.has(h) ? [[h, s.scripts.get(h)!]] : []))) },
        ON_STATE,
    );
    applyOps(s, live, opsOf(on.keys(), on), absent, later);
    applyOps(
        s,
        live,
        opsOf(
            reachOne(
                [...on.values()].flatMap((r) => [...r.refs]),
                scripts,
                toggles,
            ),
            scripts,
        ),
        absent,
        later,
    );
    for (const h of live) later.delete(h);
    const laterTriggers = nodes
        .filter((n) => later.has(n.name))
        .map(triggerOf)
        .filter((h) => h !== 0);
    applyOps(s, live, opsOf(reachOne(laterTriggers, scripts, toggles), scripts), absent, later);
    for (const h of live) later.delete(h);
    const roots = {
        start: [...s.levelScripts.filter((h) => h !== s.goalsScript), ...toggles, ...runScripts],
        triggers,
        later: laterTriggers,
        goals,
    };
    return { absent, live, later, roots, startToggles, unresolved, triggerOverride, changeNotes };
}

/** THUGPRO's <level>_LevelChanges entries as a network game's start applies them (all flags off). */
// Whether `name` is `<the level's prefix><suffix>` (any prefix when the side has none).
function prefixed(s: LevelSide, name: string, suffix: RegExp): boolean {
    const m = suffix.exec(name);
    if (!m) return false;
    return s.levelPrefix === undefined || name.slice(0, m.index).toLowerCase() === s.levelPrefix;
}

function levelChanges(
    s: LevelSide,
    live: Set<number>,
    absent: ReadonlySet<number>,
    triggerOverride: Map<number, number>,
    notes: string[],
    runScripts: number[],
): void {
    const has = new Set(sideNodes(s).map((n) => n.name));
    const text = sideNodes(s).map((n) => [n.name, (s.names.get(n.name) ?? "").toLowerCase()] as const);
    const counts = new Map<string, number>();
    const note = (k: string) => counts.set(k, (counts.get(k) ?? 0) + 1);
    for (const [key, value] of s.globals) {
        // (by its name, or - a file that doesn't spell it - by the checksum the engine looks it up by)
        const changes =
            prefixed(s, s.names.get(key) ?? "", /_levelchanges$/i) ||
            (s.levelPrefix !== undefined && key === ck(`${s.levelPrefix}_LevelChanges`));
        if (!changes || !Array.isArray(value)) continue;
        for (const e of value) {
            if (!(e instanceof Struct)) continue;
            const flag = (f: string) => e.hasFlag(f) || e.get(f) !== undefined;
            if (flag("FLAG")) {
                note("skipped: needs a host option (off)");
                continue;
            }
            if (flag("freeskate_only")) {
                note("skipped: free skate only");
                continue;
            }
            if (flag("date")) {
                note("skipped: dated (not modelled)");
                continue;
            }
            const one = nameValue(e.get("node"));
            const list = e.get("nodes");
            const many = Array.isArray(list) ? list.map((v) => nameValue(v as QbValue)).filter((h) => h !== 0) : [];
            const targets = one ? [one] : many;
            if (
                flag("ProximObject") ||
                flag("ProximNodeObject") ||
                flag("SoundEmitter") ||
                flag("static") ||
                flag("ammo_pickup")
            ) {
                note("THUGPRO-made objects (proxim / sound / static model / pick-up: not nodes)");
                continue;
            }
            if (flag("RunScript")) {
                const sc = nameValue(e.get("script"));
                if (sc) runScripts.push(sc);
                note("RunScript");
                continue;
            }
            if (flag("remove_script") || flag("replace_script")) {
                const to = flag("replace_script")
                    ? nameValue(e.get("triggerscript")) || nameValue(e.get("TriggerScript"))
                    : 0;
                for (const h of targets) {
                    if (!has.has(h)) continue;
                    triggerOverride.set(h, to);
                    if (!absent.has(h)) live.add(h); // (killed and created again)
                }
                note(flag("replace_script") ? "TriggerScript replaced" : "TriggerScript removed");
                continue;
            }
            if (flag("create_prefix_netonly")) {
                const prefixes = Array.isArray(list)
                    ? list.filter((v) => typeof v === "string").map((v) => (v as string).toLowerCase())
                    : [];
                for (const p of prefixes)
                    for (const [h, t] of text) if (t?.startsWith(p) && !absent.has(h)) live.add(h);
                note("created by prefix");
                continue;
            }
            if (flag("create")) {
                for (const h of targets) if (has.has(h) && !absent.has(h)) live.add(h);
                note("created");
                continue;
            }
            if (flag("kill")) {
                for (const h of targets) live.delete(h);
                note("killed");
                continue;
            }
            if (flag("moveto") || flag("MoveNode")) {
                note("moved (position not modelled)");
                continue;
            }
            note("other (billboard / texture: drawing only)");
        }
    }
    for (const [k, v] of counts) notes.push(`${v} ${k}`);
}

/** A node in a network game: there at the start, maybe later, or not at all (absent / never created / no such node). */
export function onlineState(s: LevelSide, h: number): "live" | "later" | "off" {
    const w = s.world;
    if (!w) return "live";
    if (w.live.has(h)) return "live";
    if (w.later.has(h)) return "later";
    return "off";
}

/** A collision object in a network game: a sector no LevelGeometry / LevelObject node names stays as loaded. */
export function colOnline(s: LevelSide, h: number): "live" | "later" | "off" {
    const n = byName(sideNodes(s)).get(h);
    if (!n) return "live";
    // a node of a class that is made (a sector, a vehicle or object with CollisionMode = Geometry...) has its
    // collision only while it is there; an absent one never
    if (s.world?.absent.has(h)) return "off";
    if (!MADE.has(n.cls)) return "live";
    return onlineState(s, h);
}

const SOLID = new Set([K.RailNode, K.ClimbingNode, C.LevelGeometry, C.LevelObject, C.Vehicle]);

const TOD_FLAG = ck("CreatedFromTOD");
const TOD_NAME = /night_?on|night_?off|(?:^|_)tod_/i;

/** Something a skater rides or hits: a rail, a vehicle, or a sector with a collidable face (not 0x10) in the side's
 * collision file (a glow or a shadow has none: drawing only). */
function isSolid(s: LevelSide, n: NodeRec): boolean {
    if (!SOLID.has(n.cls)) return false;
    if (n.cls !== C.LevelGeometry && n.cls !== C.LevelObject) return true;
    const o = s.col?.objects.get(n.name);
    return !!o && o.faceList.some((f) => (f[0]! & 0x10) === 0);
}

/** The nodes that are there when a network game starts, by name: one side has it, the other not. */
export function existenceCheck(o: LevelSide, t: LevelSide): Check | null {
    if (!o.world || !t.world) return null;
    const item =
        "what a network game has at the start (objects, sectors, rails: not AbsentInNetGames, CreatedAtStart or created by the level's start)";
    const x = byName(sideNodes(o));
    const y = byName(sideNodes(t));
    const names = new Set([...o.world.live, ...t.world.live]);
    const solid: string[] = [];
    const other: string[] = [];
    const tod: string[] = [];
    const todNode = (n: NodeRec | undefined) =>
        !!n && (n.struct.get(TOD_FLAG) !== undefined || TOD_NAME.test(nm(o, n.name) || nm(t, n.name)));
    const why = (s: LevelSide, h: number, from: Map<number, NodeRec>) => {
        const n = from.get(h);
        if (!n) return "no such node";
        if (s.world!.absent.has(h)) return "AbsentInNetGames";
        if (s.world!.later.has(h)) return "made later by a script";
        return n.flags.has(C.CreatedAtStart) ? "killed at the start" : "not CreatedAtStart";
    };
    for (const h of names) {
        const a = o.world.live.has(h);
        const b = t.world.live.has(h);
        if (a === b) continue;
        const n = (a ? x : y).get(h)!;
        const line = `${nm(a ? o : t, h)} [${nm(a ? o : t, n.cls)}]: ${a ? "ours" : "theirs"} only (${a ? "theirs" : "ours"}: ${why(a ? t : o, h, a ? y : x)})`;
        if (todNode(x.get(h)) || todNode(y.get(h))) tod.push(line);
        else (isSolid(a ? o : t, n) ? solid : other).push(line);
    }
    if (tod.length)
        other.push(
            `${tod.length} time-of-day pieces (CreatedFromTOD / NightOn / NightOff / TOD names) differ at the start: they follow the host's time of day (THUGPRO's thugpro_update_tod, ours' TOD manager), not compared here - e.g. ${tod
                .slice(0, 3)
                .join("; ")}`,
        );
    const counts = (s: LevelSide) => `${s.world!.live.size} nodes there, ${s.world!.absent.size} AbsentInNetGames`;
    if (solid.length === 0 && other.length === 0) return match(item, `${o.world.live.size} nodes, the same`);
    if (solid.length === 0)
        return check(
            item,
            "benign",
            counts(o),
            counts(t),
            `${other.length} pedestrians, particles, emitters, game objects or sectors without collision (glows, shadows) are there on one machine only: each machine runs its own (nothing of them travels), so the players see other props, never another state`,
            other,
        );
    return check(
        item,
        "desync",
        counts(o),
        counts(t),
        `${solid.length} rails, vehicles or collidable level geometry / objects are there on one machine only: a skater grinds / rides / hits something the other machine does not have`,
        [...solid, ...other],
    );
}

/** The goals a level adds in a network game (its goals script, as a network game runs it): kind and version. */
export function netGoals(s: LevelSide): string[] {
    const root = s.goalsScript ?? 0;
    if (!root) return [];
    const scripts = s.world ? s.scripts : netScripts(s); // (a network view's scripts are pruned already)
    const out: string[] = [];
    for (const h of reachOne([root], scripts, new Set())) {
        const raw = scripts.get(h)!.raw;
        for (const m of raw.matchAll(/(?<![\w.])(AddGoal_\w+|GoalManager_AddGoal)\(/g)) {
            // the call's arguments, to its closing bracket
            let depth = 0;
            let end = m.index + m[0].length - 1;
            for (; end < raw.length; end++) {
                if (raw[end] === "(") depth++;
                else if (raw[end] === ")" && --depth === 0) break;
            }
            const args = raw.slice(m.index + m[0].length, end);
            const name = /\bname:\s*N\.(\w+)/.exec(args)?.[1];
            const version = /\bversion:\s*(\w+|"[^"]*")/i.exec(args)?.[1];
            out.push(`${m[1]}${name ? ` ${name}` : ""}${version ? ` v${version}` : ""}`.toLowerCase());
        }
    }
    return out.sort();
}

export function goalsCheck(o: LevelSide, t: LevelSide): Check | null {
    const a = netGoals(o);
    const b = netGoals(t);
    if (a.length === 0 && b.length === 0) return null;
    const item = "goals a network game adds (Goal Attack's list: the goals script as a network game runs it)";
    const count = (l: string[]) => {
        const m = new Map<string, number>();
        for (const x of l) m.set(x, (m.get(x) ?? 0) + 1);
        return m;
    };
    const ca = count(a);
    const cb = count(b);
    const detail: string[] = [];
    for (const k of new Set([...ca.keys(), ...cb.keys()])) {
        const p = ca.get(k) ?? 0;
        const q = cb.get(k) ?? 0;
        if (p !== q) detail.push(`${k}: ours ${p}, theirs ${q}`);
    }
    if (detail.length === 0) return match(item, `${a.length} goals, the same kinds`);
    return check(
        item,
        "desync",
        `${a.length} goals`,
        `${b.length} goals`,
        "Goal Attack: the host's goal list names goals the other machine does not have (or has more): those goals cannot be played together",
        detail,
    );
}

/** A side for the network view: its scripts as a network game runs them, and its world. */
export function netView(s: LevelSide, world: NetWorld): LevelSide {
    const nodes =
        s.nodes && world.triggerOverride.size
            ? s.nodes.map((n) =>
                  world.triggerOverride.has(n.name) ? { ...n, trigger: world.triggerOverride.get(n.name)! } : n,
              )
            : s.nodes;
    return { ...s, nodes, scripts: netScripts(s), world };
}

// --- one level --------------------------------------------------------------------------------------------------------

/**
 * A script one side keeps in its level's file and the other in an always-loaded global file is the same script, found
 * (not "ours only" / "theirs only"): each side's scripts gain the other's names from its own global files.
 */
export function adoptGlobals(o: LevelSide, t: LevelSide): [LevelSide, LevelSide] {
    const adopt = (side: LevelSide, other: LevelSide): LevelSide => {
        if (!side.globalScripts || side.globalScripts.size === 0) return side;
        let scripts: Map<number, ScriptRec> | null = null;
        for (const name of other.scripts.keys()) {
            const g = side.globalScripts.get(name);
            if (g && !side.scripts.has(name)) {
                scripts ??= new Map(side.scripts);
                scripts.set(name, g);
            }
        }
        return scripts ? { ...side, scripts } : side;
    };
    return [adopt(o, t), adopt(t, o)];
}

/**
 * A script of the converters' / overlay's own making that has no counterpart in THUGPRO's files, because THUGPRO's
 * engine (its game code, not its level scripts) does the work:
 * - `thug2decomp_thugpro_<L>_setup` (thugpro_apply.ts, THUG2's own levels), `<l>_thugpro_setup` (THAW) and
 *   `<l>_ported_setup` (THPS3 / THPS4): the level's setup / start-up scripts run from one wrapper, where THUGPRO's
 *   Levels.qb names them (setup_script, startup_script) and its engine runs both;
 * - `<l>_thugpro_new` (THPS4 / THUG1): THUGPRO's LevelChanges applied at the start (options off, extra objects);
 * - `thps4_tp_*`: our implementations of THUGPRO's level-change objects (proximity triggers, televators, jump boosts).
 * Left out of the script comparison when the other side has no script of that name (the scripts those wrappers run are
 * compared on both sides; a THUGPRO script that happens to have such a name, THUG2's AU_thugpro_Setup, is compared).
 */
export function isOwnOverlayScript(rec: ScriptRec): boolean {
    const name = /^script\("([^"]*)"/.exec(rec.raw.trimStart())?.[1] ?? "";
    return /^thug2decomp_|^thps4_tp_|_(?:ported_setup|thugpro_setup|thugpro_new)$/i.test(name);
}

/** `o` without the converters' own wrappers THUGPRO has nothing like (see isOwnOverlayScript). */
export function withoutOwnScripts(o: LevelSide, t: LevelSide): LevelSide {
    const own = [...o.scripts].filter(([k, v]) => isOwnOverlayScript(v) && !t.scripts.has(k));
    if (own.length === 0) return o;
    const scripts = new Map(o.scripts);
    for (const [k] of own) scripts.delete(k);
    return { ...o, scripts };
}

/**
 * Level-keyed names under the other side's level prefix: each machine's engine finds a level's option toggles
 * (`<level>_LEVEL_CHANGE_0n`), host options (`<level>_option_items`) and level changes (`<level>_LevelChanges`) by its
 * own level structure's `level`, so where the two prefixes differ (a THPS4 port's skate shop is `thps4_skateshop` on
 * ours, `practice` on THUGPRO's) ours' are compared with theirs' of the same suffix.
 */
export function alignLevelKeyed(o: LevelSide, t: LevelSide): LevelSide {
    const from = o.levelPrefix;
    const to = t.levelPrefix;
    const word = /^\w+$/;
    if (from === undefined || to === undefined || !word.test(from) || !word.test(to) || from === to) return o;
    const keyed = new RegExp(`^${from}_(LEVEL_CHANGE_0[1-8]|option_items|LevelChanges)$`, "i");
    const rekeyed = new Map<number, number>();
    const names = new Map(o.names);
    const renames: [string, string][] = [];
    const moved = (name: string): string | null => {
        const m = keyed.exec(name);
        if (!m) return null;
        const theirs = `${to}_${m[1]}`;
        const spelled = t.names.get(ck(theirs)) ?? theirs;
        rekeyed.set(ck(name), ck(spelled));
        names.set(ck(spelled), spelled);
        renames.push([name, spelled]);
        return spelled;
    };
    for (const name of o.names.values()) moved(name);
    if (rekeyed.size === 0) return o;
    const scripts = new Map<number, ScriptRec>();
    for (const [k, rec] of o.scripts) {
        let raw = rec.raw;
        for (const [a, b] of renames) raw = raw.replace(new RegExp(`\\b${a}\\b`, "gi"), b);
        scripts.set(rekeyed.get(k) ?? k, raw === rec.raw ? rec : scriptRec(raw, rec.file));
    }
    const globals = new Map<number, QbValue>();
    for (const [k, v] of o.globals) globals.set(rekeyed.get(k) ?? k, v);
    return { ...o, names, scripts, globals, rekeyed, levelPrefix: to };
}

/** The checks of one view (network when the sides carry a world, else everything in the files), each with its key. */
function checksOf(o: LevelSide, t: LevelSide): [string, Check][] {
    const out: [string, Check][] = [];
    const add = (key: string, c: Check | null) => {
        if (c) out.push([key, c]);
    };
    add("scale", positionScale(o, t));
    for (const c of restartChecks(o, t)) add(`restart ${c.item}`, c);
    add("crown", crownCheck(o, t));
    add("ctf", ctfCheck(o, t));
    for (const c of triggerChecks(o, t)) add("triggers", c);
    add("graffiti", graffitiCheck(o, t));
    add("nodes", o.world ? existenceCheck(o, t) : absentCheck(o, t));
    for (const c of nodeSetChecks(o, t)) add("node array", c);
    add("options", optionChecks(o, t));
    if (o.world) add("goals", goalsCheck(o, t));
    const scripts = scriptChecks(o, t);
    for (const c of scripts)
        add(
            c.item.startsWith("all other")
                ? "scripts other"
                : c.item.includes("Goal Attack")
                  ? "scripts goals"
                  : "scripts net",
            c,
        );
    add("collision", collisionCheck(o, t));
    add("ground", groundChecks(o, t));
    add("scene", sceneCheck(o, t));
    return out;
}

/**
 * One level: every check as a network game has the level (the verdict), each with the same item counted over
 * everything in the files (`single`: what a single-player game has - informational).
 */
export function compareLevel(o0: LevelSide, t0: LevelSide): Check[] {
    const [o1, t] = adoptGlobals(alignLevelKeyed(o0, t0), t0);
    const o = withoutOwnScripts(o1, t);
    const checks: Check[] = [];
    if (!o.nodes || !t.nodes) {
        checks.push(
            check(
                "node array",
                "cant-play",
                o.nodes ? `${o.nodes.length} nodes` : "not found",
                t.nodes ? `${t.nodes.length} nodes` : "not found",
                "no node array on one side: no restarts, no triggers, nothing to start the level from",
                [...o.problems, ...t.problems],
            ),
        );
        return checks;
    }
    const single = new Map(checksOf(o, t));
    // (ours' world from its own scripts as it runs them - the wrappers withoutOwnScripts leaves out of the comparison)
    const wo = netWorld(o1, false);
    const wt = netWorld(t, true);
    for (const [key, c] of checksOf(netView(o, wo), netView(t, wt))) {
        const sp = single.get(key);
        checks.push(sp ? { ...c, single: { status: sp.status, ours: sp.ours, theirs: sp.theirs } } : c);
    }
    for (const w of [wo, wt])
        if (w.unresolved)
            checks.push(
                check(
                    "reading the data",
                    "benign",
                    `${w === wo ? "ours" : "theirs"}: ${w.unresolved} Create / Kill calls name their node through a parameter`,
                    "",
                    "not followed: what they create or kill is not in the network view",
                    [],
                ),
            );
    if (wt.changeNotes.length || wo.changeNotes.length)
        checks.push(
            check(
                "THUGPRO's LevelChanges at a game's start",
                "benign",
                wo.changeNotes.join("; ") || "-",
                wt.changeNotes.join("; "),
                "applied to THUGPRO's side of the network view where they change what exists or a TriggerScript; moves, billboards and THUGPRO-made objects are not compared",
                [],
            ),
        );
    for (const p of [...o.problems, ...t.problems])
        checks.push(check("reading the data", "benign", p, "", "this part of the comparison is missing", []));
    return checks;
}

// --- printing ---------------------------------------------------------------------------------------------------------

const MARK: Record<Status, string> = {
    match: "match   ",
    benign: "benign  ",
    desync: "DESYNC  ",
    "cant-play": "CANT-PLAY",
};

export function reportLevel(key: string, checks: readonly Check[], full: boolean): string {
    const lines: string[] = [];
    lines.push(`=== ${key}: ${verdictOf(checks)} ===`);
    for (const c of checks) {
        if (c.status === "match" && !full) {
            lines.push(`  [match]    ${c.item}: ${c.ours}`);
            if (c.single && c.single.status !== "match")
                lines.push(
                    `      single-player view: ${c.single.status} (ours: ${c.single.ours} | theirs: ${c.single.theirs})`,
                );
            continue;
        }
        lines.push(`  [${MARK[c.status].trim()}] ${c.item}`);
        if (c.status !== "match") {
            lines.push(`      ours:   ${c.ours}`);
            lines.push(`      theirs: ${c.theirs}`);
            lines.push(`      ${c.status === "benign" ? "why it does not matter" : "players see"}: ${c.consequence}`);
            for (const d of c.detail.slice(0, DETAIL_LINES)) lines.push(`        - ${d}`);
            if (c.detail.length > DETAIL_LINES) lines.push(`        ... ${c.detail.length - DETAIL_LINES} more`);
        }
        if (c.single && (c.single.status !== c.status || full))
            lines.push(
                `      single-player view: ${c.single.status} (ours: ${c.single.ours} | theirs: ${c.single.theirs})`,
            );
    }
    return lines.join("\n");
}
