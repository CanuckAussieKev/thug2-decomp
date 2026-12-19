// NOT ORIGINAL - unpack_game.ts: a converter's staged source-game scripts (careers/<id>.json's trick_set.scripts) are
// not THUG2 scripts to unpack (round BATCH7).
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, sep } from "node:path";
import { test } from "node:test";
import { careerSourceScripts } from "./unpack_game.ts";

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
