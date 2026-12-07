// NOT ORIGINAL - tools/hardening.ts reads the flags right: a made-up PE header with each flag taken away in turn.
// (The build runs hardening.ts on the real exe and plugin after each link.)

import assert from "node:assert/strict";
import { test } from "node:test";

import { missingHardening, readHardening } from "./hardening.ts";

interface Shape {
    is64: boolean;
    dllCharacteristics: number;
    cookie: boolean;
    seHandlers: boolean;
    sectionFlags: number;
}

// An MZ / PE image: one section holding the load configuration.
function image(shape: Shape): Uint8Array {
    const bytes = new Uint8Array(0x800);
    const view = new DataView(bytes.buffer);
    view.setUint16(0, 0x5a4d, true);
    const pe = 0x80;
    view.setUint32(0x3c, pe, true);
    view.setUint32(pe, 0x00004550, true);
    const coff = pe + 4;
    view.setUint16(coff, shape.is64 ? 0x8664 : 0x014c, true);
    view.setUint16(coff + 2, 1, true);
    const optionalSize = shape.is64 ? 240 : 224;
    view.setUint16(coff + 16, optionalSize, true);
    const optional = coff + 20;
    view.setUint16(optional, shape.is64 ? 0x20b : 0x10b, true);
    view.setUint16(optional + 70, shape.dllCharacteristics, true);
    const directories = optional + (shape.is64 ? 112 : 96);
    const loadConfigRva = 0x1000;
    view.setUint32(directories + 10 * 8, loadConfigRva, true);
    const section = optional + optionalSize;
    bytes.set(new TextEncoder().encode(".rdata"), section);
    view.setUint32(section + 8, 0x200, true); // virtual size
    view.setUint32(section + 12, 0x1000, true); // virtual address
    view.setUint32(section + 20, 0x400, true); // raw pointer
    view.setUint32(section + 36, shape.sectionFlags, true);
    const config = 0x400;
    view.setUint32(config, shape.is64 ? 0x140 : 0xc0, true);
    if (shape.is64) {
        if (shape.cookie) view.setBigUint64(config + 88, 0x140001000n, true);
        view.setBigUint64(config + 136, 12n, true);
    } else {
        if (shape.cookie) view.setUint32(config + 60, 0x401000, true);
        if (shape.seHandlers) view.setUint32(config + 64, 0x402000, true);
        view.setUint32(config + 84, 12, true);
    }
    return bytes;
}

const HARDENED = 0x0020 | 0x0040 | 0x0100 | 0x4000;
const READ_ONLY = 0x40000000;

test("a hardened x64 image and x86 image lack nothing", () => {
    for (const is64 of [true, false]) {
        const h = readHardening(
            image({ is64, dllCharacteristics: HARDENED, cookie: true, seHandlers: true, sectionFlags: READ_ONLY }),
        );
        assert.deepEqual(missingHardening(h), []);
        assert.equal(h.guardCfFunctions, 12);
    }
});

test("each missing flag is reported", () => {
    const cases: [Partial<Shape>, boolean, string][] = [
        [{ dllCharacteristics: HARDENED & ~0x0040 }, true, "ASLR (/DYNAMICBASE)"],
        [{ dllCharacteristics: HARDENED & ~0x0020 }, true, "high-entropy ASLR (/HIGHENTROPYVA)"],
        [{ dllCharacteristics: HARDENED & ~0x0100 }, true, "DEP (/NXCOMPAT)"],
        [{ dllCharacteristics: HARDENED & ~0x4000 }, false, "Control Flow Guard (/guard:cf)"],
        [{ cookie: false }, true, "the /GS stack cookie"],
        [{ seHandlers: false }, false, "registered exception handlers (/SAFESEH)"],
        [{ sectionFlags: 0x20000000 | 0x80000000 }, true, "no writable code (section .rdata)"],
    ];
    for (const [change, is64, expected] of cases) {
        const shape: Shape = {
            is64,
            dllCharacteristics: HARDENED,
            cookie: true,
            seHandlers: true,
            sectionFlags: READ_ONLY,
            ...change,
        };
        assert.deepEqual(missingHardening(readHardening(image(shape))), [expected]);
    }
});

test("an x86 image without high-entropy ASLR or SEH handlers (NO_SEH) is still hardened", () => {
    const h = readHardening(
        image({
            is64: false,
            dllCharacteristics: (HARDENED & ~0x0020) | 0x0400,
            cookie: true,
            seHandlers: false,
            sectionFlags: READ_ONLY,
        }),
    );
    assert.deepEqual(missingHardening(h), []);
});
