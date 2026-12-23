// NOT ORIGINAL - archive_reads.ts over every repository the decomp has (its tools, the pipeline, Anteara Mod, core, the
// converters, the compatibility profile): no tool code opens a THUG2 archive's file itself or reads the unpack's
// backup - an unpacked game's archives are read by their lists through core's archive_files (prx.entries / prx.find,
// findArchive, archivesIn, archiveAt); and the rules themselves on lines they must and mustn't catch.
import assert from "node:assert/strict";
import { test } from "node:test";
import { allFolders, allSites, sitesIn } from "./archive_reads.ts";

test("no tool reads a THUG2 archive's file itself or the unpack's backup", () => {
    const folders = allFolders();
    assert.ok(folders.length >= 3, `the repositories: ${folders.join(", ")}`);
    const sites = allSites(folders);
    assert.deepEqual(
        sites.map((s) => `${s.file}:${s.line}: ${s.why}\n    ${s.text}`),
        [],
        "read through core's level_port/archive_files.ts (node tools/archive_reads.ts lists them)",
    );
});

test("the rules: what they catch, what they leave", () => {
    const caught = (line: string) => sitesIn("x.ts", line).map((s) => s.why.split(" (")[0]);
    assert.deepEqual(caught('const b = path.join(game, "thug2-decomp-backup");'), ["reads the unpack's backup folder"]);
    assert.deepEqual(caught("const a = prx.readArchive(fs.readFileSync(file));"), ["opens an archive file itself"]);
    assert.deepEqual(caught('if (fs.existsSync(path.join(pre, "qb_scripts.prx"))) {'), [
        "finds an archive by its file alone",
    ]);
    assert.deepEqual(caught('const f = findCaseless(game, "Data", "pre", name);'), [
        "finds an archive by its file alone",
    ]);
    assert.deepEqual(caught("const f = findCaseless(game, ...SCRIPTS_PRX);"), ["finds an archive by its file alone"]);
    assert.deepEqual(sitesIn("x.ts", "if (!fs.existsSync(file)) return [];\nreturn [...prx.entries(file)];").length, 1);
    assert.deepEqual(caught('for (const f of fs.readdirSync(pre).filter((n) => n.endsWith(".prx"))) {'), [
        "lists Data\\pre's archive files itself",
    ]);
    assert.deepEqual(caught('const [size] = unpackNumbers("<iihHI", data, offset);'), [
        "reads an archive with its own parser",
    ]);
    // (left: core's ways in, THUG1's / THPS4's .pre, comments, another file's existence)
    for (const line of [
        'const f = findArchive(game, "Data", "pre", "qb_scripts.prx");',
        'for (const [n, d] of prx.entries(path.join(pre, "qb_scripts.prx"))) {',
        'const pre = findCaseless(install, "Data", "pre", "qb.pre");',
        "// the archives were in thug2-decomp-backup",
        'if (fs.existsSync(path.join(dir, "levels.json"))) {',
    ])
        assert.deepEqual(caught(line), [], line);
    // (the one way in is allowed what it does)
    assert.deepEqual(
        sitesIn(
            "node_modules/thug2-level-converter-core/level_port/archive_files.ts",
            "if (isFile(file)) return prx.readArchive(readFileSync(file));",
        ),
        [],
    );
});
