// NOT ORIGINAL - a game folder's .qb scripts as the tools see them: thug2-level-converter-core's qbts/game_files.ts
// (every version of each file the game may load, where the game's Data is, the trigger data of the game's files) with
// the binary patch the game applies to a file as it loads it - PartyMod's keyboard.qb (src/engine/script/patched.cpp),
// kept by the pipeline (tools/pipeline/menu_level/partymod_keyboard.bps). Used by unpack_game.ts, sync_scripts.ts,
// script_check.ts and the type tools.
import { existsSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import * as files from "thug2-level-converter-core/level_port/qbts/game_files.ts";
import type { TriggerData } from "thug2-level-converter-core/level_port/qbts/trigger_data.ts";

export type { QbVersion } from "thug2-level-converter-core/level_port/qbts/game_files.ts";
export { gameRoot, overlayFolders, unpatchedOrigin } from "thug2-level-converter-core/level_port/qbts/game_files.ts";

// The patched scripts (patched.cpp's register_patch) and their patches.
const PATCH_FILES: Record<string, string> = {
    "scripts\\engine\\menu\\keyboard.qb": join(
        dirname(fileURLToPath(import.meta.url)),
        "..",
        "pipeline",
        "menu_level",
        "partymod_keyboard.bps",
    ),
};

// The game's script patches (game_files.ts ScriptPatches), those whose patch file is there.
export function scriptPatches(): files.ScriptPatches {
    const out: files.ScriptPatches = {};
    for (const [name, path] of Object.entries(PATCH_FILES)) if (existsSync(path)) out[name] = readFileSync(path);
    return out;
}

export const qbVersions = (root: string): files.QbVersion[] => files.qbVersions(root, scriptPatches());

// The bytes the game runs for game file `name` read as `bytes` (its patch applied when it is the file it was made for).
export const scriptBytes = (name: string, bytes: Buffer): Buffer => files.scriptBytes(name, bytes, scriptPatches());

// The trigger data of a game folder's files (qbVersions).
export const gameTriggerData = (folder: string): TriggerData => files.gameTriggerData(folder, scriptPatches());
