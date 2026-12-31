// NOT ORIGINAL - the kinds: the renderer's table's rows, the classes', the terrains', the decision's rules.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { decideKind, KINDS, kindOfClass, kindOfTerrain, type TerrainEvidence } from "./kinds.ts";
import { mergeTerrain, noTerrain, terrainName } from "./texture_terrain.ts";

test("the kinds are the renderer's material table's first rows, in its order", () => {
    const table = readFileSync(new URL("../../src/engine/gfx/rt_material_table.h", import.meta.url), "utf8");
    const rows = [...table.matchAll(/\.name = "([a-z_]+)"/g)].map((m) => m[1]);
    assert.ok(rows.length >= KINDS.length);
    assert.deepEqual(rows.slice(0, KINDS.length), [...KINDS]);
});

test("a class as a kind", () => {
    assert.equal(kindOfClass("default"), "painted");
    assert.equal(kindOfClass("concrete"), "concrete_smooth");
    assert.equal(kindOfClass("foliage"), "grass");
    assert.equal(kindOfClass("water"), "water");
    assert.equal(kindOfClass("denim"), "denim");
});

test("terrains of several levels added up", () => {
    const into = noTerrain();
    mergeTerrain(into, evidence([["BRICK", 10]], 1, 12));
    mergeTerrain(
        into,
        evidence(
            [
                ["BRICK", 5],
                ["ROCK", 2],
            ],
            2,
            8,
        ),
    );
    assert.deepEqual(
        [...into.areas],
        [
            ["BRICK", 15],
            ["ROCK", 2],
        ],
    );
    assert.equal(into.level, 3);
    assert.equal(into.total, 20);
});

const evidence = (areas: [string, number][], level = 0, total = 100): TerrainEvidence => ({
    areas: new Map(areas),
    unmatched: 0,
    level,
    total,
});

test("kinds: terrain names, the decision's rules", () => {
    assert.equal(kindOfTerrain("CONCROUGH"), "concrete_rough");
    assert.equal(kindOfTerrain("SIDEWALK"), "concrete_smooth");
    assert.equal(kindOfTerrain("METALGRATING"), "metal");
    assert.equal(kindOfTerrain("WOODPIER"), "wood");
    assert.equal(kindOfTerrain("DEFAULT"), null);
    assert.equal(terrainName(1), "CONCSMOOTH");
    assert.equal(terrainName(37), "WETCONC");
    // the terrain decides past half the matched area
    assert.deepEqual(
        decideKind(
            "concrete",
            evidence([
                ["ASPHALT", 60],
                ["CONCSMOOTH", 40],
            ]),
        ),
        {
            kind: "asphalt",
            evidence: "terrain",
        },
    );
    // a metal terrain: bare metal only where the game draws the texture with a shine, else painted
    assert.equal(decideKind("metal", evidence([["METALSMOOTH", 100]])).kind, "metal");
    assert.equal(decideKind("concrete", evidence([["METALSMOOTH", 100]])).kind, "painted");
    assert.equal(decideKind("default", evidence([["METALROUGH", 100]])).kind, "painted");
    // no majority: the class
    assert.deepEqual(
        decideKind(
            "stone",
            evidence([
                ["ASPHALT", 40],
                ["DEFAULT", 35],
                ["BRICK", 25],
            ]),
        ),
        {
            kind: "stone",
            evidence: "class",
        },
    );
    // painted, over DEFAULT faces, upright: plaster; lying level: not
    assert.equal(decideKind("default", evidence([["DEFAULT", 100]], 10)).kind, "plaster");
    assert.equal(decideKind("default", evidence([["DEFAULT", 100]], 80)).kind, "painted");
    // glass and water stay; no evidence: the class
    assert.equal(decideKind("glass", evidence([["CONCSMOOTH", 100]])).kind, "glass");
    assert.equal(decideKind("foliage", undefined).kind, "grass");
});
