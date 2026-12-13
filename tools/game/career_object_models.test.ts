import assert from "node:assert/strict";
import { test } from "node:test";
import { countLevel, isNoModel } from "./career_object_models.ts";

test("isNoModel: absent, none, and the text table's <file>.none", () => {
    assert.ok(isNoModel(undefined));
    assert.ok(isNoModel("none"));
    assert.ok(isNoModel({ $tr: "au_sky.none" }));
    assert.ok(!isNoModel({ $string: "thps4\\gameobjects\\goal_money\\thps4_goal_money.mdl" }));
});

test("countLevel: ghosts apart; a pick-up without a model or with a ported model no folder holds draws nothing", () => {
    const json = {
        globals: {
            lvl_career_NodeArray: [
                { Name: "Key01", Class: "GameObject", Type: "Icon_Key", model: { $tr: "x.none" } },
                { Name: "Ctl", Class: "GameObject", Type: "Ghost", model: "none" },
                { Name: "Cash", Class: "GameObject", Type: "Goal_Money", model: { $string: "thps4\\gone\\gone.mdl" } },
                { Name: "Own", Class: "GameObject", Type: "Combo_B", Model: "gameobjects\\combo\\b\\b.mdl" },
            ],
        },
    };
    const c = countLevel("thug2-decomp-thps4", "lvl", json, []);
    assert.equal(c.objects, 3);
    assert.equal(c.ghosts, 1);
    assert.deepEqual(c.withoutModel, ["Key01 (Icon_Key)"]);
    assert.deepEqual(c.fileMissing, ["Cash: thps4\\gone\\gone.mdl"]);
    assert.deepEqual(c.byType.Combo_B, { drawn: 1, invisible: 0 });
});
