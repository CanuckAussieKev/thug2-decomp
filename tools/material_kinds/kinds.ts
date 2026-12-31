// NOT ORIGINAL - the material kinds a texture can show and how its kind is decided from the evidence: the terrain types of
// the collision faces drawn with it (texture_terrain.ts), else its class (classes.ts).
import type { ClassName } from "./classes.ts";

// The rows of the renderer's material table a texture can be (src/engine/gfx/rt_material_table.h kMaterialTable's names, in
// its order from the first: a kind's number in the file is its place).
export const KINDS = [
    "painted",
    "asphalt",
    "concrete_smooth",
    "concrete_rough",
    "brick",
    "stone",
    "metal",
    "wood",
    "ground",
    "grass",
    "tile",
    "plaster",
    "gravel",
    "glass",
    "water",
    "skin",
    "cloth",
    "denim",
    "leather",
    "rubber",
    "hair",
] as const;
export type KindName = (typeof KINDS)[number];

// THUG2's terrain names (scripts\game\terrain.qb's Terrain_Types, without TERRAIN_) as kinds; null: says nothing about
// the surface's look (DEFAULT, the grind terrains, glass, water, carpet...).
export function kindOfTerrain(name: string): KindName | null {
    if (name === "ASPHALT") return "asphalt";
    if (name === "CONCSMOOTH" || name === "SIDEWALK" || name === "WETCONC") return "concrete_smooth";
    if (name === "CONCROUGH") return "concrete_rough";
    if (name === "BRICK") return "brick";
    if (name === "ROCK") return "stone";
    if (name.startsWith("METAL")) return "metal";
    if (name.startsWith("WOOD")) return "wood";
    if (name === "DIRT" || name === "DIRTPACKED" || name === "SAND") return "ground";
    if (name === "GRASS" || name === "GRASSDRIED") return "grass";
    if (name === "TILE") return "tile";
    if (name === "GRAVEL") return "gravel";
    return null;
}

// A class as a kind.
export function kindOfClass(name: ClassName): KindName {
    switch (name) {
        case "default":
            return "painted";
        case "concrete":
            return "concrete_smooth";
        case "foliage":
            return "grass";
        default:
            return name;
    }
}

// The terrain evidence for one texture: the area (square units) of its triangles over collision faces of each terrain
// name, and of those with no collision face found.
export interface TerrainEvidence {
    areas: Map<string, number>;
    unmatched: number;
    level: number; // the area of its triangles facing up or down (floors, ceilings, roofs: |normal.y| > 0.7), matched or not
    total: number; // all its triangles' area
}

export interface Decision {
    kind: KindName;
    evidence: "class" | "terrain";
}

// The share of a texture's matched area one kind needs for the terrain to decide it.
export const TERRAIN_SHARE = 0.5;

// The most of a texture's area that may lie level for DEFAULT faces to make it plaster (walls, not floors).
export const WALL_LEVEL_SHARE = 0.3;

// A texture's kind: glass and water (see-through or liquid) stay what they are; else the terrain kind covering at least
// TERRAIN_SHARE of its matched area - but a metal terrain says how a surface sounds and grinds, not that its metal lies
// bare: only a texture the game draws with a shine (classes.ts metal) is bare metal, which has no colour of its own but its
// reflection; the others are painted metal, their texture's colour theirs (San Jose's lettering and ramps); else - mostly over DEFAULT faces, mostly upright and a painted (default) class -
// plaster (the game's painted walls); else its class's kind.
export function decideKind(className: ClassName, terrain: TerrainEvidence | undefined): Decision {
    const fromClass: Decision = { kind: kindOfClass(className), evidence: "class" };
    if (className === "glass" || className === "water") return fromClass;
    if (!terrain) return fromClass;
    let matched = 0;
    const byKind = new Map<KindName, number>();
    for (const [name, area] of terrain.areas) {
        matched += area;
        const kind = kindOfTerrain(name);
        if (kind) byKind.set(kind, (byKind.get(kind) ?? 0) + area);
    }
    if (matched <= 0) return fromClass;
    let best: KindName | null = null;
    let bestArea = 0;
    for (const [kind, area] of [...byKind].sort((a, b) => KINDS.indexOf(a[0]) - KINDS.indexOf(b[0]))) {
        if (area > bestArea) {
            best = kind;
            bestArea = area;
        }
    }
    if (best && bestArea >= TERRAIN_SHARE * matched) {
        if (best === "metal" && className !== "metal") return { kind: "painted", evidence: "terrain" };
        return { kind: best, evidence: "terrain" };
    }
    const upright = terrain.total > 0 && terrain.level <= WALL_LEVEL_SHARE * terrain.total;
    if ((terrain.areas.get("DEFAULT") ?? 0) >= TERRAIN_SHARE * matched && className === "default" && upright) {
        return { kind: "plaster", evidence: "terrain" };
    }
    return fromClass;
}
