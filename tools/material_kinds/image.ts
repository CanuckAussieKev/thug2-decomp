// NOT ORIGINAL - a texture's own picture measured (material_kinds.ts): its first level's texels, the statistics the
// classes are told apart by (classes.ts), and its mean albedo.
import { decode } from "thug2-level-converter-core/level_port/dxt.ts";
import type { Texture } from "thug2-level-converter-core/level_port/tex.ts";
import type { Stats } from "./classes.ts";

export interface Rgba {
    width: number;
    height: number;
    data: Uint8Array; // width * height * 4, rows top first
}

// The first level's texels as RGBA (null: a format not read - palettes).
export function textureRgba(texture: Texture): Rgba | null {
    const level = texture.levels[0];
    if (!level || texture.palette.length) return null;
    const width = texture.width;
    const height = Math.max(4, texture.height);
    let bgra: Uint8Array;
    if (texture.dxt === 0 && texture.texelDepth === 32) {
        if (level.length < width * height * 4) return null;
        bgra = level;
    } else if (texture.dxt === 1 || texture.dxt === 2 || texture.dxt === 5) {
        try {
            bgra = decode(level, width, height, texture.dxt === 5 ? 5 : 1);
        } catch {
            return null;
        }
    } else return null;
    const data = new Uint8Array(width * height * 4);
    for (let i = 0; i < width * height; i++) {
        data[i * 4] = bgra[i * 4 + 2]!;
        data[i * 4 + 1] = bgra[i * 4 + 1]!;
        data[i * 4 + 2] = bgra[i * 4]!;
        data[i * 4 + 3] = bgra[i * 4 + 3]!;
    }
    return { width, height, data };
}

function hueOf(r: number, g: number, b: number): number {
    const max = Math.max(r, g, b);
    const min = Math.min(r, g, b);
    if (max - min < 1e-3) return -1;
    let h: number;
    if (max === r) h = ((g - b) / (max - min)) % 6;
    else if (max === g) h = (b - r) / (max - min) + 2;
    else h = (r - g) / (max - min) + 4;
    return (h * 60 + 360) % 360;
}

export function statsOf(image: Rgba): Stats {
    const n = image.width * image.height;
    let cutout = 0;
    let translucent = 0;
    let lumaSum = 0;
    let satSum = 0;
    let r = 0;
    let g = 0;
    let b = 0;
    const colours = new Set<number>();
    const luma = new Float32Array(n);
    // The game's passes double the texture's alpha (2 x vertex alpha x texel alpha: 128 is opaque) unless they take it
    // alone; a texture whose alpha never goes past ~half is read the doubled way.
    let alphaMax = 0;
    for (let i = 0; i < n; i++) alphaMax = Math.max(alphaMax, image.data[i * 4 + 3]!);
    const opaque = alphaMax >= 200 ? 255 : 128;
    for (let i = 0; i < n; i++) {
        const R = image.data[i * 4]! / 255;
        const G = image.data[i * 4 + 1]! / 255;
        const B = image.data[i * 4 + 2]! / 255;
        if (image.data[i * 4 + 3]! < 0.5 * opaque) cutout++;
        if (image.data[i * 4 + 3]! < 0.9 * opaque) translucent++;
        luma[i] = 0.2126 * R + 0.7152 * G + 0.0722 * B;
        lumaSum += luma[i]!;
        const max = Math.max(R, G, B);
        satSum += max > 0 ? (max - Math.min(R, G, B)) / max : 0;
        r += R;
        g += G;
        b += B;
        colours.add(
            (image.data[i * 4]! >> 3) | ((image.data[i * 4 + 1]! >> 3) << 5) | ((image.data[i * 4 + 2]! >> 3) << 10),
        );
    }
    let detail = 0;
    let ex = 0;
    let ey = 0;
    const w = image.width;
    const h = image.height;
    for (let y = 0; y < h; y++) {
        for (let x = 0; x < w; x++) {
            const c = luma[y * w + x]!;
            const right = luma[y * w + ((x + 1) % w)]!;
            const down = luma[((y + 1) % h) * w + x]!;
            const left = luma[y * w + ((x + w - 1) % w)]!;
            const up = luma[((y + h - 1) % h) * w + x]!;
            detail += Math.abs(c - (right + down + left + up) / 4);
            ex += (right - c) ** 2;
            ey += (down - c) ** 2;
        }
    }
    return {
        width: w,
        height: h,
        cutout: cutout / n,
        translucent: translucent / n,
        meanLuma: lumaSum / n,
        saturation: satSum / n,
        hue: hueOf(r / n, g / n, b / n),
        detail: detail / n,
        colours: colours.size,
        streaks: Math.abs(Math.log((ex + 1e-6) / (ey + 1e-6))),
    };
}

const LINEAR = Float64Array.from({ length: 256 }, (_, i) => {
    const c = i / 255;
    return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
});
// (round MATALB) The texels' mean albedo: the linear luminance (Rec. 709) of the texels the game draws opaque (alpha at
// least half of opaque - statsOf's doubled-alpha rule), sRGB decoded - what the engine calibrates against the texture's
// kind's measured range (src/engine/gfx/rt_material_table.h material_albedo_scale). 0 when none is opaque.
export function meanAlbedo(image: Rgba): number {
    let alphaMax = 0;
    for (let i = 3; i < image.data.length; i += 4) alphaMax = Math.max(alphaMax, image.data[i]!);
    const opaque = alphaMax >= 200 ? 255 : 128;
    let sum = 0;
    let n = 0;
    for (let i = 0; i < image.data.length; i += 4) {
        if (image.data[i + 3]! < 0.5 * opaque) continue;
        sum +=
            0.2126 * LINEAR[image.data[i]!]! +
            0.7152 * LINEAR[image.data[i + 1]!]! +
            0.0722 * LINEAR[image.data[i + 2]!]!;
        n++;
    }
    return n ? sum / n : 0;
}
