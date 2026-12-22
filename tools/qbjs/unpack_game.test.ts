// NOT ORIGINAL - unpack_game.ts: a converter's staged source-game scripts (careers/<id>.json's trick_set.scripts) are
// not THUG2 scripts to unpack (round BATCH7); the layout - every .qb with its .ts, the archives' files loose, a wholly
// redundant archive soft-deleted with its list left behind, --restore the folder as it was (round QBTS-DUAL).
import assert from "node:assert/strict";
import {
    existsSync,
    mkdirSync,
    mkdtempSync,
    readdirSync,
    readFileSync,
    rmSync,
    statSync,
    writeFileSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join, relative, sep } from "node:path";
import { test } from "node:test";
import * as prx from "thug2-level-converter-core/level_port/prx.ts";
import {
    archiveFileList,
    careerSourceScripts,
    cutsceneLabel,
    cutsceneScript,
    isUnpacked,
    restore,
    unpack,
} from "./unpack_game.ts";

test("the careers' trick-set script folders are left out, nothing else", () => {
    const root = mkdtempSync(join(tmpdir(), "unpack-careers-"));
    try {
        const careers = join(root, "careers");
        mkdirSync(join(careers, "thps3_scripts"), { recursive: true });
        writeFileSync(
            join(careers, "thps3.json"),
            JSON.stringify({ id: "thps3", trick_set: { scripts: "thps3_scripts" } }),
        );
        // (round SRCDEFS: a career without a trick set names its source scripts so - THUG1's)
        writeFileSync(
            join(careers, "thug1.json"),
            JSON.stringify({ id: "thug1", source_scripts: { scripts: "thug1_scripts" } }),
        );
        writeFileSync(join(careers, "other.json"), JSON.stringify({ id: "other" }));
        writeFileSync(join(careers, "broken.json"), "{");
        assert.deepEqual(careerSourceScripts(root).sort(), [
            `${join(careers, "thps3_scripts").toLowerCase()}${sep}`,
            `${join(careers, "thug1_scripts").toLowerCase()}${sep}`,
        ]);
        assert.deepEqual(careerSourceScripts(join(root, "none")), []);
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});

// (round T1CUT) a cutscene's own script file: its .cut's asset of type 0x2BBEA5C3, made "<name's checksum>.ts" -
// the name the game loads it under (cutscene_package.cpp "%08x.qb")
test("a cutscene's script file is its bundle's qb asset, named by the cutscene's name", () => {
    const qb = Buffer.from([0x23, 0x16, 1, 2, 3, 4, 0]);
    const other = Buffer.from([9, 9, 9, 9]);
    const bundle = Buffer.alloc(8 + 32 + 4 + qb.length);
    bundle.writeUInt32LE(1, 0);
    bundle.writeUInt32LE(2, 4);
    const rows: [number, Buffer, number][] = [
        [40, other, 0x05ca1497],
        [44, qb, 0x2bbea5c3],
    ];
    rows.forEach(([offset, data, type], i) => {
        bundle.writeUInt32LE(offset, 8 + i * 16);
        bundle.writeUInt32LE(data.length, 12 + i * 16);
        bundle.writeUInt32LE(type, 20 + i * 16);
        data.copy(bundle, offset);
    });
    assert.deepEqual(cutsceneScript(bundle), qb);
    assert.equal(cutsceneScript(bundle.subarray(0, 8 + 16)), null);
    // (the game's checksum of the name, case-blind: NJ_01V's file is 677f7645.qb)
    assert.equal(cutsceneLabel("NJ_01V"), 0x677f7645);
    assert.equal(cutsceneLabel("nj_01v"), 0x677f7645);
});

// Every file under `root` with its bytes (base64), by its path.
function contents(root: string): Map<string, string> {
    const out = new Map<string, string>();
    const walk = (path: string) => {
        for (const name of readdirSync(path)) {
            const at = join(path, name);
            if (statSync(at).isDirectory()) walk(at);
            else out.set(relative(root, at), readFileSync(at).toString("base64"));
        }
    };
    walk(root);
    return out;
}

test("unpacked: each .qb beside its .ts, the archives loose, a redundant archive soft-deleted; restore puts it back", () => {
    const root = mkdtempSync(join(tmpdir(), "unpack-layout-"));
    try {
        // (two QB files: an empty one, and one of two line ends - the loose copy with something the archive's hasn't)
        const archived = Buffer.from([0x01, 0x00]);
        const loose = Buffer.from([0x01, 0x01, 0x00]);
        const file = (path: string, data: Buffer | string) => {
            mkdirSync(join(root, path, ".."), { recursive: true });
            writeFileSync(join(root, path), data);
        };
        file("Data/scripts/game/levels.qb", loose);
        file("Data/scripts/own.qb", loose);
        const archive = (name: string, files: [string, Buffer][]) =>
            file(
                `Data/pre/${name}`,
                prx.writeArchive({ version: prx.PRX_VERSION, entries: files.map(([n, d]) => prx.makeEntry(n, d)) }),
            );
        archive("qb_scripts.prx", [
            ["scripts\\game\\levels.qb", archived],
            ["sounds\\only_here.bin", Buffer.from("sound")],
        ]);
        // (an earlier archive's copy of a name is the loose one: a later archive holding it differently stays)
        archive("same.prx", [["sounds\\only_here.bin", Buffer.from("sound")]]);
        archive("z_other.prx", [["sounds\\only_here.bin", Buffer.from("another")]]);
        const before = contents(root);

        const { record, failed } = unpack(root);
        assert.deepEqual(failed, []);
        assert.ok(isUnpacked(root));
        // (the archive's copy over the loose one that differs - that one in the backup -, each .qb with its .ts)
        assert.deepEqual(readFileSync(join(root, "Data/scripts/game/levels.qb")), archived);
        assert.deepEqual(readFileSync(join(root, "thug2-decomp-backup/Data/scripts/game/levels.qb")), loose);
        assert.ok(existsSync(join(root, "Data/scripts/game/levels.ts")));
        assert.deepEqual(readFileSync(join(root, "Data/scripts/own.qb")), loose);
        assert.ok(existsSync(join(root, "Data/scripts/own.ts")));
        assert.equal(readFileSync(join(root, "Data/sounds/only_here.bin"), "utf8"), "sound");
        // (wholly redundant: moved, its list left; one whose file isn't loose as it has it stays)
        assert.ok(!existsSync(join(root, "Data/pre/qb_scripts.prx")));
        assert.ok(!existsSync(join(root, "Data/pre/same.prx")));
        assert.ok(existsSync(join(root, "Data/pre/z_other.prx")));
        assert.deepEqual(
            record.kept?.map((k) => k.archive),
            ["z_other.prx"],
        );
        assert.deepEqual(archiveFileList(root, "qb_scripts.prx")?.files, [
            { name: "scripts\\game\\levels.qb", size: archived.length },
            { name: "sounds\\only_here.bin", size: 5 },
        ]);
        assert.equal(archiveFileList(root, "z_other.prx"), null);

        restore(root);
        assert.ok(!isUnpacked(root));
        assert.deepEqual(contents(root), before);
        // (and no folder it made - Data\sounds was only in the archives)
        assert.ok(!existsSync(join(root, "Data/sounds")));
    } finally {
        rmSync(root, { recursive: true, force: true });
    }
});
