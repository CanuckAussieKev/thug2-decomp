// NOT ORIGINAL - tools/careers_doc.ts: the left-out lists of docs/careers/differences.md, and (with the main install's
// converted careers - read only; skipped without them; THUG2_CAREERS_GAME names another game folder) that the page is
// current.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import { test } from "node:test";
import {
    type CareerRecord,
    DEFAULT_GAME,
    leftOutTable,
    PAGE,
    pageCareers,
    readCareers,
    updatePage,
} from "./careers_doc.ts";

const CAREER: CareerRecord = {
    id: "thps4",
    title: "THPS4 CAREER",
    game: "THPS4",
    left_out: [
        { what: "sch: AddMinigame_Timer x1", reason: "minigames | betting", source: "scripts/goal_utilities.qb" },
        { what: "sch: Sch_AddMinigame_Pong x1", reason: "minigames | betting", source: "levels/sch/sch_scripts.qb" },
        { what: "kon: AddGoal_Tour x1", reason: "the tour", source: "scripts/goal_utilities.qb" },
    ],
};

test("leftOutTable: one row per reason, its records and their files together, pipes escaped", () => {
    assert.equal(
        leftOutTable(CAREER),
        [
            "| Left out | Why | Where (the source game's files) |",
            "| --- | --- | --- |",
            "| sch: AddMinigame_Timer x1; sch: Sch_AddMinigame_Pong x1 | minigames \\| betting | scripts/goal_utilities.qb; levels/sch/sch_scripts.qb |",
            "| kon: AddGoal_Tour x1 | the tour | scripts/goal_utilities.qb |",
        ].join("\n"),
    );
    assert.equal(leftOutTable({ ...CAREER, left_out: [] }), "Nothing is left out.");
});

test("updatePage: only the marked blocks are made, the hand-written text kept; a career without a record kept", () => {
    const page = [
        "# Career differences",
        "## THPS4",
        "Hand-written.",
        "<!-- careers_doc: left_out thps4 -->",
        "old",
        "<!-- careers_doc: end -->",
        "## THUG1",
        "<!-- careers_doc: left_out thug1 -->",
        "not converted yet",
        "<!-- careers_doc: end -->",
        "",
    ].join("\n");
    const { page: made, missing } = updatePage(page, new Map([["thps4", CAREER]]));
    assert.deepEqual(missing, ["thug1"]);
    assert.ok(made.includes("Hand-written."));
    assert.ok(!made.includes("\nold\n"));
    assert.ok(made.includes("| kon: AddGoal_Tour x1 | the tour |"));
    assert.ok(made.includes("not converted yet"));
    // (made again: the same)
    assert.equal(updatePage(made, new Map([["thps4", CAREER]])).page, made);
});

test("the page: a section and a list for each ported career", () => {
    const page = fs.readFileSync(PAGE, "utf8");
    assert.deepEqual(pageCareers(page), ["thps4", "thps3"]);
    for (const heading of ["## THPS3", "## THPS4", "## THUG1"]) assert.ok(page.includes(heading), heading);
});

const GAME = process.env.THUG2_CAREERS_GAME || DEFAULT_GAME;
const INSTALLED = fs.existsSync(GAME) ? readCareers(GAME) : new Map<string, CareerRecord>();
test(`the page is current: its lists as ${GAME}'s careers say`, { skip: INSTALLED.size === 0 }, () => {
    const page = fs.readFileSync(PAGE, "utf8");
    const { page: made } = updatePage(page, INSTALLED);
    // (line endings aside: a checkout may have either)
    const lf = (s: string) => s.replaceAll("\r\n", "\n");
    assert.equal(lf(made), lf(page), `node tools/careers_doc.ts --game ${GAME} makes the page again`);
});
