// NOT ORIGINAL - unpack_game.ts: a converter's staged source-game scripts (careers/<id>.json's trick_set.scripts) are
// not THUG2 scripts to unpack (round BATCH7).
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, sep } from "node:path";
import { test } from "node:test";
import { careerSourceScripts, cutsceneLabel, cutsceneScript } from "./unpack_game.ts";

test("the careers' trick-set script folders are left out, nothing else", () => {
    const root = mkdtempSync(join(tmpdir(), "unpack-careers-"));
    try {
        const careers = join(root, "careers");
        mkdirSync(join(careers, "thps3_scripts"), { recursive: true });
        writeFileSync(
            join(careers, "thps3.json"),
            JSON.stringify({ id: "thps3", trick_set: { scripts: "thps3_scripts" } }),
        );
        // (round SRCDEFS: a career without a trick set names its source scripts so - THUG1's)
        writeFileSync(
            join(careers, "thug1.json"),
            JSON.stringify({ id: "thug1", source_scripts: { scripts: "thug1_scripts" } }),
        );
        writeFileSync(join(careers, "other.json"), JSON.stringify({ id: "other" }));
        writeFileSync(join(careers, "broken.json"), "{");
        assert.deepEqual(careerSourceScripts(root).sort(), [
            `${join(careers, "thps3_scripts").toLowerCase()}${sep}`,
            `${join(careers, "thug1_scripts").toLowerCase()}${sep}`,
        ]);
        assert.deepEqual(careerSourceScripts(join(root, "none")), []);
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});

// (round T1CUT) a cutscene's own script file: its .cut's asset of type 0x2BBEA5C3, made "<name's checksum>.ts" -
// the name the game loads it under (cutscene_package.cpp "%08x.qb")
test("a cutscene's script file is its bundle's qb asset, named by the cutscene's name", () => {
    const qb = Buffer.from([0x23, 0x16, 1, 2, 3, 4, 0]);
    const other = Buffer.from([9, 9, 9, 9]);
    const bundle = Buffer.alloc(8 + 32 + 4 + qb.length);
    bundle.writeUInt32LE(1, 0);
    bundle.writeUInt32LE(2, 4);
    const rows: [number, Buffer, number][] = [
        [40, other, 0x05ca1497],
        [44, qb, 0x2bbea5c3],
    ];
    rows.forEach(([offset, data, type], i) => {
        bundle.writeUInt32LE(offset, 8 + i * 16);
        bundle.writeUInt32LE(data.length, 12 + i * 16);
        bundle.writeUInt32LE(type, 20 + i * 16);
        data.copy(bundle, offset);
    });
    assert.deepEqual(cutsceneScript(bundle), qb);
    assert.equal(cutsceneScript(bundle.subarray(0, 8 + 16)), null);
    // (the game's checksum of the name, case-blind: NJ_01V's file is 677f7645.qb)
    assert.equal(cutsceneLabel("NJ_01V"), 0x677f7645);
    assert.equal(cutsceneLabel("nj_01v"), 0x677f7645);
});
