// NOT ORIGINAL - (round U0 COLOUR) the colour balance of pictures and textures as data: is the lighting favouring a hue,
// or are the scenes' own colours that hue?
//
//   node tools/game/colour_balance.ts frame <picture> [<picture>...] [--rect x,y,w,h] [--decode 2.2|srgb]
//     each picture's mean linear colour and its r / g / b share (each channel over their sum) - an EXR as it is (linear),
//     a PNG decoded (--decode: the display's 2.2 power, the default, or the sRGB curve). With several pictures, each one's
//     shares against the first's (the hue shift: share b - share a).
//   node tools/game/colour_balance.ts textures <dictionary.tex.xbx> [<set dictionary.tex.xbx>] [--json file]
//     a texture dictionary's mean colour (each texture weighted by its texel count, alpha-weighted) decoded with 2.2 and
//     with the sRGB curve - the two transfers' r / g / b shares, the texels darker than display 0.04 (where they part),
//     and each texture's saturation (max - min over max of its mean linear colour) both ways; with a second dictionary (a
//     texture set's upscale of the same textures), each texture's mean linear colour in the set against the original's:
//     the set's hue drift.
import * as fs from "node:fs";
import { alphaKind, topLevel } from "thug2-level-converter-core/level_port/hd_textures.ts";
import * as tex from "thug2-level-converter-core/level_port/tex.ts";
import { isMain, parseCli, print, runMain } from "thug2-level-converter-core/lib/cli.ts";
import { decodePng } from "thug2-level-converter-core/lib/frame_diff.ts";
import { readExr } from "./motion_error.ts";

const USAGE =
    "usage: colour_balance.ts frame <picture> [<picture>...] [--rect x,y,w,h] [--decode 2.2|srgb]\n" +
    "       colour_balance.ts textures <dictionary.tex.xbx> [<set dictionary.tex.xbx>] [--json file]";

export type Rgb = [number, number, number];
export type Decode = "2.2" | "srgb";

