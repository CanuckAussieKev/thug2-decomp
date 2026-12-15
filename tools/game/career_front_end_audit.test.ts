import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { audit, frontEndLines, namesIn, scriptDefs } from "./career_front_end_audit.ts";

test("frontEndLines: THUG2's main-menu branches left out, their else kept", () => {
    const body = [
        "    if (yield* LevelIs(N.load_mainmenu)) {",
        "        yield* Obj_MoveToNode({ name: N.trg_playerrestart });",
        "    } else {",
        "        yield* create_pause_menu();",
        "    }",
        "    yield* after();",
    ];
    const out = frontEndLines(body);
    assert.ok(!out.some((l) => l.includes("trg_playerrestart")));
    assert.ok(out.some((l) => l.includes("create_pause_menu")));
    assert.ok(out.some((l) => l.includes("after")));
});

test("namesIn / scriptDefs: the calls and names of a script file's bodies", () => {
    assert.deepEqual(namesIn("    yield* a(); yield* on(N.x).b({ c: N.d });"), ["a", "on", "b", "x", "d"]);
    const defs = scriptDefs("f.ts", 'script("one", function* (p) {\n    yield* two();\n});\nconst x = 1;\n');
    assert.equal(defs.length, 1);
    assert.equal(defs[0]!.name, "one");
    assert.ok(defs[0]!.body.some((l) => l.includes("two")));
});

test("audit: a career screen reaching a THUG2 main-menu node counts it, its layer's script in its place none", () => {
    const game = fs.mkdtempSync(path.join(os.tmpdir(), "fe-audit-"));
    try {
        const write = (rel: string, text: string): void => {
            fs.mkdirSync(path.dirname(path.join(game, rel)), { recursive: true });
            fs.writeFileSync(path.join(game, rel), text);
        };
        write(
            "Data/levels/mainmenu/mainmenu.json",
            JSON.stringify({ globals: { mainmenu_NodeArray: [{ Name: "trg_playerrestart" }] } }),
        );
        write(
            "Data/scripts/game/menu/skateshop.ts",
            'script("front_end_cas_place", function* (p) {\n    yield* Obj_MoveToNode({ name: N.trg_playerrestart });\n});\n',
        );
        write(
            "thug2-decomp-data/scripts/game/Levels.ts",
            'script("ported_career_front_end_menu", function* (p) {\n    yield* front_end_cas_place();\n});\n' +
                'script("c_front_end_cas_skater", function* (p) {\n    yield* Obj_MoveToNode({ name: N.TRG_SS_Appearance });\n});\n',
        );
        const levels = (lent: boolean): void =>
            write(
                "thug2-decomp-data/scripts/game/Levels.json",
                JSON.stringify({
                    globals: {
                        ported_careers: [
                            { career: "c", front_end: "load_c_shop", ...(lent ? { front_end_layer: "c_layer" } : {}) },
                        ],
                        c_layer: { front_end_cas_place: "c_front_end_cas_skater" },
                        level_c_shop: { load_script: "load_c_shop", level: { $string: "c_shop" } },
                    },
                }),
            );
        write(
            "thug2-decomp-data/levels/c_shop/c_shop.json",
            JSON.stringify({ globals: { c_shop_NodeArray: [{ Name: "TRG_SS_Appearance" }] } }),
        );
        levels(false);
        assert.deepEqual(
            audit(game)[0]!.uses.map((u) => u.what),
            ["node trg_playerrestart"],
        );
        levels(true);
        assert.deepEqual(audit(game)[0]!.uses, []);
    } finally {
        fs.rmSync(game, { recursive: true, force: true });
    }
});
