import assert from "node:assert/strict";
import { test } from "node:test";
import {
    type Corners,
    centreOf,
    findTriangles,
    matchCentres,
    toTriangle,
    type V3,
    withTriangles,
} from "./light_triangle_audit.ts";

const left: Corners = [
    [0, 0, 0],
    [100, 0, 0],
    [0, 100, 0],
];
const right: Corners = [
    [100, 0, 0],
    [100, 100, 0],
    [0, 100, 0],
];
// a triangle cut in four, its pieces' centres lifted as a curved surface's are
const pieces = ([a, b, c]: Corners, lift: number): V3[] => {
    const mid = (p: V3, q: V3): V3 => [(p[0] + q[0]) / 2, (p[1] + q[1]) / 2, (p[2] + q[2]) / 2 + lift];
    const [ab, bc, ca] = [mid(a, b), mid(b, c), mid(c, a)];
    return (
        [
            [a, ab, ca],
            [ab, b, bc],
            [ca, bc, c],
            [ab, bc, ca],
        ] as Corners[]
    ).map(centreOf);
};

test("a point's distance from a triangle", () => {
    assert.equal(toTriangle([10, 10, 3], left), 3);
    assert.equal(toTriangle([-4, 50, 3], left), 5);
    assert.equal(toTriangle([103, 0, 4], left), 5);
});

test("a listed centre is its nearest triangle's, no triangle twice", () => {
    assert.deepEqual(
        matchCentres(
            [
                [0, 0, 0.5],
                [0, 0, 0],
                [9, 0, 0],
            ],
            [
                [0, 0, 0],
                [1, 0, 0],
            ],
        ),
        [1, 0, -1],
    );
});

test("a light that names a cut triangle's pieces finds the whole one", () => {
    const [found] = findTriangles([{ light: "lamp", triangles: pieces(right, 0.5) }], [left, right]);
    assert.equal(found?.lost, 3); // (the middle piece's centre is the whole one's own)
    assert.deepEqual(found?.triangles, [1]);
});

test("a triangle two lights' pieces lie on goes to the one with more of them; one on none is told", () => {
    const some = pieces(left, 0).filter((c) => Math.hypot(c[0] - 100 / 3, c[1] - 100 / 3) > 2);
    const [more, fewer, off] = findTriangles(
        [
            { light: "more", triangles: some.slice(0, 2) },
            { light: "fewer", triangles: some.slice(2) },
            { light: "off", triangles: [[0, 0, 50]] },
        ],
        [left, right],
    );
    assert.deepEqual(more, { lost: 2, off: 0, shared: 0, triangles: [0] });
    assert.deepEqual(fewer, { lost: 1, off: 0, shared: 1, triangles: [] });
    assert.deepEqual(off, { lost: 1, off: 1, shared: 0, triangles: [] });
});

test("one list of one light changes in the file's text, in either layout", () => {
    const text = `{ "lights": [
  { "id": "a", "surface": { "triangles": [[1, 2, 3]] } },
  { "id": "b", "surfaces": [{ "triangles": [[1, 2, 3]] }, { "triangles": [
     [
      4,
      5,
      6
     ]
    ] }] }
] }`;
    const out = withTriangles(text, "b", 1, [
        [1.04, -0.04, 7],
        [8, 9, 10],
    ]);
    assert.equal(out, text.replace(/\[\s+\[\s+4,[^}]*\]\s+\]/, "[[1, 0, 7], [8, 9, 10]]"));
    JSON.parse(out);
    assert.throws(() => withTriangles(text, "a", 1, []));
    assert.throws(() => withTriangles(text, "c", 0, []));
});
