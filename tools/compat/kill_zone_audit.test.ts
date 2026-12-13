import assert from "node:assert/strict";
import { test } from "node:test";
import * as qb from "thug2-level-converter-core/level_port/qb.ts";
import { isKillZone } from "./kill_zone_audit.ts";

const name = (text: string): [number, Buffer] => {
    const b = Buffer.alloc(4);
    b.writeUInt32LE(qb.checksum(text));
    return [0x16, b];
};
const IF: [number, Buffer] = [0x25, Buffer.alloc(0)];
const ELSE: [number, Buffer] = [0x26, Buffer.alloc(0)];
const ENDIF: [number, Buffer] = [0x28, Buffer.alloc(0)];

test("a kill zone's line: kill commands and the ifs between them", () => {
    assert.ok(isKillZone([[name("SK3_KillSkater_Water"), name("Bail")]]));
    assert.ok(
        isKillZone([
            [IF, name("InMultiplayerGame")],
            [name("SK3_KillSkater")],
            [ELSE],
            [name("KillSkater"), name("node")],
            [ENDIF],
        ]),
    );
});

test("a source trigger script is no kill zone line", () => {
    // (THPS4 Alcatraz's agt_WaterKill01Script as the career translates it: ALC_KillWater)
    assert.ok(!isKillZone([[name("ALC_KillWater")]]));
    assert.ok(!isKillZone([[name("PlaySound"), name("FallWater")], [name("SK3_KillSkater")]]));
    assert.ok(!isKillZone([]));
});
