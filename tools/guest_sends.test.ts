// NOT ORIGINAL (round QUITNET) - the rule for messages to the host: the game's objects, scripts and modules send
// through net::send_to_host / net::send_bulk_to_host (src/engine/net/session_query.h), which drop the message when the
// guest is gone (the server left while a level still runs). A direct call of the guest's own send_to_host /
// send_bulk_to_host outside the network library is only allowed where the call holds its guest for certain - the join
// protocol on the guest it is joining with, or a null check the original made itself - listed below with how many.

import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join, relative } from "node:path";
import { test } from "node:test";

const ROOT = join(import.meta.dirname, "..");

// file -> the direct calls it may make, and why its guest is there
const HELD: Record<string, { count: number; why: string }> = {
    "src/game/online/gamenet_join.cpp": {
        count: 2,
        why: "the connection request on the guest just made; a handler's own receiver",
    },
    "src/game/online/level_gate.cpp": {
        count: 1,
        why: "the level announcement on the guest being joined, before its request",
    },
    "src/game/online/gamenet_player_lists.cpp": {
        count: 1,
        why: "the face texture while joining: the guest's connection walked first",
    },
    "src/game/online/gamenet_state.cpp": {
        count: 1,
        why: "the ready answer: each client app null-checked (the original's)",
    },
    "src/game/commands/net_state_cfuncs.cpp": { count: 1, why: "Joined: the client app null-checked (the original's)" },
    "src/game/skate/skate_net_relay.cpp": {
        count: 1,
        why: "LeaveServer's request: the client app null-checked (the original's)",
    },
};

function sourceFiles(folder: string, out: string[] = []): string[] {
    for (const entry of readdirSync(folder, { withFileTypes: true })) {
        const path = join(folder, entry.name);
        if (entry.isDirectory()) sourceFiles(path, out);
        else if (/\.(cpp|h)$/.test(entry.name)) out.push(path);
    }
    return out;
}

test("messages to the host go through net::send_to_host outside the network library", () => {
    const counts: Record<string, number> = {};
    for (const path of sourceFiles(join(ROOT, "src"))) {
        const name = relative(ROOT, path).replaceAll("\\", "/");
        if (name.startsWith("src/engine/net/")) continue;
        const direct = readFileSync(path, "utf8").match(/(->|\.)\s*send(_bulk)?_to_host\(/g);
        if (direct) counts[name] = direct.length;
    }
    const allowed = Object.fromEntries(Object.entries(HELD).map(([file, held]) => [file, held.count]));
    assert.deepEqual(counts, allowed);
});
