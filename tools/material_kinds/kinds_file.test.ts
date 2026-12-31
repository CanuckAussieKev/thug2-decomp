import assert from "node:assert/strict";
import { test } from "node:test";
import {
    contentHash,
    contentHashReference,
    ENTRY_SIZE,
    FLAG_MODEL,
    FLAG_STRANDS_U,
    HEADER_SIZE,
    type KindEntry,
    meanAlbedoByte,
    meanAlbedoOf,
    readKinds,
    writeKinds,
} from "./kinds_file.ts";

// The same sample as src/tests/format_check_kinds.cpp (its kSampleFileHash is this file's hash).
const SAMPLE: KindEntry[] = [
    { checksum: 0x1234abcd, contentHash: 0x0102030405060708n, kind: "concrete_smooth", flags: 0, meanAlbedo: 0.25 },
    {
        checksum: 0xfeedf00d,
        contentHash: 0xa0b0c0d0e0f00010n,
        kind: "hair",
        flags: FLAG_MODEL | FLAG_STRANDS_U,
        meanAlbedo: 0,
    },
];
const SAMPLE_FILE_HASH = 0xc789180b2d9974a2n;

test("content hash: FNV-1a 64's published values", () => {
    assert.equal(contentHash(new Uint8Array(0)), 0xcbf29ce484222325n);
    assert.equal(contentHash(Buffer.from("a")), 0xaf63dc4c8601ec8cn);
    assert.equal(contentHash(Buffer.from("foobar")), 0x85944171f73967e8n);
});

test("content hash: the fast form is the BigInt one on random bytes", () => {
    let seed = 12345;
    const random = Uint8Array.from({ length: 4096 }, () => {
        seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
        return seed >>> 24;
    });
    for (const length of [1, 7, 64, 4096]) {
        assert.equal(contentHash(random.subarray(0, length)), contentHashReference(random.subarray(0, length)));
    }
});

test("the file: the C++ check's sample bytes, read back", () => {
    const file = writeKinds(SAMPLE);
    assert.equal(file.length, HEADER_SIZE + 2 * ENTRY_SIZE);
    assert.equal(contentHash(file), SAMPLE_FILE_HASH, `hash ${contentHash(file).toString(16)}`);
    const back = readKinds(file);
    assert.equal(back.length, 2);
    assert.equal(back[0]!.checksum, 0x1234abcd);
    assert.equal(back[0]!.contentHash, 0x0102030405060708n);
    assert.equal(back[0]!.kind, "concrete_smooth");
    assert.equal(back[0]!.flags, 0);
    assert.ok(Math.abs(back[0]!.meanAlbedo - 0.25) < 0.002);
    assert.deepEqual(back[1], SAMPLE[1]);
});

test("the file: broken ones refused", () => {
    const file = writeKinds(SAMPLE);
    assert.throws(() => readKinds(file.subarray(0, file.length - 1)));
    const other = Buffer.from(file);
    other[0] = 0;
    assert.throws(() => readKinds(other));
});

test("the mean albedo (round MATALB) as its sRGB-encoded byte - format_check_kinds.cpp's", () => {
    assert.equal(meanAlbedoByte(0.25), 137);
    assert.equal(meanAlbedoByte(0), 0);
    assert.equal(meanAlbedoByte(1e-6), 1);
    assert.equal(meanAlbedoByte(1), 255);
    assert.ok(Math.abs(meanAlbedoOf(137) - 0.25) < 0.002);
});
