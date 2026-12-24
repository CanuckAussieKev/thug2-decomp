// NOT ORIGINAL - one normal a seen surface (src/engine/gfx/rt_brdf.h seen_normal): every ray pass that shades a hit
// takes the hit's shading normal through brdf_seen_normal, as the drawn surface does with its mesh normal. A pass with
// a rule of its own there (the triangle's flat normal where the shading normal is past the eye's horizon) lights a band
// along every smooth mesh's rim by another normal than the picture it is put back on.

import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";

const BACKEND = join(import.meta.dirname, "..", "src", "gpu_vulkan");

test("a hit's shading normal is read through brdf_seen_normal alone", () => {
    const own: string[] = [];
    let readers = 0;
    for (const name of readdirSync(BACKEND)) {
        if (!name.endsWith(".cpp")) continue;
        readFileSync(join(BACKEND, name), "utf8")
            .split("\n")
            .forEach((line, index) => {
                // (a read: the member not assigned to)
                if (!/\.shading_normal\b(?!\s*=[^=])/.test(line)) return;
                readers += 1;
                if (!/brdf_seen_normal\(\s*\w+\.shading_normal\s*,/.test(line)) own.push(`${name}:${index + 1}`);
            });
    }
    assert.deepEqual(own, []);
    assert.ok(readers >= 8, `the passes that shade a hit: ${readers}`);
});

test("the drawn surface bends its mesh normal by the same rule", () => {
    const text = readFileSync(join(BACKEND, "ff_shaders.cpp"), "utf8");
    assert.match(text, /surface_geo = brdf_seen_normal\(surface_geo, surface_v\)/);
});
