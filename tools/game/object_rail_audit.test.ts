import assert from "node:assert/strict";
import { test } from "node:test";
import { railsOf } from "./object_rail_audit.ts";

test("rail nodes and their segments are counted from a model's node array", () => {
    const document = {
        format: "qb-data 1",
        globals: {
            platform_NodeArray: [
                { Class: "RailNode", Links: [1] },
                { Class: "RailNode" },
                { Class: "GameObject", Links: [0] },
                { Class: "RailNode", Links: [2] }, // (linked to a node that is not a rail: no segment)
            ],
        },
    };
    assert.deepEqual(railsOf(document, "platform"), { model: "platform", nodes: 3, segments: 1 });
});

test("a node array without rails, or no qb-data, gives nothing", () => {
    assert.equal(railsOf({ globals: { car_NodeArray: [{ Class: "GameObject" }] } }, "car"), null);
    assert.equal(railsOf({ something: 1 }, "x"), null);
    assert.equal(railsOf(null, "x"), null);
});
