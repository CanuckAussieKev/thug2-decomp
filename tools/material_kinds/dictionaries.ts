// NOT ORIGINAL - the level texture dictionaries as the game reads them (material_kinds.ts, albedo_census.ts), each with
// its scene and its collision.
import { existsSync, readdirSync, readFileSync, statSync } from "node:fs";
import { join, relative } from "node:path";
import { archivesIn } from "thug2-level-converter-core/level_port/archive_files.ts";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";

export const walk = (path: string): string[] =>
    !existsSync(path)
        ? []
        : statSync(path).isDirectory()
          ? readdirSync(path).flatMap((name) => walk(join(path, name)))
          : [path];

// A dictionary: its name under Data ("levels/bo/bo.tex.xbx", lower case, / between parts), its bytes, its scene's
// (<x>.scn.xbx beside it; null: none) and its collision's (<x>.col.xbx, wherever the game finds it: the terrains).
export interface Dictionary {
    name: string;
    tex: () => Buffer;
    scn: () => Buffer | null;
    col: () => Buffer | null;
    folder: string; // where its kinds go, relative to the game's root: "Data" or the overlay's folder
}

export const levelOf = (name: string): string => name.split("/")[1] ?? "";

// The data overlay the game reads before Data (src/engine/file/data_overlay.cpp: thug2-decomp-data - the ported levels,
// the new front end's files); the converters' staging folders beside it aren't read.
export const DATA_OVERLAY = "thug2-decomp-data";
export const dataOverlays = (root: string): string[] => (existsSync(join(root, DATA_OVERLAY)) ? [DATA_OVERLAY] : []);

// The level dictionaries (levels/<x>/*.tex.xbx, the skies' left out): loose under Data\levels, in the archives of
// Data\pre, and in the data overlay (thug2-decomp-data: the ported levels) - the game reads the overlay's copy
// first, then its loaded archives', then Data's; the kinds go beside the copy it reads (an archive's: in Data).
export function dictionaries(root: string, levels?: string[]): Dictionary[] {
    const wanted = levels?.map((l) => l.toLowerCase());
    const collisions = new Map<string, () => Buffer>(); // (a level's may lie in another archive than its textures)
    const keep = (name: string): boolean =>
        name.startsWith("levels/") &&
        name.endsWith(".tex.xbx") &&
        !levelOf(name).endsWith("_sky") &&
        (!wanted || wanted.includes(levelOf(name)));
    const found = new Map<string, Dictionary>();
    const loose = new Map<string, string>();
    for (const path of walk(join(root, "Data", "levels"))) {
        loose.set(relative(join(root, "Data"), path).replaceAll("\\", "/").toLowerCase(), path);
    }
    const beside = (name: string, kind: "scn" | "col"): string => name.replace(/\.tex\.xbx$/, `.${kind}.xbx`);
    const isCollision = (name: string): boolean => name.startsWith("levels/") && name.endsWith(".col.xbx");
    const read = (path: string | undefined): Buffer | null => (path ? readFileSync(path) : null);
    for (const [name, path] of loose) {
        if (isCollision(name)) collisions.set(name, () => readFileSync(path));
        if (!keep(name)) continue;
        found.set(name, {
            name,
            tex: () => readFileSync(path),
            scn: () => read(loose.get(beside(name, "scn"))),
            col: () => collisions.get(beside(name, "col"))?.() ?? null,
            folder: "Data",
        });
    }
    const pre = join(root, "Data", "pre");
    const archives = archivesIn(pre, ".prx");
    for (const archive of archives) {
        const inside = new Map<string, Buffer>();
        try {
            for (const [entry, data] of prx.entries(join(pre, archive), (n) => /\.(tex|scn|col)\.xbx$/i.test(n))) {
                inside.set(entry.replaceAll("\\", "/").toLowerCase(), data);
            }
        } catch {
            continue;
        }
        for (const [name, data] of inside) {
            if (isCollision(name)) collisions.set(name, () => data);
            if (!keep(name)) continue;
            const scn = inside.get(beside(name, "scn"));
            found.set(name, {
                name,
                tex: () => data,
                scn: () => scn ?? read(loose.get(beside(name, "scn"))),
                col: () => collisions.get(beside(name, "col"))?.() ?? null,
                folder: "Data",
            });
        }
    }
    for (const overlay of dataOverlays(root)) {
        const levelsFolder = join(root, overlay, "levels");
        const files = new Map<string, string>();
        for (const path of walk(levelsFolder)) {
            files.set(relative(join(root, overlay), path).replaceAll("\\", "/").toLowerCase(), path);
        }
        for (const [name, path] of files) {
            if (isCollision(name)) collisions.set(name, () => readFileSync(path));
            if (!keep(name)) continue;
            found.set(name, {
                name,
                tex: () => readFileSync(path),
                scn: () => read(files.get(beside(name, "scn"))),
                col: () => collisions.get(beside(name, "col"))?.() ?? null,
                folder: overlay,
            });
        }
    }
    return [...found.values()].sort((a, b) => a.name.localeCompare(b.name));
}
