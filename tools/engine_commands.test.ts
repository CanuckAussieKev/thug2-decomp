// NOT ORIGINAL - tools/engine_commands.ts (round UNDEFHEADS): the registration forms it reads, and the pipeline's list
// is what src/ gives (run `node tools/engine_commands.ts --write` after adding a script command or a published member).
import assert from "node:assert/strict";
import * as fs from "node:fs";
import { test } from "node:test";
import { arrayNames, engineCommands, fileCommands, LIST, listText } from "./engine_commands.ts";

test("a command table's entries and a published member table's names", () => {
    const text = [
        "const ScriptCommand kCommands[] = {",
        '    {.name = "PortedCareer_SetFlag", .function = &cfunc_set_flag},',
        '    {.name="Tools_Allowed",.function=&cfunc_tools},',
        "};",
        'constexpr auto kMembers = std::to_array<const char*>({"Obj_Hover", "Obj_Spin"});',
        'constexpr auto kOther = std::to_array<const char*>({"NotPublished"});',
        "void publish() { publish_method_table(kMembers); }",
    ].join("\n");
    assert.deepEqual(fileCommands(text), {
        commands: ["PortedCareer_SetFlag", "Tools_Allowed"],
        members: ["Obj_Hover", "Obj_Spin"],
    });
    assert.deepEqual(arrayNames(text, "kOther"), ["NotPublished"]);
    assert.deepEqual(arrayNames(text, "kMissing"), []);
});

test("the pipeline's list is src/'s", () => {
    const have = fs.readFileSync(LIST, "utf-8").replace(/\r\n/g, "\n");
    assert.equal(have, listText(engineCommands()), "run node tools/engine_commands.ts --write");
});
