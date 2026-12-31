import assert from "node:assert/strict";
import { test } from "node:test";
import { decodePng, encodePng } from "./png.ts";

test("png: written and read back", () => {
    const rgba = Uint8Array.from({ length: 5 * 3 * 4 }, (_, i) => (i * 37) & 0xff);
    const back = decodePng(encodePng(5, 3, rgba));
    assert.equal(back.width, 5);
    assert.deepEqual([...back.data], [...rgba]);
});
