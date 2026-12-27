// The twin session's launcher (twin.ts): the side-by-side layout and the recorder's ini.

import assert from "node:assert/strict";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import { test } from "node:test";
import { checksum, QbFile } from "thug2-level-converter-core/level_port/qb.ts";
import {
    careerFlagsFile,
    careerPrefixNamesText,
    careerStartArgs,
    channelMismatch,
    channelVersionOf,
    dispatchedNames,
    flagNumbersText,
    frameworkNamesText,
    GAME_SIDES,
    type MonitorInfo,
    ourLevelArgs,
    padsPath,
    sharedBindings,
    sideBySide,
    twinIni,
    windowedPartymod,
} from "./twin.ts";

const FULL_HD: MonitorInfo = {
    primary: true,
    workX: 0,
    workY: 0,
    workW: 1920,
    workH: 1032,
    dpi: 96,
    caption: 23,
    frameX: 4,
    frameY: 4,
    pad: 4,
};

test("two 16:9 windows side by side: as large as the halves allow, frames and title bars inside the work area", () => {
    const { thug1, ours } = sideBySide(FULL_HD, 16 / 9);
    assert.deepEqual([thug1.width, thug1.height], [944, 530]);
    assert.deepEqual([ours.width, ours.height], [944, 530]);
    assert.equal(thug1.x, 8);
    assert.equal(ours.x, 968);
    // (no overlap: THUG1's right frame edge before ours' left one)
    assert.ok(thug1.x + thug1.width + 8 <= ours.x - 8);
    assert.ok(thug1.y - 31 >= 0 && thug1.y + thug1.height + 8 <= 1032);
});

test("a tall-enough limit: the height decides on a wide monitor, and --size is kept", () => {
    const wide: MonitorInfo = {
        ...FULL_HD,
        workX: 1920,
        workW: 5120,
        workH: 1400,
        dpi: 144,
        caption: 34,
        frameX: 6,
        frameY: 6,
        pad: 6,
    };
    const { thug1, ours } = sideBySide(wide, 16 / 9);
    assert.equal(thug1.height, 1400 - (34 + 6 + 6) - 12);
    assert.equal(Math.round((thug1.width / thug1.height) * 9), 16);
    assert.ok(thug1.x >= 1920 && ours.x >= 1920 + 2560);
    const fixed = sideBySide(FULL_HD, 16 / 9, { width: 800, height: 450 });
    assert.deepEqual([fixed.thug1.width, fixed.thug1.height, fixed.ours.width], [800, 450, 800]);
});

test("the recorder's ini carries the window, the shots and the close-with-the-host", () => {
    const text = twinIni({
        level: "load_nj",
        gameType: "freeskate",
        outDir: "C:\\t\\twin",
        session: "default",
        seed: 1,
        rng: "keyed",
        calls: "",
        mute: true,
        windowDisplay: 0,
        windowRect: { x: 8, y: 262, width: 944, height: 530 },
        shots: "C:\\g\\twin-shots\\x",
    });
    assert.match(text, /window_rect=8,262,944,530/);
    assert.match(text, /shots=C:\\g\\twin-shots\\x/);
    assert.match(text, /end_with_host=1/);
});

test("one skater on both sides: THUG1's recorder selects it, ours starts the level with the career's skater layer", () => {
    const text = twinIni({
        level: "load_nj",
        gameType: "freeskate",
        outDir: "C:\\t\\twin",
        session: "default",
        seed: 1,
        rng: "keyed",
        calls: "",
        mute: true,
        windowDisplay: 0,
        skater: "hawk",
    });
    assert.match(text, /^skater=hawk$/m);
    assert.deepEqual(ourLevelArgs("nj", { career: "thug1", skater: "hawk" }), [
        "-twin-level",
        "nj",
        "-twin-career",
        "thug1",
        "-twin-skater",
        "hawk",
    ]);
    assert.deepEqual(ourLevelArgs("nj", null), ["-level", "nj"]);
    assert.deepEqual(ourLevelArgs("sch", { career: "thps4", skater: "hawk", careerMode: "portedcareer" }), [
        "-twin-level",
        "sch",
        "-twin-career",
        "thps4",
        "-twin-skater",
        "hawk",
        "-twin-career-mode",
        "portedcareer",
    ]);
    assert.doesNotMatch(
        twinIni({
            level: "l",
            gameType: "freeskate",
            outDir: "o",
            session: "s",
            seed: 1,
            rng: "keyed",
            calls: "",
            mute: true,
            windowDisplay: 0,
        }),
        /skater=/,
    );
});

