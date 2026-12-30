// NOT ORIGINAL - merging light files around the user's hand edits (round LD4b, docs/design/lights-data.md "Where hand edits
// live and how they ship"). A light the editor made or changed carries `"by": "hand"`; a light switched off by hand stays
// in the file as `"off": true`. Hand edits are permanent level data: a draft, a redraft, a collect, an install or a sync
// merges around them - it never replaces or removes one. Used by lights_draft.ts (collect, install) and lights_sync.ts.
import type { Glazing, Light, LightFile, LightSurface, Vec3 } from "./lights_draft.ts";

// A listed triangle matches a level triangle whose centroid is this near (src/engine/gfx/light_file.h kLightTriangleMatch).
export const TRIANGLE_MATCH = 2.0;

export const isHand = (light: Light): boolean => light.by === "hand";

const surfacesOf = (light: Light): LightSurface[] => (light.surface ? [light.surface] : (light.surfaces ?? []));

const near = (a: Vec3, b: Vec3): boolean => Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]) <= TRIANGLE_MATCH;

// Two surfaces name some of the same triangles: the same mesh (object, or sector) and material, and either lists none (every
// triangle of the material) or a centroid of one is near a centroid of the other.
function surfacesOverlap(a: LightSurface, b: LightSurface): boolean {
    // (a placed fixture's surface: the same fixture and part of it in place of the sector)
    if (a.fixture !== b.fixture || (a.part ?? 0) !== (b.part ?? 0)) return false;
    if (!!a.object !== !!b.object || a.material !== b.material) return false;
    if (!a.object && a.sector !== b.sector) return false;
    if (!a.triangles?.length || !b.triangles?.length) return true;
    return a.triangles.some((p) => b.triangles!.some((q) => near(p, q)));
}

// Two lights are the same light: one id, or surfaces that share triangles.
export function lightsOverlap(a: Light, b: Light): boolean {
    if (a.id === b.id) return true;
    return surfacesOf(a).some((x) => surfacesOf(b).some((y) => surfacesOverlap(x, y)));
}

const stable = (value: unknown): string =>
    JSON.stringify(value, (_key, v: unknown) =>
        v && typeof v === "object" && !Array.isArray(v)
            ? Object.fromEntries(Object.entries(v as Record<string, unknown>).sort((x, y) => x[0].localeCompare(y[0])))
            : v,
    );

// The same light, ignoring its hand mark (a hand light the game saved again is the one the repo has, marked).
export function sameLight(a: Light, b: Light): boolean {
    const { by: _x, ...restA } = a;
    const { by: _y, ...restB } = b;
    return stable(restA) === stable(restB);
}

export interface MergeResult {
    file: LightFile;
    kept: string[]; // hand lights carried through
    dropped: string[]; // the draft's lights a hand light covers (same id, or the same triangles)
    changed: boolean; // the merge changed the draft
}

// The draft with the hand lights of `existing` (and of the draft itself) in it: a draft light a hand light covers is
// replaced by it (kept in the draft's place); a hand light the draft doesn't touch is added at the end. `outside` is the
// existing file's when it sets one.
export function mergeAroundHand(existing: LightFile | undefined, draft: LightFile): MergeResult {
    const hand: Light[] = [];
    for (const light of existing?.lights ?? []) if (isHand(light)) hand.push(light);
    for (const light of draft.lights) {
        if (isHand(light) && !hand.some((h) => h.id === light.id)) hand.push(light);
    }
    const out: (Light | null)[] = draft.lights.filter((l) => !isHand(l));
    const kept: string[] = [];
    const dropped: string[] = [];
    const appended: Light[] = [];
    for (const h of hand) {
        let slot = -1;
        for (let i = 0; i < out.length; i++) {
            const d = out[i];
            if (!d || isHand(d) || !lightsOverlap(d, h)) continue;
            dropped.push(d.id);
            if (slot < 0) {
                slot = i;
                out[i] = h;
            } else {
                out[i] = null;
            }
        }
        if (slot < 0) appended.push(h);
        kept.push(h.id);
    }
    const lights = [...out.filter((l): l is Light => l !== null), ...appended];
    // (a hand light appended whose id a later draft light shares was dropped above; ids of lights left are unique)
    const file: LightFile = { ...draft, lights };
    const outside = existing?.outside ?? draft.outside;
    if (outside) file.outside = outside;
    const look = existing?.look ?? draft.look;
    if (look) file.look = look;
    // (round GLAZING) the glazing: a hand entry wins for its material, the draft's for the rest; the seals are never
    // drafted - authored, the existing file's
    const handGlazing = (existing?.glazing ?? []).filter((g) => g.by === "hand");
    const glazing = [
        ...handGlazing,
        ...(draft.glazing ?? []).filter((g) => !handGlazing.some((h) => h.material === g.material)),
    ];
    if (glazing.length) file.glazing = glazing;
    else delete file.glazing;
    const seals = existing?.seals?.length ? existing.seals : draft.seals;
    if (seals?.length) file.seals = seals;
    else delete file.seals;
    // (round REMASTER2) placed fixtures likewise: authored, the existing file's
    const fixtures = existing?.fixtures?.length ? existing.fixtures : draft.fixtures;
    if (fixtures?.length) file.fixtures = fixtures;
    else delete file.fixtures;
    const changed = stable(file) !== stable(draft);
    return { file, kept, dropped, changed };
}

