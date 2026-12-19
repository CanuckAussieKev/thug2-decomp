// NOT ORIGINAL - tests of tools/game/goal_cameras.ts's pure parts (no game data).

import assert from "node:assert/strict";
import { test } from "node:test";
import { cameraPosition, scriptKeys } from "./goal_cameras.ts";

// A one-bone float-key camera: header, the count pair (u8, or i16 with 0x400000), one rotation and one translation key.
function camera(wide: boolean, pos: [number, number, number]): Buffer {
    const header = Buffer.alloc(28);
    header.writeUInt32LE(1, 0);
    header.writeUInt32LE((0x1e000000 | (wide ? 0x400000 : 0)) >>> 0, 4);
    header.writeUInt32LE(1, 12);
    header.writeUInt32LE(1, 16);
    header.writeUInt32LE(1, 20);
    const counts = wide ? Buffer.from([1, 0, 1, 0]) : Buffer.from([1, 1]);
    const keys = Buffer.alloc(32);
    keys.writeFloatLE(0.14, 4);
    keys.writeFloatLE(pos[0], 20);
    keys.writeFloatLE(pos[1], 24);
    keys.writeFloatLE(pos[2], 28);
    return Buffer.concat([header, counts, keys]);
}

test("cameraPosition reads the first translation key after u8 and i16 counts", () => {
    for (const wide of [false, true]) {
        const p = cameraPosition(camera(wide, [-912.5, -485.75, 1438]));
        assert.deepEqual(p, [-912.5, -485.75, 1438], `wide ${wide}`);
    }
});

test("cameraPosition refuses what isn't a float-key camera", () => {
    assert.equal(cameraPosition(Buffer.alloc(10)), null);
    const notFloat = camera(false, [1, 2, 3]);
    notFloat.writeUInt32LE(0x0e000000, 4);
    assert.equal(cameraPosition(notFloat), null);
    assert.equal(cameraPosition(camera(false, [1, 2, 3]).subarray(0, 50)), null);
});

// (round WINCAM) The camera with custom keys after its keys: [kind, value] each, 16 bytes.
function keyed(wide: boolean, custom: [number, number][]): Buffer {
    const base = camera(wide, [1, 2, 3]);
    base.writeUInt32LE(custom.length, 24);
    return Buffer.concat([
        base,
        ...custom.map(([kind, value]) => {
            const k = Buffer.alloc(16);
            k.writeUInt32LE(kind, 4);
            k.writeUInt32LE(16, 8);
            k.writeUInt32LE(value, 12);
            return k;
        }),
    ]);
}

test("scriptKeys: the kind-4 custom keys' scripts, after u8 and i16 counts (round WINCAM)", () => {
    for (const wide of [false, true]) {
        assert.deepEqual(
            scriptKeys(
                keyed(wide, [
                    [1, 0x3fa0d97c],
                    [4, 0x2542ea95],
                ]),
            ),
            [0x2542ea95],
        );
    }
    assert.deepEqual(scriptKeys(keyed(false, [[1, 0]])), []);
    assert.deepEqual(scriptKeys(Buffer.alloc(10)), []);
});
