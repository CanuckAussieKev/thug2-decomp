// Each flexible particle type's positions and colours a particle, as the original's classes answer (round PARTONE: the
// shared routine 0x0052DAC0 returns 1; read as "none", no position was written for a new particle of seven types - its
// place was whatever the memory held).
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";

const header = ["particle_system.h", "particle_types.h"]
    .map((name) => readFileSync(new URL(`../src/engine/gfx/${name}`, import.meta.url), "utf8"))
    .join("\n");

const kCounts: Record<string, [positions: string, colours: string | null]> = {
    NewFlatParticles: ["1", "1"],
    ModelParticles: ["1", "1"],
    GlowParticles: ["1", "3"],
    ShadedParticles: ["1", "4"],
    SmoothParticles: ["1", "2"],
    SmoothStarParticles: ["1", "3"],
    StarParticles: ["1", "3"],
    FlatRibbonParticles: ["segments_", null],
    LineParticles: ["steps_", "2"],
    RibbonParticles: ["steps_", "2"],
    RibbonTrailParticles: ["steps_", "steps_"],
    SmoothRibbonParticles: ["steps_", "4"],
};

for (const [type, [positions, colours]] of Object.entries(kCounts)) {
    test(`${type}: positions and colours a particle`, () => {
        const start = header.search(new RegExp(`^struct ${type}\\b.*\\{`, "m"));
        assert.notEqual(start, -1, "its class");
        const body = header.slice(start, header.indexOf("\n};", start));
        const answer = (name: string): string | undefined =>
            new RegExp(`int ${name}\\(\\) override \\{ return (\\w+); \\}`).exec(body)?.[1];
        assert.equal(answer("get_num_vertex_lists"), positions);
        if (colours !== null) assert.equal(answer("get_num_colours"), colours);
    });
}
