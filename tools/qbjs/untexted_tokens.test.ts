// NOT ORIGINAL - untexted_tokens.ts on a small game folder: an overlay's script whose token Data\lang\en.json lacks is
// found (the round BOCRASH state), one whose tokens all have text is not; a game with no tables has nothing to check.
import assert from "node:assert/strict";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { tokensIn, untextedTokens } from "./untexted_tokens.ts";

test("tokensIn: tr(...) in a .ts and $tr in a .json", () => {
    assert.deepEqual(tokensIn('x = tr("levels.bo_2"); y = tr( "a.b" ); tr("a.b")'), ["levels.bo_2", "a.b"]);
    assert.deepEqual(tokensIn('{"level": {"$tr": "levels.bo_2"}, "n": {"$string": "bo"}}'), ["levels.bo_2"]);
});

test("untextedTokens: the overlay's tokens with no text in en.json", () => {
    const root = mkdtempSync(join(tmpdir(), "untexted-"));
    const file = (path: string, text: string) => {
        mkdirSync(dirname(join(root, path)), { recursive: true });
        writeFileSync(join(root, path), text);
    };
    try {
        file("Data/scripts/game/levels.ts", 'script("x", function* () { yield* say(tr("levels.bo")); });\n');
        assert.deepEqual(untextedTokens(root).files, []); // (no tables: nothing to check)
        file("Data/lang/en.json", JSON.stringify({ "levels.bo": "BO" }));
        file(
            "thug2-decomp-data/scripts/game/Levels.json",
            '{"globals": {"Level_BO": {"level": {"$tr": "levels.bo_2"}}}}',
        );
        const { files, tableSize } = untextedTokens(root);
        assert.equal(tableSize, 1);
        assert.deepEqual(files, [
            { file: join("thug2-decomp-data", "scripts", "game", "Levels.json"), tokens: ["levels.bo_2"] },
        ]);
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});
