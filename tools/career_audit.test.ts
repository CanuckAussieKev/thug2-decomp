// NOT ORIGINAL - tools/career_audit.ts: its file classes and, with the main install's converted careers (read only;
// skipped without them; THUG2_CAREERS_GAME names another game folder), that every source global gets one class.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { checksum, Name, Struct } from "thug2-level-converter-core/level_port/qb.ts";
import { audit, CATEGORIES, category, DEFAULT_GAME, engineNames, readCareersOf, slotRefs } from "./career_audit.ts";

test("category: the source games' files by what they are", () => {
    assert.equal(category("tricks.qb"), "skater: tricks & states");
    assert.equal(category("grindscripts.qb"), "skater: tricks & states");
    assert.equal(category("bails.qb"), "skater: bails");
    assert.equal(category("skater_m_bails.qb"), "skater: bails");
    assert.equal(category("physics.qb"), "physics");
    assert.equal(category("goal_utilities.qb"), "goals");
    assert.equal(category("goal_horse.qb"), "goals");
    assert.equal(category("horse.qb"), "not career play");
    assert.equal(category("panelstuff.qb"), "HUD & messages");
    assert.equal(category("terrain.qb"), "sounds & terrain");
    assert.equal(category("sk4_pedanim.qb"), "peds");
    assert.equal(category("skater_profile.qb"), "profile, CAS & save");
    assert.equal(category("edit_tricks_menu.qb"), "menus");
    assert.equal(category("something_new.qb"), "other");
    assert.ok(CATEGORIES.every(([, re]) => !re.global));
});

test("slotRefs: the key combos a trick list's entries read, and nothing else they name", () => {
    const entry = (slot: string, trick: string): Struct =>
        new Struct([
            [new Name(checksum("Trigger")), new Struct([[null, new Name(checksum("Press"))]])],
            [new Name(checksum("TrickSlot")), new Name(checksum(slot))],
            [new Name(checksum("Params")), new Struct([[new Name(checksum("Name")), new Name(checksum(trick))]])],
        ]);
    const got = slotRefs([entry("Lip_TriangleUR", "Trick_A"), [entry("Lip_TriangleU", "Trick_B")]], new Set());
    assert.deepEqual([...got].sort(), [checksum("Lip_TriangleU"), checksum("Lip_TriangleUR")].sort());
});

test("engineNames: only names whose checksum the comment's text is", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "career_audit_test_"));
    try {
        fs.writeFileSync(
            path.join(dir, "a.cpp"),
            [
                "constexpr uint32_t kSkaterInit = 0xE740F458; // SkaterInit",
                "constexpr uint32_t kWrong = 0x12345678; // SkaterInit",
                'auto x = hash_from_text("OnGroundAi");',
            ].join("\n"),
        );
        const names = engineNames(dir);
        assert.equal(names.size, 2);
        assert.ok(names.has(0xe740f458));
    } finally {
        fs.rmSync(dir, { recursive: true, force: true });
    }
});

const GAME = process.env.THUG2_CAREERS_GAME ?? DEFAULT_GAME;
const careers = fs.existsSync(GAME) ? readCareersOf(GAME) : [];

test("audit: every source global of each converted career has one class", { skip: careers.length === 0 }, () => {
    const engine = engineNames();
    for (const c of careers) {
        const a = audit(GAME, c, engine);
        assert.ok(a.rows.length > 0, c.id);
        assert.equal(new Set(a.rows.map((r) => r.name.toLowerCase())).size, a.rows.length, `${c.id}: one row a name`);
        // (a career with a trick set - THUG1's has none: THUG2's tricks)
        if (c.json.trick_set !== undefined) assert.ok(a.trickSetFields > 0, `${c.id}: the trick set is read`);
        // (round GRINDMAP) every key combo Edit Tricks offers is one a trick list of the career reads
        for (const b of a.bindings) {
            assert.ok(b.offered > 0, `${c.id}: ${b.list} is read`);
            assert.deepEqual(b.unread, [], `${c.id}: ${b.list} - bindings the skater never uses`);
        }
    }
});