test("the channel version is read from a file's stamp; a missing stamp is older than the stamps", () => {
    assert.equal(channelVersionOf(Buffer.from("xx\0THUG-TWIN-CHANNEL-VERSION=3;\0yy", "latin1")), 3);
    assert.equal(channelVersionOf(Buffer.from("no stamp here", "latin1")), null);
});

test("a game and a recorder of different channel versions are refused with the fix named", () => {
    assert.equal(channelMismatch({ name: "our game", version: 3 }, { name: "the recorder DLL", version: 3 }), null);
    const old = channelMismatch({ name: "our game", version: 3 }, { name: "the recorder DLL", version: null });
    assert.match(old ?? "", /recorder DLL has no version stamp/);
    assert.match(old ?? "", /build_recorder\.cmd/);
    const behind = channelMismatch({ name: "our game", version: 2 }, { name: "the recorder DLL", version: 3 });
    assert.match(behind ?? "", /newer game build/);
});

test("every session keeps its pads unless replaying or --no-record; --record names the file", () => {
    assert.equal(
        padsPath({}, "C:\\Games\\THUG2-3", "20261222-194454"),
        path.join("C:\\Games\\THUG2-3", "twin-pads", "20261222-194454.pads"),
    );
    assert.equal(padsPath({ noRecord: true }, "C:\\G", "s"), "");
    assert.equal(padsPath({ replay: "x.pads" }, "C:\\G", "s"), "");
    assert.equal(padsPath({ record: "C:\\p.pads", replay: "x.pads" }, "C:\\G", "s"), path.resolve("C:\\p.pads"));
});

test("THUG1's partymod.ini: windowed at the size, PartyMod's PS2 trigger patch off (round T1TWININPUT)", () => {
    const out = windowedPartymod(
        "[Graphics]\nWindowed=0\n\n[Miscellaneous]\nUsePS2Controls=1\nGlyphStyle=1\n",
        944,
        530,
    );
    assert.match(out, /UsePS2Controls=0/);
    assert.doesNotMatch(out, /UsePS2Controls=1/);
    assert.match(out, /GlyphStyle=1/);
    assert.match(out, /Windowed=1/);
    assert.match(out, /ResolutionX=944/);
});

