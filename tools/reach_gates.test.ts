// (round REACHGATES) tools/reach_gates.ts: a missing convert or input is a failure the plan names, never a skip.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { gatePlan, parseGateFolders } from "./reach_gates.ts";

test("the reach gates: every game's convert and the gate's inputs are required", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "reach-gates-"));
    try {
        const engine = path.join(dir, "engine.json");
        fs.writeFileSync(engine, '{"scripts": []}');
        const game = path.join(dir, "ws");
        fs.mkdirSync(path.join(game, "Data", "pre"), { recursive: true });
        fs.writeFileSync(path.join(game, "Data", "pre", "qb_scripts.prx"), "");
        fs.mkdirSync(path.join(game, "thug2-decomp-thps4"));
        fs.writeFileSync(path.join(game, "thug2-decomp-thps4", "levels.json"), "[]");
        const o = { game, out: undefined, thug2: undefined, sources: {}, engine, games: ["thps3", "thps4"] as const };
        const plan = gatePlan(o);
        assert.deepEqual(
            plan.runs.map((r) => r.game),
            ["thps4"],
        );
        assert.equal(plan.problems.length, 1);
        assert.match(plan.problems[0]!, /^thps3: no convert/);
        const args = plan.runs[0]!.args;
        assert.deepEqual(args.slice(args.indexOf("--thug2"), args.indexOf("--thug2") + 4), [
            "--thug2",
            game,
            "--engine",
            engine,
        ]);
        assert.ok(args.includes("--gate"));
        // a folder without THUG2 (no qb_scripts.prx, nor its list) and a missing engine list are problems too
        const bad = gatePlan({ ...o, thug2: dir, engine: path.join(dir, "absent.json"), games: ["thps4"] });
        assert.equal(bad.problems.length, 2);
        assert.equal(gatePlan({ ...o, game: undefined, games: [] }).problems.length >= 1, true);
    } finally {
        fs.rmSync(dir, { recursive: true, force: true });
    }
});

test("the parse gate: every thug2-decomp-* overlay of the workspace, or each game's --out folder", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "reach-gates-"));
    try {
        for (const d of ["thug2-decomp-data", "thug2-decomp-thaw", "thug2-decomp-thps4", "Data", "thug2-decomp-backup"])
            fs.mkdirSync(path.join(dir, d));
        for (const d of ["thug2-decomp-thaw", "thug2-decomp-thps4"])
            fs.writeFileSync(path.join(dir, d, "levels.json"), "[]");
        assert.deepEqual(
            parseGateFolders({ game: dir, out: undefined, games: [] }).map((f) => path.basename(f)),
            ["thug2-decomp-data", "thug2-decomp-thaw", "thug2-decomp-thps4"],
        );
        fs.mkdirSync(path.join(dir, "out", "thps4"), { recursive: true });
        assert.deepEqual(parseGateFolders({ game: undefined, out: path.join(dir, "out"), games: ["thps3", "thps4"] }), [
            path.join(dir, "out", "thps4"),
        ]);
    } finally {
        fs.rmSync(dir, { recursive: true, force: true });
    }
});
