// NOT ORIGINAL - tools/race_clocks.ts: a career script's races and their clocks.

import assert from "node:assert/strict";
import { test } from "node:test";
import { fullClock, racesIn, startClock } from "./race_clocks.ts";

const SCRIPT = `script("hof_AddGoal_Race", function* (p) {
    yield* thps4_AddGoal_Race(
        N.career_only,
        {
            goal_text: tr("hof_career.deliver_the_pizzas"),
            race_waypoints: [
                { id: N.TRG_G_RACE_RaceNav01, scr: N.hof_race_waypoint_1, flag: N.got_1, time: 15 },
                { id: N.TRG_G_RACE_RaceNav02, scr: N.hof_race_waypoint_2, flag: N.got_2, time: 10 },
                { id: N.TRG_G_RACE_RaceNav03, flag: N.got_3, extra: { time: 99 }, time: 10 },
                { id: N.TRG_G_RACE_RaceNav04, scr: N.hof_race_waypoint_4, flag: N.got_4 },
            ],
        },
    );
});
`;

test("racesIn: each waypoint's own time, the script holding the list", () => {
    const [race, ...rest] = racesIn(SCRIPT, "THPS4", "hof");
    assert.equal(rest.length, 0);
    assert.equal(race?.script, "hof_AddGoal_Race");
    assert.deepEqual(race?.times, [15, 10, 10, null]);
    assert.equal(startClock(race!), 15);
    assert.equal(fullClock(race!), 35);
});
