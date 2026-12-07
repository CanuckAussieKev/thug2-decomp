// NOT ORIGINAL - thug2-decomp.ini written from the choices: the keys the install's own steps need ([features] ts_scripts
// after the unpack, hd_ui, thaw_bmx) and the settings object the player (or the game's recommendation, a
// later round) gives; the settings win.

import { setIniValue } from "../game/workspace_ini.ts";
import type { Choices } from "./types.ts";

export type IniKeys = Record<string, Record<string, string>>;

export function wantedIni(c: Choices): IniKeys {
    const wanted: IniKeys = {};
    const put = (section: string, key: string, value: string): void => {
        const s = wanted[section] ?? {};
        s[key] = value;
        wanted[section] = s;
    };
    if (c.unpack) put("features", "ts_scripts", "1");
    put("features", "hd_ui", c.uiUpscale ? "1" : "0");
    // (no anteara_mod line: Anteara Mod is always in the overlay and the game's default decides; the player toggles it)
    if (c.thawBmx) put("features", "thaw_bmx", "1");
    for (const [section, keys] of Object.entries(c.settings))
        for (const [k, v] of Object.entries(keys)) put(section, k, v);
    return wanted;
}

export function applyIni(text: string, wanted: IniKeys): string {
    let out = text;
    for (const [section, keys] of Object.entries(wanted))
        for (const [key, value] of Object.entries(keys)) out = setIniValue(out, section, key, value);
    return out;
}

// The value of key in [section] (null: not there).
export function iniValue(text: string, section: string, key: string): string | null {
    let current = "";
    for (const raw of text.split(/\r?\n/)) {
        const line = raw.trim();
        const h = /^\[(.+)\]$/.exec(line);
        if (h) {
            current = h[1]!.trim().toLowerCase();
            continue;
        }
        const eq = line.indexOf("=");
        if (current === section.toLowerCase() && eq > 0 && line.slice(0, eq).trim().toLowerCase() === key.toLowerCase())
            return line.slice(eq + 1).trim();
    }
    return null;
}

export function iniHasAll(text: string, wanted: IniKeys): boolean {
    return Object.entries(wanted).every(([s, keys]) =>
        Object.entries(keys).every(([k, v]) => iniValue(text, s, k) === v),
    );
}
