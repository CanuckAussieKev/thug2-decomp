// NOT ORIGINAL - (round PHYSDIFF) the pipeline's names of the source engines' code differences (career_physics.ts
// ENGINE_DIFFERENCES, what a career's physics.engine may name) are the engine's (src/game/rider/career_physics.cpp
// kDifferenceNames, in career_physics.h EngineDifference's order): a flag the engine doesn't know would be ignored.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { MOVES } from "./pipeline/menu_level/career_moves.ts";
import { ENGINE_DIFFERENCES } from "./pipeline/menu_level/career_physics.ts";

test("the pipeline's engine differences are the engine's, in its order", () => {
    const cpp = readFileSync(join(import.meta.dirname, "..", "src", "game", "rider", "career_physics.cpp"), "utf8");
    const table = /kDifferenceNames = \{\{([^}]*)\}\};/.exec(cpp);
    assert.ok(table, "kDifferenceNames not found in career_physics.cpp");
    const names = [...(table[1] ?? "").matchAll(/"([a-z_]+)"/g)].map((m) => m[1]);
    assert.deepEqual(names, [...ENGINE_DIFFERENCES]);
    const header = readFileSync(join(import.meta.dirname, "..", "src", "game", "rider", "career_physics.h"), "utf8");
    const kinds = /enum class EngineDifference : uint8_t \{([\s\S]*?)\};/.exec(header);
    assert.ok(kinds, "EngineDifference not found in career_physics.h");
    const count = [...(kinds[1] ?? "").matchAll(/^\s+k[A-Za-z]+,/gm)].filter((m) => !m[0].includes("kCount")).length;
    assert.equal(count, names.length);
});

// (round PHYS3) the moves the engine refuses at their start point (career_moves.ts refusal "engine") are the engine's
// Move names (src/game/skate/career_moves.cpp kMoveNames), in its order: a move the engine doesn't know is never refused.
test("the pipeline's engine-refused moves are the engine's, in its order", () => {
    const cpp = readFileSync(join(import.meta.dirname, "..", "src", "game", "skate", "career_moves.cpp"), "utf8");
    const table = /kMoveNames = \{([^}]*)\};/.exec(cpp);
    assert.ok(table, "kMoveNames not found in career_moves.cpp");
    const names = [...(table[1] ?? "").matchAll(/"([a-z_]+)"/g)].map((m) => m[1]);
    assert.deepEqual(
        names,
        MOVES.filter((m) => m.refusal === "engine").map((m) => m.move),
    );
});
