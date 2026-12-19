// NOT ORIGINAL - the ported THPS4 career's goal cameras against THPS4's own (round COMPCAM). For every THPS4 level's
// goals - each goal-adding script of the level's goal scripts (<L>_Scripts.qb, level_goals_<l>.qb) - its start_cam_anim /
// success_cam_anim:
//   - THPS4's camera: the asset its LoadCameras loads under that name, and the file in the level folder;
//   - its pose: the first key's position and where it looks (THPS4's camera .ska are in world space, the space
//     THUG2's level is in: THPS4's Position= nodes are written with z negated - core nodes.ts - its cameras as they are);
//   - the converted level: <stem>.ska.xbx in the overlay's level folder and the level's LoadCameras naming it (in the
//     level's .ts since round LEFTOUT34B - the career's before: either is looked in);
//   - the scene at the win: the objects the goal's goal_deactivate_script creates (`create name= / prefix=`). Both
//     games run a won goal's deactivate hook in the same frame as its success hook (a competition's deactivate first:
//     THPS4 0x004E4090, THUG2 ContestObjective::get_win), so whatever it creates stands in the success shot in THPS4 too;
//   - (round WINCAM) the scripts its script keys start (a custom key of kind 4 names a script the engine starts on the
//     camera at the key's frame - THPS4 0x0045D9A0, THUG2's ScriptKey): London's success cameras make their shot's
//     scene that way (G_COLLECT_CameraSuccessFrame0 -> Lon_CopperHat_Success), and whether the converted level (its
//     <l>.ts or <l>_career.ts, an unpacked overlay's) defines each.
//
//   node tools/game/goal_cameras.ts [--thps4 <data folder>] [--overlay <thug2-decomp-data>] [--json]
//
// Defaults: C:\Games\THPS4\Game\data and C:\Games\THUG2-3\thug2-decomp-data. Exit 1 when a camera THPS4 has is missing
// from the converted level, or a script its script keys start that THPS4 defines is.

import * as fs from "node:fs";
import * as path from "node:path";
import { parseArgs } from "node:util";
import { checksum, QbFile } from "thug2-level-converter-core/level_port/qb.ts";
import { helpFromHeader, isMain, runMain } from "thug2-level-converter-core/lib/cli.ts";

export interface GoalCamera {
    level: string;
    script: string; // the goal-adding script
    key: "start_cam_anim" | "success_cam_anim";
    asset: string;
    file: string | null; // THPS4's camera file (null: its LoadCameras doesn't load it, or the file is missing)
    position: [number, number, number] | null;
    converted: boolean; // <stem>.ska.xbx in the overlay and the level's (or career's) LoadCameras names it
    createdAtWin: string[]; // what the goal's deactivate hook creates (name= / prefix=)
    // (round WINCAM) the scripts its script keys start: whether THPS4 defines it, and the converted level does
    scriptKeys: { name: string; inThps4: boolean; converted: boolean }[];
}

const KEYS = ["start_cam_anim", "success_cam_anim"] as const;

// The first translation key of a THPS4 camera .ska (float keys: 28-byte header, the per-bone u8 / i16 count pairs,
// rotation keys then translation keys, 16 bytes each: time, x, y, z).
export function cameraPosition(data: Buffer): [number, number, number] | null {
    if (data.length < 28 || !(data.readUInt32LE(4) & 0x10000000)) return null;
    const bones = data.readUInt32LE(12);
    const rotationKeys = data.readUInt32LE(16);
    const wide = (data.readUInt32LE(4) & 0x400000) !== 0;
    const at = 28 + bones * (wide ? 4 : 2) + rotationKeys * 16;
    if (at + 16 > data.length) return null;
    return [data.readFloatLE(at + 4), data.readFloatLE(at + 8), data.readFloatLE(at + 12)];
}

// The scripts of a THPS4 camera's script keys: the custom keys after the keys (the header's count at +24) - each an
// i32 frame, a u32 kind, the key's size in bytes (its 12-byte header included), then its data; kind 4 a script's name.
export function scriptKeys(data: Buffer): number[] {
    if (data.length < 28 || !(data.readUInt32LE(4) & 0x10000000)) return [];
    const bones = data.readUInt32LE(12);
    const wide = (data.readUInt32LE(4) & 0x400000) !== 0;
    let at = 28 + bones * (wide ? 4 : 2) + (data.readUInt32LE(16) + data.readUInt32LE(20)) * 16;
    const out: number[] = [];
    for (let i = data.readUInt32LE(24); i > 0 && at + 12 <= data.length; i--) {
        const size = data.readUInt32LE(at + 8);
        if (size < 12) break;
        if (data.readUInt32LE(at + 4) === 4 && at + 16 <= data.length) out.push(data.readUInt32LE(at + 12));
        at += size;
    }
    return out;
}