// --- the text: as the game writes it (src/engine/gfx/light_file.cpp write_light_file), so a merge reads like a save ---

function inline(value: unknown): string {
    if (Array.isArray(value)) return `[${value.map(inline).join(", ")}]`;
    if (value && typeof value === "object") {
        const parts = Object.entries(value as Record<string, unknown>).map(
            ([k, v]) => `${JSON.stringify(k)}: ${inline(v)}`,
        );
        return parts.length ? `{ ${parts.join(", ")} }` : "{}";
    }
    return JSON.stringify(value);
}

const LIGHT_ORDER = [
    "id",
    "surface",
    "surfaces",
    "colour",
    "flux_lm",
    "emitting_m2",
    "luminance_nits",
    "faces",
    "pattern",
    "switch",
    "by",
    "off",
    "draft",
];

export function lightText(light: Light): string {
    const record = light as unknown as Record<string, unknown>;
    const keys = [
        ...LIGHT_ORDER.filter((k) => k in record),
        ...Object.keys(record).filter((k) => !LIGHT_ORDER.includes(k)),
    ];
    return `    {\n${keys.map((k) => `      ${JSON.stringify(k)}: ${inline(record[k])}`).join(",\n")}\n    }`;
}

export function writeLightFile(file: LightFile): string {
    const lines: string[] = ["{"];
    lines.push(
        `  "version": ${file.version},`,
        `  "scene": ${JSON.stringify(file.scene)},`,
        `  "level": ${JSON.stringify(file.level)},`,
    );
    if (file.sun) lines.push(`  "sun": ${inline(file.sun)},`);
    if (file.north !== undefined) lines.push(`  "north": ${file.north},`);
    if (file.outside) lines.push(`  "outside": ${JSON.stringify(file.outside)},`);
    if (file.look && Object.keys(file.look).length) lines.push(`  "look": ${inline(file.look)},`);
    lines.push(
        file.lights.length ? `  "lights": [\n${file.lights.map(lightText).join(",\n")}\n  ],` : `  "lights": [],`,
    );
    const cards = file.cards ?? { hide: [], show: [] };
    lines.push(`  "cards": ${inline(cards)},`);
    const unplaced = file.unplaced ?? [];
    lines.push(
        unplaced.length
            ? `  "unplaced": [\n${unplaced.map((u) => `    ${inline(u)}`).join(",\n")}\n  ],`
            : `  "unplaced": [],`,
    );
    const glazing = file.glazing ?? [];
    const glazingText = (g: Glazing): string => {
        const record = g as unknown as Record<string, unknown>;
        const order = ["id", "material", "texture", "glass", "by", "draft"];
        const keys = [...order.filter((k) => k in record), ...Object.keys(record).filter((k) => !order.includes(k))];
        return `    { ${keys.map((k) => `${JSON.stringify(k)}: ${inline(record[k])}`).join(", ")} }`;
    };
    lines.push(glazing.length ? `  "glazing": [\n${glazing.map(glazingText).join(",\n")}\n  ],` : `  "glazing": [],`);
    const seals = file.seals ?? [];
    lines.push(
        seals.length ? `  "seals": [\n${seals.map((s) => `    ${inline(s)}`).join(",\n")}\n  ]` : `  "seals": []`,
    );
    // (written only where there are some, as the game writes it)
    const fixtures = file.fixtures ?? [];
    if (fixtures.length) {
        lines[lines.length - 1] += ",";
        lines.push(`  "fixtures": [\n${fixtures.map((f) => `    ${inline(f)}`).join(",\n")}\n  ]`);
    }
    lines.push("}");
    return `${lines.join("\n")}\n`;
}