test("THUG1's partymod.ini given our bindings, its spin keys swapped for its PartyMod (round TWIN10)", () => {
    const thug1 =
        "[Keybinds]\nOllie=44\nSpinLeft=4\nSpinRight=22\nNollie=4\nSwitch=22\nCameraUp=87\n\n[Gamepad]\nSpinLeft=9\nOllie=0\n";
    const ours =
        "[Keybinds]\nOllie=44\nSpinLeft=43\nSpinRight=57\nNollie=4\nSwitch=22\nCaveman=8\n\n[Gamepad]\nOllie=1 ; x\nGrab=24\n";
    const unshared: string[] = [];
    const out = sharedBindings(thug1, ours, unshared);
    // our SpinLeft (Tab, black in ours) is THUG1's SpinRight (black in its PartyMod), and the other way round
    assert.match(out, /^SpinRight=43$/m);
    assert.match(out, /^SpinLeft=57$/m);
    assert.match(out, /^Nollie=4$/m);
    assert.match(out, /^Switch=22$/m);
    // a key our ini leaves out: our default (CameraUp: the keypad's plus, 87; Grind: keypad 8, 96)
    assert.match(out, /^CameraUp=87$/m);
    assert.match(out, /^Grind=96$/m);
    assert.doesNotMatch(out, /Caveman/);
    // the controller as it is: our value, else our default; a button THUG1's PartyMod hasn't left out and listed
    assert.match(out, /\[Gamepad\][^[]*^Ollie=1$/m);
    assert.match(out, /\[Gamepad\][^[]*^SpinLeft=9$/m);
    assert.doesNotMatch(out, /^Grab=24$/m);
    assert.deepEqual(unshared, ["[Gamepad] Grab=24"]);
});

test("the career's numbered flags for ours: each global of global_flags.qb as `<number> <name>` (round TWIN6)", () => {
    const u32 = (v: number) => {
        const b = Buffer.alloc(4);
        b.writeUInt32LE(v >>> 0);
        return b;
    };
    const global = (name: string, v: number) =>
        Buffer.concat([
            Buffer.from([0x16]),
            u32(checksum(name)),
            Buffer.from([0x07, 0x17]),
            u32(v),
            Buffer.from([0x01]),
        ]);
    const symbol = (name: string) =>
        Buffer.concat([Buffer.from([0x2b]), u32(checksum(name)), Buffer.from(`${name}\0`, "latin1")]);
    const qbFile = Buffer.concat([
        global("TAP_BUTTONS_EXPLAINED", 117),
        global("LEVEL_UNLOCKED_NJ", 101),
        symbol("TAP_BUTTONS_EXPLAINED"),
        symbol("LEVEL_UNLOCKED_NJ"),
        Buffer.from([0]),
    ]);
    assert.equal(flagNumbersText(qbFile), "117 TAP_BUTTONS_EXPLAINED\r\n101 LEVEL_UNLOCKED_NJ\r\n");
    assert.equal(
        careerFlagsFile("C:/Games/THUG2-2", "thug1"),
        path.join("C:/Games/THUG2-2", "thug2-decomp-thug1", "careers", "thug1_scripts", "global_flags.qb"),
    );
});

test("the source game's names of a converter's renamed scripts: a net-mode dispatcher's else branch (round TWIN18)", () => {
    const u32 = (v: number) => {
        const b = Buffer.alloc(4);
        b.writeUInt32LE(v >>> 0);
        return b;
    };
    const name = (text: string) => Buffer.concat([Buffer.from([0x16]), u32(checksum(text))]);
    // `script <name> { if InNetGame { <net> <...> } else { <other> <...> } }` as thug1_levels.ts netDispatcher compiles it
    const dispatcher = (script: string, net: string, other: string) =>
        Buffer.concat([
            Buffer.from([0x23]),
            name(script),
            Buffer.from([0x01, 0x47, 0x12, 0x00]),
            name("InNetGame"),
            Buffer.from([0x01]),
            name(net),
            Buffer.from([0x2c, 0x01, 0x48, 0x0b, 0x00, 0x01]),
            name(other),
            Buffer.from([0x2c, 0x01, 0x28, 0x01, 0x24, 0x01]),
        ]);
    // a script of one call only (no dispatch): nothing
    const plain = Buffer.concat([
        Buffer.from([0x23]),
        name("NJ_Plain"),
        Buffer.from([0x01]),
        name("THUG1_NJ_Plain"),
        Buffer.from([0x2c, 0x01, 0x24, 0x01]),
    ]);
    const data = Buffer.concat([
        dispatcher("NJ_Fluff_Chopper", "THUGPRO_NJ_Fluff_Chopper", "THUG1_NJ_Fluff_Chopper"),
        plain,
        Buffer.from([0]),
    ]);
    const found = dispatchedNames(new QbFile(data, "nj.qb", true));
    assert.deepEqual(found, [[checksum("THUG1_NJ_Fluff_Chopper"), checksum("NJ_Fluff_Chopper")]]);
});

test("each game side names its exe, its copy apart from its install and the career ours skates", () => {
    for (const [id, side] of Object.entries(GAME_SIDES)) {
        assert.equal(side.career, id);
        assert.notEqual(side.copy.toLowerCase(), side.source.toLowerCase());
        assert.match(side.exe, /\.exe$/);
        assert.match(side.originalLevel, /^load_/);
    }
    // (only THUG1's recorder goes in at the entry point, and only THUG1 has profile flags to copy)
    assert.deepEqual(
        Object.values(GAME_SIDES)
            .filter((s) => s.atEntry || s.profileFlags)
            .map((s) => s.name),
        ["THUG1"],
    );
    // (round TWINTH22) THPS3 and THPS4 run --career in their careers' own modes, with the original's progress; only
    // THPS3's skips the level's intro (its career intro holds its skater for the goals screen)
    assert.deepEqual(
        Object.values(GAME_SIDES)
            .filter((s) => s.careerMode !== undefined && s.careerProgress === true)
            .map((s) => s.name),
        ["THPS4", "THPS3"],
    );
    assert.equal(GAME_SIDES.thps3?.careerMode, "portedclassic");
    assert.deepEqual(careerStartArgs(GAME_SIDES.thps3!), ["-twin-career-progress", "-twin-skip-intro"]);
    assert.deepEqual(careerStartArgs(GAME_SIDES.thps4!), ["-twin-career-progress"]);
    assert.ok(Object.values(GAME_SIDES).every((s) => s.noCareer === undefined));
});

test("the recorder's ini skips the original's level intro only when asked", () => {
    const base = {
        level: "load_foun",
        gameType: "career",
        outDir: "o",
        session: "s",
        seed: 1,
        rng: "keyed",
        calls: "",
        mute: true,
        windowDisplay: 0,
    };
    assert.match(twinIni({ ...base, skipIntro: true }), /^skip_intro=1\r$/m);
    assert.doesNotMatch(twinIni(base), /skip_intro/);
});

test("the recorder's ini names the original game and its front-end levels", () => {
    const text = twinIni({
        game: "THPS4",
        frontEndLevels: "load_skateshop,load_mainmenu",
        level: "load_sch",
        gameType: "freeskate",
        outDir: "o",
        session: "s",
        seed: 1,
        rng: "keyed",
        calls: "",
        mute: true,
        windowDisplay: 0,
    });
    assert.match(text, /the twin session's THPS4 side/);
    assert.match(text, /^front_end_levels=load_skateshop,load_mainmenu\r$/m);
    assert.match(text, /^level=load_sch\r$/m);
});

test("the overlay's framework names are read as `<ours> <source>` lines (round TWINTH22)", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "twinnames-"));
    assert.equal(frameworkNamesText(dir), "");
    fs.writeFileSync(path.join(dir, "source_names.txt"), "ported_career_cash_icon init_cash_icon\r\nbad line here\r\n");
    assert.equal(frameworkNamesText(dir), "ported_career_cash_icon init_cash_icon\r\n");
    fs.rmSync(dir, { recursive: true });
});

test("a career's prefixed scripts are named by the source's names (round TWINTH23)", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "twinprefix-"));
    assert.equal(careerPrefixNamesText(dir, "thps4"), "");
    fs.mkdirSync(path.join(dir, "careers"));
    fs.writeFileSync(path.join(dir, "careers", "thps4.json"), JSON.stringify({ script_prefix: "thps4_" }));
    fs.mkdirSync(path.join(dir, "levels", "sch"), { recursive: true });
    const entry = (name: string) => {
        const id = Buffer.alloc(4);
        id.writeUInt32LE(checksum(name));
        return Buffer.concat([Buffer.from([0x2b]), id, Buffer.from(name, "latin1"), Buffer.from([0])]);
    };
    const text = Buffer.from("DM_thps4_board01.png", "latin1"); // (a texture name: no 0x2B entry)
    fs.writeFileSync(
        path.join(dir, "levels", "sch", "sch_career.qb"),
        Buffer.concat([text, Buffer.from([0]), entry("thps4_GenericProWaiting"), entry("GenericProWaiting")]),
    );
    assert.equal(careerPrefixNamesText(dir, "thps4"), "thps4_GenericProWaiting GenericProWaiting\r\n");
    fs.rmSync(dir, { recursive: true });
});