// A file in a folder, its name's case ignored; with `cut`, also a long name cut short as THPS4's install cuts them (to
// 29-30 characters: G_COLLECT_CameraSuccessska.da, G_COUNTERCOMBO_CameraSuccess.s).
function findFile(folder: string, name: string, cut = false): string | null {
    if (!fs.existsSync(folder)) return null;
    const lower = name.toLowerCase();
    const files = fs.readdirSync(folder);
    const hit =
        files.find((f) => f.toLowerCase() === lower) ??
        (cut ? files.find((f) => f.length >= 29 && lower.startsWith(f.toLowerCase())) : undefined);
    return hit === undefined ? null : path.join(folder, hit);
}

// A script body's tokens as [type, payload] (no line breaks).
function body(file: QbFile, name: number): [number, Buffer][] {
    return (file.scripts.get(name) ?? []).flat();
}
function nameAt(tok: [number, Buffer] | undefined): number | null {
    return tok !== undefined && tok[0] === 0x16 ? tok[1].readUInt32LE(0) : null;
}
function stringAt(tok: [number, Buffer] | undefined): string | null {
    if (tok === undefined || (tok[0] !== 0x1b && tok[0] !== 0x1c)) return null;
    return tok[1].toString("latin1").replace(/\0$/, "");
}
// `key = value` pairs of a token run: the value token after each key's name and the equals.
function valuesOf(toks: [number, Buffer][], key: number): [number, Buffer][] {
    return keyIndexes(toks, key).map((i) => toks[i + 2]!);
}
function keyIndexes(toks: [number, Buffer][], key: number): number[] {
    const out: number[] = [];
    for (let i = 0; i + 2 < toks.length; i++) if (nameAt(toks[i]) === key && toks[i + 1]![0] === 0x07) out.push(i);
    return out;
}
// The tokens of the outermost struct ({ 0x03 ... 0x04 }) around token `at` - a goal's parameters (a script adding
// several goals - the Zoo's - has one struct per goal); the whole run when it isn't in one.
function goalStruct(toks: [number, Buffer][], at: number): [number, Buffer][] {
    let start = -1;
    let depth = 0;
    for (let i = 0; i < toks.length; i++) {
        const t = toks[i]![0];
        if (t === 0x03) {
            if (depth === 0) start = i;
            depth++;
        } else if (t === 0x04 && depth > 0) {
            depth--;
            if (depth === 0 && start <= at && at <= i) return toks.slice(start, i + 1);
        }
    }
    return toks;
}

// The assets a level's LoadCameras loads: asset name -> the path's file stem.
function loadCameras(file: QbFile): Map<number, string> {
    const out = new Map<number, string>();
    const loadAsset = checksum("LoadAsset");
    for (const line of file.scripts.get(checksum("LoadCameras")) ?? []) {
        const at = line.findIndex((t) => nameAt(t) === loadAsset);
        if (at < 0) continue;
        const pathText = line
            .slice(at + 1)
            .map(stringAt)
            .find((s) => s !== null);
        const asset = line
            .slice(at + 1)
            .map(nameAt)
            .find((n) => n !== null);
        if (pathText == null || asset == null) continue;
        out.set(
            asset,
            pathText
                .split(/[\\/]/)
                .at(-1)!
                .replace(/\.ska$/i, ""),
        );
    }
    return out;
}

// What a script creates: `create name=X` / `create prefix="X"` statements.
function creates(file: QbFile, script: number): string[] {
    const create = checksum("create");
    const out: string[] = [];
    for (const line of file.scripts.get(script) ?? []) {
        if (nameAt(line[0]) !== create) continue;
        for (const v of valuesOf(line, checksum("name"))) {
            const n = nameAt(v);
            if (n !== null) out.push(file.names.get(n) ?? n.toString(16));
        }
        for (const v of valuesOf(line, checksum("prefix"))) {
            const s = stringAt(v);
            if (s !== null) out.push(`${s}*`);
        }
    }
    return out;
}