// --- three ways: a game folder's file, the repo's, and what they were when the repo's was installed ---

const META_KEYS = [
    "level",
    "sun",
    "north",
    "outside",
    "look",
    "cards",
    "unplaced",
    "glazing",
    "seals",
    "fixtures",
] as const;

export interface ThreeWay {
    file: LightFile;
    conflicts: string[]; // what couldn't be decided: both sides changed it, neither a hand edit
    fromGame: string[]; // the lights taken from the game's file
}

const byId = (lights: Light[]): Map<string, Light> => new Map(lights.map((l) => [l.id, l]));

// A game file's changes since its install are hand edits: each light that differs from `base` (or isn't there) is marked
// `"by": "hand"`, each light of `base` it no longer has stays as a hand-marked off light (the editor before round LD4b
// deleted a switched-off light - a redraft would bring it back).
export function markHandEdits(game: LightFile, base: LightFile): LightFile {
    const was = byId(base.lights);
    const lights: Light[] = game.lights.map((l) => {
        const b = was.get(l.id);
        return b && sameLight(l, b) ? l : { ...l, by: "hand" as const };
    });
    const now = byId(game.lights);
    for (const b of base.lights) {
        if (!now.has(b.id)) lights.push({ ...b, by: "hand", off: true });
    }
    const out: LightFile = { ...game, lights };
    return out;
}

// The repo's file, the game's and their common base merged: per light (one side changed it: that side's; both: the hand
// light wins, equal changes agree; two non-hand changes conflict), per meta field likewise (`outside` and `look`: the game's - they
// are only ever set by hand). The game's changes are marked as hand edits first.
export function threeWay(base: LightFile, repo: LightFile, gameRaw: LightFile): ThreeWay {
    const game = markHandEdits(gameRaw, base);
    const conflicts: string[] = [];
    const fromGame: string[] = [];
    const b = byId(base.lights);
    const r = byId(repo.lights);
    const g = byId(game.lights);
    const ids = [...new Set([...repo.lights.map((l) => l.id), ...game.lights.map((l) => l.id)])];
    const lights: Light[] = [];
    for (const id of ids) {
        const bl = b.get(id);
        const rl = r.get(id);
        const gl = g.get(id);
        const rChanged = (rl && bl ? !sameLight(rl, bl) : rl !== bl) as boolean;
        const gChanged = (gl && bl ? !sameLight(gl, bl) : gl !== bl) as boolean;
        let pick: Light | undefined;
        if (!gChanged) pick = rl;
        else if (!rChanged) {
            pick = gl;
            fromGame.push(id);
        } else if (gl && rl && sameLight(gl, rl)) pick = { ...rl, by: "hand" };
        else if (gl && isHand(gl) && !(rl && isHand(rl))) {
            pick = gl;
            fromGame.push(id);
        } else if (rl && isHand(rl) && !(gl && isHand(gl))) pick = rl;
        else {
            conflicts.push(`light ${id}: changed in the game and in the repo`);
            pick = rl;
        }
        if (pick) lights.push(pick);
    }
    const file: LightFile = { ...repo, lights };
    const asRecord = (f: LightFile) => f as unknown as Record<string, unknown>;
    for (const key of META_KEYS) {
        const bv = stable(asRecord(base)[key]);
        const rv = stable(asRecord(repo)[key]);
        const gv = stable(asRecord(gameRaw)[key]);
        const take = (from: LightFile): void => {
            const v = asRecord(from)[key];
            if (v === undefined) delete asRecord(file)[key];
            else asRecord(file)[key] = v;
        };
        if (gv === bv || gv === rv) continue; // the game didn't change it, or both agree: the repo's stays
        if (rv === bv || key === "outside" || key === "look") take(gameRaw);
        else conflicts.push(`${key}: changed in the game and in the repo`);
    }
    return { file, conflicts, fromGame };
}
