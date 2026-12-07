// NOT ORIGINAL - the hardening of our Windows binaries, read from their PE headers (round NETSEC): ASLR (dynamic base,
// a 64-bit binary's high-entropy addresses), DEP (NX compatible), Control Flow Guard, the /GS stack cookie (the load
// configuration's security cookie), a 32-bit binary's registered exception handlers (/SAFESEH) and no section both
// writable and executable. The build runs it on the exe and the level editor plugin after each link (src/app,
// src/editor CMakeLists.txt) and fails when one is missing - so a flag can't be lost (CMakeLists.txt "Hardening").
//
//   node tools/hardening.ts <binary>...        (exit 1 and the missing flags when one isn't hardened)

import { readFileSync } from "node:fs";
import { basename } from "node:path";

const DLL_HIGH_ENTROPY_VA = 0x0020;
const DLL_DYNAMIC_BASE = 0x0040;
const DLL_NX_COMPAT = 0x0100;
const DLL_NO_SEH = 0x0400;
const DLL_GUARD_CF = 0x4000;
const SCN_MEM_EXECUTE = 0x20000000;
const SCN_MEM_WRITE = 0x80000000;
const MACHINE_I386 = 0x014c;
const MACHINE_AMD64 = 0x8664;
const LOAD_CONFIG_DIRECTORY = 10;

export interface Hardening {
    machine: "x86" | "x64" | "other";
    dynamicBase: boolean;
    highEntropy: boolean;
    nx: boolean;
    guardCf: boolean;
    guardCfFunctions: number;
    securityCookie: boolean;
    safeSeh: boolean; // registered handlers, or no handlers at all (NO_SEH); x64: always (table-based unwinding)
    writableExecutableSections: string[];
}

/** The hardening a PE image's headers declare. Throws on what isn't a PE image. */
export function readHardening(image: Uint8Array): Hardening {
    const view = new DataView(image.buffer, image.byteOffset, image.byteLength);
    if (view.getUint16(0, true) !== 0x5a4d) throw new Error("not an MZ image");
    const pe = view.getUint32(0x3c, true);
    if (view.getUint32(pe, true) !== 0x00004550) throw new Error("no PE signature");
    const coff = pe + 4;
    const machineCode = view.getUint16(coff, true);
    const sectionCount = view.getUint16(coff + 2, true);
    const optionalSize = view.getUint16(coff + 16, true);
    const optional = coff + 20;
    const magic = view.getUint16(optional, true);
    const is64 = magic === 0x20b;
    if (!is64 && magic !== 0x10b) throw new Error("unknown optional header");
    const dllCharacteristics = view.getUint16(optional + 70, true);
    const directories = optional + (is64 ? 112 : 96);
    const loadConfigRva = view.getUint32(directories + LOAD_CONFIG_DIRECTORY * 8, true);
    const sections = optional + optionalSize;
    const writableExecutableSections: string[] = [];
    let loadConfig = -1;
    for (let i = 0; i < sectionCount; ++i) {
        const at = sections + i * 40;
        const name = new TextDecoder().decode(image.subarray(at, at + 8)).replace(/\0+$/, "");
        const virtualSize = view.getUint32(at + 8, true);
        const virtualAddress = view.getUint32(at + 12, true);
        const rawPointer = view.getUint32(at + 20, true);
        const characteristics = view.getUint32(at + 36, true);
        if ((characteristics & SCN_MEM_EXECUTE) !== 0 && (characteristics & SCN_MEM_WRITE) >>> 0 !== 0) {
            writableExecutableSections.push(name);
        }
        if (loadConfigRva >= virtualAddress && loadConfigRva < virtualAddress + virtualSize) {
            loadConfig = rawPointer + (loadConfigRva - virtualAddress);
        }
    }
    let securityCookie = false;
    let seHandlerTable = 0;
    let guardCfFunctions = 0;
    if (loadConfig >= 0) {
        const size = view.getUint32(loadConfig, true);
        const field64 = (offset: number) => (size > offset ? Number(view.getBigUint64(loadConfig + offset, true)) : 0);
        const field32 = (offset: number) => (size > offset ? view.getUint32(loadConfig + offset, true) : 0);
        if (is64) {
            securityCookie = field64(88) !== 0;
            guardCfFunctions = field64(136);
        } else {
            securityCookie = field32(60) !== 0;
            seHandlerTable = field32(64);
            guardCfFunctions = field32(84);
        }
    }
    const machine = machineCode === MACHINE_AMD64 ? "x64" : machineCode === MACHINE_I386 ? "x86" : "other";
    return {
        machine,
        dynamicBase: (dllCharacteristics & DLL_DYNAMIC_BASE) !== 0,
        highEntropy: (dllCharacteristics & DLL_HIGH_ENTROPY_VA) !== 0,
        nx: (dllCharacteristics & DLL_NX_COMPAT) !== 0,
        guardCf: (dllCharacteristics & DLL_GUARD_CF) !== 0,
        guardCfFunctions,
        securityCookie,
        safeSeh: is64 || (dllCharacteristics & DLL_NO_SEH) !== 0 || seHandlerTable !== 0,
        writableExecutableSections,
    };
}

/** What a binary of ours lacks (empty: hardened). */
export function missingHardening(h: Hardening): string[] {
    const missing: string[] = [];
    if (!h.dynamicBase) missing.push("ASLR (/DYNAMICBASE)");
    if (h.machine === "x64" && !h.highEntropy) missing.push("high-entropy ASLR (/HIGHENTROPYVA)");
    if (!h.nx) missing.push("DEP (/NXCOMPAT)");
    if (!h.guardCf) missing.push("Control Flow Guard (/guard:cf)");
    if (!h.securityCookie) missing.push("the /GS stack cookie");
    if (!h.safeSeh) missing.push("registered exception handlers (/SAFESEH)");
    for (const name of h.writableExecutableSections) missing.push(`no writable code (section ${name})`);
    return missing;
}

function main(files: string[]): number {
    let failed = 0;
    for (const file of files) {
        const missing = missingHardening(readHardening(readFileSync(file)));
        if (missing.length > 0) {
            ++failed;
            console.error(`hardening: ${basename(file)} lacks ${missing.join(", ")}`);
        }
    }
    return failed === 0 ? 0 : 1;
}

if (import.meta.main) {
    process.exitCode = main(process.argv.slice(2));
}