export function audit(thps4Data: string, overlay: string): GoalCamera[] {
    const out: GoalCamera[] = [];
    const levelsDir = path.join(thps4Data, "levels");
    for (const levelFolder of fs.readdirSync(levelsDir)) {
        const folder = path.join(levelsDir, levelFolder);
        const level = levelFolder.toLowerCase();
        const levelQb = findFile(folder, `${level}.qb`);
        if (levelQb === null) continue;
        const goalFiles = [
            findFile(folder, `${level}_scripts.qb`),
            findFile(path.join(thps4Data, "scripts"), `level_goals_${level}.qb`),
        ]
            .filter((f): f is string => f !== null)
            .map((f) => new QbFile(fs.readFileSync(f), path.basename(f)));
        const cameras = loadCameras(new QbFile(fs.readFileSync(levelQb), path.basename(levelQb)));
        const careerTs = path.join(overlay, "levels", level, `${level}_career.ts`);
        const careerText = fs.existsSync(careerTs) ? fs.readFileSync(careerTs, "utf8") : "";
        // (the converted level's scripts: its .ts and the career's - an unpacked overlay's)
        const levelTs = path.join(overlay, "levels", level, `${level}.ts`);
        const scriptsText = careerText + (fs.existsSync(levelTs) ? fs.readFileSync(levelTs, "utf8") : "");
        // (every script THPS4 defines for the level: its level files and the shared script folder's)
        const thps4Files = [
            ...fs
                .readdirSync(folder)
                .filter((f) => /\.qb$/i.test(f))
                .map((f) => path.join(folder, f)),
            ...fs
                .readdirSync(path.join(thps4Data, "scripts"))
                .filter((f) => /\.qb$/i.test(f))
                .map((f) => path.join(thps4Data, "scripts", f)),
        ];
        let thps4Scripts: Map<number, string> | null = null;
        const thps4Script = (name: number): string | null => {
            if (thps4Scripts === null) {
                thps4Scripts = new Map();
                for (const f of thps4Files) {
                    const q = new QbFile(fs.readFileSync(f), path.basename(f));
                    for (const k of q.scripts.keys()) thps4Scripts.set(k, q.names.get(k) ?? "");
                }
            }
            return thps4Scripts.get(name) ?? null;
        };
        for (const file of goalFiles) {
            for (const [script] of file.scripts) {
                const toks = body(file, script);
                for (const key of KEYS) {
                    for (const at of keyIndexes(toks, checksum(key))) {
                        const asset = nameAt(toks[at + 2]);
                        const goal = goalStruct(toks, at);
                        const deactivate = valuesOf(goal, checksum("goal_deactivate_script"))
                            .map(nameAt)
                            .find((n) => n !== null);
                        const createdAtWin = deactivate == null ? [] : goalFiles.flatMap((f) => creates(f, deactivate));
                        if (asset === null) continue;
                        const assetName = file.names.get(asset) ?? asset.toString(16);
                        const stem = cameras.get(asset) ?? null;
                        const camFile =
                            stem === null
                                ? null
                                : (findFile(folder, `${stem}ska.dat`, true) ?? findFile(folder, `${stem}.ska`, true));
                        const converted =
                            stem !== null &&
                            findFile(path.join(overlay, "levels", level), `${stem}.ska.xbx`) !== null &&
                            new RegExp(`\\\\${stem}\\.ska"[^\\n]*\\b${assetName}\\b`, "i").test(scriptsText);
                        const keys = camFile === null ? [] : scriptKeys(fs.readFileSync(camFile));
                        const keyRows = keys.map((k) => {
                            const name = thps4Script(k);
                            const text = name || `#${k.toString(16).padStart(8, "0")}`;
                            return {
                                name: text,
                                inThps4: name !== null,
                                converted: name !== null && name !== "" && scriptsText.includes(`script("${name}"`),
                            };
                        });
                        out.push({
                            level,
                            script: file.names.get(script) ?? script.toString(16),
                            key,
                            asset: assetName,
                            file: camFile === null ? null : path.basename(camFile),
                            position: camFile === null ? null : cameraPosition(fs.readFileSync(camFile)),
                            converted,
                            createdAtWin: key === "success_cam_anim" ? createdAtWin : [],
                            scriptKeys: keyRows,
                        });
                    }
                }
            }
        }
    }
    return out;
}

function main(argv: string[]): number {
    const { values } = parseArgs({
        args: argv,
        options: { thps4: { type: "string" }, overlay: { type: "string" }, json: { type: "boolean" } },
    });
    const rows = audit(
        values.thps4 ?? "C:/Games/THPS4/Game/data",
        values.overlay ?? "C:/Games/THUG2-3/thug2-decomp-data",
    );
    // (only the cameras THPS4 has: a goal naming a camera its LoadCameras doesn't load showed none in THPS4 either)
    const missing = rows.filter((r) => r.file !== null && !r.converted);
    const keysMissing = rows.filter((r) => r.scriptKeys.some((k) => k.inThps4 && !k.converted));
    if (values.json) {
        console.log(JSON.stringify(rows, null, 1));
    } else {
        for (const r of rows) {
            const pos = r.position?.map((v) => v.toFixed(0)).join(",") ?? "-";
            const scene = r.createdAtWin.length ? ` created at the win: ${r.createdAtWin.join(" ")}` : "";
            const keyed = r.scriptKeys.length
                ? ` script keys: ${r.scriptKeys.map((k) => `${k.name} ${k.converted ? "converted" : k.inThps4 ? "MISSING" : "(not THPS4's)"}`).join(", ")}`
                : "";
            console.log(
                `${r.level} ${r.script} ${r.key}=${r.asset} ${r.file ?? "(not in THPS4's LoadCameras / files)"} at ${pos} ` +
                    `${r.file === null ? "" : r.converted ? "converted" : "MISSING"}${scene}${keyed}`,
            );
        }
        const withScene = rows.filter((r) => r.createdAtWin.length);
        console.log(
            `${rows.length} goal cameras (${rows.filter((r) => r.file !== null).length} THPS4 has), ` +
                `${missing.length} missing from the converted levels; ${withScene.length} success shots with objects ` +
                `the win's deactivate hook creates (THPS4's own order); ` +
                `${rows.filter((r) => r.scriptKeys.length).length} with script keys, ${keysMissing.length} with a ` +
                `script THPS4 defines missing from the converted level`,
        );
    }
    return missing.length || keysMissing.length ? 1 : 0;
}

if (isMain(import.meta.url)) {
    helpFromHeader(import.meta.url);
    await runMain(() => main(process.argv.slice(2)));
}
