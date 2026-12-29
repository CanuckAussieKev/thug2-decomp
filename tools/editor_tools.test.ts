import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as path from "node:path";
import { test } from "node:test";
import {
    BAKE_FILES,
    bundledFiles,
    DOCS_FILE,
    DOCS_FOLDER,
    FACTS_FILES,
    GAME,
    NODE_VERSION,
    NODE_ZIP,
    QBJS,
} from "./editor_tools.ts";
import { DOCS_NAME } from "./qbjs/script_facts.ts";

test("the editor's tools folder leaves out the submodules' tests and settings", () => {
    assert.deepEqual(
        bundledFiles([
            "run.ts",
            "menu_level/make_menu_level.ts",
            "menu_level/menu_level.test.ts",
            "deps.test.ts",
            "tsconfig.json",
            "lint.biome.json",
            ".github/workflows/ci.yml",
            ".gitignore",
            "package-lock.json",
            "",
        ]),
        ["menu_level/make_menu_level.ts", "package-lock.json", "run.ts"],
    );
});

test("Node is a pinned 24 release for Windows x64", () => {
    assert.match(NODE_VERSION, /^24\.\d+\.\d+$/);
    assert.equal(NODE_ZIP, `node-v${NODE_VERSION}-win-x64.zip`);
});

test("the bundled bake has every tools/game file apply_layout.ts imports, and only packages beside them", () => {
    const seen = new Set<string>();
    const todo = ["apply_layout.ts"];
    while (todo.length) {
        const file = todo.pop()!;
        if (seen.has(file)) continue;
        seen.add(file);
        const text = fs.readFileSync(path.join(GAME, file), "utf8");
        for (const m of text.matchAll(/from "([^"]+)"/g)) {
            const spec = m[1]!;
            if (spec.startsWith("./")) todo.push(spec.slice(2));
            else assert.ok(spec.startsWith("node:") || spec.startsWith("thug2-"), `${file} imports ${spec}`);
        }
    }
    assert.deepEqual([...seen].sort(), [...BAKE_FILES].sort());
});

// (round EDHINTS) the level editor makes its script facts with the bundled script_facts.ts
test("the bundled script facts tool imports only packages beside it", () => {
    for (const file of FACTS_FILES) {
        const text = fs.readFileSync(path.join(QBJS, file), "utf8");
        for (const m of text.matchAll(/from "([^"]+)"/g)) {
            const spec = m[1]!;
            assert.ok(spec.startsWith("node:") || spec.startsWith("thug2-"), `${file} imports ${spec}`);
        }
    }
});

// (round EDOCS) and the documentation beside it, under the name the tool looks for
test("the script commands' documentation is bundled beside the facts tool", () => {
    assert.equal(DOCS_FILE, DOCS_NAME);
    assert.ok(fs.existsSync(path.join(DOCS_FOLDER, DOCS_FILE)));
});
