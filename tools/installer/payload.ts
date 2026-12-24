// NOT ORIGINAL - the files of our build that go into an install: tools/game/game_exe.ps1's $DeployedFiles and
// $DeployedFolders (payload.test.ts compares the two lists, so a file added there is noticed here). The payload is a
// folder holding a build's output (thug2-decomp.exe and its DLLs beside it, plugins\, editor-tools\).

import * as fs from "node:fs";
import * as path from "node:path";

export const LAUNCH_EXE = "thug2-decomp.exe";

// Retired: not in an install any more (the old proxy DLL, the separate editor exe).
export const RETIRED = ["dinput8.dll", "thug2-editor.exe", "thug2-editor.pdb"];
// Debug symbols: only with --with-pdb.
export const SYMBOLS = ["thug2-decomp.pdb", "plugins/thug2-level-editor.pdb"];

export const PAYLOAD_FILES: readonly string[] = [
    LAUNCH_EXE,
    ...SYMBOLS,
    "plugins/thug2-level-editor.dll",
    "plugins/editor_text_en.txt", // (the level editor's text - the table a translation starts from: tools/editor_text.ts)
    "d3dx9_43.dll",
    "SDL3.dll",
    "gamecontrollerdb.txt",
    "avutil-59.dll",
    "avcodec-61.dll",
    "avformat-61.dll",
    "swscale-8.dll",
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "msvcp140.dll",
    "amd_fidelityfx_loader_vk.dll",
    "amd_fidelityfx_upscaler_vk.dll",
    "amd_fidelityfx_license.md",
    "sl.interposer.dll",
    "sl.common.dll",
    "sl.dlss.dll",
    "sl.dlss_d.dll",
    "nvngx_dlss.dll",
    "nvngx_dlssd.dll",
    "nvngx_dlss.license.txt",
    "streamline_license.txt",
    "amd_fidelityfx_framegeneration_vk.dll",
    "sl.dlss_g.dll",
    "sl.reflex.dll",
    "sl.pcl.dll",
    "nvngx_dlssg.dll",
    "NvLowLatencyVk.dll",
    "reflex.license.txt",
];

// Folders copied whole (the old one removed first). The levels' light files are the lights step's.
export const PAYLOAD_FOLDERS: readonly string[] = ["editor-tools"];

export interface PayloadFile {
    rel: string;
    size: number;
    mtimeMs: number;
}

// The folder with the build in it: `folder` itself or its Game folder; null when there is no thug2-decomp.exe.
export function findPayload(folder: string): string | null {
    for (const dir of [folder, path.join(folder, "Game")]) {
        if (fs.existsSync(path.join(dir, LAUNCH_EXE))) return dir;
    }
    return null;
}

function walk(dir: string, rel: string, out: PayloadFile[]): void {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const r = `${rel}/${e.name}`;
        if (e.isDirectory()) walk(path.join(dir, e.name), r, out);
        else if (e.isFile()) {
            const st = fs.statSync(path.join(dir, e.name));
            out.push({ rel: r, size: st.size, mtimeMs: st.mtimeMs });
        }
    }
}

// The payload's files that are there, sorted.
export function listPayload(payload: string, withPdb: boolean): PayloadFile[] {
    const out: PayloadFile[] = [];
    for (const rel of PAYLOAD_FILES) {
        if (!withPdb && SYMBOLS.includes(rel)) continue;
        const full = path.join(payload, ...rel.split("/"));
        if (!fs.existsSync(full)) continue;
        const st = fs.statSync(full);
        out.push({ rel, size: st.size, mtimeMs: st.mtimeMs });
    }
    for (const folder of PAYLOAD_FOLDERS) {
        const full = path.join(payload, folder);
        if (fs.existsSync(full)) walk(full, folder, out);
    }
    return out.sort((a, b) => (a.rel < b.rel ? -1 : 1));
}
