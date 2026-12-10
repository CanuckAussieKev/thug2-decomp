// NOT ORIGINAL - tests of tools/game/glazing.ts (round GLAZING): a painted window's panes found by the rule, a texture
// that isn't one refused; and the light file's glazing / seals kept through a merge and written back.

import assert from "node:assert/strict";
import { test } from "node:test";
import { windowPanes } from "./glazing.ts";
import { mergeAroundHand, writeLightFile } from "./light_merge.ts";
import { type Glazing, type LightFile, readLightFile } from "./lights_draft.ts";

// A 64 x 64 texture: grey frame, blue panes in the given boxes (texel x0, y0, x1, y1 - inclusive).
function texture(panes: [number, number, number, number][]): (i: number) => [number, number, number] {
    return (i) => {
        const x = i % 64;
        const y = Math.floor(i / 64);
        const glass = panes.some(([x0, y0, x1, y1]) => x >= x0 && x <= x1 && y >= y0 && y <= y1);
        return glass ? [60, 80, 150] : [110, 110, 110];
    };
}

test("a 3 x 3 window's panes (Foundry's f953ecf7 grid)", () => {
    const boxes: [number, number, number, number][] = [];
    for (const y of [8, 26, 44]) for (const x of [12, 26, 40]) boxes.push([x, y, x + 11, y + 15]);
    const found = windowPanes(64, 64, texture(boxes));
    assert.ok(found);
    assert.equal(found.panes.length, 9);
    assert.deepEqual(found.panes[0], [12 / 64, 8 / 64, 24 / 64, 24 / 64]);
    assert.ok(Math.abs(found.glass - (9 * 12 * 16) / 4096) < 1e-9);
});

test("not a window: one blue patch, or blue specks", () => {
    assert.equal(windowPanes(64, 64, texture([[0, 0, 40, 40]])), null);
    const specks: [number, number, number, number][] = [];
    for (let k = 0; k < 64; k += 4) specks.push([k, k, k, k]);
    assert.equal(windowPanes(64, 64, texture(specks)), null);
});

const file = (extra: Partial<LightFile>): LightFile => ({
    version: 1,
    scene: "7b3fc5cd",
    level: "foun",
    lights: [],
    ...extra,
});

test("a redraft keeps the hand glazing and the seals; the rule's glazing replaced", () => {
    const hand: Glazing = { id: "window-a", material: "00000001", glass: { rects: [[0, 0, 0.5, 0.5]] }, by: "hand" };
    const ruled: Glazing = { id: "window-b", material: "00000002", glass: { rects: [[0, 0, 1, 1]] } };
    const seal = {
        id: "gable",
        polygon: [
            [0, 0, 0],
            [1, 0, 0],
            [0, 1, 0],
        ] as [number, number, number][],
        by: "hand" as const,
    };
    const existing = file({ glazing: [hand, ruled], seals: [seal] });
    const draft = file({
        glazing: [
            { id: "window-a", material: "00000001", glass: { rects: [[0, 0, 1, 1]] } },
            { ...ruled, id: "window-b2" },
        ],
    });
    const merged = mergeAroundHand(existing, draft).file;
    assert.deepEqual(
        merged.glazing?.map((g) => g.id),
        ["window-a", "window-b2"],
    );
    assert.deepEqual(merged.glazing?.[0]?.glass.rects, [[0, 0, 0.5, 0.5]]);
    assert.deepEqual(merged.seals, [seal]);
    const again = readLightFile(writeLightFile(merged));
    assert.deepEqual(again.glazing, JSON.parse(JSON.stringify(merged.glazing)));
    assert.deepEqual(again.seals, merged.seals);
});
