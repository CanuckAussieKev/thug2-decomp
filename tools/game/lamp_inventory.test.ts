// NOT ORIGINAL - tests of tools/game/lamp_inventory.ts. SAMPLE is an inventory as the game writes it
// (src/render_pc/draft/lamp_inventory.cpp write_inventory): the format both sides agree on.

import assert from "node:assert/strict";
import { test } from "node:test";
import {
    confidenceName,
    countBy,
    type Inventory,
    lampRows,
    markdown,
    objectsText,
    readInventory,
    tsv,
} from "./lamp_inventory.ts";

const SAMPLE = `{
"scene": "4b7e41e2", "scene_name": "tr", "lamps_in_data": 2, "lent": 0, "orphan_candidate_triangles": 1,
"counts": {"lamp": 1, "glow_only": 0, "light_only": 1, "dark_light": 0},
"lamps": [
{"index": 0, "category": "lamp", "confidence": 3.0, "kind": "glow", "source": "solved", "fixture": "tube", "shape": "line", "half_length": 40.0, "core": 2.0, "reach": 600, "light_position": [1.0, 2.0, 3.0], "colour": [1, 0.9, 0.8], "kelvin": 4300, "lumens": 3000, "candela": 300, "luminous_area_m2": 0.0500, "luminance": 9000, "solved": true, "switch_sky": 1e+09, "node": {"name": "TRG_LevelLight01", "position": [1.0, 2.0, 3.0], "colour": [1, 1, 1], "radius": 300, "brightness": 1.00}, "surface": "emitting", "surface_triangles": 12, "surface_area_m2": 0.0400, "surface_centre": [1.0, 2.0, 3.0], "surface_extent": [80.0, 5.0, 0.0], "surface_shape": "tube", "offset": 0.5, "away": false, "objects": [{"sector": "TR_Light01", "object": false, "material": "lightmat", "texture": "tube", "blend": 0, "card": false, "triangles": 12}], "nearest": null, "flags": []},
{"index": 1, "category": "light, no fixture", "confidence": 1.0, "kind": "light node", "source": "the game's light (its fixture's model)", "fixture": "bulb", "shape": "point", "half_length": 0.0, "core": 30.0, "reach": 300, "light_position": [10.0, 20.0, 30.0], "colour": [1, 1, 1], "kelvin": 2700, "lumens": 410, "candela": 30, "luminous_area_m2": 0.0000, "luminance": 0, "solved": false, "switch_sky": 0, "node": {"name": "TRG_LevelLight02"}, "surface": "none", "surface_triangles": 0, "surface_area_m2": 0.0000, "surface_centre": [0.0, 0.0, 0.0], "surface_extent": [0.0, 0.0, 0.0], "surface_shape": "none", "offset": 0.0, "away": false, "objects": [], "nearest": {"lamp": 0, "distance": 31}, "flags": []}
],
"unlisted_nodes": [{"name": "TRG_LevelLight03", "position": [0.0, 0.0, 0.0], "colour": [1, 0, 0], "radius": 0, "brightness": 0.00}]
}
`;

test("the game's inventory reads", () => {
    const inv: Inventory = readInventory(SAMPLE);
    assert.equal(inv.lamps.length, 2);
    assert.equal(inv.lamps[0]?.node?.name, "TRG_LevelLight01");
    assert.equal(inv.unlisted_nodes[0]?.name, "TRG_LevelLight03");
});

test("confidence classes follow the game's thresholds", () => {
    assert.equal(confidenceName(3), "high");
    assert.equal(confidenceName(2.5), "high");
    assert.equal(confidenceName(2), "medium");
    assert.equal(confidenceName(1.5), "medium");
    assert.equal(confidenceName(1), "low");
});

test("objects list the first three and count the rest", () => {
    const o = { sector: "s", object: false, material: "m", texture: "t", blend: 1, card: true, triangles: 2 };
    assert.equal(objectsText([o]), "s / m / t [card] (2)");
    assert.match(objectsText([o, o, o, o, o]), /\+2 more$/);
});

test("the page has every section and the rows say what the lamp is", () => {
    const inv = readInventory(SAMPLE);
    const page = markdown(inv, "TR").join("\n");
    for (const heading of [
        "## Lamps",
        "## Lights with no fixture",
        "## Glows with no light",
        "## Dark lights",
        "## Light nodes",
    ])
        assert.ok(page.includes(heading), heading);
    const row = lampRows(inv.lamps.slice(0, 1))[0]!;
    assert.equal(row[1], "high 3.0");
    assert.match(row[5]!, /^emitting 12 tris, tube 80 x 5 x 0/);
    assert.ok(page.includes("#0 at 31"));
    assert.equal(tsv(inv).length, 3);
    assert.deepEqual(
        countBy(inv.lamps, (l) => l.category),
        [
            ["lamp", 1],
            ["light, no fixture", 1],
        ],
    );
});