// A display value 0 - 1 as linear light: the game's transfer (the 2.2 power, engine/gfx/rt_display.h) or the sRGB curve.
export function decodeDisplay(v: number, decode: Decode): number {
    const c = Math.min(Math.max(v, 0), 1);
    if (decode === "2.2") return c ** 2.2;
    return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

// Each channel over the three's sum (0 for black).
export function shares(c: Rgb): Rgb {
    const sum = c[0] + c[1] + c[2];
    return sum > 0 ? [c[0] / sum, c[1] / sum, c[2] / sum] : [0, 0, 0];
}

// (max - min) / max: 0 grey, 1 a pure primary.
export function saturation(c: Rgb): number {
    const most = Math.max(...c);
    return most > 0 ? (most - Math.min(...c)) / most : 0;
}

export interface Rect {
    x: number;
    y: number;
    w: number;
    h: number;
}

// A picture's mean linear colour over a rectangle (all of it by default).
export function pictureMean(file: string, decode: Decode, rect: Rect | null): Rgb {
    const data = fs.readFileSync(file);
    let width: number;
    let height: number;
    let at: (i: number) => Rgb;
    if (file.toLowerCase().endsWith(".exr")) {
        const picture = readExr(data);
        width = picture.width;
        height = picture.height;
        at = (i) => [picture.rgb[i * 3]!, picture.rgb[i * 3 + 1]!, picture.rgb[i * 3 + 2]!];
    } else {
        const image = decodePng(data);
        width = image.width;
        height = image.height;
        const table = Array.from({ length: 256 }, (_, k) => decodeDisplay(k / 255, decode));
        at = (i) => [table[image.rgb[i * 3]!]!, table[image.rgb[i * 3 + 1]!]!, table[image.rgb[i * 3 + 2]!]!];
    }
    const box = rect ?? { x: 0, y: 0, w: width, h: height };
    const sum: Rgb = [0, 0, 0];
    let count = 0;
    for (let y = Math.max(0, box.y); y < Math.min(height, box.y + box.h); y++) {
        for (let x = Math.max(0, box.x); x < Math.min(width, box.x + box.w); x++) {
            const c = at(y * width + x);
            if (!(Number.isFinite(c[0]) && Number.isFinite(c[1]) && Number.isFinite(c[2]))) continue;
            sum[0] += c[0];
            sum[1] += c[1];
            sum[2] += c[2];
            count++;
        }
    }
    return count > 0 ? [sum[0] / count, sum[1] / count, sum[2] / count] : [0, 0, 0];
}

export interface TextureStats {
    checksum: number;
    texels: number;
    linear22: Rgb; // mean linear colour, the 2.2 decode
    linearSrgb: Rgb; // the sRGB curve's
    dark: number; // texels with a channel under display 0.04, of all
}

// A texture's mean colour (alpha-weighted where it has alpha) both ways.
export function textureStats(t: tex.Texture): TextureStats {
    const bgra = topLevel(t);
    const opaque = alphaKind(bgra) === "opaque";
    const t22 = Array.from({ length: 256 }, (_, k) => decodeDisplay(k / 255, "2.2"));
    const tsr = Array.from({ length: 256 }, (_, k) => decodeDisplay(k / 255, "srgb"));
    const a22: Rgb = [0, 0, 0];
    const asr: Rgb = [0, 0, 0];
    let weight = 0;
    let dark = 0;
    const texels = bgra.length / 4;
    const kDark = Math.round(0.04 * 255);
    for (let i = 0; i < bgra.length; i += 4) {
        const w = opaque ? 1 : bgra[i + 3]! / 255;
        if (w <= 0) continue;
        const r = bgra[i + 2]!;
        const g = bgra[i + 1]!;
        const b = bgra[i]!;
        a22[0] += w * t22[r]!;
        a22[1] += w * t22[g]!;
        a22[2] += w * t22[b]!;
        asr[0] += w * tsr[r]!;
        asr[1] += w * tsr[g]!;
        asr[2] += w * tsr[b]!;
        weight += w;
        if (Math.min(r, g, b) < kDark) dark += w;
    }
    const mean = (s: Rgb): Rgb => (weight > 0 ? [s[0] / weight, s[1] / weight, s[2] / weight] : [0, 0, 0]);
    return {
        checksum: t.checksum,
        texels,
        linear22: mean(a22),
        linearSrgb: mean(asr),
        dark: weight > 0 ? dark / weight : 0,
    };
}

const fmt = (c: Rgb, digits = 3): string => c.map((v) => v.toFixed(digits)).join(" / ");

function frameCommand(files: string[], rect: Rect | null, decode: Decode): number {
    let first: Rgb | null = null;
    for (const file of files) {
        const mean = pictureMean(file, decode, rect);
        const share = shares(mean);
        let line = `${file}: mean ${fmt(mean, 4)}, share r/g/b ${fmt(share)}`;
        if (first) {
            const base = shares(first);
            line += `, shift vs the first ${share.map((v, k) => (v - base[k]! >= 0 ? "+" : "") + (v - base[k]!).toFixed(3)).join(" / ")}`;
        } else {
            first = mean;
        }
        print(line);
    }
    return 0;
}

function texturesCommand(original: string, set: string | undefined, json: string | undefined): number {
    const orig = tex.readTex(fs.readFileSync(original), original).textures;
    const stats = orig.map(textureStats);
    const total = stats.reduce((n, s) => n + s.texels, 0);
    const weighted = (pick: (s: TextureStats) => Rgb): Rgb => {
        const out: Rgb = [0, 0, 0];
        for (const s of stats) for (let k = 0; k < 3; k++) out[k]! += (pick(s)[k]! * s.texels) / total;
        return out;
    };
    const m22 = weighted((s) => s.linear22);
    const msr = weighted((s) => s.linearSrgb);
    const dark = stats.reduce((n, s) => n + s.dark * s.texels, 0) / total;
    const sat22 = stats.reduce((n, s) => n + saturation(s.linear22) * s.texels, 0) / total;
    const satSr = stats.reduce((n, s) => n + saturation(s.linearSrgb) * s.texels, 0) / total;
    print(`${original}: ${stats.length} textures, ${total} texels`);
    print(`  mean linear (2.2)  ${fmt(m22, 4)}  share ${fmt(shares(m22))}`);
    print(`  mean linear (sRGB) ${fmt(msr, 4)}  share ${fmt(shares(msr))}`);
    print(`  texels with a channel under display 0.04: ${(100 * dark).toFixed(1)} %`);
    print(
        `  texture saturation (texel-weighted, of each texture's mean): 2.2 ${sat22.toFixed(3)}, sRGB ${satSr.toFixed(3)}`,
    );
    const report: Record<string, unknown> = { original, textures: stats.length, m22, msr, dark, sat22, satSr };
    if (set) {
        const hd = new Map(tex.readTex(fs.readFileSync(set), set).textures.map((t) => [t.checksum, t]));
        const drift: { checksum: number; texels: number; a: Rgb; b: Rgb }[] = [];
        for (const t of orig) {
            const u = hd.get(t.checksum);
            if (!u) continue;
            const a = textureStats(t);
            drift.push({ checksum: t.checksum, texels: a.texels, a: a.linear22, b: textureStats(u).linear22 });
        }
        const n = drift.reduce((s, d) => s + d.texels, 0);
        const sa: Rgb = [0, 0, 0];
        const sb: Rgb = [0, 0, 0];
        for (const d of drift)
            for (let k = 0; k < 3; k++) {
                sa[k]! += (d.a[k]! * d.texels) / n;
                sb[k]! += (d.b[k]! * d.texels) / n;
            }
        const hueShift = drift.map((d) => {
            const a = shares(d.a);
            const b = shares(d.b);
            return { checksum: d.checksum, texels: d.texels, dg: b[1] - a[1], db: b[2] - a[2], dr: b[0] - a[0] };
        });
        hueShift.sort((p, q) => Math.abs(q.dg) - Math.abs(p.dg));
        print(`  set ${set}: ${drift.length} textures matched`);
        print(`    original mean ${fmt(sa, 4)} share ${fmt(shares(sa))}; set ${fmt(sb, 4)} share ${fmt(shares(sb))}`);
        const brightness = (sb[0] + sb[1] + sb[2]) / Math.max(sa[0] + sa[1] + sa[2], 1e-9);
        print(`    the set's brightness over the original's ${brightness.toFixed(3)}`);
        for (const d of hueShift.slice(0, 8))
            print(
                `    ${d.checksum.toString(16).padStart(8, "0")} (${d.texels} texels): share shift r ${d.dr.toFixed(3)} g ${d.dg.toFixed(3)} b ${d.db.toFixed(3)}`,
            );
        report.set = { set, matched: drift.length, original: sa, upscaled: sb, brightness };
    }
    if (json) fs.writeFileSync(json, `${JSON.stringify(report, null, 1)}\n`);
    return 0;
}

export function main(argv: string[] = process.argv.slice(2)): number {
    const { values, positionals } = parseCli(USAGE, {
        args: argv,
        allowPositionals: true,
        options: { rect: { type: "string" }, decode: { type: "string" }, json: { type: "string" } },
    });
    const [command, ...rest] = positionals;
    if (command === "frame" && rest.length > 0) {
        const parts = values.rect?.split(",").map(Number);
        const rect = parts && parts.length === 4 ? { x: parts[0]!, y: parts[1]!, w: parts[2]!, h: parts[3]! } : null;
        const decode: Decode = values.decode === "srgb" ? "srgb" : "2.2";
        return frameCommand(rest, rect, decode);
    }
    if (command === "textures" && rest.length >= 1 && rest.length <= 2)
        return texturesCommand(rest[0]!, rest[1], values.json);
    process.stderr.write(`${USAGE}\n`);
    return 2;
}

if (isMain(import.meta.url)) runMain(main);
