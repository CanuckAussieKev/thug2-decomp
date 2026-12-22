// NOT ORIGINAL - thug2-level-converter-core evaluates scripts' arguments with the game's value rules (its
// level_port/qbts/trigger_data.ts - the trigger data unpack_game.ts declares): its runtime/numeric.js and values.js are
// copies of scripting/'s, the runtime the game embeds. They must stay the same, byte for byte.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { helperPath } from "thug2-level-converter-core/level_port/qbts/helper_sources.ts";

const text = (file: URL): string => readFileSync(file, "utf8").replace(/\r\n/g, "\n");

test("core's copies of the value rules are scripting/'s", () => {
    for (const name of ["numeric", "values"] as const)
        // (the same text: a checkout's line ends follow core.autocrlf)
        assert.equal(
            text(helperPath(name)),
            text(new URL(`../../scripting/${name}.js`, import.meta.url)),
            `scripting/${name}.js differs from thug2-level-converter-core's level_port/qbts/runtime/${name}.js`,
        );
});
