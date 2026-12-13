// NOT ORIGINAL - tools/career_audit.ts: its file classes and, with the main install's converted careers (read only;
// skipped without them; THUG2_CAREERS_GAME names another game folder), that every source global gets one class.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { audit, CATEGORIES, category, DEFAULT_GAME, engineNames, readCareersOf } from "./career_audit.ts";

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
        assert.ok(a.trickSetFields > 0, `${c.id}: the trick set is read`);
    }
});
