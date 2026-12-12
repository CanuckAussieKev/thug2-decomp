import assert from "node:assert/strict";
import { test } from "node:test";
import { colFile, countLevel, modelNode } from "./career_node_collision.ts";

test("modelNode: PreloadModels' choice and what the components ask", () => {
    assert.equal(modelNode({ Class: "Waypoint", Name: "w" }), null);
    assert.equal(modelNode({ Class: "Vehicle", Name: "v", model: { $string: "none" } }), null);
    assert.equal(modelNode({ Class: "Vehicle", Name: "v", model: { $string: "a\\b.mdl" }, NoCollision: true }), null);
    assert.deepEqual(modelNode({ class: "vehicle", name: "v", model: { $string: "A/B.mdl" } }), {
        name: "v",
        cls: "vehicle",
        model: "a\\b.mdl",
        collides: true,
    });
    assert.equal(modelNode({ Class: "GameObject", Name: "g", model: { $string: "c.mdl" } })?.collides, false);
    assert.equal(
        modelNode({ Class: "GameObject", Name: "g", model: { $string: "c.mdl" }, CollisionMode: "Geometry" })?.collides,
        true,
    );
});

test("colFile: the model's .col.xbx beside it", () => {
    assert.match(colFile("o", "thps4\\x\\y.mdl").replaceAll("\\", "/"), /^o\/models\/thps4\/x\/y\.col\.xbx$/);
});

test("countLevel: a career model no level node preloaded has no collision before, every one after", () => {
    const level = [{ Class: "Vehicle", Name: "car", model: { $string: "car.mdl" } }];
    const career = [
        { Class: "Vehicle", Name: "same", model: { $string: "car.mdl" } },
        { Class: "Vehicle", Name: "float", model: { $string: "float.mdl" } },
        { Class: "Vehicle", Name: "nocol", model: { $string: "nocol.mdl" } },
        { Class: "GameObject", Name: "icon", model: { $string: "icon.mdl" } },
    ];
    const c = countLevel("x", level, career, (m) => m !== "nocol.mdl");
    assert.equal(c.careerModelNodes, 4);
    assert.equal(c.colliding, 2);
    assert.deepEqual(c.before, ["float (vehicle, float.mdl)"]);
    assert.deepEqual(c.after, []);
});
