// NOT ORIGINAL - what a texture shows (docs/design/vulkan.md "Per-pixel lighting and material kinds"). The game's
// dictionaries keep no texture names, so a texture is classified from how its level uses it (the scene's material passes)
// and from its own pixels. kinds.ts turns the class into the material kind the renderer lights it as.

export type ClassName =
    | "default"
    | "asphalt"
    | "concrete"
    | "stone"
    | "metal"
    | "wood"
    | "glass"
    | "water"
    | "foliage"
    | "ground"
    | "tile"
    // (characters.ts) the skaters', peds' and CAS parts' textures
    | "skin"
    | "cloth"
    | "leather"
    | "denim"
    | "rubber"
    | "hair";

// How the level's materials use a texture (the scene's passes: thug2_scene.ts PASS_*).
export interface Usage {
    base: boolean; // a material's first pass
    overlay: boolean; // only ever a later pass (a blended layer, a detail or light map)
    environment: boolean; // drawn as an environment map (the sky picture sphere-mapped on: not a surface)
    shiny: boolean; // the first pass of a material that has an environment pass (the game's shiny surfaces)
    decal: boolean; // a decal pass (PASS_DECAL)
    transparent: boolean; // a blended pass (PASS_TRANSPARENT: most of the game's materials - its alpha decides)
}

export interface Stats {
    width: number;
    height: number;
    cutout: number; // share of texels with alpha under 0.5
    translucent: number; // share of texels with alpha under 0.9
    meanLuma: number; // 0 - 1
    saturation: number; // mean HSV saturation
    hue: number; // the mean colour's hue in degrees (-1: grey)
    detail: number; // the luma's high-pass deviation (fine grain)
    colours: number; // distinct 5-bit colours (flat art and text have few)
    streaks: number; // |log(energy along x / energy along y)|: grain, planks, brick courses
}

export interface Verdict {
    skip?: string; // why it is no surface (it gets no kind)
    name: ClassName;
}

// The class of a texture, or why it gets no kind. Rules in order:
//   skipped - too small (< 16 texels a side); an environment map; only a later pass (overlays, light maps); a decal
//     pass, or a blended one whose texture is see-through (> 10% of it under 0.9 alpha: glass, glows, signs on
//     clear) - unless green (foliage); cut out by alpha (> 20%) unless green; flat art or text (fewer than 24
//     distinct 5-bit colours);
//   metal / glass - a shiny material's (an environment pass on it): grey (saturation < 0.15) is metal, else glass
//     when transparent, else tile (glazed, painted shiny);
//   foliage - green hue (70-170 degrees), saturated (> 0.25);
//   water - blue hue (180-240) and tinted (saturation > 0.1: a grey's hue is noise - round MATALB found New
//     Orleans' street, a bluish grey at 0.04, taken for water: mirror-smooth, its albedo unchecked), smooth (detail <
//     0.03), transparent use;
//   wood - orange-brown hue (15-45), saturation 0.25-0.75, streaked (> 0.35);
//   ground - brown or yellow hue (20-60), saturation 0.15-0.5, grainy (detail > 0.05);
//   asphalt - grey (saturation < 0.12), dark (luma < 0.32), grainy (detail > 0.035);
//   concrete - grey (< 0.15), luma 0.32 - 0.8;
//   stone - grainy (detail > 0.06) or streaked (> 0.5) at saturation < 0.35 (brick courses, rock);
//   default (painted) otherwise.
export function classify(stats: Stats, usage: Usage): Verdict {
    if (stats.width < 16 || stats.height < 16) return { skip: "smaller than 16 texels", name: "default" };
    if (usage.environment && !usage.base) return { skip: "an environment map", name: "default" };
    if (usage.overlay && !usage.base) return { skip: "only a later pass (an overlay)", name: "default" };
    const green = stats.hue >= 70 && stats.hue <= 170 && stats.saturation > 0.25;
    if (usage.decal && !green) return { skip: "a decal pass", name: "default" };
    if (usage.transparent && stats.translucent > 0.1 && !green)
        return { skip: "see-through and blended", name: "default" };
    if (stats.cutout > 0.2 && !green) return { skip: "cut out by alpha", name: "default" };
    if (stats.colours < 24) return { skip: "flat art or text", name: "default" };
    if (usage.shiny) {
        if (stats.saturation < 0.15) return { name: "metal" };
        return { name: usage.transparent && stats.translucent > 0.1 ? "glass" : "tile" };
    }
    if (green) return { name: "foliage" };
    if (stats.hue >= 180 && stats.hue <= 240 && stats.saturation > 0.1 && stats.detail < 0.03 && usage.transparent) {
        return { name: "water" };
    }
    if (
        stats.hue >= 15 &&
        stats.hue <= 45 &&
        stats.saturation > 0.25 &&
        stats.saturation < 0.75 &&
        stats.streaks > 0.35
    ) {
        return { name: "wood" };
    }
    if (
        stats.hue >= 20 &&
        stats.hue <= 60 &&
        stats.saturation > 0.15 &&
        stats.saturation < 0.5 &&
        stats.detail > 0.05
    ) {
        return { name: "ground" };
    }
    if (stats.saturation < 0.12 && stats.meanLuma < 0.32 && stats.detail > 0.035) return { name: "asphalt" };
    if (stats.saturation < 0.15 && stats.meanLuma >= 0.32 && stats.meanLuma <= 0.8) return { name: "concrete" };
    if ((stats.detail > 0.06 || stats.streaks > 0.5) && stats.saturation < 0.35) return { name: "stone" };
    return { name: "default" };
}
